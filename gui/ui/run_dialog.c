#include "run_dialog.h"

#include "widgets.h"

typedef struct {
    GtkWidget *window;
    GtkWidget *program, *arguments, *repo, *no_seccomp;
    GtkWidget *error;
    RunDialogFunc run;
    gpointer data;
} RunDialog;

static void on_run(RunDialog *d)
{
    RunSpec s = {
        (char *)gtk_editable_get_text(GTK_EDITABLE(d->program)),
        (char *)gtk_editable_get_text(GTK_EDITABLE(d->arguments)),
        (char *)gtk_editable_get_text(GTK_EDITABLE(d->repo)),
        adw_switch_row_get_active(ADW_SWITCH_ROW(d->no_seccomp)),
    };
    g_autoptr(GError) error = NULL;
    if (d->run(&s, &error, d->data)) {
        gtk_window_close(GTK_WINDOW(d->window));
        return;
    }
    ui_set_text(d->error, error->message);
    gtk_widget_set_visible(d->error, TRUE);
}

/* ---- choosing a file or a folder -------------------------------------- */

static void set_path(GtkEditable *row, GFile *file)
{
    g_autofree char *path = file ? g_file_get_path(file) : NULL;
    if (path && g_utf8_validate(path, -1, NULL))
        gtk_editable_set_text(row, path);
}

static void on_program_chosen(GObject *source, GAsyncResult *res, gpointer data)
{
    g_autoptr(GtkEditable) row = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), res, &error);
    set_path(row, f);
    ui_dialog_failed(GTK_WIDGET(row), error);
}

static void on_repo_chosen(GObject *source, GAsyncResult *res, gpointer data)
{
    g_autoptr(GtkEditable) row = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) f = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), res, &error);
    set_path(row, f);
    ui_dialog_failed(GTK_WIDGET(row), error);
}

static void on_choose_program(RunDialog *d)
{
    g_autoptr(GtkFileDialog) f = gtk_file_dialog_new();
    gtk_file_dialog_set_title(f, "Choose Program");
    gtk_file_dialog_open(f, GTK_WINDOW(d->window), NULL, on_program_chosen, g_object_ref(d->program));
}

static void on_choose_repo(RunDialog *d)
{
    g_autoptr(GtkFileDialog) f = gtk_file_dialog_new();
    gtk_file_dialog_set_title(f, "Choose Repository");
    gtk_file_dialog_select_folder(f, GTK_WINDOW(d->window), NULL, on_repo_chosen, g_object_ref(d->repo));
}

/* ---- dialog ----------------------------------------------------------- */

static GtkWidget *add_entry(RunDialog *d, GtkWidget *group, const char *title, const char *text,
                            const char *tooltip, GCallback choose)
{
    GtkWidget *row = adw_entry_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_entry_row_set_activates_default(ADW_ENTRY_ROW(row), TRUE);
    gtk_editable_set_text(GTK_EDITABLE(row), text ? text : "");
    if (choose) {
        GtkWidget *b = gtk_button_new_from_icon_name("document-open-symbolic");
        gtk_widget_set_tooltip_text(b, tooltip);
        gtk_widget_add_css_class(b, "flat");
        gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
        g_signal_connect_swapped(b, "clicked", choose, d);
        adw_entry_row_add_suffix(ADW_ENTRY_ROW(row), b);
    }
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
    return row;
}

static GtkWidget *build_header(RunDialog *d)
{
    GtkWidget *bar = adw_header_bar_new();
    adw_header_bar_set_show_start_title_buttons(ADW_HEADER_BAR(bar), FALSE);
    adw_header_bar_set_show_end_title_buttons(ADW_HEADER_BAR(bar), FALSE);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(cancel), "window.close");
    adw_header_bar_pack_start(ADW_HEADER_BAR(bar), cancel);
    GtkWidget *run = gtk_button_new_with_label("Run");
    gtk_widget_add_css_class(run, "suggested-action");
    g_signal_connect_swapped(run, "clicked", G_CALLBACK(on_run), d);
    adw_header_bar_pack_end(ADW_HEADER_BAR(bar), run);
    gtk_window_set_default_widget(GTK_WINDOW(d->window), run);
    return bar;
}

static GtkWidget *build_form(RunDialog *d, const RunSpec *last)
{
    GtkWidget *group = adw_preferences_group_new();
    adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(group),
                                          "The program starts in the repository directory.");
    d->program = add_entry(d, group, "Program", last->program, "Choose Program", G_CALLBACK(on_choose_program));
    d->arguments = add_entry(d, group, "Arguments", last->arguments, NULL, NULL);
    d->repo = add_entry(d, group, "Repository", last->repo, "Choose Repository", G_CALLBACK(on_choose_repo));
    d->no_seccomp = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(d->no_seccomp), "Stop on Every System Call");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(d->no_seccomp),
                                "Slower, but does not set no_new_privs (--no-seccomp)");
    adw_switch_row_set_active(ADW_SWITCH_ROW(d->no_seccomp), last->no_seccomp);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), d->no_seccomp);

    d->error = ui_label(NULL, "error");
    gtk_label_set_wrap(GTK_LABEL(d->error), TRUE);
    gtk_widget_set_visible(d->error, FALSE);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 18);
    gtk_widget_set_margin_start(box, 18);
    gtk_widget_set_margin_end(box, 18);
    gtk_box_append(GTK_BOX(box), group);
    gtk_box_append(GTK_BOX(box), d->error);
    return box;
}

GtkWindow *run_dialog_show(GtkWindow *parent, const RunSpec *last, RunDialogFunc run, gpointer data)
{
    RunDialog *d = g_new0(RunDialog, 1);
    d->run = run;
    d->data = data;
    d->window = adw_window_new();
    g_object_set_data_full(G_OBJECT(d->window), "run-dialog", d, g_free);
    GtkWindow *w = GTK_WINDOW(d->window);
    gtk_window_set_title(w, "Run Program");
    gtk_window_set_default_size(w, 560, -1);
    gtk_window_set_modal(w, TRUE);
    gtk_window_set_transient_for(w, parent);
    gtk_window_set_destroy_with_parent(w, TRUE);
    gtk_window_set_application(w, gtk_window_get_application(parent));

    GtkWidget *view = adw_toolbar_view_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), build_header(d));
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), build_form(d, last));
    GtkWidget *toasts = adw_toast_overlay_new();
    adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(toasts), view);
    adw_window_set_content(ADW_WINDOW(w), toasts);
    ui_close_on_escape(d->window);
    gtk_window_present(w);
    gtk_widget_grab_focus(d->program);
    return w;
}
