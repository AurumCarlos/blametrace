/* output.h - writes events as human-readable (optionally coloured) lines
 * or as JSON Lines, to stdout or to a file. */
#ifndef BT_OUTPUT_H
#define BT_OUTPUT_H

#include <stdbool.h>
#include <sys/types.h>

#include "event.h"

typedef enum { BT_FMT_TEXT, BT_FMT_JSON } bt_format;
typedef enum { BT_COLOR_AUTO, BT_COLOR_ALWAYS, BT_COLOR_NEVER } bt_color_mode;

typedef struct bt_output bt_output;

/* path NULL means stdout. Returns NULL (after a warning) on failure. */
bt_output *bt_output_open(const char *path, bt_format fmt, bt_color_mode color);
/* Same, to an inherited descriptor, which the output now owns: it is made
 * close-on-exec, so that neither git nor the traced program gets it. */
bt_output *bt_output_open_fd(int fd, bt_format fmt, bt_color_mode color);
/* Text format: print the whole symbolized stack under each event. */
void bt_output_set_stack(bt_output *out, bool show_stack);
/* Enable the attribution part of each line; root is the canonical
 * repository top-level (copied). */
void bt_output_set_repo(bt_output *out, const char *root);
void bt_output_event(bt_output *out, const bt_event *ev);

/* JSON only (no-ops in text mode): first record describing the run, and
 * last record with the exit status of the traced program. root and
 * commit may be NULL (no attribution). */
void bt_output_meta(bt_output *out, char *const argv[], const char *root, const char *commit,
                    bool dirty);
void bt_output_exit(bt_output *out, int exit_code);
/* JSON only: the trace is incomplete for process pid. kind is a stable
 * identifier ("io_uring"), message a sentence for humans. */
void bt_output_warning(bt_output *out, pid_t pid, pid_t tid, const char *kind, const char *message);

/* JSON form of one event (no trailing newline), also used by tests. */
void bt_event_to_json(const bt_event *ev, const char *root, strbuf *sb);
/* Flushes and closes; returns -1 if any write failed. */
int bt_output_close(bt_output *out);

/* Parse "auto" / "always" / "never". */
int bt_color_mode_parse(const char *s, bt_color_mode *out);

#endif
