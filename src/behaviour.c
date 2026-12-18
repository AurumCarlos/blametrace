#include "behaviour.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"

char *bt_diff_key(const jv *ev, const bt_normalizer *n, bool ignore_result)
{
    const char *sig = jv_str(jv_get(ev, "signature"));
    if (!sig)
        return NULL;
    char *norm = bt_normalize(n, sig);
    if (ignore_result)
        return norm;
    const char *outcome;
    const char *err = jv_str(jv_get(ev, "errno"));
    if (err)
        outcome = err;
    else if (jv_is_null(jv_get(ev, "ret")))
        outcome = "?";
    else
        outcome = "ok";
    char *key = xasprintf("%s = %s", norm, outcome);
    free(norm);
    return key;
}

void bt_behaviours_init(bt_behaviours *s)
{
    memset(s, 0, sizeof *s);
    s->index = strmap_new();
}

void bt_behaviours_clear(bt_behaviours *s)
{
    for (size_t i = 0; i < s->n; i++)
        free(s->v[i].key);
    free(s->v);
    strmap_free(s->index, NULL);
    memset(s, 0, sizeof *s);
}

int bt_behaviours_add(bt_behaviours *s, const jv *ev, const bt_normalizer *n, bool ignore_result,
                      void *data)
{
    char *key = bt_diff_key(ev, n, ignore_result);
    if (!key)
        return -1;
    uintptr_t idx = (uintptr_t)strmap_get(s->index, key);
    if (idx) {
        s->v[idx - 1].count++;
        free(key);
        return 0;
    }
    if (s->n == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 64;
        s->v = xrealloc(s->v, s->cap * sizeof *s->v);
    }
    s->v[s->n] = (bt_behaviour){key, 1, ev, data};
    s->n++;
    strmap_put(s->index, key, (void *)(uintptr_t)s->n);
    return 1;
}

static size_t only_in(const bt_behaviours *x, const bt_behaviours *other, bool added,
                      bt_behaviour_fn fn, void *ctx)
{
    size_t n = 0;
    for (size_t i = 0; i < x->n; i++) {
        if (strmap_has(other->index, x->v[i].key))
            continue;
        n++;
        fn(added, &x->v[i], ctx);
    }
    return n;
}

bt_diff_counts bt_behaviours_diff(const bt_behaviours *a, const bt_behaviours *b, bt_behaviour_fn fn,
                                  void *ctx)
{
    bt_diff_counts c;
    c.added = only_in(b, a, true, fn, ctx);
    c.removed = only_in(a, b, false, fn, ctx);
    return c;
}
