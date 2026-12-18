#include "trace.h"

#include <stdlib.h>
#include <string.h>

#define TRACE_FORMAT 1

void bt_trace_init(bt_trace *t)
{
    memset(t, 0, sizeof *t);
    sb_init(&t->partial);
}

static void rec_free(bt_rec *r)
{
    jv_free(r->v);
    free(r->target);
    free(r->result);
    free(r);
}

void bt_trace_clear(bt_trace *t)
{
    for (size_t i = 0; i < t->n; i++)
        rec_free(t->ev[i]);
    free(t->ev);
    for (size_t i = 0; i < t->nwarnings; i++) {
        free(t->warnings[i].kind);
        free(t->warnings[i].message);
    }
    free(t->warnings);
    jv_free(t->meta);
    sb_free(&t->partial);
    free(t->error);
    memset(t, 0, sizeof *t);
}

static char *sockaddr_target(const jv *sa)
{
    const char *path = jv_str(jv_get(sa, "path"));
    if (path)
        return xasprintf("unix:%s%s", jv_bool(jv_get(sa, "abstract"), false) ? "@" : "", path);
    const char *addr = jv_str(jv_get(sa, "address"));
    if (addr) {
        const char *fam = jv_str(jv_get(sa, "family"));
        bool v6 = fam && strcmp(fam, "AF_INET6") == 0;
        return xasprintf(v6 ? "[%s]:%lld" : "%s:%lld", addr, (long long)jv_int(jv_get(sa, "port"), 0));
    }
    const char *fam = jv_str(jv_get(sa, "family"));
    return xstrdup(fam ? fam : "");
}

/* The first path or address. Calls with two paths (rename) show both. */
char *bt_trace_target(const jv *event)
{
    const jv *args = jv_get(event, "args");
    char *first = NULL;
    for (size_t i = 0; i < jv_len(args); i++) {
        const jv *a = jv_at(args, i);
        const char *type = jv_str(jv_get(a, "type"));
        const jv *value = jv_get(a, "value");
        if (!type)
            continue;
        if (strcmp(type, "sockaddr") == 0) {
            free(first);
            return sockaddr_target(value);
        }
        if (strcmp(type, "path") != 0 || !jv_str(value))
            continue;
        if (first) {
            char *both = xasprintf("%s -> %s", first, jv_str(value));
            free(first);
            return both;
        }
        first = xstrdup(jv_str(value));
    }
    return first ? first : xstrdup("");
}

static bool has_flag(const jv *event, const char *flag)
{
    const jv *flags = jv_get(event, "flags");
    for (size_t i = 0; i < jv_len(flags); i++) {
        const char *s = jv_str(jv_at(flags, i));
        if (s && strcmp(s, flag) == 0)
            return true;
    }
    return false;
}

static bt_rec *rec_new(jv *v)
{
    bt_rec *r = xcalloc(1, sizeof *r);
    r->v = v;
    r->seq = (uint64_t)jv_int(jv_get(v, "seq"), 0);
    r->pid = (int)jv_int(jv_get(v, "pid"), 0);
    r->tid = (int)jv_int(jv_get(v, "tid"), 0);
    r->syscall = jv_str(jv_get(v, "syscall"));
    r->call = jv_str(jv_get(v, "call"));
    r->target = bt_trace_target(v);
    const char *err = jv_str(jv_get(v, "errno"));
    const jv *ret = jv_get(v, "ret");
    if (err) {
        r->outcome = BT_OUTCOME_ERROR;
        r->result = xstrdup(err);
    } else if (jv_is_null(ret)) {
        r->outcome = BT_OUTCOME_NONE;
        r->result = xstrdup("?");
    } else {
        r->outcome = BT_OUTCOME_OK;
        r->result = xasprintf("%lld", (long long)jv_int(ret, 0));
    }
    r->no_debuginfo = has_flag(v, "no_debuginfo");

    r->frame = (int)jv_int(jv_get(v, "frame"), -1);
    if (r->frame < 0 || (size_t)r->frame >= jv_len(jv_get(v, "stack")))
        r->frame = -1;
    const jv *loc = jv_get(v, "location");
    r->file = jv_str(jv_get(loc, "file"));
    r->line = (int)jv_int(jv_get(loc, "line"), 0);
    r->function = jv_str(jv_get(loc, "function"));

    const jv *b = jv_get(v, "blame");
    if (!jv_is_null(b)) {
        r->has_blame = true;
        r->uncommitted = jv_bool(jv_get(b, "uncommitted"), false);
        r->author = jv_str(jv_get(b, "author"));
        r->summary = jv_str(jv_get(b, "summary"));
        if (!r->uncommitted) {
            r->commit = jv_str(jv_get(b, "commit"));
            r->date = jv_str(jv_get(b, "date"));
            r->author_time = jv_int(jv_get(b, "author_time"), 0);
        }
    }
    return r;
}

