/* commit_details.h - hash, summary, author and date of a commit, with the
 * buttons to copy its hash and to show it. */
#ifndef BT_COMMIT_DETAILS_H
#define BT_COMMIT_DETAILS_H

#include <gtk/gtk.h>

#include "trace.h"

/* r->commit must not be NULL. */
GtkWidget *commit_details_new(const char *repo, const bt_rec *r);

#endif
