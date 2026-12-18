#include "git_async.h"

#include <string.h>

typedef struct {
    GCancellable *cancel;
    GitFunc done;
    gpointer data;
} Run;

static void run_free(Run *r)
{
    g_object_unref(r->cancel);
    g_free(r);
}

/* "fatal: path 'x' does not exist in 'y'\n..." -> "path 'x' does not..." */
static char *first_error(GBytes *err)
{
    gsize len = 0;
    const char *s = err ? g_bytes_get_data(err, &len) : NULL;
    g_autofree char *text = s ? g_strndup(s, len) : g_strdup("");
    text[strcspn(text, "\n")] = '\0';
    return g_strdup(g_str_has_prefix(text, "fatal: ") ? text + strlen("fatal: ") : text);
}

static void on_done(GObject *source, GAsyncResult *res, gpointer data)
{
    Run *r = data;
    GSubprocess *p = G_SUBPROCESS(source);
    g_autoptr(GBytes) out = NULL, err = NULL;
    g_autoptr(GError) error = NULL;
    gboolean ok = g_subprocess_communicate_finish(p, res, &out, &err, &error);
    if (g_cancellable_is_cancelled(r->cancel)) {
        g_subprocess_force_exit(p);
    } else if (!ok) {
        r->done(NULL, error->message, r->data);
    } else if (!g_subprocess_get_successful(p)) {
        g_autofree char *message = first_error(err);
        r->done(NULL, *message ? message : "git failed", r->data);
    } else {
        r->done(out, NULL, r->data);
    }
    run_free(r);
}

void git_run(const char *repo, const char *const *args, GCancellable *cancel, GitFunc done, gpointer data)
{
    g_autoptr(GPtrArray) argv = g_ptr_array_new();
    g_ptr_array_add(argv, (gpointer)"git");
    g_ptr_array_add(argv, (gpointer)"--no-pager");
    g_ptr_array_add(argv, (gpointer)"-C");
    g_ptr_array_add(argv, (gpointer)repo);
    for (; *args; args++)
        g_ptr_array_add(argv, (gpointer)*args);
    g_ptr_array_add(argv, NULL);

    g_autoptr(GSubprocessLauncher) l =
        g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
    /* Messages in English, as the rest; and looking at a trace must not
     * write to the repository, fetch, or ask for a password. */
    g_subprocess_launcher_setenv(l, "LC_ALL", "C", TRUE);
    g_subprocess_launcher_setenv(l, "GIT_OPTIONAL_LOCKS", "0", TRUE);
    g_subprocess_launcher_setenv(l, "GIT_NO_LAZY_FETCH", "1", TRUE);
    g_subprocess_launcher_setenv(l, "GIT_TERMINAL_PROMPT", "0", TRUE);
    g_autoptr(GError) error = NULL;
    g_autoptr(GSubprocess) p = g_subprocess_launcher_spawnv(l, (const char *const *)argv->pdata, &error);
    if (!p) {
        done(NULL, error->message, data);
        return;
    }
    Run *r = g_new0(Run, 1);
    r->cancel = g_object_ref(cancel);
    r->done = done;
    r->data = data;
    g_subprocess_communicate_async(p, NULL, cancel, on_done, r);
}
