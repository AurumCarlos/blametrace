#include "window.h"

#include "banner.h"
#include "run_dialog.h"

/* The commits are refreshed at most this often while a program runs. */
#define COMMITS_DELAY_MS 200

struct _BtWindow {
    AdwApplicationWindow parent_instance;
    GtkWidget *toasts;         /* NULL once the window is closed */
    GtkWidget *banner;
    GtkWidget *pages;          /* AdwViewStack */
    GtkWidget *switcher;
    GtkWidget *search_button, *run_button, *stop_button;
    GtkWidget *status, *state; /* both ends of the status bar */
    EventsView *events;
    CommitsView *commits;
    DiffView *diff;
    Session *session;          /* shown */
    GCancellable *loading;     /* of the file being read */
    Runner *runner;            /* NULL if no program is running */
    RunSpec last_run;          /* fills the dialog */
    guint commits_timer;
    char *error;               /* shown in the banner, before warnings */
    char *dismissed;           /* banner text the user closed */
};

G_DEFINE_FINAL_TYPE(BtWindow, bt_window, ADW_TYPE_APPLICATION_WINDOW)

/* ---- banner and status bar -------------------------------------------- */

static gboolean on_page_named(BtWindow *w, const char *name)
{
    return g_strcmp0(adw_view_stack_get_visible_child_name(ADW_VIEW_STACK(w->pages)), name) == 0;
}

static void update_banner(BtWindow *w)
{
    g_autofree char *warning = NULL;
    if (on_page_named(w, "diff"))
        warning = diff_view_warnings(w->diff);
    else if (w->session)
        warning = bt_banner_text(&w->session->trace);
    const char *text = w->error ? w->error : warning;
    g_autofree char *valid = text ? g_utf8_make_valid(text, -1) : NULL;
    gboolean show = valid && g_strcmp0(valid, w->dismissed) != 0;
    if (show)
        adw_banner_set_title(ADW_BANNER(w->banner), valid);
    adw_banner_set_revealed(ADW_BANNER(w->banner), show);
}

static void on_dismiss(BtWindow *w)
{
    g_free(w->dismissed);
    w->dismissed = g_strdup(adw_banner_get_title(ADW_BANNER(w->banner)));
    g_clear_pointer(&w->error, g_free);
    update_banner(w);
}

static void show_error(BtWindow *w, const char *message)
{
    g_free(w->error);
    w->error = g_strdup(message);
    g_clear_pointer(&w->dismissed, g_free);
    update_banner(w);
}

static char *describe_state(const Session *s)
{
    if (s->loading)
        return g_strdup_printf("%s: %s", s->name, s->live ? "running" : "loading");
    if (s->stopped)
        return g_strdup_printf("%s: stopped", s->name);
    if (s->trace.has_exit)
        return g_strdup_printf("%s: exited with status %d", s->name, s->trace.exit_status);
    return g_strdup_printf("%s: interrupted", s->name);
}

static void update_status(gpointer data)
{
    BtWindow *w = data;
    g_autofree char *left = NULL;
    if (on_page_named(w, "diff"))
        left = diff_view_status(w->diff);
    else if (on_page_named(w, "commits"))
        left = commits_view_status(w->commits);
    else
        left = events_view_status(w->events);
    g_autofree char *right = NULL;
    /* blametrace looks at the repository before it starts the program. */
    if (w->runner && runner_session(w->runner) != w->session)
        right = g_strdup_printf("%s: starting", runner_session(w->runner)->name);
    else if (w->session)
        right = describe_state(w->session);
    ui_set_text(w->status, left);
    ui_set_text(w->state, right);
}

/* ---- traces ----------------------------------------------------------- */

static void set_runner(BtWindow *w, Runner *r)
{
    runner_free(w->runner);
    w->runner = r;
    gtk_widget_set_visible(w->run_button, !r);
    gtk_widget_set_visible(w->stop_button, r != NULL);
    gtk_widget_action_set_enabled(GTK_WIDGET(w), "win.run", !r);
    gtk_widget_action_set_enabled(GTK_WIDGET(w), "win.stop", r != NULL);
}

static void cancel_loading(BtWindow *w)
{
    if (w->loading)
        g_cancellable_cancel(w->loading);
    g_clear_object(&w->loading);
}

