#include "diff_view.h"

#include "banner.h"
#include "behaviour.h"
#include "detail_pane.h"

typedef struct {
    Session *session;      /* NULL: none chosen */
    GCancellable *loading; /* of the file that will replace it */
    GtkWidget *button;     /* chooses the file; shows its name */
} Side;

struct DiffView {
    GtkWidget *root;       /* box: both files above the stack */
    Side side[2];          /* by DiffSide */
    gboolean after_chosen; /* "after" no longer follows the current trace */
    GtkWidget *stack;      /* "none", "same", "list" */
    GtkWidget *paned;
    GtkWidget *table;
    GListStore *store;
    GtkSingleSelection *selection;
    DetailPane *detail;
    GCancellable *comparing; /* NULL: done, or nothing to compare */
    gboolean compared;
    bt_diff_counts counts;
    void (*changed)(const char *, gpointer);
    gpointer data;
};

/* ---- comparison, in a thread ------------------------------------------ */

typedef struct {
    const bt_rec *rec;
    guint count;
    gboolean added;
} Change;

/* The references are taken and dropped in the main thread: the thread only
 * reads traces that no longer change. */
typedef struct {
    DiffView *view; /* valid unless `cancel` is cancelled */
    GCancellable *cancel;
    Session *session[2];
    GArray *changes;
    bt_diff_counts counts;
} Comparison;

static void on_change(bool added, const bt_behaviour *b, void *ctx)
{
    Change c = {b->data, (guint)b->count, added};
    g_array_append_val((GArray *)ctx, c);
}

static void collect(const bt_trace *t, const bt_normalizer *norm, bt_behaviours *set)
{
    bt_behaviours_init(set);
    for (size_t i = 0; i < t->n; i++)
        bt_behaviours_add(set, t->ev[i]->v, norm, false, t->ev[i]);
}

static void compare(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    Comparison *c = data;
    bt_normalizer *norm = bt_normalizer_new(true);
    bt_behaviours a, b;
    collect(&c->session[BT_DIFF_BEFORE]->trace, norm, &a);
    collect(&c->session[BT_DIFF_AFTER]->trace, norm, &b);
    c->counts = bt_behaviours_diff(&a, &b, on_change, c->changes);
    bt_behaviours_clear(&a);
    bt_behaviours_clear(&b);
    bt_normalizer_free(norm);
    g_task_return_boolean(task, TRUE);
}

static void refresh(DiffView *v, const char *error)
{
    const char *page = "none";
    if (v->compared)
        page = v->counts.added + v->counts.removed ? "list" : "same";
    gtk_stack_set_visible_child_name(GTK_STACK(v->stack), page);
    for (int i = 0; i < 2; i++) {
        const Side *s = &v->side[i];
        g_autofree char *name = g_utf8_make_valid(s->session ? s->session->name : "Choose Trace", -1);
        gtk_button_set_label(GTK_BUTTON(s->button), name);
    }
    v->changed(error, v->data);
}

static void on_compared(GObject *source, GAsyncResult *res, gpointer data)
{
    (void)source;
    (void)res;
    Comparison *c = data;
    if (!g_cancellable_is_cancelled(c->cancel)) {
        DiffView *v = c->view;
        g_clear_object(&v->comparing);
        v->compared = TRUE;
        v->counts = c->counts;
        g_autoptr(GPtrArray) items = g_ptr_array_new_with_free_func(g_object_unref);
        for (guint i = 0; i < c->changes->len; i++) {
            const Change *ch = &g_array_index(c->changes, Change, i);
            Session *s = c->session[ch->added ? BT_DIFF_AFTER : BT_DIFF_BEFORE];
            g_ptr_array_add(items, bt_item_new_tagged(s, (gpointer)ch->rec, ch->count, ch->added));
        }
        g_list_store_splice(v->store, 0, g_list_model_get_n_items(G_LIST_MODEL(v->store)), items->pdata,
                            items->len);
        gtk_single_selection_set_selected(v->selection, 0);
        refresh(v, NULL);
    }
    g_array_unref(c->changes);
    session_unref(c->session[0]);
    session_unref(c->session[1]);
    g_object_unref(c->cancel);
    g_free(c);
}

