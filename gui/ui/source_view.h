/* source_view.h - a few lines of source code around the one an event comes
 * from. */
#ifndef BT_SOURCE_VIEW_H
#define BT_SOURCE_VIEW_H

#include <gtk/gtk.h>

#include "excerpt.h"

typedef struct SourceView SourceView;

/* Lives as long as its widget. */
SourceView *source_view_new(void);
GtkWidget *source_view_widget(SourceView *v);
/* Reads the file in the background. */
void source_view_show(SourceView *v, const char *repo, const bt_source *s);

#endif
