/* commits_view.h - the "Commits" page: the commits behind the events of a
 * trace, and the behaviours attributed to each. */
#ifndef BT_COMMITS_VIEW_H
#define BT_COMMITS_VIEW_H

#include "session.h"
#include "widgets.h"

typedef struct CommitsView CommitsView;

/* `activated` is called when the user asks for the event behind a
 * behaviour. The view lives as long as its widget. */
CommitsView *commits_view_new(void (*activated)(const bt_rec *r, gpointer data), gpointer data);
GtkWidget *commits_view_widget(CommitsView *v);
GtkPaned *commits_view_paned(CommitsView *v);

void commits_view_set_session(CommitsView *v, Session *s);
/* The session has new events; with done, no more will come. */
void commits_view_update(CommitsView *v, gboolean done);

/* Keyboard focus to the selected commit. */
void commits_view_focus(CommitsView *v);
/* "4 commits, 12 behaviours"; "" if there is nothing. Caller frees. */
char *commits_view_status(CommitsView *v);
/* The commits, as shown: items are BtItem groups. */
GtkSingleSelection *commits_view_selection(CommitsView *v);

#endif
