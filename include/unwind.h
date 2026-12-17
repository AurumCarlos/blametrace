/* unwind.h - walks the call stack of a thread stopped at syscall entry,
 * using libdwfl (one Dwfl per traced process, attached with
 * assume_ptrace_stopped since blametrace already is the tracer), and
 * symbolizes every frame. */
#ifndef BT_UNWIND_H
#define BT_UNWIND_H

#include <stdbool.h>
#include <sys/types.h>

#include "event.h"
#include "symbolize.h"

#define BT_DEFAULT_DEPTH 64

typedef struct bt_unwinder bt_unwinder;

/* use_debuginfod: let libdwfl download missing debug info. */
bt_unwinder *bt_unwinder_new(int max_depth, bool use_debuginfod, bt_symbolizer *sym);
void bt_unwinder_free(bt_unwinder *u);

/* Fill ev->frames / ev->nframes for ev->tid (which must be stopped) and
 * set BT_EV_UNWIND_PARTIAL / BT_EV_NO_DEBUGINFO in ev->flags. */
void bt_unwind_event(bt_unwinder *u, bt_event *ev);

/* Process pid exec'd or exited: drop its address-space state. */
void bt_unwinder_forget(bt_unwinder *u, pid_t pid);

#endif
