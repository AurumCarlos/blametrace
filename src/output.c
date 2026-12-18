#include "output.h"

#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/socket.h>
#include <time.h>

#include "attrib.h"
#include "blame.h"
#include "decode.h"
#include "json.h"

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

/* f NULL means stdout, else it is closed with the output. */
static bt_output *output_new(FILE *f, bt_format fmt, bt_color_mode color)
{
    bt_output *o = xcalloc(1, sizeof *o);
    o->fmt = fmt;
    o->f = f ? f : stdout;
    o->owned = f != NULL;
    if (fmt == BT_FMT_JSON || color == BT_COLOR_NEVER)
        o->color = false;
    else if (color == BT_COLOR_ALWAYS)
        o->color = true;
    else
        o->color = !f && isatty(STDOUT_FILENO) && !getenv("NO_COLOR");
    return o;
}

bt_output *bt_output_open(const char *path, bt_format fmt, bt_color_mode color)
{
    FILE *f = NULL;
    if (path && !(f = fopen(path, "we"))) {
        bt_warn_errno("cannot open '%s'", path);
        return NULL;
    }
    return output_new(f, fmt, color);
}

bt_output *bt_output_open_fd(int fd, bt_format fmt, bt_color_mode color)
{
    FILE *f = NULL;
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || !(f = fdopen(fd, "w"))) {
        bt_warn_errno("cannot write to descriptor %d", fd);
        return NULL;
    }
    return output_new(f, fmt, color);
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

static const char *arg_type_name(bt_arg_kind k)
{
    switch (k) {
    case BT_ARG_INT: return "int";
    case BT_ARG_FD: return "fd";
    case BT_ARG_PATH: return "path";
    case BT_ARG_OPEN_FLAGS: return "open_flags";
    case BT_ARG_MODE: return "mode";
    case BT_ARG_SOCKADDR: return "sockaddr";
    case BT_ARG_ARGV: return "argv";
    case BT_ARG_HEX: return "hex";
    }
    return "?";
}

static void json_sockaddr(bt_jw *w, const bt_sockaddr *sa)
{
    jw_obj_begin(w);
    const char *fam = bt_family_name(sa->family);
    jw_key(w, "family");
    if (fam)
        jw_str(w, fam);
    else
        jw_int(w, sa->family);
    if (sa->family == AF_INET || sa->family == AF_INET6) {
        if (!sa->truncated) {
            jw_key(w, "address");
            jw_str(w, sa->addr);
            jw_key(w, "port");
            jw_uint(w, sa->port);
        }
    } else if (sa->family == AF_UNIX) {
        jw_key(w, "path");
        jw_str(w, sa->unnamed ? NULL : sa->path);
        jw_key(w, "abstract");
        jw_bool(w, sa->abstract);
    }
    if (sa->truncated) {
        jw_key(w, "truncated");
        jw_bool(w, true);
    }
    jw_obj_end(w);
}

static void json_arg(bt_jw *w, const bt_arg *a)
{
    jw_obj_begin(w);
    jw_key(w, "name");
    jw_str(w, a->name);
    jw_key(w, "type");
    jw_str(w, arg_type_name(a->kind));
    strbuf tmp = STRBUF_INIT;
    switch (a->kind) {
    case BT_ARG_INT:
    case BT_ARG_FD:
        jw_key(w, "value");
        jw_int(w, a->kind == BT_ARG_FD ? (int64_t)(int)a->raw : (int64_t)a->raw);
        break;
    case BT_ARG_HEX:
        jw_key(w, "value");
        jw_uint(w, a->raw);
        break;
    case BT_ARG_OPEN_FLAGS:
        bt_format_open_flags(a->raw, &tmp);
        jw_key(w, "value");
        jw_str(w, sb_str(&tmp));
        jw_key(w, "raw");
        jw_uint(w, a->raw);
        break;
    case BT_ARG_MODE:
        sb_addf(&tmp, "%#04llo", (unsigned long long)a->raw);
        jw_key(w, "value");
        jw_str(w, sb_str(&tmp));
        jw_key(w, "raw");
        jw_uint(w, a->raw);
        break;
    case BT_ARG_PATH:
        jw_key(w, "value");
        jw_str(w, a->fault ? NULL : a->str);
        break;
    case BT_ARG_SOCKADDR:
        jw_key(w, "value");
        if (a->fault)
            jw_null(w);
        else
            json_sockaddr(w, &a->sa);
        break;
    case BT_ARG_ARGV:
        jw_key(w, "value");
        if (a->fault || !a->argv) {
            jw_null(w);
        } else {
            jw_arr_begin(w);
            for (char **p = a->argv; *p; p++)
                jw_str(w, *p);
            jw_arr_end(w);
        }
        break;
    }
    sb_free(&tmp);
    if (a->fault) {
        jw_key(w, "fault");
        jw_bool(w, true);
    }
    if (a->truncated) {
        jw_key(w, "truncated");
        jw_bool(w, true);
    }
    jw_obj_end(w);
}

