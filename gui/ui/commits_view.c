#include "commits_view.h"

#include "commit_details.h"
#include "describe.h"

struct CommitsView {
    GtkWidget *root;      /* stack: "empty", "norepo", "list" */
    GtkWidget *paned;
    GtkWidget *list;
    GListStore *groups;
    GtkSingleSelection *selection;
    GtkWidget *right;     /* stack: "none", "group" */
    GtkWidget *header;    /* box rebuilt for each group */
    GListStore *behaviours;
    GtkWidget *table;
    Session *session;
    bt_commit_group *shown;
    gboolean updating;
    void (*activated)(const bt_rec *, gpointer);
    gpointer data;
};

/* ---- list of commits -------------------------------------------------- */

static const char *group_title(const bt_commit_group *g)
{
    switch (g->kind) {
    case BT_GROUP_UNCOMMITTED:
        return "Not committed yet";
    case BT_GROUP_COMMIT:
        return g->first->summary;
    case BT_GROUP_NO_BLAME:
        return "Lines git could not blame";
    case BT_GROUP_NO_FRAME:
        break;
    }
    return "No frame in the repository";
}

static void on_row_setup(GtkSignalListItemFactory *f, GObject *object, gpointer data)
{
    (void)f;
    (void)data;
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_margin_top(row, 4);
    gtk_widget_set_margin_bottom(row, 4);
    gtk_widget_set_margin_start(row, 10);
    gtk_widget_set_margin_end(row, 10);
    GtkWidget *title = ui_label(NULL, NULL);
    gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(row), title);
    GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    static const char *const classes[] = {"monospace", "numeric", NULL, "numeric"};
    for (size_t i = 0; i < G_N_ELEMENTS(classes); i++) {
        GtkWidget *l = ui_label(NULL, classes[i]);
        gtk_widget_add_css_class(l, "dim-label");
        if (i == 2) { /* author */
            gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
            gtk_widget_set_hexpand(l, TRUE);
        }
        gtk_box_append(GTK_BOX(line), l);
    }
    gtk_box_append(GTK_BOX(row), line);
    gtk_list_item_set_child(GTK_LIST_ITEM(object), row);
}

static void on_row_bind(GtkSignalListItemFactory *f, GObject *object, gpointer data)
{
    (void)f;
    (void)data;
    BtItem *item = gtk_list_item_get_item(GTK_LIST_ITEM(object));
    const bt_commit_group *g = bt_item_group(item);
    gboolean commit = g->kind == BT_GROUP_COMMIT;
    guint n = bt_item_count(item);
    GtkWidget *title = gtk_widget_get_first_child(gtk_list_item_get_child(GTK_LIST_ITEM(object)));
    ui_set_text(title, group_title(g));
    g_autofree char *hash = commit ? g_strndup(g->first->commit, 7) : NULL;
    g_autofree char *count = g_strdup_printf("%u %s", n, n == 1 ? "behaviour" : "behaviours");
    const char *text[] = {hash, commit ? g->first->date : NULL, commit ? g->first->author : NULL, count};
    GtkWidget *l = gtk_widget_get_first_child(gtk_widget_get_next_sibling(title));
    for (size_t i = 0; i < G_N_ELEMENTS(text); i++, l = gtk_widget_get_next_sibling(l)) {
        ui_set_text(l, text[i]);
        gtk_widget_set_visible(l, text[i] || i == 2);
    }
}

static GtkWidget *build_list(CommitsView *v)
{
    v->groups = g_list_store_new(BT_TYPE_ITEM);
    v->selection = gtk_single_selection_new(G_LIST_MODEL(v->groups));
    gtk_single_selection_set_autoselect(v->selection, FALSE);
    GtkListItemFactory *f = gtk_signal_list_item_factory_new();
    g_signal_connect(f, "setup", G_CALLBACK(on_row_setup), NULL);
    g_signal_connect(f, "bind", G_CALLBACK(on_row_bind), NULL);
    GtkWidget *list = v->list = gtk_list_view_new(GTK_SELECTION_MODEL(v->selection), f);
    gtk_list_view_set_show_separators(GTK_LIST_VIEW(list), TRUE);
    ui_tab_leaves(list);
    gtk_accessible_update_property(GTK_ACCESSIBLE(list), GTK_ACCESSIBLE_PROPERTY_LABEL, "Commits", -1);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
    gtk_widget_set_size_request(scroll, 320, 100);
    return scroll;
}

