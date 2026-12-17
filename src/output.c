#include "output.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "attrib.h"
#include "blame.h"

struct bt_output {
    FILE *f;
    bool owned;
    bool color;
    bt_format fmt;
    pid_t root;      /* pid of the first event: other pids are prefixed */
    bool show_stack;
    char *repo;      /* attribution enabled when set */
    bool failed;
};

void bt_output_set_stack(bt_output *o, bool show_stack)
{
    o->show_stack = show_stack;
}

void bt_output_set_repo(bt_output *o, const char *root)
{
    free(o->repo);
    o->repo = root ? xstrdup(root) : NULL;
}

static const char *base_name(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static void format_stack(const bt_event *ev, strbuf *sb)
{
    for (size_t i = 0; i < ev->nframes; i++) {
        const bt_frame *f = &ev->frames[i];
        sb_addf(sb, "\n    #%-2zu 0x%016llx %s", i, (unsigned long long)f->pc, f->func ? f->func : "??");
        if (f->file)
            sb_addf(sb, " at %s:%d", f->file, f->line);
        else if (f->module)
            sb_addf(sb, " (%s)", base_name(f->module));
    }
    if (ev->flags & BT_EV_UNWIND_PARTIAL)
        sb_adds(sb, "\n    (stack incomplete)");
}

#define C_RESET "\033[0m"
#define C_BOLD "\033[1m"
#define C_DIM "\033[2m"
#define C_RED "\033[31m"
#define C_YELLOW "\033[33m"
#define C_MAGENTA "\033[35m"
#define C_CYAN "\033[36m"

int bt_color_mode_parse(const char *s, bt_color_mode *out)
{
    if (strcmp(s, "auto") == 0)
        *out = BT_COLOR_AUTO;
    else if (strcmp(s, "always") == 0)
        *out = BT_COLOR_ALWAYS;
    else if (strcmp(s, "never") == 0)
        *out = BT_COLOR_NEVER;
    else
        return -1;
    return 0;
}

bt_output *bt_output_open(const char *path, bt_format fmt, bt_color_mode color)
{
    bt_output *o = xcalloc(1, sizeof *o);
    o->fmt = fmt;
    if (path) {
        o->f = fopen(path, "we");
        if (!o->f) {
            bt_warn_errno("cannot open '%s'", path);
            free(o);
            return NULL;
        }
        o->owned = true;
    } else {
        o->f = stdout;
    }
    if (fmt == BT_FMT_JSON || color == BT_COLOR_NEVER)
        o->color = false;
    else if (color == BT_COLOR_ALWAYS)
        o->color = true;
    else
        o->color = !path && isatty(STDOUT_FILENO) && !getenv("NO_COLOR");
    return o;
}

static void paint(const bt_output *o, strbuf *sb, const char *color, const char *text)
{
    if (o->color)
        sb_addf(sb, "%s%s%s", color, text, C_RESET);
    else
        sb_adds(sb, text);
}

static void format_text(bt_output *o, const bt_event *ev, strbuf *sb)
{
    if (ev->pid != o->root)
        sb_addf(sb, "[pid %d] ", (int)ev->pid);
    else if (ev->tid != ev->pid)
        sb_addf(sb, "[tid %d] ", (int)ev->tid);

    strbuf call = STRBUF_INIT;
    bt_event_format_call(ev, false, &call);
    size_t paren = strcspn(sb_str(&call), "(");
    char *name = xstrndup(sb_str(&call), paren);
    paint(o, sb, C_BOLD, name);
    free(name);
    sb_adds(sb, sb_str(&call) + paren);
    sb_free(&call);

    strbuf ret = STRBUF_INIT;
    bt_event_format_ret(ev, &ret);
    if (ev->has_ret && bt_ret_is_error(ev->ret))
        paint(o, sb, C_RED, sb_str(&ret));
    else
        sb_adds(sb, sb_str(&ret));
    sb_free(&ret);

    if (!o->repo)
        return;
    sb_adds(sb, "  <- ");
    if (ev->chosen < 0 || (size_t)ev->chosen >= ev->nframes) {
        paint(o, sb, C_DIM, "<no frame in repo>");
        return;
    }
    const bt_frame *f = &ev->frames[ev->chosen];
    strbuf loc = STRBUF_INIT;
    sb_addf(&loc, "%s:%d %s()", bt_attrib_relpath(o->repo, f->file), f->line, f->func ? f->func : "??");
    paint(o, sb, C_CYAN, sb_str(&loc));
    sb_free(&loc);
    sb_adds(sb, "  <- ");
    const bt_blame *b = ev->blame;
    if (!b) {
        paint(o, sb, C_DIM, "<blame unavailable>");
    } else if (b->uncommitted) {
        paint(o, sb, C_MAGENTA, BT_NOT_COMMITTED);
    } else {
        char date[16];
        bt_blame_date(b, date);
        char hash[8];
        snprintf(hash, sizeof hash, "%.7s", b->commit);
        paint(o, sb, C_YELLOW, hash);
        sb_addf(sb, " \"%s\" (%s, %s)", b->summary, b->author, date);
    }
}

void bt_output_event(bt_output *o, const bt_event *ev)
{
    if (!o->root)
        o->root = ev->pid;
    strbuf sb = STRBUF_INIT;
    format_text(o, ev, &sb);
    if (o->show_stack)
        format_stack(ev, &sb);
    sb_addc(&sb, '\n');
    if (fwrite(sb.buf, 1, sb.len, o->f) != sb.len)
        o->failed = true;
    /* Line-oriented: keep the trace readable if the tracee crashes us. */
    if (fflush(o->f) != 0)
        o->failed = true;
    sb_free(&sb);
}

int bt_output_close(bt_output *o)
{
    if (!o)
        return 0;
    int rc = o->failed ? -1 : 0;
    if (fflush(o->f) != 0)
        rc = -1;
    if (o->owned && fclose(o->f) != 0)
        rc = -1;
    if (rc < 0)
        bt_warn_errno("error writing the trace");
    free(o->repo);
    free(o);
    return rc;
}
