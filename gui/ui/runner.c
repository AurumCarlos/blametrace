#include "runner.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gunixinputstream.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define TRACE_FD 3
#define PREFIX "blametrace: "

struct Runner {
    Session *session;
    GSubprocess *process;
    GCancellable *cancel;
    GSource *messages;   /* watches the standard error of blametrace */
    GString *line;       /* last one, still incomplete */
    char *last_error;    /* last message of blametrace that is not a warning */
    gboolean trace_read, exited;
    RunnerFunc changed;
    gpointer data;
};

void run_spec_copy(RunSpec *dst, const RunSpec *src)
{
    RunSpec s = {g_strdup(src->program), g_strdup(src->arguments), g_strdup(src->repo), src->no_seccomp};
    run_spec_clear(dst);
    *dst = s;
}

void run_spec_clear(RunSpec *s)
{
    g_free(s->program);
    g_free(s->arguments);
    g_free(s->repo);
    memset(s, 0, sizeof *s);
}

static gboolean is_blank(const char *s)
{
    return !s || s[strspn(s, " \t")] == '\0';
}

char **run_spec_argv(const RunSpec *s, int fd, GError **error)
{
    if (is_blank(s->program)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Enter a program.");
        return NULL;
    }
    if (!s->repo || !g_file_test(s->repo, G_FILE_TEST_IS_DIR)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "The repository is not a directory.");
        return NULL;
    }
    g_auto(GStrv) args = NULL;
    if (!is_blank(s->arguments) && !g_shell_parse_argv(s->arguments, NULL, &args, NULL)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "The arguments have an unmatched quote.");
        return NULL;
    }
    g_autoptr(GStrvBuilder) b = g_strv_builder_new();
    g_autofree char *number = g_strdup_printf("%d", fd);
    g_strv_builder_add_many(b, "run", "--json", "--output-fd", number, "--repo", s->repo, NULL);
    if (s->no_seccomp)
        g_strv_builder_add(b, "--no-seccomp");
    g_strv_builder_add_many(b, "--", s->program, NULL);
    if (args)
        g_strv_builder_addv(b, (const char **)args);
    return g_strv_builder_end(b);
}

/* $BLAMETRACE_BIN, next to this program, or in the PATH. */
static char *find_blametrace(void)
{
    const char *env = g_getenv("BLAMETRACE_BIN");
    if (env && *env)
        return g_canonicalize_filename(env, NULL);
    g_autofree char *self = g_file_read_link("/proc/self/exe", NULL);
    if (self) {
        g_autofree char *dir = g_path_get_dirname(self);
        g_autofree char *path = g_build_filename(dir, "blametrace", NULL);
        if (g_file_test(path, G_FILE_TEST_IS_EXECUTABLE) && !g_file_test(path, G_FILE_TEST_IS_DIR))
            return g_steal_pointer(&path);
    }
    return g_find_program_in_path("blametrace");
}

/* ---- messages --------------------------------------------------------- */

static void end_line(Runner *r)
{
    const char *s = r->line->str;
    if (g_str_has_prefix(s, PREFIX) && !g_str_has_prefix(s, PREFIX "warning:")) {
        g_free(r->last_error);
        r->last_error = g_strdup(s + strlen(PREFIX));
    }
    g_string_truncate(r->line, 0);
}

/* The program writes there too: pass everything on. */
static gboolean on_message(GObject *stream, gpointer data)
{
    Runner *r = data;
    char buf[4096];
    for (;;) {
        gssize n = g_pollable_input_stream_read_nonblocking(G_POLLABLE_INPUT_STREAM(stream), buf, sizeof buf,
                                                            NULL, NULL);
        if (n == 0)
            return G_SOURCE_REMOVE;
        if (n < 0)
            return G_SOURCE_CONTINUE; /* nothing more for now */
        fwrite(buf, 1, (size_t)n, stderr);
        for (gssize i = 0; i < n; i++) {
            if (buf[i] == '\n')
                end_line(r);
            else if (buf[i] && r->line->len < sizeof buf)
                g_string_append_c(r->line, buf[i]);
        }
    }
}

/* ---- life of the process ---------------------------------------------- */

/* The end is when both the trace and the process have ended: the events are
 * then complete, and the exit status known. */
