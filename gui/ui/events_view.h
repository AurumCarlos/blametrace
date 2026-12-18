/* events_view.h - the "Events" page: search bar, dense table of events, and
 * detail of the selected one. */
#ifndef BT_EVENTS_VIEW_H
#define BT_EVENTS_VIEW_H

#include "session.h"
#include "widgets.h"

typedef struct EventsView EventsView;

/* `status_changed` is called when the text of events_view_status changes.
 * The view lives as long as its widget. */
EventsView *events_view_new(void (*status_changed)(gpointer), gpointer data);
GtkWidget *events_view_widget(EventsView *v);
GtkSearchBar *events_view_search_bar(EventsView *v);
GtkPaned *events_view_paned(EventsView *v);

/* Show another session (NULL: none). */
void events_view_set_session(EventsView *v, Session *s);
/* The session has new events; with done, no more will come, and the first
 * row is selected unless the user already chose one: returns TRUE then. */
gboolean events_view_update(EventsView *v, gboolean done);
/* Select an event, dropping the filters that hide it. */
void events_view_select(EventsView *v, const bt_rec *r);
/* NULL if nothing is selected. */
const bt_rec *events_view_selected(EventsView *v);

/* Keyboard focus to the selected event. */
void events_view_focus(EventsView *v);
void events_view_search(EventsView *v, gboolean show);
void events_view_set_filter(EventsView *v, const char *text, const char *syscall, bt_result_filter result,
                            const char *author);
void events_view_clear_filter(EventsView *v);

/* "14 events, 3 shown, filtered"; "" without a session. Caller frees. */
char *events_view_status(EventsView *v);

#endif
