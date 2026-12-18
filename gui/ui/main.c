/* blametrace-gui [TRACE.jsonl...] */
#include "window.h"

static void on_startup(GtkApplication *app)
{
    bt_shortcuts_install(app);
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
