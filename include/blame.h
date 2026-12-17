/* blame.h - `git blame --porcelain` of single lines against a revision
 * recorded once at startup, with a (file, line) cache. */
#ifndef BT_BLAME_H
#define BT_BLAME_H

#include <stdbool.h>

#include "event.h"

#define BT_NOT_COMMITTED "Not Committed Yet"

typedef struct bt_blamer bt_blamer;

/* Open the repository containing dir and resolve rev (NULL: HEAD) to a
 * commit hash. On failure returns NULL and stores a message in *err
 * (malloc'd). */
bt_blamer *bt_blamer_open(const char *dir, const char *rev, char **err);
void bt_blamer_free(bt_blamer *b);

/* Canonical top-level directory of the work tree. */
const char *bt_blamer_root(const bt_blamer *b);
/* Full hash of the recorded revision. */
const char *bt_blamer_commit(const bt_blamer *b);
/* True if tracked files of the work tree differ from the revision. */
bool bt_blamer_dirty(const bt_blamer *b);

/* Blame of line `line` of relpath (relative to the root), as it is in
 * the work tree: lines that differ from the revision come back as
 * uncommitted. Cached; NULL if git could not blame it. */
const bt_blame *bt_blamer_line(bt_blamer *b, const char *relpath, int line);

/* Parse one-line `git blame --porcelain` output. Returns 0 or -1. */
int bt_blame_parse_porcelain(const char *text, bt_blame *out);
void bt_blame_clear(bt_blame *b);
/* "YYYY-MM-DD" of the author date, in the author's time zone. */
void bt_blame_date(const bt_blame *b, char buf[16]);

#endif
