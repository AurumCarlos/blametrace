/* test_gui - opens the real window and drives it (make check-gui).
 *
 *   test_gui DIR
 *
 * DIR is prepared by run.sh. With BT_SHOTS=DIR2, also writes screenshots
 * there, light and dark. */
#include <adwaita.h>
#include <stdlib.h>

#include "window.h"

static int failures;
static const char *dir;
static GtkApplication *app;

#define CHECK(cond)                                                           \
    do {                                                                      \
        if (!(cond)) {                                                        \
            failures++;                                                       \
            g_printerr("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                     \
    } while (0)

#define CHECK_STR(got, want)                                                             \
    do {                                                                                 \
        const char *g_ = (got), *w_ = (want);                                            \
        if (g_strcmp0(g_, w_) != 0) {                                                    \
            failures++;                                                                  \
            g_printerr("%s:%d: expected \"%s\", got \"%s\"\n", __FILE__, __LINE__, w_, g_); \
        }                                                                                \
    } while (0)

/* ---- driving the main loop -------------------------------------------- */

static gboolean on_timeout(gpointer p)
{
    *(gboolean *)p = TRUE;
    return G_SOURCE_REMOVE;
}

static void spin(guint ms)
{
    gboolean over = FALSE;
    g_timeout_add(ms, on_timeout, &over);
    while (!over)
        g_main_context_iteration(NULL, TRUE);
}

typedef gboolean (*Condition)(BtWindow *w);

static gboolean wait_for(BtWindow *w, Condition cond, const char *what)
{
    for (int i = 0; i < 1000; i++) {
        if (cond(w))
            return TRUE;
        spin(10);
    }
    failures++;
    g_printerr("timeout waiting for: %s\n", what);
    return FALSE;
}

#define WAIT(w, cond) wait_for(w, cond, #cond)

static gboolean loaded(BtWindow *w)
{
    Session *s = bt_window_get_session(w);
    return s && !s->loading;
}

static gboolean banner_shown(BtWindow *w)
{
    return *bt_window_get_banner(w) != '\0';
}

static BtWindow *open_window(const char *trace)
{
    BtWindow *w = bt_window_new(app);
    gtk_window_present(GTK_WINDOW(w));
    if (trace) {
        g_autofree char *path = g_build_filename(dir, trace, NULL);
        g_autoptr(GFile) f = g_file_new_for_path(path);
        bt_window_open(w, f);
    }
    return w;
}

static void close_window(BtWindow *w)
{
    gtk_window_destroy(GTK_WINDOW(w));
    spin(20);
}

/* ---- looking at widgets ------------------------------------------------ */

/* First visible label whose text contains `text`. */
static GtkWidget *find_label(GtkWidget *root, const char *text)
{
    if (!gtk_widget_get_mapped(root))
        return NULL;
    if (GTK_IS_LABEL(root) && strstr(gtk_label_get_text(GTK_LABEL(root)), text))
        return root;
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = find_label(c, text);
        if (found)
            return found;
    }
    return NULL;
}

static gboolean shows(BtWindow *w, const char *text)
{
    return find_label(GTK_WIDGET(w), text) != NULL;
}

/* ---- input ------------------------------------------------------------ */

/* First controller of a type that a widget has, after `skip` others. */
static gpointer controller_of(GtkWidget *w, GType type, guint skip)
{
    g_autoptr(GListModel) all = gtk_widget_observe_controllers(w);
    for (guint i = 0; i < g_list_model_get_n_items(all); i++) {
        g_autoptr(GObject) c = g_list_model_get_item(all, i);
        if (G_TYPE_CHECK_INSTANCE_TYPE(c, type) && !skip--)
            return c; /* the widget owns it */
    }
    return NULL;
}

/* What a key does: from the widget that has the focus, the first one up with
 * a binding for it. GTK 4 cannot make key events. */
static gboolean press(BtWindow *w, guint keyval)
{
    g_autoptr(GtkShortcutTrigger) key = gtk_keyval_trigger_new(keyval, 0);
    for (GtkWidget *at = gtk_root_get_focus(GTK_ROOT(w)); at; at = gtk_widget_get_parent(at)) {
        GListModel *keys;
        for (guint n = 0; (keys = controller_of(at, GTK_TYPE_SHORTCUT_CONTROLLER, n)); n++) {
            for (guint i = 0; i < g_list_model_get_n_items(keys); i++) {
                g_autoptr(GtkShortcut) s = g_list_model_get_item(keys, i);
                if (gtk_shortcut_trigger_equal(gtk_shortcut_get_trigger(s), key) &&
                    gtk_shortcut_action_activate(gtk_shortcut_get_action(s), 0, at,
                                                 gtk_shortcut_get_arguments(s)))
                    return TRUE;
            }
        }
    }
    return FALSE;
}

static guint selected_row(BtWindow *w)
{
    const bt_rec *r = events_view_selected(bt_window_get_events(w));
    return r ? (guint)r->seq : 0;
}

/* The first event is selected, and the arrow keys go on from there. */
static void check_arrows(BtWindow *w)
{
    CHECK_STR(bt_window_get_page(w), "events");
    CHECK(selected_row(w) == 1);
    CHECK(press(w, GDK_KEY_Down));
    CHECK(selected_row(w) == 2);
    CHECK(press(w, GDK_KEY_Down));
    CHECK(selected_row(w) == 3);
    CHECK(press(w, GDK_KEY_Up));
    CHECK(selected_row(w) == 2);
}

/* ---- screenshots ------------------------------------------------------ */

static void shoot_one(GtkWidget *win, const char *name, const char *suffix)
{
    const char *out = g_getenv("BT_SHOTS");
    int width = gtk_widget_get_width(win), height = gtk_widget_get_height(win);
    g_autoptr(GdkPaintable) p = gtk_widget_paintable_new(win);
    GtkSnapshot *snap = gtk_snapshot_new();
    gdk_paintable_snapshot(p, snap, width, height);
    g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snap);
    if (!node)
        return;
    GskRenderer *r = gtk_native_get_renderer(GTK_NATIVE(win));
    g_autoptr(GdkTexture) t = gsk_renderer_render_texture(r, node, &GRAPHENE_RECT_INIT(0, 0, width, height));
    g_autofree char *path = g_strdup_printf("%s/%s-%s.png", out, name, suffix);
    gdk_texture_save_to_png(t, path);
}

static void shoot(GtkWidget *win, const char *name)
{
    if (!g_getenv("BT_SHOTS"))
        return;
    AdwStyleManager *style = adw_style_manager_get_default();
    adw_style_manager_set_color_scheme(style, ADW_COLOR_SCHEME_FORCE_LIGHT);
    spin(400);
    shoot_one(win, name, "light");
    adw_style_manager_set_color_scheme(style, ADW_COLOR_SCHEME_FORCE_DARK);
    spin(400);
    shoot_one(win, name, "dark");
    adw_style_manager_set_color_scheme(style, ADW_COLOR_SCHEME_DEFAULT);
    spin(50);
}

/* ---- tests ------------------------------------------------------------ */

static const bt_rec *event_for(BtWindow *w, const char *syscall, const char *target)
{
    const bt_trace *t = &bt_window_get_session(w)->trace;
    for (size_t i = 0; i < t->n; i++) {
        if (g_str_equal(t->ev[i]->syscall, syscall) && strstr(t->ev[i]->target, target))
            return t->ev[i];
    }
    g_printerr("no event %s %s\n", syscall, target);
    exit(1);
}

static void test_empty(void)
{
    BtWindow *w = open_window(NULL);
    spin(50);
    CHECK(shows(w, "No Trace Open"));
    CHECK_STR(bt_window_get_status(w), "");
    CHECK_STR(bt_window_get_banner(w), "");
    /* Nothing to search yet. */
    gtk_widget_activate_action(GTK_WIDGET(w), "win.find", NULL);
    CHECK(!gtk_search_bar_get_search_mode(events_view_search_bar(bt_window_get_events(w))));
    shoot(GTK_WIDGET(w), "empty");
    close_window(w);
}

static void test_events(void)
{
    BtWindow *w = open_window("toy.jsonl");
    WAIT(w, loaded);
    spin(50);
    EventsView *v = bt_window_get_events(w);
    const bt_trace *t = &bt_window_get_session(w)->trace;
    g_autofree char *all = g_strdup_printf("%zu events", t->n);
    CHECK_STR(bt_window_get_status(w), all);
    CHECK_STR(bt_window_get_state(w), "toy.jsonl: exited with status 0");
    CHECK_STR(bt_window_get_banner(w), "");
    check_arrows(w);

    const bt_rec *c = event_for(w, "connect", "127.0.0.1");
    events_view_select(v, c);
    spin(50);
    CHECK(events_view_selected(v) == c);
    CHECK(shows(w, "AF_INET 127.0.0.1 port"));
    CHECK(shows(w, "add telemetry"));
    CHECK(shows(w, c->commit));
    shoot(GTK_WIDGET(w), "events");

    /* Search bar: Ctrl+F opens it, filters outlive it. */
    gtk_widget_activate_action(GTK_WIDGET(w), "win.find", NULL);
    CHECK(gtk_search_bar_get_search_mode(events_view_search_bar(v)));
    events_view_set_filter(v, "toy.", NULL, BT_SHOW_ANY, NULL);
    spin(300);
    g_autofree char *two = g_strdup_printf("%zu events, 2 shown, filtered", t->n);
    CHECK_STR(bt_window_get_status(w), two);
    shoot(GTK_WIDGET(w), "filter");
    events_view_search(v, FALSE);
    spin(300);
    CHECK_STR(bt_window_get_status(w), two);
    events_view_set_filter(v, NULL, "connect", BT_SHOW_ANY, "Carol");
    g_autofree char *one = g_strdup_printf("%zu events, 1 shown, filtered", t->n);
    CHECK_STR(bt_window_get_status(w), one);
    events_view_set_filter(v, NULL, "connect", BT_SHOW_ERRORS, NULL);
    spin(50);
    CHECK(shows(w, "No events match the filter"));
    /* Selecting a hidden event drops the filter. */
    events_view_select(v, c);
    CHECK_STR(bt_window_get_status(w), all);
    CHECK(events_view_selected(v) == c);

    /* Narrow window: the detail goes below the list. */
    GtkOrientable *paned = GTK_ORIENTABLE(events_view_paned(v));
    CHECK(gtk_orientable_get_orientation(paned) == GTK_ORIENTATION_HORIZONTAL);
    gtk_window_set_default_size(GTK_WINDOW(w), 800, 820);
    spin(300);
    CHECK(gtk_orientable_get_orientation(paned) == GTK_ORIENTATION_VERTICAL);
    shoot(GTK_WIDGET(w), "narrow");
    gtk_window_set_default_size(GTK_WINDOW(w), 960, 820);
    spin(300);
    CHECK(gtk_orientable_get_orientation(paned) == GTK_ORIENTATION_VERTICAL);
    shoot(GTK_WIDGET(w), "half");
    close_window(w);
}

static GtkWindow *child_window(BtWindow *parent)
{
    for (GList *l = gtk_application_get_windows(app); l; l = l->next) {
        if (gtk_window_get_transient_for(l->data) == GTK_WINDOW(parent))
            return l->data;
    }
    return NULL;
}

static const char *waited_name;

static gboolean name_loaded(BtWindow *w)
{
    Session *s = bt_window_get_session(w);
    return s && !s->loading && g_str_equal(s->name, waited_name);
}

/* Other ways in: dropped on the window, or with a trace already open. */
static void test_open(void)
{
    BtWindow *w = open_window(NULL);
    GtkDropTarget *drop = controller_of(GTK_WIDGET(w), GTK_TYPE_DROP_TARGET, 0);
    CHECK(drop != NULL);
    /* File managers offer this type. */
    g_autoptr(GdkContentFormats) types = gdk_content_formats_union_deserialize_mime_types(
        gdk_content_formats_ref(gtk_drop_target_get_formats(drop)));
    CHECK(gdk_content_formats_contain_mime_type(types, "text/uri-list"));
    static const char *const names[] = {"toy.jsonl", "uring.jsonl", "dirty.jsonl"};
    for (size_t i = 0; drop && i < G_N_ELEMENTS(names); i++) {
        g_autofree char *path = g_build_filename(dir, names[i], NULL);
        g_auto(GValue) file = G_VALUE_INIT;
        g_value_init(&file, G_TYPE_FILE);
        g_value_take_object(&file, g_file_new_for_path(path));
        gboolean handled = FALSE;
        g_signal_emit_by_name(drop, "drop", &file, 10.0, 10.0, &handled);
        CHECK(handled);
        waited_name = names[i];
        WAIT(w, name_loaded);
        check_arrows(w);
        /* The next one takes the focus from the search or another page. */
        if (i == 0)
            gtk_widget_activate_action(GTK_WIDGET(w), "win.find", NULL);
        else
            bt_window_show_page(w, "commits");
    }
    close_window(w);
}

/* Why a file dialog gave no file. */
static void test_dialog_errors(void)
{
    BtWindow *w = open_window("toy.jsonl");
    WAIT(w, loaded);
    GtkWidget *inside[] = {events_view_widget(bt_window_get_events(w)), diff_view_widget(bt_window_get_diff(w))};
    g_autoptr(GError) closed = g_error_new(GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED, "Dismissed by user");
    ui_dialog_failed(inside[0], closed);
    ui_dialog_failed(inside[0], NULL);
    spin(300);
    CHECK(!shows(w, "Could not open file chooser"));
    for (size_t i = 0; i < G_N_ELEMENTS(inside); i++) {
        g_autofree char *why = g_strdup_printf("no <portal> %zu", i);
        g_autofree char *text = g_strdup_printf("Could not open file chooser: %s", why);
        g_autoptr(GError) failed = g_error_new_literal(GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_FAILED, why);
        ui_dialog_failed(inside[i], failed);
        if (i == 0) {
            spin(400);
            CHECK(shows(w, text));
            shoot(GTK_WIDGET(w), "toast");
        }
    }
    close_window(w);

    /* The dialog that asks for a program has its own. */
    w = open_window(NULL);
    gtk_widget_activate_action(GTK_WIDGET(w), "win.run", NULL);
    spin(100);
    GtkWindow *d = child_window(w);
    GtkWidget *label = d ? find_label(GTK_WIDGET(d), "Repository") : NULL;
    CHECK(label && gtk_widget_get_ancestor(label, ADW_TYPE_TOAST_OVERLAY));
    close_window(w);
}

static const char *waited_text;

static gboolean text_shown(BtWindow *w)
{
    return shows(w, waited_text);
}

static void wait_text(BtWindow *w, const char *text)
{
    waited_text = text;
    wait_for(w, text_shown, text);
}

static gboolean has_class(BtWindow *w, const char *text, const char *css_class)
{
    GtkWidget *detail = gtk_paned_get_end_child(events_view_paned(bt_window_get_events(w)));
    GtkWidget *l = find_label(detail, text);
    return l && gtk_widget_has_css_class(l, css_class);
}

/* Text of the line highlighted in the excerpt. */
static const char *current_line(GtkWidget *root)
{
    if (gtk_widget_has_css_class(root, "current-line"))
        return gtk_label_get_text(GTK_LABEL(gtk_widget_get_last_child(root)));
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        const char *found = current_line(c);
        if (found)
            return found;
    }
    return NULL;
}

