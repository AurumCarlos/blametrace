/* output.h - writes events as human-readable (optionally coloured) lines
 * or as JSON Lines, to stdout or to a file. */
#ifndef BT_OUTPUT_H
#define BT_OUTPUT_H

#include <stdbool.h>

#include "event.h"

typedef enum { BT_FMT_TEXT, BT_FMT_JSON } bt_format;
typedef enum { BT_COLOR_AUTO, BT_COLOR_ALWAYS, BT_COLOR_NEVER } bt_color_mode;

typedef struct bt_output bt_output;

/* path NULL means stdout. Returns NULL (after a warning) on failure. */
bt_output *bt_output_open(const char *path, bt_format fmt, bt_color_mode color);
/* Text format: print the whole symbolized stack under each event. */
void bt_output_set_stack(bt_output *out, bool show_stack);
/* Enable the attribution part of each line; root is the canonical
 * repository top-level (copied). */
void bt_output_set_repo(bt_output *out, const char *root);
void bt_output_event(bt_output *out, const bt_event *ev);
/* Flushes and closes; returns -1 if any write failed. */
int bt_output_close(bt_output *out);

/* Parse "auto" / "always" / "never". */
int bt_color_mode_parse(const char *s, bt_color_mode *out);

#endif
