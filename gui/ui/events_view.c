#include "events_view.h"

#include "detail_pane.h"

struct EventsView {
    GtkWidget *root;          /* box: search bar above the stack */
    GtkWidget *search_bar, *entry;
    GtkWidget *by_syscall, *by_result, *by_author;
    GtkStringList *syscalls, *authors;
    GtkWidget *stack;         /* "empty", "list" */
    GtkWidget *list_stack;    /* "rows", "nomatch" */
    GtkWidget *paned;
    GtkWidget *table;
    GListStore *store;
    GtkFilter *filter;
    GtkSingleSelection *selection;
    DetailPane *detail;
    Session *session;
    bt_filter criteria;
    gboolean updating;        /* the menus are being changed by the code */
    void (*status_changed)(gpointer);
    gpointer data;
};

/* ---- columns ---------------------------------------------------------- */

static void bind_seq(GtkWidget *l, gpointer item)
{
    g_autofree char *s = g_strdup_printf("%" G_GUINT64_FORMAT, (guint64)bt_item_rec(item)->seq);
    ui_set_text(l, s);
}

static void bind_pid(GtkWidget *l, gpointer item)
{
    g_autofree char *s = g_strdup_printf("%d", bt_item_rec(item)->pid);
    ui_set_text(l, s);
}

static void bind_syscall(GtkWidget *l, gpointer item)
{
    ui_set_text(l, bt_item_rec(item)->syscall);
}

static void bind_target(GtkWidget *l, gpointer item)
{
    ui_set_text(l, bt_item_rec(item)->target);
}

static void bind_result(GtkWidget *l, gpointer item)
{
    const bt_rec *r = bt_item_rec(item);
    ui_set_text(l, r->result);
    ui_set_class(l, "error", r->outcome == BT_OUTCOME_ERROR);
}

static void bind_commit(GtkWidget *l, gpointer item)
{
    const char *commit = bt_item_rec(item)->commit;
    g_autofree char *s = commit ? g_strndup(commit, 7) : NULL;
    ui_set_text(l, s);
}

static void bind_author(GtkWidget *l, gpointer item)
{
    ui_set_text(l, bt_item_rec(item)->author);
}

static void bind_date(GtkWidget *l, gpointer item)
{
    ui_set_text(l, bt_item_rec(item)->date);
}

#define COMPARE(name, expr)                                                          \
    static int name(gconstpointer pa, gconstpointer pb, gpointer data)               \
    {                                                                                \
        (void)data;                                                                  \
        const bt_rec *a = bt_item_rec((gpointer)pa), *b = bt_item_rec((gpointer)pb); \
        return expr;                                                                 \
    }

static int compare_numbers(gint64 a, gint64 b)
{
    return a < b ? GTK_ORDERING_SMALLER : a > b ? GTK_ORDERING_LARGER : GTK_ORDERING_EQUAL;
}

/* Numbers first, then error names. */
static int compare_results(const bt_rec *a, const bt_rec *b)
{
    if (a->outcome != b->outcome)
        return compare_numbers(a->outcome, b->outcome);
    if (a->outcome == BT_OUTCOME_OK)
        return compare_numbers(jv_int(jv_get(a->v, "ret"), 0), jv_int(jv_get(b->v, "ret"), 0));
    return g_strcmp0(a->result, b->result);
}

COMPARE(compare_seq, compare_numbers((gint64)a->seq, (gint64)b->seq))
COMPARE(compare_pid, compare_numbers(a->pid, b->pid))
COMPARE(compare_syscall, g_strcmp0(a->syscall, b->syscall))
COMPARE(compare_target, g_strcmp0(a->target, b->target))
COMPARE(compare_result, compare_results(a, b))
COMPARE(compare_commit, g_strcmp0(a->commit, b->commit))
COMPARE(compare_author, g_strcmp0(a->author, b->author))
COMPARE(compare_date, compare_numbers(a->author_time, b->author_time))

static const UiColumn columns[] = {
    {"#", bind_seq, compare_seq, 1, TRUE, PANGO_ELLIPSIZE_NONE, 56, 0, FALSE},
    {"PID", bind_pid, compare_pid, 1, TRUE, PANGO_ELLIPSIZE_NONE, 72, 0, FALSE},
    {"Syscall", bind_syscall, compare_syscall, 0, TRUE, PANGO_ELLIPSIZE_END, 88, 0, FALSE},
    /* Middle: the file name, at the end, is what matters most. */
    {"Target", bind_target, compare_target, 0, TRUE, PANGO_ELLIPSIZE_MIDDLE, -1, 16, TRUE},
    {"Result", bind_result, compare_result, 1, TRUE, PANGO_ELLIPSIZE_END, 104, 0, FALSE},
    {"Commit", bind_commit, compare_commit, 0, TRUE, PANGO_ELLIPSIZE_NONE, 80, 0, FALSE},
    {"Author", bind_author, compare_author, 0, FALSE, PANGO_ELLIPSIZE_END, 112, 0, FALSE},
    {"Date", bind_date, compare_date, 0, FALSE, PANGO_ELLIPSIZE_NONE, 100, 10, FALSE},
};

