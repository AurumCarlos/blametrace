#include "commit_window.h"

#include "git_async.h"
#include "widgets.h"

typedef struct {
    GtkWidget *stack; /* "text", "error" */
    GtkWidget *text;
    GtkWidget *error;
    GCancellable *cancel;
} CommitWindow;

static void commit_window_free(gpointer p)
{
    CommitWindow *c = p;
    g_cancellable_cancel(c->cancel);
    g_object_unref(c->cancel);
    g_free(c);
}

static void on_commit(GBytes *out, const char *error, gpointer data)
{
    CommitWindow *c = data;
    if (error) {
        g_autofree char *valid = g_utf8_make_valid(error, -1);
        g_autofree char *escaped = g_markup_escape_text(valid, -1);
        adw_status_page_set_description(ADW_STATUS_PAGE(c->error), escaped);
        gtk_stack_set_visible_child(GTK_STACK(c->stack), c->error);
        return;
    }
    gsize len;
    const char *s = g_bytes_get_data(out, &len);
    g_autofree char *valid = g_utf8_make_valid(s ? s : "", (gssize)len);
    g_strchomp(valid);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->text)), valid, -1);
}

static GtkWidget *build_text(void)
{
    GtkWidget *t = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(t), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(t), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(t), TRUE);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(t), 12);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(t), 12);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(t), 12);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(t), 12);
    /* Tab moves the focus: there is nothing to indent here. */
    gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(t), FALSE);
    return t;
}

GtkWindow *commit_window_show(GtkWindow *parent, const char *repo, const char *hash)
{
    CommitWindow *c = g_new0(CommitWindow, 1);
    c->cancel = g_cancellable_new();
    GtkWidget *w = adw_window_new();
    g_object_set_data_full(G_OBJECT(w), "commit-window", c, commit_window_free);
    g_autofree char *title = g_strdup_printf("Commit %.7s", hash);
    gtk_window_set_title(GTK_WINDOW(w), title);
    gtk_window_set_default_size(GTK_WINDOW(w), 760, 480);
    gtk_window_set_transient_for(GTK_WINDOW(w), parent);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(w), TRUE);
    /* For the accelerators, Ctrl+W first. */
    gtk_window_set_application(GTK_WINDOW(w), gtk_window_get_application(parent));

    c->text = build_text();
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), c->text);
    c->error = ui_status_page("Cannot Show Commit", NULL, NULL);
    c->stack = gtk_stack_new();
    gtk_stack_add_child(GTK_STACK(c->stack), scroll);
    gtk_stack_add_child(GTK_STACK(c->stack), c->error);

    GtkWidget *view = adw_toolbar_view_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
    adw_toolbar_view_set_top_bar_style(ADW_TOOLBAR_VIEW(view), ADW_TOOLBAR_RAISED_BORDER);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), c->stack);
    adw_window_set_content(ADW_WINDOW(w), view);

    GtkEventController *keys = gtk_shortcut_controller_new();
    gtk_shortcut_controller_add_shortcut(
        GTK_SHORTCUT_CONTROLLER(keys),
        gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_Escape, 0), gtk_named_action_new("window.close")));
    gtk_widget_add_controller(w, keys);

    git_run(repo,
            (const char *const[]){"show", "--stat", "--format=medium", "--no-color", "--no-ext-diff",
                                  "--no-textconv", "--no-show-signature", hash, "--", NULL},
            c->cancel, on_commit, c);
    gtk_window_present(GTK_WINDOW(w));
    return GTK_WINDOW(w);
}