/* Replace the session being shown: what was feeding it ends. */
static void install(BtWindow *w, Session *s)
{
    if (s->live)
        cancel_loading(w);
    else if (w->runner)
        set_runner(w, NULL);
    session_ref(s);
    session_unref(w->session);
    w->session = s;
    g_clear_pointer(&w->error, g_free);
    g_clear_pointer(&w->dismissed, g_free);
    g_autofree char *name = g_utf8_make_valid(s->name, -1);
    g_autofree char *title = g_strdup_printf("%s - Blametrace", name);
    gtk_window_set_title(GTK_WINDOW(w), title);
    events_view_set_session(w->events, s);
    commits_view_set_session(w->commits, s);
}

static gboolean on_commits_timer(gpointer data)
{
    BtWindow *w = data;
    w->commits_timer = 0;
    commits_view_update(w->commits, FALSE);
    return G_SOURCE_REMOVE;
}

/* A trace is complete, and its first event selected: the arrow keys go to
 * the list. The end of a program does not interrupt a search being typed. */
static void focus_events(BtWindow *w, const Session *s)
{
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(w));
    GtkWidget *search = GTK_WIDGET(events_view_search_bar(w->events));
    gboolean searching = s->live && focus && gtk_widget_is_ancestor(focus, search);
    if (on_page_named(w, "events") && !searching)
        events_view_focus(w->events);
}

static void session_changed(BtWindow *w, Session *s, gboolean done, const char *error)
{
    const bt_trace *t = &s->trace;
    /* The current trace stays until the new one proves to be a trace. */
    if (w->session != s && (t->meta || t->n))
        install(w, s);
    if (w->session == s) {
        if (events_view_update(w->events, done))
            focus_events(w, s);
        if (done) {
            g_clear_handle_id(&w->commits_timer, g_source_remove);
            commits_view_update(w->commits, TRUE);
            diff_view_set_current(w->diff, s);
        } else if (!w->commits_timer) {
            w->commits_timer = g_timeout_add(COMMITS_DELAY_MS, on_commits_timer, w);
        }
    }
    if (error)
        show_error(w, error);
    update_banner(w);
    update_status(w);
}

static void on_loaded(Session *s, gboolean done, const GError *error, gpointer data)
{
    BtWindow *w = data;
    g_autofree char *message = NULL;
    if (error)
        message = g_strdup_printf("Cannot read %s: %s", s->name, error->message);
    else if (done && s->trace.error)
        message = g_strdup_printf("%s, %s", s->name, s->trace.error);
    if (done)
        g_clear_object(&w->loading);
    session_changed(w, s, done, message);
}

static void on_run_changed(Runner *r, gboolean done, const char *error, gpointer data)
{
    BtWindow *w = data;
    g_autofree char *message = error ? g_strdup_printf("%s: %s", runner_session(r)->name, error) : NULL;
    session_changed(w, runner_session(r), done, message);
    if (done) {
        set_runner(w, NULL);
        update_status(w);
    }
}

gboolean bt_window_run(BtWindow *w, const RunSpec *s, GError **error)
{
    Runner *r = runner_start(s, on_run_changed, w, error);
    if (!r)
        return FALSE;
    run_spec_copy(&w->last_run, s);
    set_runner(w, r);
    update_status(w);
    return TRUE;
}

void bt_window_open(BtWindow *w, GFile *file)
{
    g_autofree char *name = g_file_get_basename(file);
    g_autoptr(GError) error = NULL;
    g_autoptr(GFileInputStream) in = g_file_read(file, NULL, &error);
    if (!in) {
        g_autofree char *message = g_strdup_printf("Cannot open %s: %s", name, error->message);
        show_error(w, message);
        return;
    }
    cancel_loading(w);
    bt_window_show_page(w, "events");
    w->loading = g_cancellable_new();
    Session *s = session_new(name);
    session_load(s, G_INPUT_STREAM(in), w->loading, on_loaded, w);
    session_unref(s);
}

/* ---- actions ---------------------------------------------------------- */

static void on_file_chosen(GObject *source, GAsyncResult *res, gpointer data)
{
    g_autoptr(BtWindow) w = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), res, &error);
    if (!w->toasts)
        return;
    if (file)
        bt_window_open(w, file);
    else
        ui_dialog_failed(w->pages, error);
}

static gboolean on_drop(GtkDropTarget *target, const GValue *value, double x, double y, gpointer data)
{
    (void)target;
    (void)x;
    (void)y;
    bt_window_open(data, g_value_get_object(value));
    return TRUE;
}