static char *view_text(GtkWidget *root)
{
    if (GTK_IS_TEXT_VIEW(root)) {
        GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(root));
        GtkTextIter from, to;
        gtk_text_buffer_get_bounds(b, &from, &to);
        return gtk_text_buffer_get_text(b, &from, &to, FALSE);
    }
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        char *found = view_text(c);
        if (found)
            return found;
    }
    return NULL;
}

static gboolean commit_loaded(BtWindow *w)
{
    GtkWindow *c = child_window(w);
    g_autofree char *text = c ? view_text(GTK_WIDGET(c)) : NULL;
    return text && *text;
}

static void test_source(void)
{
    BtWindow *w = open_window("toy.jsonl");
    WAIT(w, loaded);
    EventsView *v = bt_window_get_events(w);
    events_view_select(v, event_for(w, "connect", "127.0.0.1"));
    wait_text(w, "sa.sin_family = AF_INET;");
    /* The line the event comes from, in the version that was run. */
    CHECK(shows(w, "net.c at "));
    CHECK_STR(current_line(GTK_WIDGET(w)),
              "    if (connect(s, (struct sockaddr *)&sa, sizeof sa) == 0)");
    /* Retained frame, other frame of the repository, libc. */
    CHECK(has_class(w, "net.c:23", "accent"));
    CHECK(has_class(w, "send_metrics", "accent"));
    CHECK(!has_class(w, "main.c:", "accent") && !has_class(w, "main.c:", "dim-label"));
    CHECK(has_class(w, "libc.so.6", "dim-label"));
    shoot(GTK_WIDGET(w), "source");

    GtkWidget *button = gtk_widget_get_ancestor(find_label(GTK_WIDGET(w), "Show Commit"), GTK_TYPE_BUTTON);
    g_signal_emit_by_name(button, "clicked");
    WAIT(w, commit_loaded);
    GtkWindow *c = child_window(w);
    g_autofree char *text = view_text(GTK_WIDGET(c));
    CHECK(strstr(text, "Author: Carol <carol@example.com>") != NULL);
    CHECK(strstr(text, "add telemetry") != NULL);
    CHECK(strstr(text, "net.c") != NULL);
    shoot(GTK_WIDGET(c), "commit");
    gtk_window_close(c);
    spin(50);
    CHECK(child_window(w) == NULL);

    /* An event without any frame in the repository has no source. */
    events_view_select(v, event_for(w, "openat", "ld.so.cache"));
    spin(50);
    CHECK(shows(w, "No frame of the stack is in the repository."));
    CHECK(current_line(GTK_WIDGET(w)) == NULL);

    /* Selections faster than git: only the last one counts. */
    events_view_select(v, event_for(w, "openat", "toy.conf"));
    events_view_select(v, event_for(w, "connect", "127.0.0.1"));
    events_view_select(v, event_for(w, "openat", "toy.state"));
    wait_text(w, "worker.c at ");
    spin(300);
    const char *line = current_line(GTK_WIDGET(w));
    CHECK(line && strstr(line, "toy.state") != NULL);
    /* Closing while git runs must not crash. */
    events_view_select(v, event_for(w, "openat", "toy.conf"));
    close_window(w);

    /* Modified work tree: the uncommitted line is read from the disk, the
     * others from the commit that wrote them. */
    w = open_window("dirty.jsonl");
    WAIT(w, loaded);
    v = bt_window_get_events(w);
    events_view_select(v, event_for(w, "openat", "toy.conf"));
    wait_text(w, "config.c in the work tree");
    wait_text(w, "#include <fcntl.h>");
    line = current_line(GTK_WIDGET(w));
    CHECK(line && strstr(line, "/* edited */") != NULL);
    CHECK(shows(w, "This line is not committed yet."));
    CHECK(!shows(w, "Show Commit"));
    const bt_rec *moved = event_for(w, "connect", "127.0.0.1");
    events_view_select(v, moved);
    g_autofree char *title = g_strdup_printf("net.c at %.7s", moved->commit);
    wait_text(w, title);
    wait_text(w, "sa.sin_family = AF_INET;");
    CHECK(moved->line == 24);
    CHECK_STR(current_line(GTK_WIDGET(w)),
              "    if (connect(s, (struct sockaddr *)&sa, sizeof sa) == 0)");
    close_window(w);

    /* The repository is gone. */
    w = open_window("moved.jsonl");
    WAIT(w, loaded);
    events_view_select(bt_window_get_events(w), event_for(w, "openat", "toy.conf"));
    wait_text(w, "Source not available: ");
    button = gtk_widget_get_ancestor(find_label(GTK_WIDGET(w), "Show Commit"), GTK_TYPE_BUTTON);
    g_signal_emit_by_name(button, "clicked");
    spin(300);
    c = child_window(w);
    CHECK(c && find_label(GTK_WIDGET(c), "Cannot Show Commit"));
    /* It closes with its parent. */
    close_window(w);
    CHECK(gtk_application_get_windows(app) == NULL);
}

