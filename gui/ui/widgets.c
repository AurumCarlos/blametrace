#include "widgets.h"

#include "session.h"

void ui_set_text(GtkWidget *label, const char *text)
{
    if (!text)
        text = "";
    if (g_utf8_validate(text, -1, NULL)) {
        gtk_label_set_text(GTK_LABEL(label), text);
    } else {
        g_autofree char *valid = g_utf8_make_valid(text, -1);
        gtk_label_set_text(GTK_LABEL(label), valid);
    }
}

void ui_set_class(GtkWidget *w, const char *css_class, gboolean on)
{
    if (on)
        gtk_widget_add_css_class(w, css_class);
    else
        gtk_widget_remove_css_class(w, css_class);
}

GtkWidget *ui_label(const char *text, const char *css_class)
{
    GtkWidget *l = gtk_label_new(NULL);
    ui_set_text(l, text);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    if (css_class)
        gtk_widget_add_css_class(l, css_class);
    return l;
}

GtkWidget *ui_value(const char *text)
{
    GtkWidget *l = ui_label(text, "monospace");
    gtk_label_set_selectable(GTK_LABEL(l), TRUE);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    /* A hyphen added where a path or a hash is cut would look part of it. */
    PangoAttrList *attrs = pango_attr_list_new();
    pango_attr_list_insert(attrs, pango_attr_insert_hyphens_new(FALSE));
    gtk_label_set_attributes(GTK_LABEL(l), attrs);
    pango_attr_list_unref(attrs);
    gtk_widget_set_hexpand(l, TRUE);
    return l;
}

static void free_text(gpointer data, GClosure *closure)
{
    (void)closure;
    g_free(data);
}

static void on_copy(GtkButton *button, gpointer data)
{
    gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(button)), data);
}

GtkWidget *ui_copy_button(const char *text, const char *tooltip)
{
    GtkWidget *b = gtk_button_new_from_icon_name("edit-copy-symbolic");
    gtk_widget_set_tooltip_text(b, tooltip);
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    g_signal_connect_data(b, "clicked", G_CALLBACK(on_copy), g_strdup(text), free_text, 0);
    return b;
}

static void on_setup(GtkSignalListItemFactory *factory, GObject *object, gpointer data)
{
    (void)factory;
    const UiColumn *col = data;
    GtkWidget *l = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(l), col->xalign);
    gtk_label_set_ellipsize(GTK_LABEL(l), col->ellipsize);
    gtk_label_set_single_line_mode(GTK_LABEL(l), TRUE);
    if (col->min_chars)
        gtk_label_set_width_chars(GTK_LABEL(l), col->min_chars);
    if (col->monospace)
        gtk_widget_add_css_class(l, "monospace");
    if (col->xalign > 0)
        gtk_widget_add_css_class(l, "numeric");
    gtk_list_item_set_child(GTK_LIST_ITEM(object), l);
}

static void on_bind(GtkSignalListItemFactory *factory, GObject *object, gpointer data)
{
    (void)factory;
    const UiColumn *col = data;
    GtkListItem *li = GTK_LIST_ITEM(object);
    col->bind(gtk_list_item_get_child(li), gtk_list_item_get_item(li));
}

GtkColumnViewColumn *ui_add_column(GtkColumnView *view, const UiColumn *col)
{
    GtkListItemFactory *f = gtk_signal_list_item_factory_new();
    g_signal_connect(f, "setup", G_CALLBACK(on_setup), (gpointer)col);
    g_signal_connect(f, "bind", G_CALLBACK(on_bind), (gpointer)col);
    GtkColumnViewColumn *c = gtk_column_view_column_new(col->title, f);
    gtk_column_view_column_set_resizable(c, TRUE);
    gtk_column_view_column_set_expand(c, col->expand);
    if (col->width > 0)
        gtk_column_view_column_set_fixed_width(c, col->width);
    if (col->compare) {
        g_autoptr(GtkSorter) s = GTK_SORTER(gtk_custom_sorter_new(col->compare, NULL, NULL));
        gtk_column_view_column_set_sorter(c, s);
    }
    gtk_column_view_append_column(view, c);
    g_object_unref(c); /* the view has its own reference */
    return c;
}

void ui_bind_call(GtkWidget *l, gpointer item)
{
    ui_set_text(l, bt_item_rec(item)->call);
    gtk_widget_set_tooltip_text(l, gtk_label_get_text(GTK_LABEL(l)));
}

void ui_bind_location(GtkWidget *l, gpointer item)
{
    const bt_rec *r = bt_item_rec(item);
    g_autofree char *s = r->file ? g_strdup_printf("%s:%d", r->file, r->line) : NULL;
    ui_set_text(l, s);
}