static void action_open(GtkWidget *widget, const char *name, GVariant *arg)
{
    (void)name;
    (void)arg;
    g_autoptr(GtkFileDialog) d = ui_trace_dialog("Open Trace");
    gtk_file_dialog_open(d, GTK_WINDOW(widget), NULL, on_file_chosen, g_object_ref(widget));
}

static gboolean on_run_dialog(const RunSpec *s, GError **error, gpointer data)
{
    return bt_window_run(data, s, error);
}

static void action_run(GtkWidget *widget, const char *name, GVariant *arg)
{
    (void)name;
    (void)arg;
    BtWindow *w = BT_WINDOW(widget);
    run_dialog_show(GTK_WINDOW(w), &w->last_run, on_run_dialog, w);
}

static void action_stop(GtkWidget *widget, const char *name, GVariant *arg)
{
    (void)name;
    (void)arg;
    BtWindow *w = BT_WINDOW(widget);
    if (w->runner)
        runner_stop(w->runner);
}

static void action_find(GtkWidget *widget, const char *name, GVariant *arg)
{
    (void)name;
    (void)arg;
    BtWindow *w = BT_WINDOW(widget);
    if (!w->session)
        return;
    bt_window_show_page(w, "events");
    events_view_search(w->events, TRUE);
}

static void action_page(GtkWidget *widget, const char *name, GVariant *arg)
{
    (void)name;
    BtWindow *w = BT_WINDOW(widget);
    bt_window_show_page(w, g_variant_get_string(arg, NULL));
    if (on_page_named(w, "commits"))
        commits_view_focus(w->commits);
    else if (on_page_named(w, "diff"))
        diff_view_focus(w->diff);
    else
        events_view_focus(w->events);
}

static void action_shortcuts(GtkWidget *widget, const char *name, GVariant *arg)
{
    (void)name;
    (void)arg;
    bt_shortcuts_show(GTK_WINDOW(widget));
}

static void action_about(GtkWidget *widget, const char *name, GVariant *arg)
{
    (void)name;
    (void)arg;
    adw_show_about_window(GTK_WINDOW(widget), "application-name", "Blametrace", "developer-name",
                          "Charles Roussel", "license-type", GTK_LICENSE_MIT_X11, "website",
                          "https://github.com/AurumCarlos/blametrace", NULL);
}

/* ---- window ----------------------------------------------------------- */

static void on_page(BtWindow *w)
{
    gtk_widget_set_sensitive(w->search_button, on_page_named(w, "events"));
    update_banner(w);
    update_status(w);
}

static GtkWidget *build_header(BtWindow *w)
{
    GtkWidget *bar = adw_header_bar_new();
    GtkWidget *open = gtk_button_new_with_label("Open");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(open), "win.open");
    gtk_widget_set_tooltip_text(open, "Open Trace");
    adw_header_bar_pack_start(ADW_HEADER_BAR(bar), open);
    w->run_button = gtk_button_new_with_label("Run");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(w->run_button), "win.run");
    gtk_widget_set_tooltip_text(w->run_button, "Run Program");
    adw_header_bar_pack_start(ADW_HEADER_BAR(bar), w->run_button);
    w->stop_button = gtk_button_new_with_label("Stop");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(w->stop_button), "win.stop");
    gtk_widget_set_tooltip_text(w->stop_button, "Stop Program");
    adw_header_bar_pack_start(ADW_HEADER_BAR(bar), w->stop_button);

    g_autoptr(GMenu) menu = g_menu_new();
    g_menu_append(menu, "_Keyboard Shortcuts", "win.shortcuts");
    g_menu_append(menu, "_About Blametrace", "win.about");
    GtkWidget *menu_button = gtk_menu_button_new();
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(menu_button), "open-menu-symbolic");
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu_button), G_MENU_MODEL(menu));
    gtk_menu_button_set_primary(GTK_MENU_BUTTON(menu_button), TRUE);
    gtk_widget_set_tooltip_text(menu_button, "Main Menu");
    adw_header_bar_pack_end(ADW_HEADER_BAR(bar), menu_button);

    w->search_button = gtk_toggle_button_new();
    gtk_button_set_icon_name(GTK_BUTTON(w->search_button), "system-search-symbolic");
    gtk_widget_set_tooltip_text(w->search_button, "Search and Filter");
    g_object_bind_property(events_view_search_bar(w->events), "search-mode-enabled", w->search_button, "active",
                           G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);
    adw_header_bar_pack_end(ADW_HEADER_BAR(bar), w->search_button);

    GtkWidget *switcher = w->switcher = adw_view_switcher_new();
    adw_view_switcher_set_stack(ADW_VIEW_SWITCHER(switcher), ADW_VIEW_STACK(w->pages));
    adw_view_switcher_set_policy(ADW_VIEW_SWITCHER(switcher), ADW_VIEW_SWITCHER_POLICY_WIDE);
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(bar), switcher);
    return bar;
}