static void stop_comparing(DiffView *v)
{
    if (v->comparing)
        g_cancellable_cancel(v->comparing);
    g_clear_object(&v->comparing);
}

static void start_comparing(DiffView *v)
{
    stop_comparing(v);
    v->compared = FALSE;
    g_list_store_remove_all(v->store);
    Session *a = v->side[BT_DIFF_BEFORE].session, *b = v->side[BT_DIFF_AFTER].session;
    if (!a || !b || a->loading || b->loading)
        return;
    v->comparing = g_cancellable_new();
    Comparison *c = g_new0(Comparison, 1);
    c->view = v;
    c->cancel = g_object_ref(v->comparing);
    c->session[BT_DIFF_BEFORE] = session_ref(a);
    c->session[BT_DIFF_AFTER] = session_ref(b);
    c->changes = g_array_new(FALSE, FALSE, sizeof(Change));
    g_autoptr(GTask) task = g_task_new(NULL, NULL, on_compared, c);
    g_task_set_task_data(task, c, NULL);
    g_task_run_in_thread(task, compare);
}

/* ---- the two traces --------------------------------------------------- */

static void set_side(DiffView *v, DiffSide side, Session *s)
{
    if (s)
        session_ref(s);
    session_unref(v->side[side].session);
    v->side[side].session = s;
    start_comparing(v);
}

void diff_view_set_current(DiffView *v, Session *s)
{
    if (v->after_chosen)
        return;
    set_side(v, BT_DIFF_AFTER, s);
    refresh(v, NULL);
}

static void load_done(DiffView *v, DiffSide side, Session *s, gboolean done, const GError *error)
{
    if (!done)
        return;
    g_clear_object(&v->side[side].loading);
    g_autofree char *message = NULL;
    if (error)
        message = g_strdup_printf("Cannot read %s: %s", s->name, error->message);
    else if (s->trace.error)
        message = g_strdup_printf("%s, %s", s->name, s->trace.error);
    /* As elsewhere, a file that is not a trace replaces nothing. */
    if (s->trace.meta || s->trace.n) {
        if (side == BT_DIFF_AFTER)
            v->after_chosen = TRUE;
        set_side(v, side, s);
    }
    refresh(v, message);
}

static void on_before(Session *s, gboolean done, const GError *error, gpointer data)
{
    load_done(data, BT_DIFF_BEFORE, s, done, error);
}

static void on_after(Session *s, gboolean done, const GError *error, gpointer data)
{
    load_done(data, BT_DIFF_AFTER, s, done, error);
}

static void cancel_load(Side *s)
{
    if (s->loading)
        g_cancellable_cancel(s->loading);
    g_clear_object(&s->loading);
}

void diff_view_open(DiffView *v, DiffSide side, GFile *file)
{
    g_autofree char *name = g_file_get_basename(file);
    g_autoptr(GError) error = NULL;
    g_autoptr(GFileInputStream) in = g_file_read(file, NULL, &error);
    if (!in) {
        g_autofree char *message = g_strdup_printf("Cannot open %s: %s", name, error->message);
        refresh(v, message);
        return;
    }
    cancel_load(&v->side[side]);
    v->side[side].loading = g_cancellable_new();
    Session *s = session_new(name);
    session_load(s, G_INPUT_STREAM(in), v->side[side].loading, side == BT_DIFF_BEFORE ? on_before : on_after, v);
    session_unref(s);
}

/* ---- widgets ---------------------------------------------------------- */

typedef struct {
    GtkWidget *root; /* keeps the view alive */
    DiffView *view;
    DiffSide side;
} Choice;

static void on_chosen(GObject *source, GAsyncResult *res, gpointer data)
{
    Choice *c = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), res, &error);
    if (file)
        diff_view_open(c->view, c->side, file);
    else
        ui_dialog_failed(c->root, error);
    g_object_unref(c->root);
    g_free(c);
}