/* Not the value: it may differ between the events of one behaviour. */
void ui_bind_outcome(GtkWidget *l, gpointer item)
{
    const bt_rec *r = bt_item_rec(item);
    ui_set_text(l, r->outcome == BT_OUTCOME_OK ? "ok" : r->result);
    ui_set_class(l, "error", r->outcome == BT_OUTCOME_ERROR);
}

GtkWidget *ui_status_page(const char *title, const char *description, GtkWidget *child)
{
    GtkWidget *p = adw_status_page_new();
    adw_status_page_set_title(ADW_STATUS_PAGE(p), title);
    adw_status_page_set_description(ADW_STATUS_PAGE(p), description);
    adw_status_page_set_child(ADW_STATUS_PAGE(p), child);
    gtk_widget_add_css_class(p, "compact");
    gtk_widget_set_vexpand(p, TRUE);
    return p;
}

void ui_tab_leaves(GtkWidget *view)
{
#if GTK_CHECK_VERSION(4, 12, 0)
    g_object_set(view, "tab-behavior", GTK_LIST_TAB_ITEM, NULL);
#else
    (void)view;
#endif
}

void ui_focus_selected(GtkWidget *view)
{
    if (!gtk_widget_get_mapped(view))
        return;
    /* Before GTK 4.12, the focus goes to the row that had it last. */
#if GTK_CHECK_VERSION(4, 12, 0)
    gboolean table = GTK_IS_COLUMN_VIEW(view);
    GtkSelectionModel *m = table ? gtk_column_view_get_model(GTK_COLUMN_VIEW(view))
                                 : gtk_list_view_get_model(GTK_LIST_VIEW(view));
    guint i = gtk_single_selection_get_selected(GTK_SINGLE_SELECTION(m));
    if (i != GTK_INVALID_LIST_POSITION && table)
        gtk_column_view_scroll_to(GTK_COLUMN_VIEW(view), i, NULL, GTK_LIST_SCROLL_FOCUS, NULL);
    else if (i != GTK_INVALID_LIST_POSITION)
        gtk_list_view_scroll_to(GTK_LIST_VIEW(view), i, GTK_LIST_SCROLL_FOCUS, NULL);
#endif
    gtk_widget_grab_focus(view);
}

void ui_close_on_escape(GtkWidget *window)
{
    GtkEventController *keys = gtk_shortcut_controller_new();
    gtk_shortcut_controller_add_shortcut(
        GTK_SHORTCUT_CONTROLLER(keys),
        gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_Escape, 0), gtk_named_action_new("window.close")));
    gtk_widget_add_controller(window, keys);
}

static GtkWidget *action_button(const char *label, const char *action)
{
    GtkWidget *b = gtk_button_new_with_label(label);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(b), action);
    return b;
}

GtkWidget *ui_no_trace_page(void)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(row), action_button("Open Trace", "win.open"));
    gtk_box_append(GTK_BOX(row), action_button("Run Program", "win.run"));
    return ui_status_page("No Trace Open", "Open a file written by blametrace run --json, or run a program.",
                          row);
}

GtkFileDialog *ui_trace_dialog(const char *title)
{
    GtkFileDialog *d = gtk_file_dialog_new();
    gtk_file_dialog_set_title(d, title);
    g_autoptr(GListStore) filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_autoptr(GtkFileFilter) traces = gtk_file_filter_new();
    gtk_file_filter_set_name(traces, "Traces (*.jsonl)");
    gtk_file_filter_add_pattern(traces, "*.jsonl");
    g_list_store_append(filters, traces);
    g_autoptr(GtkFileFilter) all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, "All files");
    gtk_file_filter_add_pattern(all, "*");
    g_list_store_append(filters, all);
    gtk_file_dialog_set_filters(d, G_LIST_MODEL(filters));
    return d;
}

void ui_dialog_failed(GtkWidget *from, const GError *error)
{
    if (!error || g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
        return;
    /* None if the window was closed in the meantime. */
    GtkWidget *overlay = gtk_widget_get_ancestor(from, ADW_TYPE_TOAST_OVERLAY);
    if (!overlay)
        return;
    g_autofree char *text = g_strdup_printf("Could not open file chooser: %s", error->message);
    AdwToast *toast = adw_toast_new("");
    adw_toast_set_use_markup(toast, FALSE);
    adw_toast_set_title(toast, text);
    adw_toast_overlay_add_toast(ADW_TOAST_OVERLAY(overlay), toast);
}
