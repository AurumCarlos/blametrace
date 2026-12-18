/* git_async.h - runs git without blocking the interface, and without a
 * shell. */
#ifndef BT_GIT_ASYNC_H
#define BT_GIT_ASYNC_H

#include <gio/gio.h>

/* `error` is NULL on success, else the reason, for the user; out is then
 * NULL. */
typedef void (*GitFunc)(GBytes *out, const char *error, gpointer data);

/* git -C repo args... (NULL-terminated). `done` is called once, possibly
 * before this returns, and never after `cancel` is cancelled. */
void git_run(const char *repo, const char *const *args, GCancellable *cancel, GitFunc done, gpointer data);

#endif
