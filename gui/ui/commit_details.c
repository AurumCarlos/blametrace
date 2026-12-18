#include "commit_details.h"

#include "commit_window.h"
#include "excerpt.h"
#include "widgets.h"

typedef struct {
    char *repo, *hash;
} Commit;

static void commit_free(gpointer data, GClosure *closure)
{
    (void)closure;
    Commit *c = data;
    g_free(c->repo);
    g_free(c->hash);
    g_free(c);
}

static void on_show(GtkWidget *button, gpointer data)
{
    const Commit *c = data;
    commit_window_show(GTK_WINDOW(gtk_widget_get_root(button)), c->repo, c->hash);
}

GtkWidget *commit_details_new(const char *repo, const bt_rec *r)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *summary = ui_label(r->summary, NULL);
    gtk_label_set_wrap(GTK_LABEL(summary), TRUE);
    gtk_label_set_selectable(GTK_LABEL(summary), TRUE);
    gtk_box_append(GTK_BOX(box), summary);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *hash = ui_value(r->commit);
    gtk_widget_set_hexpand(hash, FALSE); /* the button stays next to it */
    gtk_label_set_wrap(GTK_LABEL(hash), FALSE);
    gtk_label_set_ellipsize(GTK_LABEL(hash), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(row), hash);
    gtk_box_append(GTK_BOX(row), ui_copy_button(r->commit, "Copy Hash"));
    gtk_box_append(GTK_BOX(box), row);
    g_autofree char *who = g_strdup_printf("%s, %s", r->author ? r->author : "?", r->date ? r->date : "?");
    gtk_box_append(GTK_BOX(box), ui_label(who, "dim-label"));
    /* The hash comes from a file and becomes an argument of git. */
    if (repo && bt_is_hash(r->commit)) {
        GtkWidget *show = gtk_button_new_with_label("Show Commit");
        gtk_widget_set_halign(show, GTK_ALIGN_START);
        Commit *c = g_new(Commit, 1);
        *c = (Commit){g_strdup(repo), g_strdup(r->commit)};
        g_signal_connect_data(show, "clicked", G_CALLBACK(on_show), c, commit_free, 0);
        gtk_box_append(GTK_BOX(box), show);
    }
    return box;
}
