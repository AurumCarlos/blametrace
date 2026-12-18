/* trace.h - a JSON Lines trace (`blametrace run --json`) loaded in
 * memory, piece by piece: it can be read while it is being written. */
#ifndef BT_TRACE_H
#define BT_TRACE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common.h"
#include "json.h"

typedef enum {
    BT_OUTCOME_OK,
    BT_OUTCOME_ERROR,
    BT_OUTCOME_NONE, /* no return seen: the task vanished */
} bt_outcome;

/* One event. Strings marked "borrowed" point into v; NULL if absent. */
typedef struct {
    jv *v;                 /* the whole record */
    uint64_t seq;
    int pid, tid;
    const char *syscall;   /* borrowed */
    const char *call;      /* borrowed */
    char *target;          /* path or address the call is about, "" if none */
    char *result;          /* return value, errno name, or "?" */
    bt_outcome outcome;

    int frame;             /* index of the retained frame, -1 if none */
    const char *file;      /* borrowed: path relative to the repository */
    int line;
    const char *function;  /* borrowed */

    bool has_blame;
    bool uncommitted;
    const char *commit;    /* borrowed: full hash, NULL if uncommitted */
    const char *author;    /* borrowed */
    const char *date;      /* borrowed: YYYY-MM-DD, NULL if uncommitted */
    const char *summary;   /* borrowed */
    int64_t author_time;
    bool no_debuginfo;     /* the program itself has no DWARF */
} bt_rec;

typedef struct {
    char *kind;
    char *message;
    int pid;
} bt_trace_warning;

typedef struct {
    jv *meta;              /* NULL until the first record is read */
    const char *repo;      /* borrowed from meta, NULL: no attribution */
    const char *commit;    /* borrowed from meta */
    bool dirty;            /* work tree modified when the trace was made */

    bt_rec **ev;           /* stable pointers */
    size_t n, cap;
    bt_trace_warning *warnings;
    size_t nwarnings;

    bool has_exit;
    int exit_status;

    size_t lineno;         /* lines read so far */
    strbuf partial;        /* last line, still incomplete */
    char *error;           /* set once, when the input is not a trace */
} bt_trace;

void bt_trace_init(bt_trace *t);
void bt_trace_clear(bt_trace *t);

/* Read the next bytes of the file, cut anywhere. Returns 0, or -1 if they
 * are not a trace: t->error says why ("line 3: ..."), and what was read
 * before remains usable. */
int bt_trace_feed(bt_trace *t, const char *buf, size_t len);
/* End of input: read the last line if it has no newline. An interrupted
 * trace may end in the middle of a line, which is then dropped. */
int bt_trace_finish(bt_trace *t);

/* "connect" + arguments -> "127.0.0.1:80", "openat" -> its path, ... */
char *bt_trace_target(const jv *event);

#endif