/* ---- behaviours of a commit ------------------------------------------- */

static void bind_count(GtkWidget *l, gpointer item)
{
    g_autofree char *s = g_strdup_printf("%u", bt_item_count(item));
    ui_set_text(l, s);
}

static const UiColumn columns[] = {
    {"Behaviour", ui_bind_call, NULL, 0, TRUE, PANGO_ELLIPSIZE_MIDDLE, -1, 20, TRUE},
    {"Location", ui_bind_location, NULL, 0, TRUE, PANGO_ELLIPSIZE_MIDDLE, 176, 0, FALSE},
    {"Result", ui_bind_outcome, NULL, 0, TRUE, PANGO_ELLIPSIZE_END, 104, 0, FALSE},
    {"Events", bind_count, NULL, 1, TRUE, PANGO_ELLIPSIZE_NONE, 72, 0, FALSE},
};

static void on_activate(GtkColumnView *table, guint position, CommitsView *v)
{
    g_autoptr(GObject) item = g_list_model_get_item(G_LIST_MODEL(gtk_column_view_get_model(table)), position);
    if (item)
        v->activated(bt_item_rec(item), v->data);
}

static GtkWidget *build_behaviours(CommitsView *v)
{
    v->behaviours = g_list_store_new(BT_TYPE_ITEM);
    GtkSingleSelection *selection = gtk_single_selection_new(G_LIST_MODEL(v->behaviours));
    gtk_single_selection_set_autoselect(selection, FALSE);
    v->table = gtk_column_view_new(GTK_SELECTION_MODEL(selection));
    for (size_t i = 0; i < G_N_ELEMENTS(columns); i++)
        ui_add_column(GTK_COLUMN_VIEW(v->table), &columns[i]);
    gtk_widget_add_css_class(v->table, "data-table");
    ui_tab_leaves(v->table);
    gtk_accessible_update_property(GTK_ACCESSIBLE(v->table), GTK_ACCESSIBLE_PROPERTY_LABEL, "Behaviours",
                                   -1);
    g_signal_connect(v->table, "activate", G_CALLBACK(on_activate), v);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), v->table);
    gtk_widget_set_vexpand(scroll, TRUE);

    v->header = gtk_box_new(GTK_ORIENTATION_VERTICAL, 18);
    gtk_widget_set_margin_top(v->header, 12);
    gtk_widget_set_margin_bottom(v->header, 6);
    gtk_widget_set_margin_start(v->header, 6); /* as the cells of the table */
    gtk_widget_set_margin_end(v->header, 6);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(box), v->header);
    gtk_box_append(GTK_BOX(box), scroll);

    GtkWidget *none = gtk_label_new("No commit selected");
    gtk_widget_add_css_class(none, "dim-label");
    v->right = gtk_stack_new();
    gtk_stack_add_named(GTK_STACK(v->right), none, "none");
    gtk_stack_add_named(GTK_STACK(v->right), box, "group");
    gtk_widget_set_size_request(v->right, 400, 120);
    return v->right;
}

static void sync_behaviours(CommitsView *v)
{
    const bt_behaviours *set = &v->shown->set;
    g_autofree gpointer *recs = g_new(gpointer, set->n);
    g_autofree guint *counts = g_new(guint, set->n);
    for (size_t i = 0; i < set->n; i++) {
        recs[i] = set->v[i].data;
        counts[i] = (guint)set->v[i].count;
    }
    bt_items_sync(v->behaviours, v->session, recs, counts, (guint)set->n);
}

static void on_selected(CommitsView *v)
{
    if (v->updating)
        return;
    gpointer item = gtk_single_selection_get_selected_item(v->selection);
    v->shown = item ? bt_item_group(item) : NULL;
    g_list_store_remove_all(v->behaviours);
    GtkWidget *old;
    while ((old = gtk_widget_get_first_child(v->header)))
        gtk_box_remove(GTK_BOX(v->header), old);
    gtk_stack_set_visible_child_name(GTK_STACK(v->right), v->shown ? "group" : "none");
    if (!v->shown)
        return;
    gboolean commit = v->shown->kind == BT_GROUP_COMMIT;
    if (commit)
        gtk_box_append(GTK_BOX(v->header), commit_details_new(v->session->trace.repo, v->shown->first));
    gtk_box_append(GTK_BOX(v->header),
                   ui_label(commit ? "Behaviours attributed to this commit" : group_title(v->shown), "heading"));
    sync_behaviours(v);
}