/* First visible widget of a type. */
static GtkWidget *find_type(GtkWidget *root, GType type)
{
    if (!gtk_widget_get_mapped(root))
        return NULL;
    if (G_TYPE_CHECK_INSTANCE_TYPE(root, type))
        return root;
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = find_type(c, type);
        if (found)
            return found;
    }
    return NULL;
}

static const bt_commit_group *commit_at(GListModel *m, guint i)
{
    g_autoptr(GObject) item = g_list_model_get_item(m, i);
    return item ? bt_item_group(item) : NULL;
}

static void test_commits(void)
{
    BtWindow *w = open_window("toy.jsonl");
    WAIT(w, loaded);
    gtk_widget_activate_action(GTK_WIDGET(w), "win.page", "s", "commits");
    spin(300);
    CHECK_STR(bt_window_get_page(w), "commits");
    /* Newest first, then what has no commit. */
    GtkSingleSelection *commits = commits_view_selection(bt_window_get_commits(w));
    GListModel *m = G_LIST_MODEL(commits);
    static const char *const authors[] = {"Frank", "Erin", "Carol", "Bob"};
    CHECK(g_list_model_get_n_items(m) == G_N_ELEMENTS(authors) + 1);
    for (guint i = 0; i < G_N_ELEMENTS(authors); i++)
        CHECK_STR(commit_at(m, i)->first->author, authors[i]);
    CHECK(commit_at(m, G_N_ELEMENTS(authors))->kind == BT_GROUP_NO_FRAME);
    CHECK(gtk_single_selection_get_selected(commits) == 0);
    CHECK(shows(w, "Behaviours attributed to this commit"));
    CHECK(shows(w, "worker.c:"));

    gtk_single_selection_set_selected(commits, 2);
    spin(50);
    CHECK(shows(w, "net.c:23"));
    CHECK(shows(w, "connect(127.0.0.1:"));
    CHECK(!shows(w, "worker.c:"));
    CHECK(shows(w, "Show Commit"));
    shoot(GTK_WIDGET(w), "commits");
    gtk_window_set_default_size(GTK_WINDOW(w), 800, 820);
    spin(300);
    shoot(GTK_WIDGET(w), "commits-narrow");
    CHECK_STR(bt_window_get_status(w), "4 commits, 4 behaviours");
    /* Tab goes from the commits to what is next to them. */
    gtk_widget_activate_action(GTK_WIDGET(w), "win.page", "s", "commits");
    GtkWidget *right = gtk_paned_get_end_child(commits_view_paned(bt_window_get_commits(w)));
    CHECK(!gtk_widget_is_ancestor(gtk_root_get_focus(GTK_ROOT(w)), right));
    gtk_widget_child_focus(GTK_WIDGET(w), GTK_DIR_TAB_FORWARD);
    CHECK(gtk_widget_is_ancestor(gtk_root_get_focus(GTK_ROOT(w)), right));
    /* As small as it gets: a child that does not fit is a warning, and
     * thus a failure. */
    gtk_window_set_default_size(GTK_WINDOW(w), 1, 1);
    spin(300);
    static const char *const pages[] = {"diff", "events", "commits"};
    for (size_t i = 0; i < G_N_ELEMENTS(pages); i++) {
        gtk_widget_activate_action(GTK_WIDGET(w), "win.page", "s", pages[i]);
        spin(100);
        CHECK(gtk_root_get_focus(GTK_ROOT(w)) != NULL);
    }
    shoot(GTK_WIDGET(w), "smallest");

    /* Activating a behaviour goes to its event, whatever the filter. */
    events_view_set_filter(bt_window_get_events(w), "toy.", NULL, BT_SHOW_ANY, NULL);
    g_signal_emit_by_name(find_type(GTK_WIDGET(w), GTK_TYPE_COLUMN_VIEW), "activate", 0);
    CHECK_STR(bt_window_get_page(w), "events");
    CHECK_STR(events_view_selected(bt_window_get_events(w))->syscall, "connect");
    bt_window_show_page(w, "commits");
    gtk_single_selection_set_selected(commits, G_N_ELEMENTS(authors));
    spin(50);
    CHECK(!shows(w, "Show Commit"));
    CHECK(shows(w, "ENOENT"));
    close_window(w);

    w = open_window("dirty.jsonl");
    WAIT(w, loaded);
    bt_window_show_page(w, "commits");
    spin(100);
    CHECK(commit_at(G_LIST_MODEL(commits_view_selection(bt_window_get_commits(w))), 0)->kind ==
          BT_GROUP_UNCOMMITTED);
    CHECK(shows(w, "Not committed yet"));
    CHECK(shows(w, "config.c:10"));
    close_window(w);

    w = open_window("norepo.jsonl");
    WAIT(w, loaded);
    bt_window_show_page(w, "commits");
    spin(100);
    CHECK(shows(w, "No Repository"));
    close_window(w);
}

