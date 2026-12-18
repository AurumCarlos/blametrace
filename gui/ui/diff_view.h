/* diff_view.h - the "Diff" page: the behaviours present in only one of two
 * traces, as `blametrace diff` finds them. */
#ifndef BT_DIFF_VIEW_H
#define BT_DIFF_VIEW_H

#include "session.h"
#include "widgets.h"

typedef struct DiffView DiffView;

typedef enum { BT_DIFF_BEFORE, BT_DIFF_AFTER } DiffSide;

/* `changed` is called when the status or the warnings change; `error`, for
 * the user, is NULL most of the time. The view lives as long as its
 * widget. */
DiffView *diff_view_new(void (*changed)(const char *error, gpointer data), gpointer data);
GtkWidget *diff_view_widget(DiffView *v);
GtkPaned *diff_view_paned(DiffView *v);

/* The trace of the other pages: used as "after" until another is chosen.
 * Call it again when that trace is complete. */
void diff_view_set_current(DiffView *v, Session *s);
void diff_view_open(DiffView *v, DiffSide side, GFile *file);

/* Keyboard focus to the selected change. */
void diff_view_focus(DiffView *v);

/* "2 added, 1 removed"; "" if there is nothing to compare. Caller frees. */
char *diff_view_status(DiffView *v);
/* Warnings about the two traces, or NULL. Caller frees. */
char *diff_view_warnings(DiffView *v);
/* The changes, as shown: items are BtItem events, whose tag is TRUE for an
 * addition. */
GtkSingleSelection *diff_view_selection(DiffView *v);

#endif
