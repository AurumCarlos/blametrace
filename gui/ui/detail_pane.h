/* detail_pane.h - everything known about the selected event. */
#ifndef BT_DETAIL_PANE_H
#define BT_DETAIL_PANE_H

#include "session.h"
#include "widgets.h"

typedef struct DetailPane DetailPane;

/* Lives as long as its widget. */
DetailPane *detail_pane_new(void);
GtkWidget *detail_pane_widget(DetailPane *d);
/* r NULL: nothing selected. */
void detail_pane_show(DetailPane *d, Session *s, const bt_rec *r);

#endif
