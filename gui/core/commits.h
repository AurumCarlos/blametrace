/* commits.h - the events of a trace grouped by the commit their line is
 * blamed on, each group reduced to its distinct behaviours. */
#ifndef BT_COMMITS_H
#define BT_COMMITS_H

#include <stddef.h>
#include <stdint.h>

#include "behaviour.h"
#include "trace.h"

/* In display order: what is not committed is the most recent, what has no
 * commit comes last. */
typedef enum {
    BT_GROUP_UNCOMMITTED,
    BT_GROUP_COMMIT,
    BT_GROUP_NO_BLAME,  /* a line of the repository git could not blame */
    BT_GROUP_NO_FRAME,  /* no frame of the stack is in the repository */
} bt_group_kind;

typedef struct {
    bt_group_kind kind;
    const bt_rec *first;   /* commit, author, date and summary are there */
    size_t events;
    bt_behaviours set;     /* data: the first bt_rec of each behaviour */
    size_t order;          /* of appearance in the trace */
} bt_commit_group;

typedef struct bt_commits bt_commits;

bt_commits *bt_commits_new(void);
void bt_commits_free(bt_commits *c);
/* r must outlive c. Returns its group, whose address never changes. */
bt_commit_group *bt_commits_add(bt_commits *c, bt_rec *r);
/* Groups sorted by kind, then by date, newest first. The array is valid
 * until the next call. */
bt_commit_group *const *bt_commits_sorted(bt_commits *c, size_t *n);

#endif