static GtkWidget *build_status_bar(BtWindow *w)
{
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_add_css_class(bar, "toolbar");
    w->status = ui_label("", "numeric");
    w->state = ui_label("", "dim-label");
    gtk_label_set_ellipsize(GTK_LABEL(w->state), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_xalign(GTK_LABEL(w->state), 1);
    gtk_widget_set_hexpand(w->state, TRUE);
    gtk_widget_set_margin_start(w->status, 6);
    gtk_widget_set_margin_end(w->state, 6);
    gtk_box_append(GTK_BOX(bar), w->status);
    gtk_box_append(GTK_BOX(bar), w->state);
    return bar;
}

static void set_paned(AdwBreakpoint *bp, GtkPaned *paned, GtkOrientation orientation, int position)
{
    GValue v = G_VALUE_INIT;
    g_value_init(&v, GTK_TYPE_ORIENTATION);
    g_value_set_enum(&v, orientation);
    adw_breakpoint_add_setter(bp, G_OBJECT(paned), "orientation", &v);
    g_value_unset(&v);
    g_value_init(&v, G_TYPE_INT);
    g_value_set_int(&v, position);
    adw_breakpoint_add_setter(bp, G_OBJECT(paned), "position", &v);
    g_value_unset(&v);
}

/* From a behaviour to its first event. */
static void on_behaviour(const bt_rec *r, gpointer data)
{
    BtWindow *w = data;
    bt_window_show_page(w, "events");
    events_view_select(w->events, r);
}

/* Only the last breakpoint that matches applies: each has everything. */
static void add_breakpoint(BtWindow *w, const char *condition, gboolean narrow_header)
{
    AdwBreakpoint *bp = adw_breakpoint_new(adw_breakpoint_condition_parse(condition));
    set_paned(bp, events_view_paned(w->events), GTK_ORIENTATION_VERTICAL, 300);
    set_paned(bp, commits_view_paned(w->commits), GTK_ORIENTATION_VERTICAL, 240);
    set_paned(bp, diff_view_paned(w->diff), GTK_ORIENTATION_VERTICAL, 240);
    if (narrow_header) {
        GValue v = G_VALUE_INIT;
        g_value_init(&v, ADW_TYPE_VIEW_SWITCHER_POLICY);
        g_value_set_enum(&v, ADW_VIEW_SWITCHER_POLICY_NARROW);
        adw_breakpoint_add_setter(bp, G_OBJECT(w->switcher), "policy", &v);
        g_value_unset(&v);
    }
    adw_application_window_add_breakpoint(ADW_APPLICATION_WINDOW(w), bp);
}

static void on_diff_changed(const char *error, gpointer data)
{
    BtWindow *w = data;
    if (!w->diff)
        return; /* being built */
    if (error)
        show_error(w, error);
    update_banner(w);
    update_status(w);
}

static void bt_window_init(BtWindow *w)
{
    gtk_window_set_default_size(GTK_WINDOW(w), 1360, 820);
    gtk_widget_set_size_request(GTK_WIDGET(w), 560, 480);
    gtk_window_set_title(GTK_WINDOW(w), "Blametrace");

    w->status = NULL;
    w->pages = adw_view_stack_new();
    GtkWidget *status_bar = build_status_bar(w);
    w->events = events_view_new(update_status, w);
    adw_view_stack_add_titled_with_icon(ADW_VIEW_STACK(w->pages), events_view_widget(w->events), "events",
                                        "Events", "view-list-symbolic");
    w->commits = commits_view_new(on_behaviour, w);
    adw_view_stack_add_titled_with_icon(ADW_VIEW_STACK(w->pages), commits_view_widget(w->commits), "commits",
                                        "Commits", "document-open-recent-symbolic");
    w->diff = diff_view_new(on_diff_changed, w);
    adw_view_stack_add_titled_with_icon(ADW_VIEW_STACK(w->pages), diff_view_widget(w->diff), "diff", "Diff",
                                        "view-dual-symbolic");

    w->banner = adw_banner_new("");
    adw_banner_set_use_markup(ADW_BANNER(w->banner), FALSE);
    adw_banner_set_button_label(ADW_BANNER(w->banner), "Dismiss");
    g_signal_connect_swapped(w->banner, "button-clicked", G_CALLBACK(on_dismiss), w);

    GtkWidget *view = adw_toolbar_view_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), build_header(w));
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), w->banner);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), w->pages);
    adw_toolbar_view_add_bottom_bar(ADW_TOOLBAR_VIEW(view), status_bar);
    adw_toolbar_view_set_top_bar_style(ADW_TOOLBAR_VIEW(view), ADW_TOOLBAR_RAISED_BORDER);
    adw_toolbar_view_set_bottom_bar_style(ADW_TOOLBAR_VIEW(view), ADW_TOOLBAR_RAISED_BORDER);
    w->toasts = adw_toast_overlay_new();
    adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(w->toasts), view);
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(w), w->toasts);

    GtkDropTarget *drop = gtk_drop_target_new(G_TYPE_FILE, GDK_ACTION_COPY);
    g_signal_connect(drop, "drop", G_CALLBACK(on_drop), w);
    gtk_widget_add_controller(GTK_WIDGET(w), GTK_EVENT_CONTROLLER(drop));

    /* Narrow window: the detail goes below the list. All the columns next to
     * the narrowest detail need about 1080 px. */
    add_breakpoint(w, "max-width: 1080px", FALSE);
    add_breakpoint(w, "max-width: 720px", TRUE);

    g_signal_connect_swapped(w->pages, "notify::visible-child", G_CALLBACK(on_page), w);
    w->last_run.repo = g_get_current_dir();
    set_runner(w, NULL);
    update_status(w);
}