/* ---- view ------------------------------------------------------------- */

static void view_free(gpointer p)
{
    CommitsView *v = p;
    session_unref(v->session);
    g_free(v);
}

CommitsView *commits_view_new(void (*activated)(const bt_rec *r, gpointer data), gpointer data)
{
    CommitsView *v = g_new0(CommitsView, 1);
    v->activated = activated;
    v->data = data;
    v->root = gtk_stack_new();
    g_object_set_data_full(G_OBJECT(v->root), "commits-view", v, view_free);
    v->paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_start_child(GTK_PANED(v->paned), build_list(v));
    gtk_paned_set_end_child(GTK_PANED(v->paned), build_behaviours(v));
    gtk_paned_set_resize_start_child(GTK_PANED(v->paned), FALSE);
    gtk_paned_set_shrink_start_child(GTK_PANED(v->paned), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(v->paned), FALSE);
    gtk_paned_set_position(GTK_PANED(v->paned), 420);
    gtk_stack_add_named(GTK_STACK(v->root), ui_no_trace_page(), "empty");
    gtk_stack_add_named(GTK_STACK(v->root),
                        ui_status_page("No Repository", "This trace was recorded outside of a git repository.", NULL),
                        "norepo");
    gtk_stack_add_named(GTK_STACK(v->root), v->paned, "list");
    g_signal_connect_swapped(v->selection, "notify::selected-item", G_CALLBACK(on_selected), v);
    return v;
}

GtkWidget *commits_view_widget(CommitsView *v)
{
    return v->root;
}

GtkPaned *commits_view_paned(CommitsView *v)
{
    return GTK_PANED(v->paned);
}

GtkSingleSelection *commits_view_selection(CommitsView *v)
{
    return v->selection;
}

void commits_view_set_session(CommitsView *v, Session *s)
{
    if (s)
        session_ref(s);
    g_list_store_remove_all(v->groups);
    session_unref(v->session);
    v->session = s;
    commits_view_update(v, FALSE);
}

static void sync_groups(CommitsView *v)
{
    size_t n;
    bt_commit_group *const *groups = bt_commits_sorted(v->session->commits, &n);
    g_autofree gpointer *values = g_new(gpointer, n);
    g_autofree guint *counts = g_new(guint, n);
    for (size_t i = 0; i < n; i++) {
        values[i] = groups[i];
        counts[i] = (guint)groups[i]->set.n;
    }
    /* Updating the item of the group being shown unselects it. */
    v->updating = TRUE;
    bt_items_sync(v->groups, v->session, values, counts, (guint)n);
    for (size_t i = 0; i < n && v->shown; i++) {
        if (groups[i] == v->shown)
            gtk_single_selection_set_selected(v->selection, (guint)i);
    }
    v->updating = FALSE;
}

void commits_view_update(CommitsView *v, gboolean done)
{
    gboolean attributed = v->session && v->session->trace.repo;
    gtk_stack_set_visible_child_name(GTK_STACK(v->root),
                                     !v->session ? "empty" : attributed ? "list" : "norepo");
    if (!attributed)
        return;
    sync_groups(v);
    if (v->shown)
        sync_behaviours(v);
    else if (done)
        gtk_single_selection_set_selected(v->selection, 0);
}

void commits_view_focus(CommitsView *v)
{
    ui_focus_selected(v->list);
}

char *commits_view_status(CommitsView *v)
{
    if (!v->session || !v->session->trace.repo)
        return g_strdup("");
    size_t n, commits = 0, behaviours = 0;
    bt_commit_group *const *groups = bt_commits_sorted(v->session->commits, &n);
    for (size_t i = 0; i < n; i++) {
        if (groups[i]->kind == BT_GROUP_COMMIT) {
            commits++;
            behaviours += groups[i]->set.n;
        }
    }
    return g_strdup_printf("%zu %s, %zu %s", commits, commits == 1 ? "commit" : "commits", behaviours,
                           behaviours == 1 ? "behaviour" : "behaviours");
}