static void json_time(bt_jw *w, const struct timespec *ts)
{
    struct tm tm;
    time_t sec = ts->tv_sec;
    char buf[64];
    if (!gmtime_r(&sec, &tm) || strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%S", &tm) == 0) {
        jw_null(w);
        return;
    }
    char full[96];
    snprintf(full, sizeof full, "%s.%06ldZ", buf, ts->tv_nsec / 1000);
    jw_str(w, full);
}

void bt_event_to_json(const bt_event *ev, const char *root, strbuf *sb)
{
    bt_jw w;
    jw_init(&w, sb);
    jw_obj_begin(&w);
    jw_key(&w, "type");
    jw_str(&w, "event");
    jw_key(&w, "seq");
    jw_uint(&w, ev->seq);
    jw_key(&w, "time");
    json_time(&w, &ev->ts);
    jw_key(&w, "pid");
    jw_int(&w, ev->pid);
    jw_key(&w, "tid");
    jw_int(&w, ev->tid);
    jw_key(&w, "syscall");
    jw_str(&w, ev->name);

    strbuf tmp = STRBUF_INIT;
    bt_event_format_call(ev, false, &tmp);
    jw_key(&w, "call");
    jw_str(&w, sb_str(&tmp));
    sb_reset(&tmp);
    bt_event_format_call(ev, true, &tmp);
    jw_key(&w, "signature");
    jw_str(&w, sb_str(&tmp));
    sb_free(&tmp);

    jw_key(&w, "args");
    jw_arr_begin(&w);
    for (int i = 0; i < ev->nargs; i++)
        json_arg(&w, &ev->args[i]);
    jw_arr_end(&w);

    jw_key(&w, "ret");
    if (ev->has_ret)
        jw_int(&w, ev->ret);
    else
        jw_null(&w);
    jw_key(&w, "errno");
    if (ev->has_ret && bt_ret_is_error(ev->ret)) {
        char buf[16];
        jw_str(&w, bt_errno_name((int)-ev->ret, buf));
    } else {
        jw_null(&w);
    }

    jw_key(&w, "flags");
    jw_arr_begin(&w);
    if (ev->flags & BT_EV_LAUNCHER)
        jw_str(&w, "launcher");
    if (ev->flags & BT_EV_NO_EXIT)
        jw_str(&w, "no_exit");
    if (ev->flags & BT_EV_UNWIND_PARTIAL)
        jw_str(&w, "unwind_partial");
    if (ev->flags & BT_EV_NO_DEBUGINFO)
        jw_str(&w, "no_debuginfo");
    jw_arr_end(&w);

    jw_key(&w, "stack");
    jw_arr_begin(&w);
    for (size_t i = 0; i < ev->nframes; i++) {
        const bt_frame *f = &ev->frames[i];
        char pc[32];
        snprintf(pc, sizeof pc, "0x%llx", (unsigned long long)f->pc);
        jw_obj_begin(&w);
        jw_key(&w, "pc");
        jw_str(&w, pc);
        jw_key(&w, "module");
        jw_str(&w, f->module);
        jw_key(&w, "function");
        jw_str(&w, f->func);
        jw_key(&w, "file");
        jw_str(&w, f->file);
        jw_key(&w, "line");
        if (f->line > 0)
            jw_int(&w, f->line);
        else
            jw_null(&w);
        jw_obj_end(&w);
    }
    jw_arr_end(&w);

    const bt_frame *chosen = NULL;
    if (ev->chosen >= 0 && (size_t)ev->chosen < ev->nframes)
        chosen = &ev->frames[ev->chosen];
    jw_key(&w, "frame");
    if (chosen)
        jw_int(&w, ev->chosen);
    else
        jw_null(&w);
    jw_key(&w, "location");
    if (chosen && root) {
        jw_obj_begin(&w);
        jw_key(&w, "file");
        jw_str(&w, bt_attrib_relpath(root, chosen->file));
        jw_key(&w, "line");
        jw_int(&w, chosen->line);
        jw_key(&w, "function");
        jw_str(&w, chosen->func);
        jw_obj_end(&w);
    } else {
        jw_null(&w);
    }

    jw_key(&w, "blame");
    const bt_blame *b = ev->blame;
    if (b) {
        char date[16];
        bt_blame_date(b, date);
        jw_obj_begin(&w);
        jw_key(&w, "commit");
        jw_str(&w, b->commit);
        jw_key(&w, "uncommitted");
        jw_bool(&w, b->uncommitted);
        jw_key(&w, "boundary");
        jw_bool(&w, b->boundary);
        jw_key(&w, "author");
        jw_str(&w, b->author);
        jw_key(&w, "author_mail");
        jw_str(&w, b->author_mail);
        jw_key(&w, "author_time");
        jw_int(&w, b->author_time);
        jw_key(&w, "author_tz");
        jw_str(&w, b->author_tz);
        jw_key(&w, "date");
        jw_str(&w, date);
        jw_key(&w, "summary");
        jw_str(&w, b->summary);
        jw_key(&w, "orig_file");
        jw_str(&w, b->path);
        jw_key(&w, "orig_line");
        jw_int(&w, b->line);
        jw_obj_end(&w);
    } else {
        jw_null(&w);
    }
    jw_obj_end(&w);
}

