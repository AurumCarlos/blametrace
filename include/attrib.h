/* attrib.h - choose the frame an event is attributed to: the innermost
 * frame whose (canonical) source file lies inside the target repository. */
#ifndef BT_ATTRIB_H
#define BT_ATTRIB_H

#include "event.h"

/* Path of file relative to root ("src/net.c"), or NULL if file is not
 * inside root. Both must be canonical absolute paths. Returns a pointer
 * into file. */
const char *bt_attrib_relpath(const char *root, const char *file);

/* Index of the first frame (from the innermost) with a source file and
 * line inside root, or -1. */
int bt_attrib_choose(const bt_event *ev, const char *root);

#endif