static gboolean finished(BtWindow *w)
{
    return !bt_window_is_running(w);
}

static gboolean has_cat(BtWindow *w)
{
    Session *s = bt_window_get_session(w);
    for (size_t i = 0; s && i < s->trace.n; i++) {
        if (g_str_equal(s->trace.ev[i]->target, "toy.conf"))
            return TRUE;
    }
    return FALSE;
}

static gboolean has_events(BtWindow *w)
{
    Session *s = bt_window_get_session(w);
    return s && s->trace.n > 0;
}

static int gone_pid;

static gboolean gone(BtWindow *w)
{
    (void)w;
    /* A zombie has ended: the PID 1 of a container may never reap it. */
    g_autofree char *path = g_strdup_printf("/proc/%d/stat", gone_pid);
    g_autofree char *stat = NULL;
    if (!g_file_get_contents(path, &stat, NULL, NULL))
        return TRUE;
    const char *name_end = strrchr(stat, ')');
    return name_end && g_str_has_prefix(name_end, ") Z");
}

static void start(BtWindow *w, RunSpec s)
{
    g_autoptr(GError) error = NULL;
    CHECK(bt_window_run(w, &s, &error));
    if (error)
        g_printerr("%s\n", error->message);
}

static void test_argv(void)
{
    g_autoptr(GError) error = NULL;
    RunSpec s = {(char *)"./toy", (char *)"a 'b  c' \"$HOME;\" --json", (char *)"/", TRUE};
    g_auto(GStrv) v = run_spec_argv(&s, 3, &error);
    static const char *const want[] = {"run", "--json", "--output-fd", "3", "--repo", "/", "--no-seccomp",
                                       "--", "./toy", "a", "b  c", "$HOME;", "--json", NULL};
    CHECK(v && g_strv_equal((const char *const *)v, want));
    static const struct {
        RunSpec s;
        const char *error;
    } bad[] = {
        {{(char *)" ", NULL, (char *)"/", FALSE}, "Enter a program."},
        {{(char *)"x", (char *)"'a", (char *)"/", FALSE}, "The arguments have an unmatched quote."},
        {{(char *)"x", NULL, (char *)"/nonexistent", FALSE}, "The repository is not a directory."},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(bad); i++) {
        g_autoptr(GError) e = NULL;
        CHECK(run_spec_argv(&bad[i].s, 3, &e) == NULL);
        CHECK_STR(e ? e->message : NULL, bad[i].error);
    }
}

