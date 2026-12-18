/* runner.h - runs blametrace on a program and reads its trace as it is
 * written. The GUI itself never uses ptrace. */
#ifndef BT_RUNNER_H
#define BT_RUNNER_H

#include "session.h"

typedef struct {
    char *program;
    char *arguments;  /* as typed: split like a shell would, without one */
    char *repo;       /* also the directory the program starts in */
    gboolean no_seccomp;
} RunSpec;

void run_spec_copy(RunSpec *dst, const RunSpec *src);
void run_spec_clear(RunSpec *s);
/* Arguments of blametrace, argv[0] excepted, the trace going to
 * descriptor `fd`. NULL, with an error for the user, if the spec is not
 * complete. */
char **run_spec_argv(const RunSpec *s, int fd, GError **error);

typedef struct Runner Runner;

/* Called when there are new events, then once with done set, when
 * blametrace has ended; `error` then says what went wrong, if anything.
 * The runner may be freed from that last call. */
typedef void (*RunnerFunc)(Runner *r, gboolean done, const char *error, gpointer data);

Runner *runner_start(const RunSpec *s, RunnerFunc changed, gpointer data, GError **error);
Session *runner_session(Runner *r);
/* Kills the program; the events already received remain. */
void runner_stop(Runner *r);
/* Also kills the program if it is still running. Nothing is called
 * afterwards. */
void runner_free(Runner *r);

#endif
