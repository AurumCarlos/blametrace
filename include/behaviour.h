/* behaviour.h - sets of behaviours: events reduced to a normalized key
 * (signature + outcome) and counted. Comparing two sets is what
 * `blametrace diff` and the GUI show. */
#ifndef BT_BEHAVIOUR_H
#define BT_BEHAVIOUR_H

#include <stdbool.h>
#include <stddef.h>

#include "json.h"
#include "normalize.h"
#include "strmap.h"

/* Key of an event record: normalized signature, " = ", then "ok", the
 * errno name, or "?" (no exit seen). With ignore_result, the signature
 * only. NULL if the record has no signature. */
char *bt_diff_key(const jv *event, const bt_normalizer *n, bool ignore_result);

typedef struct {
    char *key;
    size_t count;
    const jv *ev;  /* first occurrence, borrowed from the caller */
    void *data;    /* given with that first occurrence */
} bt_behaviour;

typedef struct {
    bt_behaviour *v; /* in order of first occurrence */
    size_t n, cap;
    strmap *index;   /* key -> position + 1 */
} bt_behaviours;

void bt_behaviours_init(bt_behaviours *s);
void bt_behaviours_clear(bt_behaviours *s);

/* Count one event. Returns 1 if its key is new (the set now refers to
 * ev, which must outlive it), 0 if it was already there, -1 if the
 * record has no signature. */
int bt_behaviours_add(bt_behaviours *s, const jv *ev, const bt_normalizer *n, bool ignore_result,
                      void *data);

typedef void (*bt_behaviour_fn)(bool added, const bt_behaviour *b, void *ctx);

typedef struct {
    size_t added, removed;
} bt_diff_counts;

/* Behaviours of b missing from a ("added"), in the order of b, then
 * those of a missing from b ("removed"), in the order of a. */
bt_diff_counts bt_behaviours_diff(const bt_behaviours *a, const bt_behaviours *b, bt_behaviour_fn fn,
                                  void *ctx);

#endif
