/* excerpt.h - where to read the source of an event, and the lines to show
 * around it. */
#ifndef BT_EXCERPT_H
#define BT_EXCERPT_H

#include <stdbool.h>
#include <stddef.h>

#include "trace.h"

typedef enum {
    BT_SOURCE_NONE,      /* nothing to show */
    BT_SOURCE_REVISION,  /* git show rev:path */
    BT_SOURCE_WORK_TREE, /* the file on disk */
} bt_source_kind;

typedef struct {
    bt_source_kind kind;
    char *rev;   /* full hash (BT_SOURCE_REVISION) */
    char *path;  /* relative to the repository */
    int line;    /* in that version of the file */
} bt_source;

/* The version of the file in which the line number of r is right:
 * - clean work tree: the revision recorded in the trace;
 * - modified work tree: line numbers may be shifted from that revision, so
 *   the blamed commit, with the line it had there;
 * - uncommitted line: only the work tree has it. */
bt_source bt_source_of(const bt_trace *t, const bt_rec *r);
void bt_source_clear(bt_source *s);
/* "net.c at ff728b1", "net.c in the work tree". Caller frees. */
char *bt_source_title(const bt_source *s);

/* A commit hash and nothing else: safe as a git argument. */
bool bt_is_hash(const char *s);

typedef struct {
    int first;        /* number of the first line */
    int current;      /* number of the line to highlight */
    char **lines;     /* valid UTF-8 is not guaranteed */
    size_t n;
} bt_excerpt;

/* Up to `context` lines on each side of `line`. Returns -1 if the text has
 * no such line or is binary. */
int bt_excerpt_cut(const char *text, size_t len, int line, int context, bt_excerpt *out);
void bt_excerpt_clear(bt_excerpt *e);

#endif
