/* filter.h - which events a search and three menus let through, and the
 * values these menus offer. */
#ifndef BT_FILTER_H
#define BT_FILTER_H

#include <stdbool.h>
#include <stddef.h>

#include "trace.h"

typedef enum { BT_SHOW_ANY, BT_SHOW_OK, BT_SHOW_ERRORS } bt_result_filter;

typedef struct {
    char *text;     /* NULL or "": any */
    char *syscall;  /* NULL: any */
    char *author;   /* NULL: any */
    bt_result_filter result;
} bt_filter;

void bt_filter_clear(bt_filter *f);
/* Copies s; NULL or "" removes the criterion. */
void bt_filter_set(char **field, const char *s);
bool bt_filter_active(const bt_filter *f);
/* The text is searched without regard to ASCII case in the call, its
 * result, the code location, and the commit (hash, author, summary). */
bool bt_filter_match(const bt_filter *f, const bt_rec *r);

/* Sorted set of distinct values. */
typedef struct {
    char **v;
    size_t n, cap;
} bt_values;

/* True if s was not there yet. NULL is ignored. */
bool bt_values_add(bt_values *vals, const char *s);
void bt_values_clear(bt_values *vals);

/* "14 events", "14 events, 3 shown, filtered". Caller frees. */
char *bt_filter_status(size_t total, size_t shown, bool active);

#endif