static void test_run(void)
{
    g_autofree char *toy = g_build_filename(dir, "toy", NULL);

    /* The dialog: what is wrong is said there. */
    BtWindow *w = open_window(NULL);
    gtk_widget_activate_action(GTK_WIDGET(w), "win.run", NULL);
    spin(200);
    GtkWindow *d = child_window(w);
    CHECK(d && find_label(GTK_WIDGET(d), "Repository"));
    gtk_widget_activate_default(GTK_WIDGET(d));
    spin(500); /* the button is seen pressed for a moment */
    CHECK(find_label(GTK_WIDGET(d), "Enter a program.") != NULL);
    shoot(GTK_WIDGET(d), "run");
    gtk_window_close(d);
    spin(50);

    /* Same events as from a file. */
    start(w, (RunSpec){(char *)"./toy", NULL, toy, FALSE});
    CHECK_STR(bt_window_get_state(w), "toy: starting");
    WAIT(w, finished);
    CHECK_STR(bt_window_get_state(w), "toy: exited with status 0");
    CHECK_STR(bt_window_get_banner(w), "");
    check_arrows(w);
    CHECK(g_list_model_get_n_items(G_LIST_MODEL(commits_view_selection(bt_window_get_commits(w)))) == 5);

    /* Events come while the program runs, and Stop kills it. */
    start(w, (RunSpec){(char *)"sh", (char *)"-c 'cat toy.conf; exec sleep 1000'", toy, TRUE});
    wait_text(w, "sh: running");
    WAIT(w, has_cat);
    CHECK(bt_window_is_running(w));
    CHECK(shows(w, "Stop") && !shows(w, "Run"));
    shoot(GTK_WIDGET(w), "running");
    gone_pid = bt_window_get_session(w)->trace.ev[0]->pid;
    CHECK(!gone(w));
    /* The end leaves the event that was chosen meanwhile, and the search. */
    CHECK(events_view_selected(bt_window_get_events(w)) == NULL);
    const bt_rec *chosen = event_for(w, "openat", "toy.conf");
    events_view_select(bt_window_get_events(w), chosen);
    gtk_widget_activate_action(GTK_WIDGET(w), "win.find", NULL);
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(w));
    CHECK(GTK_IS_TEXT(focus));
    gtk_widget_activate_action(GTK_WIDGET(w), "win.stop", NULL);
    WAIT(w, finished);
    WAIT(w, gone);
    CHECK_STR(bt_window_get_state(w), "sh: stopped");
    CHECK(strstr(bt_window_get_banner(w), "no debug information") != NULL);
    CHECK(has_cat(w));
    spin(50);
    CHECK(events_view_selected(bt_window_get_events(w)) == chosen);
    CHECK(gtk_root_get_focus(GTK_ROOT(w)) == focus);
    CHECK(shows(w, "Run") && !shows(w, "Stop"));

    /* Errors. A run that does not start leaves the trace in place. */
    Session *before = bt_window_get_session(w);
    start(w, (RunSpec){(char *)"./toy", NULL, (char *)dir, FALSE});
    WAIT(w, finished);
    CHECK(strstr(bt_window_get_banner(w), "toy: ") && strstr(bt_window_get_banner(w), "is not in a git work tree"));
    CHECK(bt_window_get_session(w) == before);
    start(w, (RunSpec){(char *)"./missing", NULL, toy, FALSE});
    WAIT(w, finished);
    CHECK_STR(bt_window_get_banner(w),
              "missing: cannot execute './missing': No such file or directory");
    /* A program that fails is not an error of ours. */
    start(w, (RunSpec){(char *)"cat", (char *)"/nonexistent", toy, FALSE});
    WAIT(w, finished);
    CHECK_STR(bt_window_get_state(w), "cat: exited with status 1");
    CHECK(strstr(bt_window_get_banner(w), "no debug information") != NULL);

    /* Opening a trace, then closing the window, end the program. */
    for (int i = 0; i < 2; i++) {
        start(w, (RunSpec){(char *)"sleep", (char *)"1000", toy, FALSE});
        wait_text(w, "sleep: running");
        WAIT(w, has_events);
        gone_pid = bt_window_get_session(w)->trace.ev[0]->pid;
        if (i == 0) {
            g_autofree char *path = g_build_filename(dir, "toy.jsonl", NULL);
            g_autoptr(GFile) f = g_file_new_for_path(path);
            bt_window_open(w, f);
            WAIT(w, loaded);
            CHECK(!bt_window_is_running(w));
        } else {
            close_window(w);
        }
        WAIT(w, gone);
    }
}

