#include "excerpt.h"

#include <stdlib.h>
#include <string.h>

/* Longer lines (minified or generated code) are cut. */
#define MAX_LINE 1000

bool bt_is_hash(const char *s)
{
    size_t n = s ? strspn(s, "0123456789abcdef") : 0;
    return (n == 40 || n == 64) && s[n] == '\0';
}

/* Paths come from the trace file: stay inside the repository. */
static bool is_inside(const char *path)
{
    if (!path || !*path || *path == '/')
        return false;
    for (const char *p = path; p; p = strchr(p, '/')) {
        p += *p == '/';
        if (strncmp(p, "..", 2) == 0 && (p[2] == '/' || p[2] == '\0'))
            return false;
    }
    return true;
}

bt_source bt_source_of(const bt_trace *t, const bt_rec *r)
{
    bt_source s = {BT_SOURCE_NONE, NULL, NULL, 0};
    if (!t->repo || r->line < 1 || !is_inside(r->file))
        return s;
    if (r->uncommitted) {
        s.kind = BT_SOURCE_WORK_TREE;
        s.path = xstrdup(r->file);
        s.line = r->line;
        return s;
    }
    const char *rev = t->commit, *path = r->file;
    int line = r->line;
    if (t->dirty) {
        const jv *b = jv_get(r->v, "blame");
        rev = r->commit;
        path = jv_str(jv_get(b, "orig_file"));
        line = (int)jv_int(jv_get(b, "orig_line"), 0);
    }
    if (!bt_is_hash(rev) || line < 1 || !is_inside(path))
        return s;
    s.kind = BT_SOURCE_REVISION;
    s.rev = xstrdup(rev);
    s.path = xstrdup(path);
    s.line = line;
    return s;
}

void bt_source_clear(bt_source *s)
{
    free(s->rev);
    free(s->path);
    memset(s, 0, sizeof *s);
}

char *bt_source_title(const bt_source *s)
{
    switch (s->kind) {
    case BT_SOURCE_REVISION:
        return xasprintf("%s at %.7s", s->path, s->rev);
    case BT_SOURCE_WORK_TREE:
        return xasprintf("%s in the work tree", s->path);
    case BT_SOURCE_NONE:
        break;
    }
    return xstrdup("");
}

int bt_excerpt_cut(const char *text, size_t len, int line, int context, bt_excerpt *out)
{
    memset(out, 0, sizeof *out);
    if (line < 1 || context < 0 || memchr(text, '\0', len))
        return -1;
    int first = line > context ? line - context : 1;
    int last = line + context;
    const char *p = text, *end = text + len;
    out->first = first;
    out->current = line;
    out->lines = xcalloc((size_t)(last - first) + 1, sizeof(*out->lines));
    for (int no = 1; p < end && no <= last; no++) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t n = (size_t)((nl ? nl : end) - p);
        if (no >= first) {
            if (n && p[n - 1] == '\r')
                n--;
            out->lines[out->n++] = xstrndup(p, n > MAX_LINE ? MAX_LINE : n);
        }
        p = nl ? nl + 1 : end;
    }
    if (out->n <= (size_t)(line - first)) {
        bt_excerpt_clear(out);
        return -1;
    }
    return 0;
}

void bt_excerpt_clear(bt_excerpt *e)
{
    for (size_t i = 0; i < e->n; i++)
        free(e->lines[i]);
    free(e->lines);
    memset(e, 0, sizeof *e);
}
