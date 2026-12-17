#include "unwind.h"

#include <dwarf.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common.h"
#include "strmap.h"

typedef struct proc_state {
    pid_t pid;
    Dwfl *dwfl;
    bool failed;            /* do not retry a process we cannot inspect */
    char *exe;              /* readlink(/proc/pid/exe) */
    struct proc_state *next;
} proc_state;

struct bt_unwinder {
    int max_depth;
    bool use_debuginfod;
    bool env_done;
    bt_symbolizer *sym;
    proc_state *procs;
    strmap *warned;         /* modules already reported as stripped */
    char *root_exe;         /* executable of the first process unwound */
};

static char *debuginfo_path;
static const Dwfl_Callbacks callbacks = {
    .find_elf = dwfl_linux_proc_find_elf,
    .find_debuginfo = dwfl_standard_find_debuginfo,
    .debuginfo_path = &debuginfo_path,
};

bt_unwinder *bt_unwinder_new(int max_depth, bool use_debuginfod, bt_symbolizer *sym)
{
    bt_unwinder *u = xcalloc(1, sizeof *u);
    u->max_depth = max_depth > 0 ? max_depth : BT_DEFAULT_DEPTH;
    u->use_debuginfod = use_debuginfod;
    u->sym = sym;
    u->warned = strmap_new();
    return u;
}

static void proc_free(proc_state *p)
{
    if (p->dwfl)
        dwfl_end(p->dwfl);
    free(p->exe);
    free(p);
}

void bt_unwinder_free(bt_unwinder *u)
{
    if (!u)
        return;
    while (u->procs) {
        proc_state *p = u->procs;
        u->procs = p->next;
        proc_free(p);
    }
    strmap_free(u->warned, NULL);
    free(u->root_exe);
    free(u);
}

void bt_unwinder_forget(bt_unwinder *u, pid_t pid)
{
    for (proc_state **pp = &u->procs; *pp; pp = &(*pp)->next) {
        if ((*pp)->pid == pid) {
            proc_state *p = *pp;
            *pp = p->next;
            proc_free(p);
            return;
        }
    }
}

/* (Re)load the module list from /proc/pid/maps. A full report (not
 * dwfl_report_begin_add) also drops modules that were unmapped, so a new
 * mapping at a recycled address cannot collide with a stale module;
 * modules reported again unchanged are kept, with their loaded data. */
static int report_modules(Dwfl *d, pid_t pid)
{
    dwfl_report_begin(d);
    int r = dwfl_linux_proc_report(d, pid);
    if (dwfl_report_end(d, NULL, NULL) != 0 && r == 0)
        r = -1;
    return r;
}

static const char *dwfl_err(int r)
{
    return r > 0 ? strerror(r) : dwfl_errmsg(-1);
}

static proc_state *get_proc(bt_unwinder *u, pid_t pid)
{
    for (proc_state *p = u->procs; p; p = p->next)
        if (p->pid == pid)
            return p;

    /* Done here, after the tracee was forked, so that the traced program
     * still inherits the user's environment unchanged. */
    if (!u->env_done) {
        if (!u->use_debuginfod)
            unsetenv("DEBUGINFOD_URLS");
        u->env_done = true;
    }

    proc_state *p = xcalloc(1, sizeof *p);
    p->pid = pid;
    p->next = u->procs;
    u->procs = p;

    char link[64];
    snprintf(link, sizeof link, "/proc/%d/exe", (int)pid);
    char buf[PATH_MAX];
    ssize_t n = readlink(link, buf, sizeof buf - 1);
    if (n > 0) {
        buf[n] = '\0';
        p->exe = xstrdup(buf);
        /* Launcher events are never unwound, so the first process seen
         * here is the traced program itself. */
        if (!u->root_exe)
            u->root_exe = xstrdup(buf);
    }

    p->dwfl = dwfl_begin(&callbacks);
    if (!p->dwfl) {
        bt_warn("pid %d: dwfl_begin: %s", (int)pid, dwfl_errmsg(-1));
        p->failed = true;
        return p;
    }
    int r = report_modules(p->dwfl, pid);
    if (r != 0) {
        bt_warn("pid %d: cannot read memory map: %s", (int)pid, dwfl_err(r));
        p->failed = true;
        return p;
    }
    /* We already are the tracer and the thread is stopped: libdwfl must
     * not PTRACE_ATTACH / detach itself. */
    r = dwfl_linux_proc_attach(p->dwfl, pid, true);
    if (r != 0) {
        bt_warn("pid %d: dwfl_linux_proc_attach: %s", (int)pid, dwfl_err(r));
        p->failed = true;
    }
    return p;
}

