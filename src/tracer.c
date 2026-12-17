#include "tracer.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "seccomp.h"
#include "syscalls.h"

#define AUDIT_ARCH_X86_64_ 0xC000003Eu
#define X32_SYSCALL_BIT 0x40000000L

typedef struct {
    pid_t tid;
    pid_t tgid;          /* 0 until known */
    bool start_seen;     /* initial SIGSTOP of an auto-attached task consumed */
    bt_event *pending;   /* syscall entered, exit not seen yet */
} task;

typedef struct {
    const bt_tracer_opts *opts;
    task **v;
    size_t n, cap;
    uint64_t seq;
    bool warned_compat;
    pid_t launcher;      /* root process until its first successful exec */
    pid_t *uring;        /* live processes already reported for io_uring */
    size_t nuring, uring_cap;
} tracer;

static task *task_find(tracer *t, pid_t tid)
{
    for (size_t i = 0; i < t->n; i++)
        if (t->v[i]->tid == tid)
            return t->v[i];
    return NULL;
}

static task *task_add(tracer *t, pid_t tid)
{
    if (t->n == t->cap) {
        t->cap = t->cap ? t->cap * 2 : 16;
        t->v = xrealloc(t->v, t->cap * sizeof *t->v);
    }
    task *k = xcalloc(1, sizeof *k);
    k->tid = tid;
    t->v[t->n++] = k;
    return k;
}

static task *task_get(tracer *t, pid_t tid)
{
    task *k = task_find(t, tid);
    return k ? k : task_add(t, tid);
}

static pid_t read_tgid(pid_t tid)
{
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/status", (int)tid);
    FILE *f = fopen(path, "re");
    if (!f)
        return 0;
    char line[256];
    pid_t tgid = 0;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "Tgid:", 5) == 0) {
            tgid = (pid_t)strtol(line + 5, NULL, 10);
            break;
        }
    }
    fclose(f);
    return tgid;
}

static pid_t task_tgid(task *k)
{
    if (!k->tgid) {
        pid_t g = read_tgid(k->tid);
        k->tgid = g > 0 ? g : k->tid;
    }
    return k->tgid;
}

static void emit(tracer *t, bt_event *ev)
{
    if (t->opts->on_event)
        t->opts->on_event(ev, t->opts->ctx);
    bt_event_free(ev);
}

/* Report the pending syscall of a task that will never see its exit. */
static void flush_pending(tracer *t, task *k)
{
    if (k->pending) {
        k->pending->flags |= BT_EV_NO_EXIT;
        emit(t, k->pending);
        k->pending = NULL;
    }
}

/* Report the use of io_uring once per process. */
static void uring_report(tracer *t, task *k)
{
    pid_t pid = task_tgid(k);
    for (size_t i = 0; i < t->nuring; i++)
        if (t->uring[i] == pid)
            return;
    if (t->nuring == t->uring_cap) {
        t->uring_cap = t->uring_cap ? t->uring_cap * 2 : 4;
        t->uring = xrealloc(t->uring, t->uring_cap * sizeof *t->uring);
    }
    t->uring[t->nuring++] = pid;
    if (t->opts->on_io_uring)
        t->opts->on_io_uring(pid, k->tid, t->opts->ctx);
}

/* The process is gone: its pid may be reused by another one. */
static void uring_forget(tracer *t, pid_t pid)
{
    for (size_t i = 0; i < t->nuring; i++) {
        if (t->uring[i] == pid) {
            t->uring[i] = t->uring[--t->nuring];
            return;
        }
    }
}

static void task_remove(tracer *t, pid_t tid)
{
    for (size_t i = 0; i < t->n; i++) {
        task *k = t->v[i];
        if (k->tid != tid)
            continue;
        flush_pending(t, k);
        pid_t tgid = k->tgid ? k->tgid : k->tid;
        t->v[i] = t->v[--t->n];
        free(k);
        bool alive = false;
        for (size_t j = 0; j < t->n; j++)
            if ((t->v[j]->tgid ? t->v[j]->tgid : t->v[j]->tid) == tgid)
                alive = true;
        if (!alive) {
            uring_forget(t, tgid);
            if (t->opts->on_process_exit)
                t->opts->on_process_exit(tgid, t->opts->ctx);
        }
        return;
    }
}

/* Syscall entry, seen either as a syscall-entry-stop (PTRACE_SYSCALL) or
 * as a PTRACE_EVENT_SECCOMP stop (seccomp mode): same registers, same
 * stack, same event. */