/* ---- filter ----------------------------------------------------------- */

static gboolean match(gpointer item, gpointer data)
{
    EventsView *v = data;
    return bt_filter_match(&v->criteria, bt_item_rec(item));
}

static guint n_shown(EventsView *v)
{
    return g_list_model_get_n_items(G_LIST_MODEL(v->selection));
}

static void refresh_pages(EventsView *v)
{
    size_t total = v->session ? v->session->trace.n : 0;
    gboolean empty = !v->session || (total == 0 && !v->session->loading);
    gtk_stack_set_visible_child_name(GTK_STACK(v->stack), empty ? "empty" : "list");
    gtk_stack_set_visible_child_name(GTK_STACK(v->list_stack),
                                     total > 0 && n_shown(v) == 0 ? "nomatch" : "rows");
    v->status_changed(v->data);
}

/* The first entry of each menu is "any". */
static const char *chosen(GtkWidget *menu)
{
    guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(menu));
    if (i == 0 || i == GTK_INVALID_LIST_POSITION)
        return NULL;
    return gtk_string_object_get_string(
        GTK_STRING_OBJECT(gtk_drop_down_get_selected_item(GTK_DROP_DOWN(menu))));
}

static void on_criteria(EventsView *v)
{
    if (v->updating)
        return;
    bt_filter_set(&v->criteria.text, gtk_editable_get_text(GTK_EDITABLE(v->entry)));
    bt_filter_set(&v->criteria.syscall, chosen(v->by_syscall));
    bt_filter_set(&v->criteria.author, chosen(v->by_author));
    v->criteria.result = (bt_result_filter)gtk_drop_down_get_selected(GTK_DROP_DOWN(v->by_result));
    gtk_filter_changed(v->filter, GTK_FILTER_CHANGE_DIFFERENT);
    refresh_pages(v);
}

static void choose(GtkWidget *menu, GtkStringList *list, const char *value)
{
    guint pos = 0;
    for (guint i = 1; value && i < g_list_model_get_n_items(G_LIST_MODEL(list)); i++) {
        if (g_str_equal(gtk_string_list_get_string(list, i), value))
            pos = i;
    }
    gtk_drop_down_set_selected(GTK_DROP_DOWN(menu), pos);
}

void events_view_set_filter(EventsView *v, const char *text, const char *syscall, bt_result_filter result,
                            const char *author)
{
    v->updating = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(v->entry), text ? text : "");
    choose(v->by_syscall, v->syscalls, syscall);
    choose(v->by_author, v->authors, author);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(v->by_result), result);
    v->updating = FALSE;
    on_criteria(v);
}

void events_view_clear_filter(EventsView *v)
{
    events_view_set_filter(v, NULL, NULL, BT_SHOW_ANY, NULL);
}

/* Both lists are sorted: insert what is missing, so that the current choice
 * of the menu is kept. */
static void sync_values(GtkStringList *list, const bt_values *vals)
{
    for (size_t i = 0; i < vals->n; i++) {
        g_autofree char *s = g_utf8_make_valid(vals->v[i], -1);
        const char *have = gtk_string_list_get_string(list, (guint)i + 1);
        if (g_strcmp0(have, s) != 0)
            gtk_string_list_splice(list, (guint)i + 1, 0, (const char *const[]){s, NULL});
    }
}

static void reset_values(GtkStringList *list)
{
    gtk_string_list_splice(list, 1, g_list_model_get_n_items(G_LIST_MODEL(list)) - 1, NULL);
}

/* ---- search bar ------------------------------------------------------- */

void events_view_search(EventsView *v, gboolean show)
{
    gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(v->search_bar), show);
    if (show)
        gtk_widget_grab_focus(v->entry);
    else if (v->session)
        gtk_widget_grab_focus(v->table);
}

static gboolean on_escape(GtkWidget *w, GVariant *args, gpointer data)
{
    (void)w;
    (void)args;
    events_view_search(data, FALSE);
    return TRUE;
}