typedef struct {
    bt_frame *frames;
    size_t n;
    size_t max;
    bool depth_reached;
} walk;

static int frame_cb(Dwfl_Frame *state, void *arg)
{
    walk *w = arg;
    if (w->n >= w->max) {
        w->depth_reached = true;
        return DWARF_CB_ABORT;
    }
    Dwarf_Addr pc;
    bool activation;
    if (!dwfl_frame_pc(state, &pc, &activation))
        return DWARF_CB_ABORT;
    w->frames[w->n].pc = pc;
    w->frames[w->n].activation = activation;
    w->n++;
    return DWARF_CB_OK;
}

static int walk_stack(Dwfl *d, pid_t tid, walk *w)
{
    w->n = 0;
    w->depth_reached = false;
    return dwfl_getthread_frames(d, tid, frame_cb, w);
}

/* Index of the first frame outside every known module, or -1. */
static long first_unknown(Dwfl *d, const walk *w)
{
    for (size_t i = 0; i < w->n; i++) {
        Dwarf_Addr pc = w->frames[i].pc;
        if (!w->frames[i].activation && pc)
            pc--;
        if (!dwfl_addrmodule(d, pc))
            return (long)i;
    }
    return -1;
}

void bt_unwind_event(bt_unwinder *u, bt_event *ev)
{
    proc_state *p = get_proc(u, ev->pid);
    if (p->failed) {
        ev->flags |= BT_EV_UNWIND_PARTIAL;
        return;
    }
    walk w;
    w.max = (size_t)u->max_depth;
    w.frames = xcalloc(w.max, sizeof *w.frames);
    int r = walk_stack(p->dwfl, ev->tid, &w);

    /* A frame outside every known module means the address space changed
     * since the module list was read (ld.so mapping libc, dlopen): refresh
     * the list and walk again, once. */
    if (w.n == 0 || first_unknown(p->dwfl, &w) >= 0) {
        if (report_modules(p->dwfl, ev->pid) == 0)
            r = walk_stack(p->dwfl, ev->tid, &w);
    }
    /* r == 0: reached the outermost frame. Otherwise the walk stopped on
     * an error or at max depth; with no frame at all it is an error. */
    if (w.n == 0 || (r != 0 && !w.depth_reached && first_unknown(p->dwfl, &w) >= 0))
        ev->flags |= BT_EV_UNWIND_PARTIAL;

    for (size_t i = 0; i < w.n; i++) {
        bool no_dwarf;
        bt_symbolize_frame(u->sym, p->dwfl, &w.frames[i], &no_dwarf);
        bt_frame *f = &w.frames[i];
        if (no_dwarf && f->module && p->exe && strcmp(f->module, p->exe) == 0) {
            ev->flags |= BT_EV_NO_DEBUGINFO;
            /* Warn about the program the user asked to trace, not about
             * every system tool it runs (/bin/true, sh, ...). */
            bool is_root = u->root_exe && strcmp(f->module, u->root_exe) == 0;
            if (is_root && !strmap_has(u->warned, f->module)) {
                strmap_put(u->warned, f->module, NULL);
                bt_warn("warning: %s has no debug information (stripped?): "
                        "its frames cannot be attributed",
                        f->module);
            }
        }
    }
    if (w.n == 0) {
        free(w.frames);
        w.frames = NULL;
    }
    ev->frames = w.frames;
    ev->nframes = w.n;
}