static void syscall_entry(tracer *t, task *k, uint32_t arch, uint64_t nr, const uint64_t args[6])
{
    if (arch != AUDIT_ARCH_X86_64_ || (nr & X32_SYSCALL_BIT)) {
        if (!t->warned_compat) {
            bt_warn("task %d uses a 32-bit/x32 syscall ABI: not traced", (int)k->tid);
            t->warned_compat = true;
        }
        return;
    }
    if (nr == BT_NR_IO_URING_SETUP) {
        uring_report(t, k);
        return;
    }
    const bt_syscall_desc *d = bt_syscall_lookup((long)nr);
    if (!d || !bt_syscall_enabled(d, t->opts->file_ops))
        return;
    flush_pending(t, k);
    bt_event *ev = bt_event_new();
    ev->seq = ++t->seq;
    ev->tid = k->tid;
    ev->pid = task_tgid(k);
    clock_gettime(CLOCK_REALTIME, &ev->ts);
    bt_syscall_decode(d, k->tid, args, ev);
    /* Before its exec, the root process still runs blametrace's code:
     * its stack says nothing about the traced program. */
    if (ev->pid == t->launcher)
        ev->flags |= BT_EV_LAUNCHER;
    else if (t->opts->on_entry)
        t->opts->on_entry(ev, t->opts->ctx);
    k->pending = ev;
}

static void handle_syscall_stop(tracer *t, task *k)
{
    struct __ptrace_syscall_info info;
    /* Zeroed so that tools unaware of this request (valgrind) see the
     * buffer as initialised. */
    memset(&info, 0, sizeof info);
    long r = ptrace(PTRACE_GET_SYSCALL_INFO, k->tid, (void *)sizeof info, &info);
    if (r < 0) {
        if (errno != ESRCH)
            bt_warn_errno("PTRACE_GET_SYSCALL_INFO(%d)", (int)k->tid);
        return;
    }
    if (info.op == PTRACE_SYSCALL_INFO_ENTRY) {
        uint64_t args[6];
        for (int i = 0; i < 6; i++)
            args[i] = info.entry.args[i];
        syscall_entry(t, k, info.arch, info.entry.nr, args);
    } else if (info.op == PTRACE_SYSCALL_INFO_SECCOMP) {
        uint64_t args[6];
        for (int i = 0; i < 6; i++)
            args[i] = info.seccomp.args[i];
        syscall_entry(t, k, info.arch, info.seccomp.nr, args);
    } else if (info.op == PTRACE_SYSCALL_INFO_EXIT) {
        bt_event *ev = k->pending;
        if (!ev)
            return;
        k->pending = NULL;
        ev->has_ret = true;
        ev->ret = info.exit.rval;
        emit(t, ev);
    }
}

static void handle_event_stop(tracer *t, task *k, int event)
{
    unsigned long msg = 0;
    switch (event) {
    case PTRACE_EVENT_FORK:
    case PTRACE_EVENT_VFORK:
    case PTRACE_EVENT_CLONE:
        if (ptrace(PTRACE_GETEVENTMSG, k->tid, NULL, &msg) == 0) {
            /* The new task may already have reported its first stop. */
            (void)task_get(t, (pid_t)msg);
        }
        break;
    case PTRACE_EVENT_EXEC: {
        if (ptrace(PTRACE_GETEVENTMSG, k->tid, NULL, &msg) < 0)
            msg = (unsigned long)k->tid;
        pid_t former = (pid_t)msg;
        if (former != k->tid) {
            /* A non-leader thread called execve: it now has the leader's
             * tid. Its pending execve moves along; what the old leader was
             * doing will never complete. */
            task *old = task_find(t, former);
            flush_pending(t, k);
            if (old) {
                k->pending = old->pending;
                if (k->pending)
                    k->pending->tid = k->tid;
                old->pending = NULL;
                old->tgid = task_tgid(k);
                task_remove(t, former);
            }
        }
        if (task_tgid(k) == t->launcher)
            t->launcher = 0;
        if (t->opts->on_exec)
            t->opts->on_exec(task_tgid(k), t->opts->ctx);
        break;
    }
    default:
        break;
    }
}

/* In seccomp mode a task runs freely (PTRACE_CONT) until the filter stops
 * it, except while one of its syscalls is pending: PTRACE_SYSCALL then
 * gives exactly one more stop, the syscall-exit-stop with the return
 * value (or the exec event first, for a successful execve). */
static void resume(const tracer *t, const task *k, int sig)
{
    bool syscall_stops = !t->opts->use_seccomp || k->pending;
    int req = syscall_stops ? PTRACE_SYSCALL : PTRACE_CONT;
    pid_t tid = k->tid;
    if (ptrace(req, tid, NULL, (void *)(long)sig) < 0 && errno != ESRCH)
        bt_warn_errno("%s(%d)", syscall_stops ? "PTRACE_SYSCALL" : "PTRACE_CONT", (int)tid);
}

int bt_wstatus_to_exit(int wstatus)
{
    if (WIFEXITED(wstatus))
        return WEXITSTATUS(wstatus);
    if (WIFSIGNALED(wstatus))
        return 128 + WTERMSIG(wstatus);
    return BT_EXIT_INTERNAL;
}

static void ignore_signal(int sig)
{
    (void)sig;
}

/* While tracing, ^C / ^\ are meant for the traced program (it is in the
 * same process group). A no-op handler, unlike SIG_IGN, is reset by
 * execve and thus not inherited by the tracee. */
static void install_handlers(struct sigaction old[2])
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = ignore_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    if (sigaction(SIGINT, &sa, &old[0]) < 0 || sigaction(SIGQUIT, &sa, &old[1]) < 0)
        bt_die_errno("sigaction");
}

