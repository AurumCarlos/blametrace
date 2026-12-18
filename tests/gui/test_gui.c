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
    /* The first event with a blame is selected. */
    CHECK_STR(events_view_selected(v)->target, "toy.conf");
    CHECK(shows(w, "load config file"));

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