static int fail(bt_trace *t, const char *message)
{
    if (!t->error)
        t->error = xasprintf("line %zu: %s", t->lineno, message);
    return -1;
}

static int read_line(bt_trace *t, const char *line)
{
    t->lineno++;
    if (line[strspn(line, " \t\r")] == '\0')
        return 0;
    char *err = NULL;
    jv *v = jv_parse(line, &err);
    if (!v) {
        char *msg = xasprintf("invalid JSON: %s", err);
        free(err);
        fail(t, msg);
        free(msg);
        return -1;
    }
    const char *type = jv_str(jv_get(v, "type"));
    if (!type) {
        jv_free(v);
        return fail(t, "not a blametrace record");
    }
    if (strcmp(type, "event") == 0) {
        if (!jv_str(jv_get(v, "syscall")) || !jv_str(jv_get(v, "signature"))) {
            jv_free(v);
            return fail(t, "event without a syscall or a signature");
        }
        if (t->n == t->cap) {
            t->cap = t->cap ? t->cap * 2 : 256;
            t->ev = xrealloc(t->ev, t->cap * sizeof(*t->ev));
        }
        t->ev[t->n++] = rec_new(v);
        return 0; /* the event owns v */
    }
    if (strcmp(type, "meta") == 0 && !t->meta) {
        if (jv_int(jv_get(v, "format"), 0) != TRACE_FORMAT) {
            jv_free(v);
            return fail(t, "unknown trace format version");
        }
        t->meta = v;
        t->repo = jv_str(jv_get(v, "repo"));
        t->commit = jv_str(jv_get(v, "commit"));
        t->dirty = jv_bool(jv_get(v, "dirty"), false);
        return 0;
    }
    if (strcmp(type, "warning") == 0) {
        const char *kind = jv_str(jv_get(v, "kind"));
        const char *message = jv_str(jv_get(v, "message"));
        t->warnings = xrealloc(t->warnings, (t->nwarnings + 1) * sizeof *t->warnings);
        t->warnings[t->nwarnings++] = (bt_trace_warning){
            xstrdup(kind ? kind : ""), xstrdup(message ? message : ""), (int)jv_int(jv_get(v, "pid"), 0)};
    } else if (strcmp(type, "exit") == 0) {
        t->has_exit = true;
        t->exit_status = (int)jv_int(jv_get(v, "status"), 0);
    }
    /* Other types: written by a newer version, ignored. */
    jv_free(v);
    return 0;
}

int bt_trace_feed(bt_trace *t, const char *buf, size_t len)
{
    while (len > 0) {
        if (t->error)
            return -1;
        const char *nl = memchr(buf, '\n', len);
        size_t chunk = nl ? (size_t)(nl - buf) : len;
        /* A NUL byte would silently cut the line. */
        if (memchr(buf, '\0', chunk)) {
            t->lineno++;
            return fail(t, "not a text file");
        }
        sb_addn(&t->partial, buf, chunk);
        if (!nl)
            return 0;
        int rc = read_line(t, sb_str(&t->partial));
        sb_reset(&t->partial);
        if (rc < 0)
            return -1;
        buf = nl + 1;
        len -= chunk + 1;
    }
    return t->error ? -1 : 0;
}

int bt_trace_finish(bt_trace *t)
{
    if (t->error)
        return -1;
    if (t->partial.len > 0) {
        /* Complete records before it: an interrupted trace, keep them. */
        char *err = NULL;
        jv *v = jv_parse(sb_str(&t->partial), &err);
        free(err);
        int rc = 0;
        if (v || t->lineno == 0)
            rc = read_line(t, sb_str(&t->partial));
        jv_free(v);
        sb_reset(&t->partial);
        if (rc < 0)
            return -1;
    }
    if (!t->meta && t->n == 0)
        return fail(t, t->lineno ? "no blametrace record" : "empty file");
    return 0;
}