static void restore_handlers(const struct sigaction old[2])
{
    if (sigaction(SIGINT, &old[0], NULL) < 0 || sigaction(SIGQUIT, &old[1], NULL) < 0)
        bt_warn_errno("sigaction");
}

static pid_t xwaitpid(pid_t pid, int *status, int flags)
{
    for (;;) {
        pid_t r = waitpid(pid, status, flags);
        if (r >= 0 || errno != EINTR)
            return r;
    }
}

int bt_trace_run(char *const argv[], const bt_tracer_opts *opts, int *wstatus)
{
    fflush(NULL); /* nothing buffered must be written twice by the child */
    pid_t child = fork();
    if (child < 0) {
        bt_warn_errno("fork");
        return -1;
    }
    if (child == 0) {
        if (ptrace(PTRACE_TRACEME, 0, NULL, NULL) < 0) {
            bt_warn_errno("PTRACE_TRACEME");
            _exit(BT_EXIT_INTERNAL);
        }
        /* Stop so that the tracer sets its options before execve. */
        if (raise(SIGSTOP) != 0)
            _exit(BT_EXIT_INTERNAL);
        /* After the stop: PTRACE_O_TRACESECCOMP is set by now, so the
         * first SECCOMP_RET_TRACE (the execve below) reaches the tracer
         * instead of failing with ENOSYS. */
        if (opts->use_seccomp && bt_seccomp_install(opts->file_ops) < 0) {
            bt_warn_errno("cannot install the seccomp filter (use --no-seccomp)");
            _exit(BT_EXIT_INTERNAL);
        }
        execvp(argv[0], argv);
        int e = errno;
        bt_warn("cannot execute '%s': %s", argv[0], strerror(e));
        _exit(e == ENOENT ? 127 : 126);
    }

    int st;
    if (xwaitpid(child, &st, __WALL) < 0) {
        bt_warn_errno("waitpid");
        return -1;
    }
    if (!WIFSTOPPED(st) || WSTOPSIG(st) != SIGSTOP) {
        bt_warn("traced child did not stop as expected (status %#x)", (unsigned)st);
        if (!WIFEXITED(st) && !WIFSIGNALED(st)) {
            kill(child, SIGKILL);
            xwaitpid(child, &st, __WALL);
        }
        return -1;
    }
    long options = PTRACE_O_TRACESYSGOOD | PTRACE_O_TRACEEXEC | PTRACE_O_TRACECLONE |
                   PTRACE_O_TRACEFORK | PTRACE_O_TRACEVFORK | PTRACE_O_EXITKILL;
    if (opts->use_seccomp)
        options |= PTRACE_O_TRACESECCOMP;
    if (ptrace(PTRACE_SETOPTIONS, child, NULL, (void *)options) < 0) {
        bt_warn_errno("PTRACE_SETOPTIONS");
        kill(child, SIGKILL);
        xwaitpid(child, &st, __WALL);
        return -1;
    }

    tracer t;
    memset(&t, 0, sizeof t);
    t.opts = opts;
    t.launcher = child;
    task *root = task_add(&t, child);
    root->start_seen = true;
    root->tgid = child;
    struct sigaction old[2];
    install_handlers(old);
    resume(&t, root, 0);

    int root_status = 0;
    bool root_done = false;
    for (;;) {
        pid_t tid = xwaitpid(-1, &st, __WALL);
        if (tid < 0) {
            if (errno == ECHILD)
                break;
            bt_die_errno("waitpid");
        }
        if (WIFEXITED(st) || WIFSIGNALED(st)) {
            if (tid == child) {
                root_status = st;
                root_done = true;
            }
            task_remove(&t, tid);
            continue;
        }
        if (!WIFSTOPPED(st))
            continue;

        task *k = task_get(&t, tid);
        int sig = WSTOPSIG(st);
        int event = (st >> 16) & 0xff;
        int inject = 0;
        if (sig == (SIGTRAP | 0x80) || (sig == SIGTRAP && event == PTRACE_EVENT_SECCOMP)) {
            handle_syscall_stop(&t, k);
        } else if (sig == SIGTRAP && event) {
            handle_event_stop(&t, k, event);
        } else if (sig == SIGSTOP && !k->start_seen) {
            /* Initial stop of an auto-attached thread or child. */
            k->start_seen = true;
        } else {
            siginfo_t si;
            if (ptrace(PTRACE_GETSIGINFO, tid, NULL, &si) < 0 && errno == EINVAL) {
                /* Group-stop: with PTRACE_TRACEME the only option is to
                 * resume (see docs/DESIGN.md). */
                inject = 0;
            } else {
                /* Signal-delivery-stop: deliver the signal untouched. */
                inject = sig;
            }
        }
        k->start_seen = true;
        resume(&t, k, inject);
    }

    while (t.n)
        task_remove(&t, t.v[t.n - 1]->tid);
    free(t.v);
    free(t.uring);
    restore_handlers(old);
    *wstatus = root_done ? root_status : 0;
    return 0;
}
