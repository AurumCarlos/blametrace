/* blametrace-gui [TRACE.jsonl...] */
#include <glib-unix.h>

#include "window.h"

/* As if the windows were closed, which also ends a program being run. */
static gboolean on_signal(gpointer app)
{
    GList *windows = g_list_copy(gtk_application_get_windows(app));
    for (GList *l = windows; l; l = l->next)
        gtk_window_destroy(l->data);
    g_list_free(windows);
    return G_SOURCE_CONTINUE;
}

static void on_startup(GtkApplication *app)
{
    bt_shortcuts_install(app);
    g_unix_signal_add(SIGINT, on_signal, app);
    g_unix_signal_add(SIGTERM, on_signal, app);
}

static void on_activate(GtkApplication *app)
{
    gtk_window_present(GTK_WINDOW(bt_window_new(app)));
}

static void on_open(GtkApplication *app, GFile **files, int n, const char *hint)
{
    (void)hint;
    for (int i = 0; i < n; i++) {
        BtWindow *w = bt_window_new(app);
        gtk_window_present(GTK_WINDOW(w));
        bt_window_open(w, files[i]);
    }
}

int main(int argc, char **argv)
{
    g_autoptr(AdwApplication) app = adw_application_new(
        "io.github.aurumcarlos.Blametrace", G_APPLICATION_HANDLES_OPEN | G_APPLICATION_NON_UNIQUE);
    g_application_set_option_context_parameter_string(G_APPLICATION(app), "[TRACE.jsonl...]");
    g_application_set_option_context_summary(G_APPLICATION(app),
                                             "Shows what a program did, and the commit behind each action.");
    g_signal_connect(app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(app, "open", G_CALLBACK(on_open), NULL);
    return g_application_run(G_APPLICATION(app), argc, argv);
}
