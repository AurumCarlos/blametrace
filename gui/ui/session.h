/* session.h - a trace being shown: the model plus what is derived from it,
 * shared by reference between the window, its views and their list items. */
#ifndef BT_SESSION_H
#define BT_SESSION_H

#include <gio/gio.h>

#include "commits.h"
#include "filter.h"
#include "trace.h"

typedef struct {
    bt_trace trace;
    bt_commits *commits;
    bt_values syscalls, authors;
    char *name;       /* file name or program */
    gboolean live;    /* of a program being run, not of a file */
    gboolean loading; /* more events may come */
    gboolean stopped; /* by the user */
} Session;

Session *session_new(const char *name);
Session *session_ref(Session *s);
void session_unref(Session *s);
/* Parse more bytes; returns FALSE if they are not a trace. */
gboolean session_feed(Session *s, const char *buf, gsize len);

/* Reads a stream into a session without blocking the interface. `changed`
 * is called after each piece, then once with done set. Nothing is called
 * after `cancel` is cancelled. */
typedef void (*SessionFunc)(Session *s, gboolean done, const GError *error, gpointer data);
void session_load(Session *s, GInputStream *stream, GCancellable *cancel, SessionFunc changed,
                  gpointer data);

/* List items: an event of a session, or one of its commit groups. */
#define BT_TYPE_ITEM (bt_item_get_type())
G_DECLARE_FINAL_TYPE(BtItem, bt_item, BT, ITEM, GObject)
BtItem *bt_item_new(Session *s, gpointer value);
bt_rec *bt_item_rec(gpointer item);
bt_commit_group *bt_item_group(gpointer item);
/* With a count and a tag, whose meaning is that of the list. */
BtItem *bt_item_new_tagged(Session *s, gpointer value, guint count, gboolean tag);
guint bt_item_count(gpointer item);
gboolean bt_item_tag(gpointer item);
Session *bt_item_session(gpointer item);
/* Makes the store list `values`, each with its count. They must be in the
 * same order as last time, with new ones possibly inserted: items that did
 * not change are kept, with what the views know of them. */
void bt_items_sync(GListStore *store, Session *s, const gpointer *values, const guint *counts, guint n);

#endif