static GFile *test_file(const char *name)
{
    g_autofree char *path = g_build_filename(dir, name, NULL);
    return g_file_new_for_path(path);
}

static const char *wanted_status;

static gboolean status_reached(BtWindow *w)
{
    return g_str_equal(bt_window_get_status(w), wanted_status);
}

static void wait_status(BtWindow *w, const char *status)
{
    wanted_status = status;
    wait_for(w, status_reached, status);
}

static void test_diff(void)
{
    BtWindow *w = open_window(NULL);
    DiffView *v = bt_window_get_diff(w);
    gtk_widget_activate_action(GTK_WIDGET(w), "win.page", "s", "diff");
    spin(50);
    CHECK(shows(w, "No Traces to Compare"));
    g_autoptr(GFile) before = test_file("before.jsonl");
    g_autoptr(GFile) after = test_file("after.jsonl");
    g_autoptr(GFile) garbage = test_file("garbage.jsonl");
    diff_view_open(v, BT_DIFF_BEFORE, before);
    diff_view_open(v, BT_DIFF_AFTER, after);
    wait_status(w, "1 added, 0 removed");
    GtkSingleSelection *sel = diff_view_selection(v);
    gpointer item = gtk_single_selection_get_selected_item(sel);
    CHECK(item && bt_item_tag(item) && g_str_equal(bt_item_rec(item)->syscall, "connect"));
    wait_text(w, "sa.sin_family = AF_INET;");
    CHECK(shows(w, "Added") && shows(w, "Carol") && shows(w, "add telemetry"));
    GtkWidget *l = find_label(GTK_WIDGET(w), "Added");
    CHECK(l && gtk_widget_has_css_class(l, "success"));
    shoot(GTK_WIDGET(w), "diff");

    /* The other way round: a removal, which blame does not explain. */
    diff_view_open(v, BT_DIFF_AFTER, before);
    wait_status(w, "0 added, 0 removed");
    spin(50);
    CHECK(shows(w, "No Differences"));
    diff_view_open(v, BT_DIFF_BEFORE, after);
    wait_status(w, "0 added, 1 removed");
    spin(50);
    l = find_label(GTK_WIDGET(w), "Removed");
    CHECK(l && gtk_widget_has_css_class(l, "error"));
    CHECK(!find_label(gtk_paned_get_start_child(diff_view_paned(v)), "Carol"));

    /* Not a trace: an error, and the comparison stays. */
    diff_view_open(v, BT_DIFF_BEFORE, garbage);
    WAIT(w, banner_shown);
    CHECK(strstr(bt_window_get_banner(w), "garbage.jsonl, line 1") != NULL);
    CHECK_STR(bt_window_get_status(w), "0 added, 1 removed");
    close_window(w);

    /* "After" is the current trace until another is chosen. */
    w = open_window("after.jsonl");
    WAIT(w, loaded);
    v = bt_window_get_diff(w);
    diff_view_open(v, BT_DIFF_BEFORE, before);
    bt_window_show_page(w, "diff");
    wait_status(w, "1 added, 0 removed");
    bt_window_open(w, before);
    CHECK_STR(bt_window_get_page(w), "events");
    bt_window_show_page(w, "diff"); /* stays, once the trace is loaded */
    wait_status(w, "0 added, 0 removed");
    /* Closing while comparing must not crash. */
    diff_view_open(v, BT_DIFF_BEFORE, after);
    while (g_str_equal(bt_window_get_status(w), "0 added, 0 removed"))
        g_main_context_iteration(NULL, TRUE);
    close_window(w);
    spin(100);
}

