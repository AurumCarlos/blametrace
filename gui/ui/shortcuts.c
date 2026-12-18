/* Keyboard shortcuts: one table for the accelerators and for the window
 * that lists them. */
#include "window.h"

typedef struct {
    const char *section; /* starts a new section when not NULL */
    const char *title;
    const char *action;
    const char *accel;
} Shortcut;

static const Shortcut shortcuts[] = {
    {"Trace", "Open trace", "win.open", "<Ctrl>O"},
    {NULL, "Run program", "win.run", "<Ctrl>R"},
    {NULL, "Stop program", "win.stop", "<Ctrl>period"},
    {NULL, "Search and filter", "win.find", "<Ctrl>F"},
    {"View", "Events", "win.page::events", "<Alt>1"},
    {NULL, "Commits", "win.page::commits", "<Alt>2"},
    {NULL, "Diff", "win.page::diff", "<Alt>3"},
    {"Window", "Keyboard shortcuts", "win.shortcuts", "<Ctrl>question"},
    {NULL, "Close window", "window.close", "<Ctrl>W"},
};

void bt_shortcuts_install(GtkApplication *app)
{
    for (size_t i = 0; i < G_N_ELEMENTS(shortcuts); i++)
        gtk_application_set_accels_for_action(app, shortcuts[i].action,
                                              (const char *const[]){shortcuts[i].accel, NULL});
}

/* BT_OLD_SHORTCUTS builds the fallback with a recent libadwaita, to test it. */
#if ADW_CHECK_VERSION(1, 8, 0) && !defined(BT_OLD_SHORTCUTS)

void bt_shortcuts_show(GtkWindow *parent)
{
    AdwDialog *d = adw_shortcuts_dialog_new();
    AdwShortcutsSection *section = NULL;
    for (size_t i = 0; i < G_N_ELEMENTS(shortcuts); i++) {
        if (shortcuts[i].section) {
            if (section)
                adw_shortcuts_dialog_add(ADW_SHORTCUTS_DIALOG(d), section);
            section = adw_shortcuts_section_new(shortcuts[i].section);
        }
        adw_shortcuts_section_add(section, adw_shortcuts_item_new(shortcuts[i].title, shortcuts[i].accel));
    }
    adw_shortcuts_dialog_add(ADW_SHORTCUTS_DIALOG(d), section);
    adw_dialog_present(d, GTK_WIDGET(parent));
}

#else

/* GtkShortcutsWindow, deprecated since GTK 4.18, is meant to be made from a
 * GtkBuilder description. */
void bt_shortcuts_show(GtkWindow *parent)
{
    GString *xml = g_string_new("<interface><object class='GtkShortcutsWindow' id='w'>"
                                "<child><object class='GtkShortcutsSection'>"
                                "<property name='section-name'>shortcuts</property>");
    for (size_t i = 0; i < G_N_ELEMENTS(shortcuts); i++) {
        if (shortcuts[i].section)
            g_string_append_printf(xml,
                                   "%s<child><object class='GtkShortcutsGroup'>"
                                   "<property name='title'>%s</property>",
                                   i ? "</object></child>" : "", shortcuts[i].section);
        g_autofree char *accel = g_markup_escape_text(shortcuts[i].accel, -1);
        g_string_append_printf(xml,
                               "<child><object class='GtkShortcutsShortcut'>"
                               "<property name='title'>%s</property>"
                               "<property name='accelerator'>%s</property></object></child>",
                               shortcuts[i].title, accel);
    }
    g_string_append(xml, "</object></child></object></child></object></interface>");
    g_autoptr(GtkBuilder) b = gtk_builder_new_from_string(xml->str, (gssize)xml->len);
    g_string_free(xml, TRUE);
    GtkWindow *w = GTK_WINDOW(gtk_builder_get_object(b, "w"));
    gtk_window_set_transient_for(w, parent);
    gtk_window_set_modal(w, TRUE);
    gtk_window_present(w);
}

#endif
