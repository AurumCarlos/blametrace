#include "detail_pane.h"

#include "describe.h"

struct DetailPane {
    GtkWidget *root;    /* stack: "none", "event" */
    GtkWidget *scroll;
    Session *session;   /* owns the event being shown */
};

/* A section: title, then its content. */
static void add_section(GtkWidget *box, const char *title, GtkWidget *content)
{
    GtkWidget *section = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_box_append(GTK_BOX(section), ui_label(title, "heading"));
    gtk_box_append(GTK_BOX(section), content);
    gtk_box_append(GTK_BOX(box), section);
}

static GtkWidget *new_grid(void)
{
    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(g), 12);
    gtk_grid_set_row_spacing(GTK_GRID(g), 2);
    return g;
}

static GtkWidget *add_field(GtkWidget *grid, int row, const char *name, gboolean mono_name, const char *value)
{
    GtkWidget *n = ui_label(name, "dim-label");
    ui_set_class(n, "monospace", mono_name);
    gtk_widget_set_valign(n, GTK_ALIGN_START);
    GtkWidget *l = ui_value(value);
    gtk_grid_attach(GTK_GRID(grid), n, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), l, 1, row, 1, 1);
    return l;
}

static GtkWidget *build_call(const bt_rec *r)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_box_append(GTK_BOX(box), ui_value(r->call));
    GtkWidget *grid = new_grid();
    g_autofree char *ret = bt_describe_return(r);
    GtkWidget *l = add_field(grid, 0, "Returned", FALSE, ret);
    ui_set_class(l, "error", r->outcome == BT_OUTCOME_ERROR);
    g_autofree char *task = r->tid == r->pid ? g_strdup_printf("%d", r->pid)
                                             : g_strdup_printf("%d, thread %d", r->pid, r->tid);
    add_field(grid, 1, "Process", FALSE, task);
    add_field(grid, 2, "Time", FALSE, jv_str(jv_get(r->v, "time")));
    gtk_box_append(GTK_BOX(box), grid);
    return box;
}

static GtkWidget *build_args(const bt_rec *r)
{
    GtkWidget *grid = new_grid();
    const jv *args = jv_get(r->v, "args");
    for (size_t i = 0; i < jv_len(args); i++) {
        const jv *a = jv_at(args, i);
        g_autofree char *value = bt_describe_arg(a);
        add_field(grid, (int)i, jv_str(jv_get(a, "name")), TRUE, value);
    }
    return grid;
}

static GtkWidget *build_blame(const bt_rec *r)
{
    if (r->frame < 0)
        return ui_label("No frame of the stack is in the repository.", "dim-label");
    if (!r->has_blame || (!r->uncommitted && !r->commit))
        return ui_label("git could not blame this line.", "dim-label");
    if (r->uncommitted)
        return ui_label("This line is not committed yet.", NULL);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_append(GTK_BOX(row), ui_value(r->commit));
    gtk_box_append(GTK_BOX(row), ui_copy_button(r->commit, "Copy Hash"));
    gtk_box_append(GTK_BOX(box), row);
    GtkWidget *summary = ui_label(r->summary, NULL);
    gtk_label_set_wrap(GTK_LABEL(summary), TRUE);
    gtk_label_set_selectable(GTK_LABEL(summary), TRUE);
    gtk_box_append(GTK_BOX(box), summary);
    g_autofree char *who = g_strdup_printf("%s, %s", r->author ? r->author : "?", r->date ? r->date : "?");
    gtk_box_append(GTK_BOX(box), ui_label(who, "dim-label"));
    return box;
}

void detail_pane_show(DetailPane *d, Session *s, const bt_rec *r)
{
    if (s)
        session_ref(s);
    session_unref(d->session);
    d->session = s;
    if (!s || !r) {
        gtk_stack_set_visible_child_name(GTK_STACK(d->root), "none");
        return;
    }
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 18);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    g_autofree char *title = g_strdup_printf("Event %" G_GUINT64_FORMAT, (guint64)r->seq);
    add_section(box, title, build_call(r));
    if (jv_len(jv_get(r->v, "args")))
        add_section(box, "Arguments", build_args(r));
    if (s->trace.repo)
        add_section(box, "Blame", build_blame(r));
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(d->scroll), box);
    gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(d->scroll)), 0);
    gtk_stack_set_visible_child_name(GTK_STACK(d->root), "event");
}

static void pane_free(gpointer p)
{
    DetailPane *d = p;
    session_unref(d->session);
    g_free(d);
}

DetailPane *detail_pane_new(void)
{
    DetailPane *d = g_new0(DetailPane, 1);
    d->root = gtk_stack_new();
    d->scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(d->scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    GtkWidget *none = gtk_label_new("No event selected");
    gtk_widget_add_css_class(none, "dim-label");
    gtk_stack_add_named(GTK_STACK(d->root), none, "none");
    gtk_stack_add_named(GTK_STACK(d->root), d->scroll, "event");
    gtk_widget_set_size_request(d->root, 320, 160);
    g_object_set_data_full(G_OBJECT(d->root), "detail-pane", d, pane_free);
    return d;
}

GtkWidget *detail_pane_widget(DetailPane *d)
{
    return d->root;
}
