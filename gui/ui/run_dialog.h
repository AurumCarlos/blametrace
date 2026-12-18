/* run_dialog.h - asks which program to run. */
#ifndef BT_RUN_DIALOG_H
#define BT_RUN_DIALOG_H

#include <adwaita.h>

#include "runner.h"

/* Starts the program. On failure, returns FALSE and sets the error: the
 * dialog shows it and stays open. */
typedef gboolean (*RunDialogFunc)(const RunSpec *s, GError **error, gpointer data);

/* `last` fills the fields. `data` must live as long as the parent. */
GtkWindow *run_dialog_show(GtkWindow *parent, const RunSpec *last, RunDialogFunc run, gpointer data);

#endif
