/* describe.h - text of the detail pane: arguments, return value, frames. */
#ifndef BT_DESCRIBE_H
#define BT_DESCRIBE_H

#include <stdbool.h>

#include "trace.h"

/* Value of one element of "args". Caller frees. */
char *bt_describe_arg(const jv *arg);
/* "3", "-1 ENOENT (No such file or directory)", "no return seen". */
char *bt_describe_return(const bt_rec *r);
/* "src/net.c:23" for a frame of the repository, else the file name of the
 * module. *in_repo says which. Caller frees. */
char *bt_describe_frame(const bt_trace *t, const jv *frame, bool *in_repo);

#endif