static void bt_window_dispose(GObject *o)
{
    BtWindow *w = BT_WINDOW(o);
    w->toasts = NULL;
    cancel_loading(w);
    g_clear_handle_id(&w->commits_timer, g_source_remove);
    g_clear_pointer(&w->runner, runner_free);
    run_spec_clear(&w->last_run);
    g_clear_pointer(&w->session, session_unref);
    g_clear_pointer(&w->error, g_free);
    g_clear_pointer(&w->dismissed, g_free);
    G_OBJECT_CLASS(bt_window_parent_class)->dispose(o);
}

static const char style[] =
#include "style.inc"
    ;

static void install_style(void)
{
    g_autoptr(GtkCssProvider) css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, style, -1);
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

static void bt_window_class_init(BtWindowClass *klass)
{
    install_style();
    G_OBJECT_CLASS(klass)->dispose = bt_window_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_install_action(wc, "win.open", NULL, action_open);
    gtk_widget_class_install_action(wc, "win.run", NULL, action_run);
    gtk_widget_class_install_action(wc, "win.stop", NULL, action_stop);
    gtk_widget_class_install_action(wc, "win.find", NULL, action_find);
    gtk_widget_class_install_action(wc, "win.page", "s", action_page);
    gtk_widget_class_install_action(wc, "win.shortcuts", NULL, action_shortcuts);
    gtk_widget_class_install_action(wc, "win.about", NULL, action_about);
}

BtWindow *bt_window_new(GtkApplication *app)
{
    return g_object_new(BT_TYPE_WINDOW, "application", app, NULL);
}

void bt_window_show_page(BtWindow *w, const char *name)
{
    adw_view_stack_set_visible_child_name(ADW_VIEW_STACK(w->pages), name);
}

Session *bt_window_get_session(BtWindow *w)
{
    return w->session;
}

EventsView *bt_window_get_events(BtWindow *w)
{
    return w->events;
}

const char *bt_window_get_banner(BtWindow *w)
{
    return adw_banner_get_revealed(ADW_BANNER(w->banner)) ? adw_banner_get_title(ADW_BANNER(w->banner)) : "";
}

const char *bt_window_get_status(BtWindow *w)
{
    return gtk_label_get_text(GTK_LABEL(w->status));
}

const char *bt_window_get_state(BtWindow *w)
{
    return gtk_label_get_text(GTK_LABEL(w->state));
}

CommitsView *bt_window_get_commits(BtWindow *w)
{
    return w->commits;
}

const char *bt_window_get_page(BtWindow *w)
{
    return adw_view_stack_get_visible_child_name(ADW_VIEW_STACK(w->pages));
}

gboolean bt_window_is_running(BtWindow *w)
{
    return w->runner != NULL;
}

DiffView *bt_window_get_diff(BtWindow *w)
{
    return w->diff;
}
