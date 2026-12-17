/* tracer.h - runs a program under ptrace, follows every thread and child
 * process, and reports the intercepted syscalls as bt_event objects. */
#ifndef BT_TRACER_H
#define BT_TRACER_H

#include <stdbool.h>
#include <sys/types.h>

#include "event.h"

typedef struct {
    bool file_ops; /* also trace the unlink and rename families (--extra) */
    /* Stop only on the intercepted syscalls (seccomp-BPF filter installed
     * in the child, PTRACE_CONT between them) rather than on every syscall
     * entry and exit (PTRACE_SYSCALL, --no-seccomp). */
    bool use_seccomp;

    /* Syscall entry: ev->args are decoded and ev->tid is stopped, so its
     * registers and stack can be inspected (used for unwinding). */
    void (*on_entry)(bt_event *ev, void *ctx);
    /* The event is complete (syscall exit seen, or the task vanished:
     * BT_EV_NO_EXIT). The tracer frees ev after the callback. */
    void (*on_event)(bt_event *ev, void *ctx);
    /* Process pid replaced its image (execve succeeded). */
    void (*on_exec)(pid_t pid, void *ctx);
    /* First io_uring_setup call of process pid (made by thread tid): the
     * I/O it submits through the ring never shows up as syscalls. */
    void (*on_io_uring)(pid_t pid, pid_t tid, void *ctx);
    /* Last thread of process pid is gone. */
    void (*on_process_exit)(pid_t pid, void *ctx);
    void *ctx;
} bt_tracer_opts;

/* Fork, PTRACE_TRACEME and execvp(argv[0], argv), then trace until every
 * tracee has exited. *wstatus receives the wait status of the initial
 * process. Returns 0, or -1 if tracing could not be set up. */
int bt_trace_run(char *const argv[], const bt_tracer_opts *opts, int *wstatus);

/* Exit code a shell would report for a wait status (128+sig if killed). */
int bt_wstatus_to_exit(int wstatus);

#endif
