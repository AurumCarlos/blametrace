/* banner.h - what makes a trace incomplete or its attribution doubtful,
 * in one line. */
#ifndef BT_BANNER_H
#define BT_BANNER_H

#include "trace.h"

/* NULL if there is nothing to report. Caller frees. */
char *bt_banner_text(const bt_trace *t);

#endif