static void write_line(bt_output *o, strbuf *sb)
{
    sb_addc(sb, '\n');
    if (fwrite(sb->buf, 1, sb->len, o->f) != sb->len)
        o->failed = true;
    /* Line-oriented: keep the trace usable if something kills us. */
    if (fflush(o->f) != 0)
        o->failed = true;
}

void bt_output_event(bt_output *o, const bt_event *ev)
{
    if (!o->root)
        o->root = ev->pid;
    strbuf sb = STRBUF_INIT;
    if (o->fmt == BT_FMT_JSON) {
        bt_event_to_json(ev, o->repo, &sb);
    } else {
        format_text(o, ev, &sb);
        if (o->show_stack)
            format_stack(ev, &sb);
    }
    write_line(o, &sb);
    sb_free(&sb);
}

void bt_output_meta(bt_output *o, char *const argv[], const char *root, const char *commit,
                    bool dirty)
{
    if (o->fmt != BT_FMT_JSON)
        return;
    strbuf sb = STRBUF_INIT;
    bt_jw w;
    jw_init(&w, &sb);
    jw_obj_begin(&w);
    jw_key(&w, "type");
    jw_str(&w, "meta");
    jw_key(&w, "format");
    jw_int(&w, 1);
    jw_key(&w, "argv");
    jw_arr_begin(&w);
    for (char *const *p = argv; *p; p++)
        jw_str(&w, *p);
    jw_arr_end(&w);
    jw_key(&w, "repo");
    jw_str(&w, root);
    jw_key(&w, "commit");
    jw_str(&w, commit);
    jw_key(&w, "dirty");
    jw_bool(&w, dirty);
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    jw_key(&w, "start");
    json_time(&w, &now);
    jw_obj_end(&w);
    write_line(o, &sb);
    sb_free(&sb);
}

void bt_output_exit(bt_output *o, int exit_code)
{
    if (o->fmt != BT_FMT_JSON)
        return;
    strbuf sb = STRBUF_INIT;
    sb_addf(&sb, "{\"type\":\"exit\",\"status\":%d}", exit_code);
    write_line(o, &sb);
    sb_free(&sb);
}

void bt_output_warning(bt_output *o, pid_t pid, pid_t tid, const char *kind, const char *message)
{
    if (o->fmt != BT_FMT_JSON)
        return;
    strbuf sb = STRBUF_INIT;
    bt_jw w;
    jw_init(&w, &sb);
    jw_obj_begin(&w);
    jw_key(&w, "type");
    jw_str(&w, "warning");
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    jw_key(&w, "time");
    json_time(&w, &now);
    jw_key(&w, "pid");
    jw_int(&w, pid);
    jw_key(&w, "tid");
    jw_int(&w, tid);
    jw_key(&w, "kind");
    jw_str(&w, kind);
    jw_key(&w, "message");
    jw_str(&w, message);
    jw_obj_end(&w);
    write_line(o, &sb);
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