static void test_banner(void)
{
    BtWindow *w = open_window("uring.jsonl");
    WAIT(w, loaded);
    CHECK_STR(bt_window_get_banner(w), "1 process uses io_uring: its I/O is not visible.");
    spin(300);
    shoot(GTK_WIDGET(w), "banner");
    /* The warnings of the Diff page are those of its traces. */
    g_autoptr(GFile) dirty = test_file("dirty.jsonl");
    diff_view_open(bt_window_get_diff(w), BT_DIFF_BEFORE, dirty);
    bt_window_show_page(w, "diff");
    wait_text(w, "uring.jsonl: 1 process uses io_uring");
    wait_text(w, "dirty.jsonl: The work tree differed from ");
    bt_window_show_page(w, "events");
    CHECK_STR(bt_window_get_banner(w), "1 process uses io_uring: its I/O is not visible.");
    /* Dismissed until there is something else to say. */
    g_signal_emit_by_name(find_type(GTK_WIDGET(w), ADW_TYPE_BANNER), "button-clicked");
    CHECK_STR(bt_window_get_banner(w), "");
    bt_window_open(w, dirty);
    WAIT(w, banner_shown);
    CHECK(g_str_has_prefix(bt_window_get_banner(w), "The work tree differed from "));
    close_window(w);
}

