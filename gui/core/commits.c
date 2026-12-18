#include "commits.h"

#include <stdlib.h>
#include <string.h>

struct bt_commits {
    strmap *by_commit;        /* hash -> group */
    bt_commit_group *special[4]; /* the groups that are not a commit */
    bt_commit_group **v;
    size_t n, cap;
    bt_normalizer *norm;
};

bt_commits *bt_commits_new(void)
{
    bt_commits *c = xcalloc(1, sizeof *c);
    c->by_commit = strmap_new();
    c->norm = bt_normalizer_new(true);
    return c;
}

void bt_commits_free(bt_commits *c)
{
    if (!c)
        return;
    for (size_t i = 0; i < c->n; i++) {
        bt_behaviours_clear(&c->v[i]->set);
        free(c->v[i]);
    }
    free(c->v);
    strmap_free(c->by_commit, NULL);
    bt_normalizer_free(c->norm);
    free(c);
}

static bt_group_kind kind_of(const bt_rec *r)
{
    if (r->uncommitted)
        return BT_GROUP_UNCOMMITTED;
    if (r->commit)
        return BT_GROUP_COMMIT;
    return r->frame >= 0 ? BT_GROUP_NO_BLAME : BT_GROUP_NO_FRAME;
}

bt_commit_group *bt_commits_add(bt_commits *c, bt_rec *r)
{
    bt_group_kind kind = kind_of(r);
    bt_commit_group *g =
        kind == BT_GROUP_COMMIT ? strmap_get(c->by_commit, r->commit) : c->special[kind];
    if (!g) {
        g = xcalloc(1, sizeof *g);
        g->kind = kind;
        g->first = r;
        g->order = c->n;
        bt_behaviours_init(&g->set);
        if (c->n == c->cap) {
            c->cap = c->cap ? c->cap * 2 : 32;
            c->v = xrealloc(c->v, c->cap * sizeof(*c->v));
        }
        c->v[c->n++] = g;
        if (kind == BT_GROUP_COMMIT)
            strmap_put(c->by_commit, r->commit, g);
        else
            c->special[kind] = g;
    }
    g->events++;
    bt_behaviours_add(&g->set, r->v, c->norm, false, r);
    return g;
}

static int compare(const void *pa, const void *pb)
{
    const bt_commit_group *a = *(bt_commit_group *const *)pa, *b = *(bt_commit_group *const *)pb;
    if (a->kind != b->kind)
        return a->kind < b->kind ? -1 : 1;
    if (a->first->author_time != b->first->author_time)
        return a->first->author_time > b->first->author_time ? -1 : 1;
    return a->order < b->order ? -1 : a->order > b->order;
}

bt_commit_group *const *bt_commits_sorted(bt_commits *c, size_t *n)
{
    if (c->n)
        qsort(c->v, c->n, sizeof(*c->v), compare);
    *n = c->n;
    return c->v;
}