static void report(Runner *r)
{
    if (!r->trace_read || !r->exited) {
        r->changed(r, FALSE, NULL, r->data);
        return;
    }
    on_message(G_OBJECT(g_subprocess_get_stderr_pipe(r->process)), r);
    end_line(r);
    const bt_trace *t = &r->session->trace;
    g_autofree char *error = NULL;
    if (r->session->stopped)
        error = NULL;
    else if (r->last_error && !g_subprocess_get_successful(r->process))
        error = g_strdup(r->last_error);
    else if (t->error)
        error = g_strdup(t->error);
    else if (!t->has_exit && g_subprocess_get_if_signaled(r->process))
        error = g_strdup_printf("blametrace was killed by signal %d", g_subprocess_get_term_sig(r->process));
    else if (!t->has_exit)
        error = g_strdup("blametrace ended before the program");
    r->changed(r, TRUE, error, r->data);
}

static void on_trace(Session *s, gboolean done, const GError *error, gpointer data)
{
    (void)error;
    Runner *r = data;
    r->trace_read = done;
    /* Nobody reads the rest of an invalid trace. */
    if (done && s->trace.error)
        g_subprocess_force_exit(r->process);
    report(r);
}

static void on_exited(GObject *source, GAsyncResult *res, gpointer data)
{
    if (!g_subprocess_wait_finish(G_SUBPROCESS(source), res, NULL))
        return; /* cancelled: the runner is gone */
    Runner *r = data;
    r->exited = TRUE;
    report(r);
}

Runner *runner_start(const RunSpec *s, RunnerFunc changed, gpointer data, GError **error)
{
    g_auto(GStrv) args = run_spec_argv(s, TRACE_FD, error);
    if (!args)
        return NULL;
    g_autofree char *exe = find_blametrace();
    if (!exe) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "blametrace is not installed.");
        return NULL;
    }
    g_autoptr(GPtrArray) argv = g_ptr_array_new();
    g_ptr_array_add(argv, exe);
    for (char **a = args; *a; a++)
        g_ptr_array_add(argv, *a);
    g_ptr_array_add(argv, NULL);

    int fds[2];
    if (pipe2(fds, O_CLOEXEC) < 0) {
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "pipe: %s", g_strerror(errno));
        return NULL;
    }
    g_autoptr(GInputStream) trace = g_unix_input_stream_new(fds[0], TRUE);
    g_autoptr(GSubprocessLauncher) l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDERR_PIPE);
    g_subprocess_launcher_set_cwd(l, s->repo);
    g_subprocess_launcher_take_fd(l, fds[1], TRACE_FD);
    GSubprocess *p = g_subprocess_launcher_spawnv(l, (const char *const *)argv->pdata, error);
    /* Our copy of the writing end, or the trace would never end. */
    g_subprocess_launcher_close(l);
    if (!p)
        return NULL;

    Runner *r = g_new0(Runner, 1);
    r->process = p;
    r->cancel = g_cancellable_new();
    r->line = g_string_new(NULL);
    r->changed = changed;
    r->data = data;
    g_autofree char *name = g_path_get_basename(s->program);
    r->session = session_new(name);
    r->session->live = TRUE;
    r->messages = g_pollable_input_stream_create_source(
        G_POLLABLE_INPUT_STREAM(g_subprocess_get_stderr_pipe(p)), NULL);
    g_source_set_callback(r->messages, G_SOURCE_FUNC(on_message), r, NULL);
    g_source_attach(r->messages, NULL);
    session_load(r->session, trace, r->cancel, on_trace, r);
    g_subprocess_wait_async(p, r->cancel, on_exited, r);
    return r;
}

Session *runner_session(Runner *r)
{
    return r->session;
}

void runner_stop(Runner *r)
{
    if (r->exited)
        return;
    r->session->stopped = TRUE;
    /* The kernel kills the traced processes with their tracer
     * (PTRACE_O_EXITKILL). */
    g_subprocess_send_signal(r->process, SIGTERM);
}

void runner_free(Runner *r)
{
    if (!r)
        return;
    runner_stop(r);
    g_cancellable_cancel(r->cancel);
    g_object_unref(r->cancel);
    g_source_destroy(r->messages);
    g_source_unref(r->messages);
    g_object_unref(r->process);
    g_string_free(r->line, TRUE);
    g_free(r->last_error);
    session_unref(r->session);
    g_free(r);
}
