/* window.h - the main window. */
#ifndef BT_WINDOW_H
#define BT_WINDOW_H

#include <adwaita.h>

#include "commits_view.h"
#include "diff_view.h"
#include "events_view.h"
#include "runner.h"
#include "session.h"

#define BT_TYPE_WINDOW (bt_window_get_type())
G_DECLARE_FINAL_TYPE(BtWindow, bt_window, BT, WINDOW, AdwApplicationWindow)

BtWindow *bt_window_new(GtkApplication *app);
void bt_window_open(BtWindow *w, GFile *file);
/* FALSE, with an error, if the program cannot be started. */
gboolean bt_window_run(BtWindow *w, const RunSpec *s, GError **error);
void bt_window_show_page(BtWindow *w, const char *name);

/* State, for the tests. */
Session *bt_window_get_session(BtWindow *w);
EventsView *bt_window_get_events(BtWindow *w);
CommitsView *bt_window_get_commits(BtWindow *w);
DiffView *bt_window_get_diff(BtWindow *w);
const char *bt_window_get_page(BtWindow *w);
gboolean bt_window_is_running(BtWindow *w);
const char *bt_window_get_banner(BtWindow *w); /* "" when hidden */
const char *bt_window_get_status(BtWindow *w); /* left of the status bar */
const char *bt_window_get_state(BtWindow *w);  /* right of the status bar */

/* Accelerators, and the window that lists them (Ctrl+?). */
void bt_shortcuts_install(GtkApplication *app);
void bt_shortcuts_show(GtkWindow *parent);

#endif
