/* proc.h - run an external program (git) with fork/execvp and pipes.
 * Never goes through a shell: arguments are passed as an argv array, so
 * no file name or revision can be interpreted as shell syntax. */
#ifndef BT_PROC_H
#define BT_PROC_H

#include <signal.h>
#include <stdbool.h>
#include <stddef.h>

enum {
    BT_PROC_CAPTURE = 1u << 0,  /* capture stdout and stderr (else inherited) */
    BT_PROC_QUIET = 1u << 1,    /* without CAPTURE: stdout/stderr to /dev/null */
    BT_PROC_PASS_STDERR = 1u << 2, /* with CAPTURE: capture stdout only */
    BT_PROC_KEEP_ENV = 1u << 3, /* do not force LC_ALL=C (default, for git) */
    /* Run the child in a process group of its own, published in
     * bt_proc_child_pgrp while it runs, so that a signal handler can
     * terminate the whole tree it spawns (git bisect run, make, ...). */
    BT_PROC_NEWPGRP = 1u << 4,
};

typedef struct {
    int status;     /* raw wait status */
    char *out;      /* NUL-terminated captured stdout ("" if none) */
    size_t out_len;
    char *err;      /* captured stderr */
    size_t err_len;
} bt_proc_result;

/* Run argv[0] (looked up in PATH) with stdin from /dev/null, in directory
 * cwd (NULL: current). Returns 0 once the program ran (inspect status),
 * -1 if it could not be started (fork/exec failure, reported). */
int bt_proc_run(const char *const argv[], const char *cwd, unsigned flags, bt_proc_result *res);
void bt_proc_result_free(bt_proc_result *res);

/* True if the program exited normally with status 0. */
bool bt_proc_ok(const bt_proc_result *res);
/* Exit status, or 128+signal, or -1. */
int bt_proc_exit_code(const bt_proc_result *res);

/* Convenience: run and return trimmed stdout (malloc'd) if the command
 * succeeded, NULL otherwise. If errout is not NULL it receives the
 * captured stderr (malloc'd, trimmed) on failure. */
char *bt_proc_output(const char *const argv[], const char *cwd, char **errout);

/* Process group of the running BT_PROC_NEWPGRP child, 0 if none. */
extern volatile sig_atomic_t bt_proc_child_pgrp;

#endif