static void close_on_escape(GtkWidget *w, EventsView *v)
{
    GtkEventController *keys = gtk_shortcut_controller_new();
    gtk_shortcut_controller_add_shortcut(
        GTK_SHORTCUT_CONTROLLER(keys),
        gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_Escape, 0),
                         gtk_callback_action_new(on_escape, v, NULL)));
    gtk_widget_add_controller(w, keys);
}

static void on_search_mode(EventsView *v)
{
    /* Opened with the header bar button: start typing at once. */
    if (gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(v->search_bar)))
        gtk_widget_grab_focus(v->entry);
}

static GtkWidget *make_menu(GtkStringList *list, const char *label, EventsView *v)
{
    GtkWidget *d = gtk_drop_down_new(G_LIST_MODEL(list), NULL);
    gtk_accessible_update_property(GTK_ACCESSIBLE(d), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    gtk_widget_set_tooltip_text(d, label);
    g_signal_connect_swapped(d, "notify::selected", G_CALLBACK(on_criteria), v);
    return d;
}

/* The entry is not given to gtk_search_bar_connect_entry: closing the bar
 * would then clear it, and the filters outlive the bar. */
static void build_search_bar(EventsView *v)
{
    v->search_bar = gtk_search_bar_new();
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    v->entry = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(v->entry), "Path, address, function, commit");
    gtk_widget_set_hexpand(v->entry, TRUE);
    g_signal_connect_swapped(v->entry, "search-changed", G_CALLBACK(on_criteria), v);
    close_on_escape(v->entry, v);

    v->syscalls = gtk_string_list_new((const char *const[]){"All syscalls", NULL});
    v->authors = gtk_string_list_new((const char *const[]){"All authors", NULL});
    v->by_syscall = make_menu(v->syscalls, "Syscall", v);
    v->by_result = make_menu(
        gtk_string_list_new((const char *const[]){"Any result", "Succeeded", "Failed", NULL}), "Result", v);
    v->by_author = make_menu(v->authors, "Author", v);
    gtk_box_append(GTK_BOX(row), v->entry);
    gtk_box_append(GTK_BOX(row), v->by_syscall);
    gtk_box_append(GTK_BOX(row), v->by_result);
    gtk_box_append(GTK_BOX(row), v->by_author);
    close_on_escape(row, v);
    gtk_search_bar_set_child(GTK_SEARCH_BAR(v->search_bar), row);
    g_signal_connect_swapped(v->search_bar, "notify::search-mode-enabled", G_CALLBACK(on_search_mode), v);
}

/* ---- view ------------------------------------------------------------- */

const bt_rec *events_view_selected(EventsView *v)
{
    gpointer item = gtk_single_selection_get_selected_item(v->selection);
    return item ? bt_item_rec(item) : NULL;
}

static void on_selected(EventsView *v)
{
    const bt_rec *r = events_view_selected(v);
    detail_pane_show(v->detail, r ? v->session : NULL, r);
}

static void view_free(gpointer p)
{
    EventsView *v = p;
    bt_filter_clear(&v->criteria);
    session_unref(v->session);
    g_free(v);
}

static void build_table(EventsView *v)
{
    v->store = g_list_store_new(BT_TYPE_ITEM);
    v->filter = GTK_FILTER(gtk_custom_filter_new(match, v, NULL));
    GtkFilterListModel *filtered = gtk_filter_list_model_new(G_LIST_MODEL(v->store), v->filter);
    GtkSortListModel *sorted = gtk_sort_list_model_new(G_LIST_MODEL(filtered), NULL);
    v->selection = gtk_single_selection_new(G_LIST_MODEL(sorted));
    gtk_single_selection_set_autoselect(v->selection, FALSE);
    v->table = gtk_column_view_new(GTK_SELECTION_MODEL(v->selection));
    for (size_t i = 0; i < G_N_ELEMENTS(columns); i++)
        ui_add_column(GTK_COLUMN_VIEW(v->table), &columns[i]);
    GtkSorter *sorter = gtk_column_view_get_sorter(GTK_COLUMN_VIEW(v->table));
    gtk_sort_list_model_set_sorter(sorted, sorter);
    gtk_widget_add_css_class(v->table, "data-table");
    gtk_accessible_update_property(GTK_ACCESSIBLE(v->table), GTK_ACCESSIBLE_PROPERTY_LABEL, "Events", -1);
    g_signal_connect_swapped(v->selection, "notify::selected-item", G_CALLBACK(on_selected), v);
}