static void on_choose(GtkWidget *button, gpointer data)
{
    DiffView *v = data;
    Choice *c = g_new(Choice, 1);
    *c = (Choice){g_object_ref(v->root), v, button == v->side[BT_DIFF_AFTER].button};
    g_autoptr(GtkFileDialog) d =
        ui_trace_dialog(c->side == BT_DIFF_BEFORE ? "Open Trace Before" : "Open Trace After");
    gtk_file_dialog_open(d, GTK_WINDOW(gtk_widget_get_root(button)), NULL, on_chosen, c);
}

static void bind_change(GtkWidget *l, gpointer item)
{
    gboolean added = bt_item_tag(item);
    ui_set_text(l, added ? "Added" : "Removed");
    ui_set_class(l, "success", added);
    ui_set_class(l, "error", !added);
}

/* The blame says who wrote the line. That makes it responsible for a
 * behaviour that appears, not for one that disappears. */
static const bt_rec *responsible(gpointer item)
{
    return bt_item_tag(item) ? bt_item_rec(item) : NULL;
}

static void bind_commit(GtkWidget *l, gpointer item)
{
    const bt_rec *r = responsible(item);
    g_autofree char *s = r && r->commit ? g_strndup(r->commit, 7) : NULL;
    ui_set_text(l, s);
}

static void bind_author(GtkWidget *l, gpointer item)
{
    const bt_rec *r = responsible(item);
    ui_set_text(l, r ? r->author : NULL);
}

static void bind_date(GtkWidget *l, gpointer item)
{
    const bt_rec *r = responsible(item);
    ui_set_text(l, r ? r->date : NULL);
}

static const UiColumn columns[] = {
    {"Change", bind_change, NULL, 0, FALSE, PANGO_ELLIPSIZE_NONE, 84, 0, FALSE},
    {"Behaviour", ui_bind_call, NULL, 0, TRUE, PANGO_ELLIPSIZE_MIDDLE, -1, 16, TRUE},
    {"Result", ui_bind_outcome, NULL, 0, TRUE, PANGO_ELLIPSIZE_END, 88, 0, FALSE},
    {"Location", ui_bind_location, NULL, 0, TRUE, PANGO_ELLIPSIZE_MIDDLE, 136, 0, FALSE},
    {"Commit", bind_commit, NULL, 0, TRUE, PANGO_ELLIPSIZE_NONE, 80, 0, FALSE},
    {"Author", bind_author, NULL, 0, FALSE, PANGO_ELLIPSIZE_END, 112, 0, FALSE},
    {"Date", bind_date, NULL, 0, FALSE, PANGO_ELLIPSIZE_NONE, 100, 10, FALSE},
};

static void on_selected(DiffView *v)
{
    gpointer item = gtk_single_selection_get_selected_item(v->selection);
    detail_pane_show(v->detail, item ? bt_item_session(item) : NULL, item ? bt_item_rec(item) : NULL);
}

static GtkWidget *build_files(DiffView *v)
{
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(bar, "toolbar");
    static const char *const titles[] = {"Before", "After"};
    for (int i = 0; i < 2; i++) {
        GtkWidget *title = ui_label(titles[i], "dim-label");
        gtk_widget_set_margin_start(title, i ? 18 : 6);
        GtkWidget *b = gtk_button_new_with_label("");
        gtk_button_set_can_shrink(GTK_BUTTON(b), TRUE);
        g_autofree char *tooltip = g_strdup_printf("Open Trace %s", titles[i]);
        gtk_widget_set_tooltip_text(b, tooltip);
        g_signal_connect(b, "clicked", G_CALLBACK(on_choose), v);
        v->side[i].button = b;
        gtk_box_append(GTK_BOX(bar), title);
        gtk_box_append(GTK_BOX(bar), b);
    }
    return bar;
}

