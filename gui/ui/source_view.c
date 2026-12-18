#include "source_view.h"

#include <string.h>

#include "git_async.h"
#include "widgets.h"

#define CONTEXT 10

struct SourceView {
    GtkWidget *root;    /* box: title, then the lines or a message */
    GtkWidget *title;
    GtkWidget *body;
    GCancellable *cancel;
    GHashTable *cache;  /* "rev:path" -> GBytes, for the repository `repo` */
    char *repo;
    char *key;          /* of the file being read, NULL if not cacheable */
    int line;
};

static void set_body(SourceView *v, GtkWidget *body)
{
    if (v->body)
        gtk_box_remove(GTK_BOX(v->root), v->body);
    v->body = body;
    if (body)
        gtk_box_append(GTK_BOX(v->root), body);
}

static void show_message(SourceView *v, const char *message)
{
    g_autofree char *text = g_strdup_printf("Source not available: %s", message);
    GtkWidget *l = ui_label(text, "dim-label");
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    set_body(v, l);
}

static GtkWidget *build_line(int number, int digits, const char *text)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    g_autofree char *no = g_strdup_printf("%d", number);
    GtkWidget *n = ui_label(no, "monospace");
    gtk_widget_add_css_class(n, "dim-label");
    gtk_label_set_width_chars(GTK_LABEL(n), digits);
    gtk_label_set_xalign(GTK_LABEL(n), 1);
    gtk_widget_set_margin_start(n, 6);
    GtkWidget *code = ui_label(text, "monospace");
    gtk_widget_set_margin_end(code, 12);
    gtk_box_append(GTK_BOX(row), n);
    gtk_box_append(GTK_BOX(row), code);
    return row;
}

static void show_text(SourceView *v, GBytes *bytes)
{
    gsize len;
    const char *text = g_bytes_get_data(bytes, &len);
    bt_excerpt e;
    if (bt_excerpt_cut(text ? text : "", len, v->line, CONTEXT, &e) < 0) {
        g_autofree char *message = g_strdup_printf("no line %d in this version of the file", v->line);
        show_message(v, message);
        return;
    }
    g_autofree char *last = g_strdup_printf("%d", e.first + (int)e.n - 1);
    GtkWidget *lines = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    for (size_t i = 0; i < e.n; i++) {
        int number = e.first + (int)i;
        GtkWidget *row = build_line(number, (int)strlen(last), e.lines[i]);
        if (number == e.current)
            gtk_widget_add_css_class(row, "current-line");
        gtk_box_append(GTK_BOX(lines), row);
    }
    bt_excerpt_clear(&e);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), lines);
    set_body(v, scroll);
}

static void on_revision(GBytes *out, const char *error, gpointer data)
{
    SourceView *v = data;
    if (error) {
        show_message(v, error);
        return;
    }
    g_hash_table_insert(v->cache, g_strdup(v->key), g_bytes_ref(out));
    show_text(v, out);
}

typedef struct {
    SourceView *view;
    GCancellable *cancel;
} Read;

static void on_file(GObject *source, GAsyncResult *res, gpointer data)
{
    Read *r = data;
    g_autoptr(GError) error = NULL;
    char *text = NULL;
    gsize len = 0;
    gboolean ok = g_file_load_contents_finish(G_FILE(source), res, &text, &len, NULL, &error);
    g_autoptr(GBytes) bytes = ok ? g_bytes_new_take(text, len) : NULL;
    if (!g_cancellable_is_cancelled(r->cancel)) {
        if (ok)
            show_text(r->view, bytes);
        else
            show_message(r->view, error->message);
    }
    g_object_unref(r->cancel);
    g_free(r);
}

void source_view_show(SourceView *v, const char *repo, const bt_source *s)
{
    g_cancellable_cancel(v->cancel);
    g_object_unref(v->cancel);
    v->cancel = g_cancellable_new();
    g_clear_pointer(&v->key, g_free);
    if (g_strcmp0(v->repo, repo) != 0) {
        g_hash_table_remove_all(v->cache);
        g_free(v->repo);
        v->repo = g_strdup(repo);
    }
    set_body(v, NULL);
    gtk_widget_set_visible(v->title, s->kind != BT_SOURCE_NONE);
    g_autofree char *title = bt_source_title(s);
    ui_set_text(v->title, title);
    v->line = s->line;

    if (s->kind == BT_SOURCE_NONE) {
        show_message(v, "the trace does not say which version of the file was run");
    } else if (s->kind == BT_SOURCE_WORK_TREE) {
        g_autoptr(GFile) f = g_file_new_build_filename(repo, s->path, NULL);
        Read *r = g_new0(Read, 1);
        r->view = v;
        r->cancel = g_object_ref(v->cancel);
        g_file_load_contents_async(f, v->cancel, on_file, r);
    } else {
        v->key = g_strdup_printf("%s:%s", s->rev, s->path);
        GBytes *known = g_hash_table_lookup(v->cache, v->key);
        if (known)
            show_text(v, known);
        else
            git_run(repo, (const char *const[]){"show", "--no-textconv", "--no-ext-diff", v->key, NULL},
                    v->cancel, on_revision, v);
    }
}

static void source_view_free(gpointer p)
{
    SourceView *v = p;
    g_cancellable_cancel(v->cancel);
    g_object_unref(v->cancel);
    g_hash_table_unref(v->cache);
    g_free(v->repo);
    g_free(v->key);
    g_free(v);
}

SourceView *source_view_new(void)
{
    SourceView *v = g_new0(SourceView, 1);
    v->cancel = g_cancellable_new();
    v->cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_bytes_unref);
    v->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    v->title = ui_label(NULL, "monospace");
    gtk_widget_add_css_class(v->title, "dim-label");
    gtk_label_set_ellipsize(GTK_LABEL(v->title), PANGO_ELLIPSIZE_MIDDLE);
    gtk_box_append(GTK_BOX(v->root), v->title);
    g_object_set_data_full(G_OBJECT(v->root), "source-view", v, source_view_free);
    return v;
}

GtkWidget *source_view_widget(SourceView *v)
{
    return v->root;
}