/* The lists of a session that grows keep their items and their order. */
static void test_sync(void)
{
    g_autoptr(GListStore) store = g_list_store_new(BT_TYPE_ITEM);
    Session *s = session_new("sync");
    char a, b, c;
    bt_items_sync(store, s, (gpointer[]){&a, &c}, (guint[]){1, 1}, 2);
    g_autoptr(GObject) first = g_list_model_get_item(G_LIST_MODEL(store), 0);
    bt_items_sync(store, s, (gpointer[]){&a, &b, &c}, (guint[]){1, 1, 5}, 3);
    CHECK(g_list_model_get_n_items(G_LIST_MODEL(store)) == 3);
    const gpointer want[] = {&a, &b, &c};
    for (guint i = 0; i < 3; i++) {
        g_autoptr(GObject) item = g_list_model_get_item(G_LIST_MODEL(store), i);
        CHECK((gpointer)bt_item_rec(item) == want[i]);
        CHECK(bt_item_count(item) == (i == 2 ? 5 : 1));
        CHECK(i != 0 || item == first);
    }
    session_unref(s);
}

static void test_errors(void)
{
    BtWindow *w = open_window("garbage.jsonl");
    WAIT(w, banner_shown);
    CHECK(strstr(bt_window_get_banner(w), "garbage.jsonl, line 1: invalid JSON") != NULL);
    CHECK(bt_window_get_session(w) == NULL);
    close_window(w);

    w = open_window("missing.jsonl");
    CHECK(strstr(bt_window_get_banner(w), "Cannot open missing.jsonl") != NULL);
    close_window(w);

    /* A bad file does not replace the trace being shown. */
    w = open_window("toy.jsonl");
    WAIT(w, loaded);
    Session *before = bt_window_get_session(w);
    g_autofree char *path = g_build_filename(dir, "garbage.jsonl", NULL);
    g_autoptr(GFile) f = g_file_new_for_path(path);
    bt_window_open(w, f);
    WAIT(w, banner_shown);
    CHECK(bt_window_get_session(w) == before);
    close_window(w);

    w = open_window("cut.jsonl");
    WAIT(w, loaded);
    CHECK_STR(bt_window_get_state(w), "cut.jsonl: interrupted");
    CHECK_STR(bt_window_get_banner(w), "");
    /* Closing while loading must not crash. */
    bt_window_open(w, f);
    close_window(w);
}

static void test_shortcuts(void)
{
    BtWindow *w = open_window("toy.jsonl");
    WAIT(w, loaded);
    static const char *const want[][2] = {
        {"win.open", "<Control>o"},
        {"win.run", "<Control>r"},
        {"win.find", "<Control>f"},
        {"window.close", "<Control>w"},
        {"win.shortcuts", "<Control>question"},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(want); i++) {
        g_auto(GStrv) accels = gtk_application_get_accels_for_action(app, want[i][0]);
        CHECK_STR(accels[0], want[i][1]);
    }
    gtk_widget_activate_action(GTK_WIDGET(w), "win.shortcuts", NULL);
    spin(400);
    shoot(GTK_WIDGET(w), "shortcuts");
    close_window(w);
}

static void on_activate(void)
{
    static const struct {
        const char *name;
        void (*fn)(void);
    } tests[] = {
        {"empty", test_empty},
        {"events", test_events},
        {"open", test_open},
        {"dialogs", test_dialog_errors},
        {"source", test_source},
        {"commits", test_commits},
        {"diff", test_diff},
        {"banner", test_banner},
        {"sync", test_sync},
        {"argv", test_argv},
        {"run", test_run},
        {"errors", test_errors},
        {"shortcuts", test_shortcuts},
    };
    g_application_hold(G_APPLICATION(app));
    const char *only = g_getenv("BT_ONLY");
    for (size_t i = 0; i < G_N_ELEMENTS(tests); i++) {
        if (only && !g_str_equal(only, tests[i].name))
            continue;
        int before = failures;
        tests[i].fn();
        g_printerr("gui: %-10s %s\n", tests[i].name, failures == before ? "ok" : "FAILED");
    }
    g_application_release(G_APPLICATION(app));
    g_application_quit(G_APPLICATION(app));
}

static void on_startup(GtkApplication *a)
{
    bt_shortcuts_install(a);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        g_printerr("usage: test_gui DIR\n");
        return 2;
    }
    dir = argv[1];
    app = GTK_APPLICATION(adw_application_new("io.github.aurumcarlos.Blametrace.Test", G_APPLICATION_NON_UNIQUE));
    g_signal_connect(app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
    int rc = g_application_run(G_APPLICATION(app), 1, argv);
    g_object_unref(app);
    return rc ? rc : failures ? 1 : 0;
}