static GtkWidget *build_table(DiffView *v)
{
    v->store = g_list_store_new(BT_TYPE_ITEM);
    v->selection = gtk_single_selection_new(G_LIST_MODEL(v->store));
    gtk_single_selection_set_autoselect(v->selection, FALSE);
    GtkWidget *table = v->table = gtk_column_view_new(GTK_SELECTION_MODEL(v->selection));
    for (size_t i = 0; i < G_N_ELEMENTS(columns); i++)
        ui_add_column(GTK_COLUMN_VIEW(table), &columns[i]);
    gtk_widget_add_css_class(table, "data-table");
    ui_tab_leaves(table);
    gtk_accessible_update_property(GTK_ACCESSIBLE(table), GTK_ACCESSIBLE_PROPERTY_LABEL, "Changes", -1);
    g_signal_connect_swapped(v->selection, "notify::selected-item", G_CALLBACK(on_selected), v);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), table);
    gtk_widget_set_size_request(scroll, 280, 100);
    return scroll;
}

static void view_free(gpointer p)
{
    DiffView *v = p;
    stop_comparing(v);
    for (int i = 0; i < 2; i++) {
        cancel_load(&v->side[i]);
        session_unref(v->side[i].session);
    }
    g_free(v);
}

DiffView *diff_view_new(void (*changed)(const char *error, gpointer data), gpointer data)
{
    DiffView *v = g_new0(DiffView, 1);
    v->changed = changed;
    v->data = data;
    v->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    g_object_set_data_full(G_OBJECT(v->root), "diff-view", v, view_free);
    gtk_box_append(GTK_BOX(v->root), build_files(v));
    gtk_box_append(GTK_BOX(v->root), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));

    v->detail = detail_pane_new();
    v->paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_start_child(GTK_PANED(v->paned), build_table(v));
    gtk_paned_set_end_child(GTK_PANED(v->paned), detail_pane_widget(v->detail));
    gtk_paned_set_shrink_start_child(GTK_PANED(v->paned), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(v->paned), FALSE);
    gtk_paned_set_position(GTK_PANED(v->paned), UI_LIST_WIDTH);

    v->stack = gtk_stack_new();
    gtk_stack_add_named(GTK_STACK(v->stack),
                        ui_status_page("No Traces to Compare",
                                       "Choose two traces to list the behaviours that only one of them has.",
                                       NULL),
                        "none");
    gtk_stack_add_named(GTK_STACK(v->stack),
                        ui_status_page("No Differences", "Both traces have the same behaviours.", NULL), "same");
    gtk_stack_add_named(GTK_STACK(v->stack), v->paned, "list");
    gtk_widget_set_vexpand(v->stack, TRUE);
    gtk_box_append(GTK_BOX(v->root), v->stack);
    refresh(v, NULL);
    return v;
}

GtkWidget *diff_view_widget(DiffView *v)
{
    return v->root;
}

GtkPaned *diff_view_paned(DiffView *v)
{
    return GTK_PANED(v->paned);
}

GtkSingleSelection *diff_view_selection(DiffView *v)
{
    return v->selection;
}

char *diff_view_status(DiffView *v)
{
    if (v->comparing)
        return g_strdup("Comparing");
    if (!v->compared)
        return g_strdup("");
    return g_strdup_printf("%zu added, %zu removed", v->counts.added, v->counts.removed);
}

char *diff_view_warnings(DiffView *v)
{
    GString *text = g_string_new(NULL);
    for (int i = 0; i < 2; i++) {
        const Session *s = v->side[i].session;
        char *warning = s ? bt_banner_text(&s->trace) : NULL;
        if (warning)
            g_string_append_printf(text, "%s%s: %s", text->len ? "\n" : "", s->name, warning);
        free(warning);
    }
    return g_string_free(text, text->len == 0);
}

void diff_view_focus(DiffView *v)
{
    if (gtk_widget_get_mapped(v->table))
        ui_focus_selected(v->table);
    else
        gtk_widget_grab_focus(v->side[BT_DIFF_BEFORE].button);
}