EventsView *events_view_new(void (*status_changed)(gpointer), gpointer data)
{
    EventsView *v = g_new0(EventsView, 1);
    v->status_changed = status_changed;
    v->data = data;
    v->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    g_object_set_data_full(G_OBJECT(v->root), "events-view", v, view_free);

    v->detail = detail_pane_new();
    build_table(v);
    build_search_bar(v);
    gtk_box_append(GTK_BOX(v->root), v->search_bar);

    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), v->table);
    GtkWidget *clear = gtk_button_new_with_label("Clear Filter");
    gtk_widget_set_halign(clear, GTK_ALIGN_CENTER);
    g_signal_connect_swapped(clear, "clicked", G_CALLBACK(events_view_clear_filter), v);
    v->list_stack = gtk_stack_new();
    gtk_stack_add_named(GTK_STACK(v->list_stack), scroll, "rows");
    gtk_stack_add_named(GTK_STACK(v->list_stack), ui_status_page("No events match the filter", NULL, clear),
                        "nomatch");
    gtk_widget_set_size_request(v->list_stack, 280, 160);

    v->paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_start_child(GTK_PANED(v->paned), v->list_stack);
    gtk_paned_set_end_child(GTK_PANED(v->paned), detail_pane_widget(v->detail));
    gtk_paned_set_shrink_start_child(GTK_PANED(v->paned), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(v->paned), FALSE);
    gtk_paned_set_position(GTK_PANED(v->paned), 800);

    GtkWidget *open = gtk_button_new_with_label("Open Trace");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(open), "win.open");
    gtk_widget_set_halign(open, GTK_ALIGN_CENTER);
    v->stack = gtk_stack_new();
    gtk_stack_add_named(
        GTK_STACK(v->stack),
        ui_status_page("No Trace Open", "Open a file written by blametrace run --json.", open), "empty");
    gtk_stack_add_named(GTK_STACK(v->stack), v->paned, "list");
    gtk_widget_set_vexpand(v->stack, TRUE);
    gtk_box_append(GTK_BOX(v->root), v->stack);
    return v;
}

GtkWidget *events_view_widget(EventsView *v)
{
    return v->root;
}

GtkSearchBar *events_view_search_bar(EventsView *v)
{
    return GTK_SEARCH_BAR(v->search_bar);
}

GtkPaned *events_view_paned(EventsView *v)
{
    return GTK_PANED(v->paned);
}

void events_view_set_session(EventsView *v, Session *s)
{
    if (s)
        session_ref(s);
    g_list_store_remove_all(v->store);
    session_unref(v->session);
    v->session = s;
    v->updating = TRUE;
    reset_values(v->syscalls);
    reset_values(v->authors);
    v->updating = FALSE;
    events_view_clear_filter(v);
    events_view_update(v, FALSE);
}

void events_view_update(EventsView *v, gboolean done)
{
    const bt_trace *t = v->session ? &v->session->trace : NULL;
    guint have = g_list_model_get_n_items(G_LIST_MODEL(v->store));
    if (t && t->n > have) {
        guint add = (guint)t->n - have;
        g_autoptr(GPtrArray) items = g_ptr_array_new_full(add, g_object_unref);
        for (guint i = have; i < t->n; i++)
            g_ptr_array_add(items, bt_item_new(v->session, t->ev[i]));
        g_list_store_splice(v->store, have, 0, items->pdata, add);
        v->updating = TRUE;
        sync_values(v->syscalls, &v->session->syscalls);
        sync_values(v->authors, &v->session->authors);
        v->updating = FALSE;
    }
    refresh_pages(v);
    /* Start on the first event that has something to say. */
    if (done && t && t->n && !events_view_selected(v) && !bt_filter_active(&v->criteria)) {
        size_t i = 0;
        while (i < t->n && !t->ev[i]->has_blame)
            i++;
        events_view_select(v, t->ev[i < t->n ? i : 0]);
    }
}

void events_view_select(EventsView *v, const bt_rec *r)
{
    if (!bt_filter_match(&v->criteria, r))
        events_view_clear_filter(v);
    GListModel *m = G_LIST_MODEL(v->selection);
    for (guint i = 0; i < g_list_model_get_n_items(m); i++) {
        g_autoptr(GObject) item = g_list_model_get_item(m, i);
        if (bt_item_rec(item) == r) {
            gtk_single_selection_set_selected(v->selection, i);
            /* 4.12; before that the row is selected but may be off screen. */
#if GTK_CHECK_VERSION(4, 12, 0)
            gtk_column_view_scroll_to(GTK_COLUMN_VIEW(v->table), i, NULL, GTK_LIST_SCROLL_FOCUS, NULL);
#endif
            return;
        }
    }
}

char *events_view_status(EventsView *v)
{
    if (!v->session)
        return g_strdup("");
    return bt_filter_status(v->session->trace.n, n_shown(v), bt_filter_active(&v->criteria));
}
