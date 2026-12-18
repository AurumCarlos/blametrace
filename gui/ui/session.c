#include "session.h"

#define CHUNK (256 * 1024)

Session *session_new(const char *name)
{
    Session *s = g_rc_box_new0(Session);
    bt_trace_init(&s->trace);
    s->commits = bt_commits_new();
    s->name = g_strdup(name);
    return s;
}

Session *session_ref(Session *s)
{
    return g_rc_box_acquire(s);
}

static void session_clear(gpointer p)
{
    Session *s = p;
    /* The groups refer to the events: they go first. */
    bt_commits_free(s->commits);
    bt_trace_clear(&s->trace);
    bt_values_clear(&s->syscalls);
    bt_values_clear(&s->authors);
    g_free(s->name);
}

void session_unref(Session *s)
{
    if (s)
        g_rc_box_release_full(s, session_clear);
}

static void index_from(Session *s, size_t first)
{
    for (size_t i = first; i < s->trace.n; i++) {
        bt_rec *r = s->trace.ev[i];
        bt_commits_add(s->commits, r);
        bt_values_add(&s->syscalls, r->syscall);
        bt_values_add(&s->authors, r->author);
    }
}

gboolean session_feed(Session *s, const char *buf, gsize len)
{
    size_t first = s->trace.n;
    int rc = bt_trace_feed(&s->trace, buf, len);
    index_from(s, first);
    return rc == 0;
}

typedef struct {
    Session *session;
    GInputStream *stream;
    GCancellable *cancel;
    SessionFunc changed;
    gpointer data;
} Load;

static void load_free(Load *l)
{
    session_unref(l->session);
    g_object_unref(l->stream);
    g_object_unref(l->cancel);
    g_free(l);
}

static void on_bytes(GObject *source, GAsyncResult *res, gpointer data)
{
    Load *l = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GBytes) bytes = g_input_stream_read_bytes_finish(G_INPUT_STREAM(source), res, &error);
    if (g_cancellable_is_cancelled(l->cancel)) {
        load_free(l);
        return;
    }
    gsize len = 0;
    const char *buf = bytes ? g_bytes_get_data(bytes, &len) : NULL;
    gboolean more = len > 0 && session_feed(l->session, buf, len);
    if (!more) {
        size_t first = l->session->trace.n;
        bt_trace_finish(&l->session->trace);
        index_from(l->session, first);
        l->session->loading = FALSE;
    }
    l->changed(l->session, !more, error, l->data);
    if (!more || g_cancellable_is_cancelled(l->cancel)) {
        load_free(l);
        return;
    }
    g_input_stream_read_bytes_async(l->stream, CHUNK, G_PRIORITY_DEFAULT_IDLE, l->cancel, on_bytes, l);
}

void session_load(Session *s, GInputStream *stream, GCancellable *cancel, SessionFunc changed,
                  gpointer data)
{
    Load *l = g_new(Load, 1);
    *l = (Load){session_ref(s), g_object_ref(stream), g_object_ref(cancel), changed, data};
    s->loading = TRUE;
    g_input_stream_read_bytes_async(stream, CHUNK, G_PRIORITY_DEFAULT_IDLE, cancel, on_bytes, l);
}

struct _BtItem {
    GObject parent_instance;
    Session *session;
    gpointer value;
    guint count;
    gboolean tag;
};

G_DEFINE_FINAL_TYPE(BtItem, bt_item, G_TYPE_OBJECT)

static void bt_item_finalize(GObject *o)
{
    session_unref(BT_ITEM(o)->session);
    G_OBJECT_CLASS(bt_item_parent_class)->finalize(o);
}

static void bt_item_class_init(BtItemClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = bt_item_finalize;
}

static void bt_item_init(BtItem *item)
{
    (void)item;
}

BtItem *bt_item_new(Session *s, gpointer value)
{
    BtItem *item = g_object_new(BT_TYPE_ITEM, NULL);
    item->session = session_ref(s);
    item->value = value;
    return item;
}

bt_rec *bt_item_rec(gpointer item)
{
    return BT_ITEM(item)->value;
}

bt_commit_group *bt_item_group(gpointer item)
{
    return BT_ITEM(item)->value;
}

BtItem *bt_item_new_tagged(Session *s, gpointer value, guint count, gboolean tag)
{
    BtItem *item = bt_item_new(s, value);
    item->count = count;
    item->tag = tag;
    return item;
}

gboolean bt_item_tag(gpointer item)
{
    return BT_ITEM(item)->tag;
}

Session *bt_item_session(gpointer item)
{
    return BT_ITEM(item)->session;
}

guint bt_item_count(gpointer item)
{
    return BT_ITEM(item)->count;
}

void bt_items_sync(GListStore *store, Session *s, const gpointer *values, const guint *counts, guint n)
{
    for (guint i = 0; i < n; i++) {
        g_autoptr(BtItem) have = g_list_model_get_item(G_LIST_MODEL(store), i);
        gboolean same = have && have->value == values[i];
        if (same && have->count == counts[i])
            continue;
        g_autoptr(BtItem) item = bt_item_new_tagged(s, values[i], counts[i], FALSE);
        g_list_store_splice(store, i, same ? 1 : 0, (gpointer *)&item, 1);
    }
}
