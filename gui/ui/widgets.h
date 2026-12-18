/* widgets.h - small helpers shared by the views. */
#ifndef BT_WIDGETS_H
#define BT_WIDGETS_H

#include <adwaita.h>

/* Labels must be valid UTF-8; paths and source code may not be. */
void ui_set_text(GtkWidget *label, const char *text);
void ui_set_class(GtkWidget *w, const char *css_class, gboolean on);

/* Left-aligned label; css_class may be NULL. */
GtkWidget *ui_label(const char *text, const char *css_class);
/* Same, monospace, selectable, wrapping anywhere. */
GtkWidget *ui_value(const char *text);
GtkWidget *ui_copy_button(const char *text, const char *tooltip);

typedef void (*UiCellFunc)(GtkWidget *label, gpointer item);

typedef struct {
    const char *title;
    UiCellFunc bind;
    GCompareDataFunc compare;        /* NULL: not sortable */
    float xalign;
    gboolean monospace;
    PangoEllipsizeMode ellipsize;
    int width;                       /* initial width, px; -1: natural */
    int min_chars;                   /* never narrower than this */
    gboolean expand;
} UiColumn;

GtkColumnViewColumn *ui_add_column(GtkColumnView *view, const UiColumn *col);

/* "No Trace Open" and the like. */
GtkWidget *ui_status_page(const char *title, const char *description, GtkWidget *child);

/* Escape closes the window, as its close button does. */
void ui_close_on_escape(GtkWidget *window);

/* The same for every page without a trace. */
GtkWidget *ui_no_trace_page(void);

/* File dialog for *.jsonl traces. */
GtkFileDialog *ui_trace_dialog(const char *title);

#endif
