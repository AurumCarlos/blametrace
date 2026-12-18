/* commit_window.h - "git show --stat" of a commit, in its own window. */
#ifndef BT_COMMIT_WINDOW_H
#define BT_COMMIT_WINDOW_H

#include <adwaita.h>

/* `hash` must satisfy bt_is_hash. */
GtkWindow *commit_window_show(GtkWindow *parent, const char *repo, const char *hash);

#endif
