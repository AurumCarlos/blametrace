#include "filter.h"

#include <stdlib.h>
#include <string.h>

void bt_filter_set(char **field, const char *s)
{
    char *copy = s && *s ? xstrdup(s) : NULL;
    free(*field);
    *field = copy;
}

void bt_filter_clear(bt_filter *f)
{
    free(f->text);
    free(f->syscall);
    free(f->author);
    memset(f, 0, sizeof *f);
}

bool bt_filter_active(const bt_filter *f)
{
    return f->text || f->syscall || f->author || f->result != BT_SHOW_ANY;
}

static bool contains(const char *hay, const char *needle)
{
    return hay && strcasestr(hay, needle) != NULL;
}

bool bt_filter_match(const bt_filter *f, const bt_rec *r)
{
    if (f->result == BT_SHOW_OK && r->outcome != BT_OUTCOME_OK)
        return false;
    if (f->result == BT_SHOW_ERRORS && r->outcome != BT_OUTCOME_ERROR)
        return false;
    if (f->syscall && (!r->syscall || strcmp(f->syscall, r->syscall) != 0))
        return false;
    if (f->author && (!r->author || strcmp(f->author, r->author) != 0))
        return false;
    if (!f->text)
        return true;
    return contains(r->call, f->text) || contains(r->syscall, f->text) || contains(r->target, f->text) ||
           contains(r->result, f->text) || contains(r->file, f->text) || contains(r->function, f->text) ||
           contains(r->commit, f->text) || contains(r->author, f->text) || contains(r->summary, f->text);
}

bool bt_values_add(bt_values *vals, const char *s)
{
    if (!s)
        return false;
    size_t lo = 0, hi = vals->n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(vals->v[mid], s);
        if (c == 0)
            return false;
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (vals->n == vals->cap) {
        vals->cap = vals->cap ? vals->cap * 2 : 16;
        vals->v = xrealloc(vals->v, vals->cap * sizeof *vals->v);
    }
    memmove(vals->v + lo + 1, vals->v + lo, (vals->n - lo) * sizeof *vals->v);
    vals->v[lo] = xstrdup(s);
    vals->n++;
    return true;
}

void bt_values_clear(bt_values *vals)
{
    for (size_t i = 0; i < vals->n; i++)
        free(vals->v[i]);
    free(vals->v);
    memset(vals, 0, sizeof *vals);
}

char *bt_filter_status(size_t total, size_t shown, bool active)
{
    const char *s = total == 1 ? "" : "s";
    if (!active)
        return xasprintf("%zu event%s", total, s);
    return xasprintf("%zu event%s, %zu shown, filtered", total, s, shown);
}
