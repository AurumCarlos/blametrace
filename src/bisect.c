#include "bisect.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <getopt.h>
#include <libgen.h>
#include <limits.h>
#include <regex.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cli.h"
#include "common.h"
#include "behaviour.h"
#include "json.h"
#include "normalize.h"
#include "proc.h"

/* ------------------------------------------------------------------ */
/* Configuration handed from `bisect` to the predicate, as a JSON file
 * in the temporary directory (no shell, no quoting issues). */

typedef struct {
    bool is_file;
    char *value;
} rule_src;

typedef struct {
    char *build;     /* NULL: nothing to build */
    char *match;
    char **argv;     /* NULL-terminated; argv[0] mapped into the worktree */
    size_t argc;
    char *worktree;
    char *subdir;    /* "" or path relative to the worktree */
    char *outdir;
    rule_src *rules;
    size_t nrules;
    bool defaults;
    bool extra;
    char *lc_all;    /* the user's LC_ALL, NULL if unset */
} bisect_cfg;

static void cfg_free(bisect_cfg *c)
{
    free(c->build);
    free(c->match);
    for (size_t i = 0; i < c->argc; i++)
        free(c->argv[i]);
    free(c->argv);
    free(c->worktree);
    free(c->subdir);
    free(c->outdir);
    for (size_t i = 0; i < c->nrules; i++)
        free(c->rules[i].value);
    free(c->rules);
    free(c->lc_all);
    memset(c, 0, sizeof *c);
}

static int write_file(const char *path, const char *data, size_t len)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) {
        bt_warn_errno("cannot create '%s'", path);
        return -1;
    }
    if (bt_write_all(fd, data, len) < 0) {
        bt_warn_errno("cannot write '%s'", path);
        close(fd);
        return -1;
    }
    if (close(fd) < 0) {
        bt_warn_errno("cannot write '%s'", path);
        return -1;
    }
    return 0;
}

static char *read_file(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return NULL;
    strbuf sb = STRBUF_INIT;
    char buf[8192];
    for (;;) {
        ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0) {
            int e = errno;
            close(fd);
            sb_free(&sb);
            errno = e;
            return NULL;
        }
        if (n == 0)
            break;
        sb_addn(&sb, buf, (size_t)n);
    }
    close(fd);
    if (!sb.len)
        sb_adds(&sb, ""); /* allocate */
    return sb_detach(&sb);
}

static int cfg_save(const bisect_cfg *c, const char *path)
{
    strbuf sb = STRBUF_INIT;
    bt_jw w;
    jw_init(&w, &sb);
    jw_obj_begin(&w);
    jw_key(&w, "build");
    jw_str(&w, c->build);
    jw_key(&w, "match");
    jw_str(&w, c->match);
    jw_key(&w, "argv");
    jw_arr_begin(&w);
    for (size_t i = 0; i < c->argc; i++)
        jw_str(&w, c->argv[i]);
    jw_arr_end(&w);
    jw_key(&w, "worktree");
    jw_str(&w, c->worktree);
    jw_key(&w, "subdir");
    jw_str(&w, c->subdir);
    jw_key(&w, "outdir");
    jw_str(&w, c->outdir);
    jw_key(&w, "rules");
    jw_arr_begin(&w);
    for (size_t i = 0; i < c->nrules; i++) {
        jw_obj_begin(&w);
        jw_key(&w, c->rules[i].is_file ? "file" : "rule");
        jw_str(&w, c->rules[i].value);
        jw_obj_end(&w);
    }
    jw_arr_end(&w);
    jw_key(&w, "defaults");
    jw_bool(&w, c->defaults);
    jw_key(&w, "extra");
    jw_bool(&w, c->extra);
    jw_key(&w, "lc_all");
    jw_str(&w, c->lc_all);
    jw_obj_end(&w);
    sb_addc(&sb, '\n');
    int rc = write_file(path, sb.buf, sb.len);
    sb_free(&sb);
    return rc;
}

static char *dup_or_null(const jv *v)
{
    const char *s = jv_str(v);
    return s ? xstrdup(s) : NULL;
}

static int cfg_load(const char *path, bisect_cfg *c)
{
    memset(c, 0, sizeof *c);
    char *text = read_file(path);
    if (!text) {
        bt_warn_errno("cannot read '%s'", path);
        return -1;
    }
    char *err = NULL;
    jv *v = jv_parse(text, &err);
    free(text);
    if (!v) {
        bt_warn("%s: %s", path, err);
        free(err);
        return -1;
    }
    c->build = dup_or_null(jv_get(v, "build"));
    c->match = dup_or_null(jv_get(v, "match"));
    c->worktree = dup_or_null(jv_get(v, "worktree"));
    c->subdir = dup_or_null(jv_get(v, "subdir"));
    c->outdir = dup_or_null(jv_get(v, "outdir"));
    c->lc_all = dup_or_null(jv_get(v, "lc_all"));
    c->defaults = jv_bool(jv_get(v, "defaults"), true);
    c->extra = jv_bool(jv_get(v, "extra"), false);
    const jv *a = jv_get(v, "argv");
    c->argc = jv_len(a);
    c->argv = xcalloc(c->argc + 1, sizeof *c->argv);
    bool ok = c->match && c->worktree && c->subdir && c->outdir && c->argc > 0;
    for (size_t i = 0; i < c->argc; i++) {
        c->argv[i] = dup_or_null(jv_at(a, i));
        ok = ok && c->argv[i];
    }
    const jv *r = jv_get(v, "rules");
    c->nrules = jv_len(r);
    c->rules = xcalloc(c->nrules + 1, sizeof *c->rules);
    for (size_t i = 0; i < c->nrules; i++) {
        const jv *f = jv_get(jv_at(r, i), "file");
        c->rules[i].is_file = f != NULL;
        c->rules[i].value = dup_or_null(f ? f : jv_get(jv_at(r, i), "rule"));
        ok = ok && c->rules[i].value;
    }
    jv_free(v);
    if (!ok) {
        bt_warn("%s: incomplete bisect configuration", path);
        cfg_free(c);
        return -1;
    }
    return 0;
}

static bt_normalizer *make_normalizer(const bisect_cfg *c)
{
    bt_normalizer *n = bt_normalizer_new(c->defaults);
    for (size_t i = 0; i < c->nrules; i++) {
        char *err = NULL;
        int rc = c->rules[i].is_file ? bt_normalizer_load(n, c->rules[i].value, &err)
                                     : bt_normalizer_add(n, c->rules[i].value, &err);
        if (rc < 0) {
            bt_warn("%s", err);
            free(err);
            bt_normalizer_free(n);
            return NULL;
        }
    }
    return n;
}

static int compile_match(const char *pattern, regex_t *re)
{
    int rc = regcomp(re, pattern, REG_EXTENDED | REG_NOSUB);
    if (rc != 0) {
        char msg[256];
        regerror(rc, re, msg, sizeof msg);
        bt_warn("invalid --match regex '%s': %s", pattern, msg);
        return -1;
    }
    return 0;
}

/* Progress line on stderr: "bisect: <commit> <message>". */
static void progress(const char *commit, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void progress(const char *commit, const char *fmt, ...)
{
    strbuf sb = STRBUF_INIT;
    sb_addf(&sb, "bisect: %.7s ", commit);
    va_list ap;
    va_start(ap, fmt);
    sb_vaddf(&sb, fmt, ap);
    va_end(ap);
    sb_addc(&sb, '\n');
    (void)bt_write_all(STDERR_FILENO, sb.buf, sb.len);
    sb_free(&sb);
}

/* Print the last `n` lines of text to stderr, indented. */
static void print_tail(const char *text, int n)
{
    size_t len = strlen(text);
    while (len && text[len - 1] == '\n')
        len--;
    size_t start = len;
    int lines = 0;
    while (start > 0) {
        if (text[start - 1] == '\n' && ++lines == n)
            break;
        start--;
    }
    strbuf sb = STRBUF_INIT;
    for (size_t i = start; i < len;) {
        const char *nl = memchr(text + i, '\n', len - i);
        size_t end = nl ? (size_t)(nl - text) : len;
        sb_adds(&sb, "    | ");
        sb_addn(&sb, text + i, end - i);
        sb_addc(&sb, '\n');
        i = end + 1;
    }
    (void)bt_write_all(STDERR_FILENO, sb.buf, sb.len);
    sb_free(&sb);
}

/* ------------------------------------------------------------------ */
/* The predicate: build, trace, look for the behaviour. */

/* Trace the program with `blametrace run --json` in this process, with
 * the program's own output sent to `log`. Returns run's status, -1 on
 * setup error. */
static int trace_program(const bisect_cfg *c, const char *trace, const char *log)
{
    size_t n = 0;
    char **args = xcalloc(c->argc + 10, sizeof *args);
    args[n++] = "run";
    args[n++] = "--json";
    args[n++] = "-o";
    args[n++] = (char *)trace;
    args[n++] = "--repo";
    args[n++] = c->worktree;
    if (c->extra)
        args[n++] = "--extra";
    args[n++] = "--";
    for (size_t i = 0; i < c->argc; i++)
        args[n++] = c->argv[i];
    args[n] = NULL;

    int logfd = open(log, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (logfd < 0) {
        bt_warn_errno("cannot create '%s'", log);
        free(args);
        return -1;
    }
    fflush(NULL);
    int saved_out = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3);
    int saved_err = fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 3);
    if (saved_out < 0 || saved_err < 0 || dup2(logfd, STDOUT_FILENO) < 0 || dup2(logfd, STDERR_FILENO) < 0) {
        bt_warn_errno("redirecting output");
        if (saved_out >= 0)
            close(saved_out);
        if (saved_err >= 0)
            close(saved_err);
        close(logfd);
        free(args);
        return -1;
    }
    close(logfd);
    int rc = bt_cmd_run((int)n, args);
    fflush(NULL);
    if (dup2(saved_out, STDOUT_FILENO) < 0 || dup2(saved_err, STDERR_FILENO) < 0)
        rc = -1; /* cannot even report it */
    close(saved_out);
    close(saved_err);
    free(args);
    return rc;
}

/* Scan the trace: BT_STEP_PRESENT (and the matching event saved to
 * match_path), BT_STEP_ABSENT, or BT_STEP_ERROR if the trace is
 * incomplete. */
static int scan_trace(const char *trace, const regex_t *re, const bt_normalizer *norm, const char *match_path,
                      char **found_key)
{
    *found_key = NULL;
    FILE *f = fopen(trace, "re");
    if (!f)
        return BT_STEP_ERROR;
    char *line = NULL;
    size_t cap = 0;
    ssize_t len;
    bool complete = false;
    int rc = BT_STEP_ABSENT;
    while ((len = getline(&line, &cap, f)) >= 0) {
        jv *v = jv_parse(line, NULL);
        if (!v) {
            rc = BT_STEP_ERROR;
            break;
        }
        const char *type = jv_str(jv_get(v, "type"));
        if (type && strcmp(type, "exit") == 0)
            complete = true;
        if (type && strcmp(type, "event") == 0 && rc == BT_STEP_ABSENT) {
            char *key = bt_diff_key(v, norm, false);
            if (key && regexec(re, key, 0, NULL, 0) == 0) {
                strbuf sb = STRBUF_INIT;
                bt_jw w;
                jw_init(&w, &sb);
                jw_value(&w, v);
                sb_addc(&sb, '\n');
                unlink(match_path); /* a commit may be tested twice */
                rc = write_file(match_path, sb.buf, sb.len) < 0 ? BT_STEP_ERROR : BT_STEP_PRESENT;
                sb_free(&sb);
                *found_key = key;
                key = NULL;
            }
            free(key);
        }
        jv_free(v);
    }
    free(line);
    fclose(f);
    if (rc != BT_STEP_ERROR && !complete)
        rc = BT_STEP_ERROR;
    return rc;
}

int bt_cmd_bisect_step(int argc, char **argv)
{
    if (argc != 2) {
        bt_warn("usage: blametrace __bisect-step CONFIG (internal command of bisect)");
        return BT_STEP_ERROR;
    }
    bisect_cfg c;
    if (cfg_load(argv[1], &c) < 0)
        return BT_STEP_ERROR;

    int rc = BT_STEP_ERROR;
    char *dir = NULL, *trace = NULL, *log = NULL, *match = NULL, *key = NULL;
    bt_normalizer *norm = NULL;
    regex_t re;
    bool re_ok = false;
    char *err = NULL;
    const char *head_argv[] = {"git", "rev-parse", "--verify", "HEAD", NULL};
    char *head = bt_proc_output(head_argv, c.worktree, &err);
    if (!head) {
        bt_warn("cannot read HEAD in %s: %s", c.worktree, err ? err : "?");
        goto out;
    }
    norm = make_normalizer(&c);
    if (!norm || compile_match(c.match, &re) < 0)
        goto out;
    re_ok = true;

    /* git runs us with LC_ALL=C (see proc.c): the build and the program
     * get the user's environment back. */
    if ((c.lc_all ? setenv("LC_ALL", c.lc_all, 1) : unsetenv("LC_ALL")) < 0) {
        bt_warn_errno("setenv");
        goto out;
    }
    dir = c.subdir[0] ? xasprintf("%s/%s", c.worktree, c.subdir) : xstrdup(c.worktree);

    if (c.build) {
        /* The one place where a shell is used: --build is a command line
         * written by the user for their own build, run as `sh -c`. */
        const char *sh[] = {"sh", "-c", c.build, NULL};
        bt_proc_result r;
        if (bt_proc_run(sh, dir, BT_PROC_CAPTURE | BT_PROC_KEEP_ENV, &r) < 0)
            goto out;
        if (!bt_proc_ok(&r)) {
            progress(head, "build failed (exit %d): skipped", bt_proc_exit_code(&r));
            print_tail(r.err_len ? r.err : r.out, 5);
            bt_proc_result_free(&r);
            rc = BT_STEP_SKIP;
            goto out;
        }
        bt_proc_result_free(&r);
    }

    if (chdir(dir) < 0) {
        bt_warn_errno("cannot enter '%s'", dir);
        goto out;
    }
    trace = xasprintf("%s/trace.jsonl", c.outdir);
    log = xasprintf("%s/run.log", c.outdir);
    match = xasprintf("%s/match-%s.json", c.outdir, head);
    unlink(trace);
    if (trace_program(&c, trace, log) < 0)
        goto out;
    rc = scan_trace(trace, &re, norm, match, &key);
    if (rc == BT_STEP_PRESENT) {
        progress(head, "present: %s", key);
    } else if (rc == BT_STEP_ABSENT) {
        progress(head, "absent");
    } else {
        progress(head, "tracing failed");
        char *text = read_file(log);
        if (text) {
            print_tail(text, 10);
            free(text);
        }
    }

out:
    free(err);
    free(head);
    free(dir);
    free(trace);
    free(log);
    free(match);
    free(key);
    if (re_ok)
        regfree(&re);
    bt_normalizer_free(norm);
    cfg_free(&c);
    return rc;
}

/* ------------------------------------------------------------------ */
/* The driver. */

static volatile sig_atomic_t got_signal;
static volatile sig_atomic_t cleaning;

static void on_signal(int sig)
{
    if (!got_signal)
        got_signal = sig;
    /* Children run in their own process group (BT_PROC_NEWPGRP): end the
     * whole tree (git, the predicate, make, the traced program). During
     * the cleanup, let `git worktree remove` finish. */
    pid_t g = bt_proc_child_pgrp;
    if (g > 0 && !cleaning)
        kill(-g, SIGTERM);
}

static const int handled_signals[] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT};

static int rm_entry(const char *path, const struct stat *sb, int type, struct FTW *ftw)
{
    (void)sb;
    (void)ftw;
    int r = type == FTW_DP || type == FTW_DNR ? rmdir(path) : unlink(path);
    if (r < 0 && errno != ENOENT)
        bt_warn_errno("cannot remove '%s'", path);
    return 0;
}

static void rm_rf(const char *path)
{
    if (nftw(path, rm_entry, 16, FTW_DEPTH | FTW_PHYS) < 0 && errno != ENOENT)
        bt_warn_errno("cannot remove '%s'", path);
}

/* Run git (captured, own process group); 0 on success, else -1 with
 * git's message printed. */
static int git_run(const char *const argv[], const char *cwd, bt_proc_result *keep)
{
    bt_proc_result r;
    if (bt_proc_run(argv, cwd, BT_PROC_CAPTURE | BT_PROC_NEWPGRP, &r) < 0)
        return -1;
    int rc = bt_proc_ok(&r) ? 0 : -1;
    if (rc < 0 && !got_signal) {
        strbuf cmd = STRBUF_INIT;
        for (size_t i = 0; argv[i]; i++)
            sb_addf(&cmd, "%s%s", i ? " " : "", argv[i]);
        bt_warn("'%s' failed (exit %d)", cmd.buf, bt_proc_exit_code(&r));
        print_tail(r.err_len ? r.err : r.out, 10);
        sb_free(&cmd);
    }
    if (keep)
        *keep = r;
    else
        bt_proc_result_free(&r);
    return rc;
}

static char *resolve_commit(const char *rev, const char *top)
{
    char *spec = xasprintf("%s^{commit}", rev);
    const char *argv[] = {"git", "rev-parse", "--verify", "--quiet", "--end-of-options", spec, NULL};
    char *sha = bt_proc_output(argv, top, NULL);
    free(spec);
    if (!sha)
        bt_warn("'%s' is not a valid revision in %s", rev, top);
    return sha;
}

/* Path of `p` inside root ("" for root itself), or NULL if outside. */
static const char *inside(const char *p, const char *root)
{
    size_t n = strlen(root);
    if (strcmp(root, "/") == 0)
        return p + 1;
    if (strncmp(p, root, n) != 0)
        return NULL;
    if (p[n] == '\0')
        return p + n;
    return p[n] == '/' ? p + n + 1 : NULL;
}

/* An absolute program path inside the repository is moved into the
 * worktree; anything else is kept (relative paths are resolved there). */
static char *map_program(const char *prog, const char *top, const char *wt)
{
    if (prog[0] != '/')
        return xstrdup(prog);
    char *copy = xstrdup(prog), *copy2 = xstrdup(prog);
    char *dir = realpath(dirname(copy), NULL);
    char *res = NULL;
    const char *rel = dir ? inside(dir, top) : NULL;
    if (rel)
        res = xasprintf("%s%s%s/%s", wt, *rel ? "/" : "", rel, basename(copy2));
    else
        res = xstrdup(prog);
    free(dir);
    free(copy);
    free(copy2);
    return res;
}

/* Run the predicate on the commit checked out in the worktree. */
static int run_step(const char *self, const char *cfg_path, const char *wt)
{
    const char *argv[] = {self, "__bisect-step", cfg_path, NULL};
    bt_proc_result r;
    if (bt_proc_run(argv, wt, BT_PROC_NEWPGRP, &r) < 0)
        return -1;
    int code = bt_proc_exit_code(&r);
    bt_proc_result_free(&r);
    return code;
}

static int check_endpoint(int code, bool bad, const char *rev)
{
    const char *opt = bad ? "--bad" : "--good";
    if (got_signal)
        return BT_EXIT_INTERNAL;
    if (code == (bad ? BT_STEP_PRESENT : BT_STEP_ABSENT))
        return 0;
    if (code == (bad ? BT_STEP_ABSENT : BT_STEP_PRESENT)) {
        bt_warn(bad ? "the behaviour does not occur at %s %s: nothing to bisect"
                    : "the behaviour already occurs at %s %s: nothing to bisect",
                opt, rev);
        return 1;
    }
    if (code == BT_STEP_SKIP) {
        bt_warn("cannot test %s %s: the build fails (the predicate returns 125)", opt, rev);
        return 1;
    }
    bt_warn("testing %s %s failed (predicate exit status %d)", opt, rev, code);
    return BT_EXIT_INTERNAL;
}

static void report(const char *sha, const char *top, const char *outdir)
{
    const char *log_argv[] = {"git", "log", "-1", "--no-show-signature", "--date=short",
                              "--format=%H%x1f%s%x1f%an%x1f%ae%x1f%ad", sha, "--", NULL};
    char *info = bt_proc_output(log_argv, top, NULL);
    char *f[5] = {0};
    if (info) {
        char *p = info;
        for (int i = 0; i < 5 && p; i++) {
            f[i] = p;
            p = strchr(p, '\x1f');
            if (p)
                *p++ = '\0';
        }
    }
    printf("first bad commit: %s\n", sha);
    if (f[4])
        printf("    %s\n    %s <%s>, %s\n", f[1], f[2], f[3], f[4]);
    free(info);

    char *match_path = xasprintf("%s/match-%s.json", outdir, sha);
    char *text = read_file(match_path);
    free(match_path);
    jv *ev = text ? jv_parse(text, NULL) : NULL;
    free(text);
    if (ev) {
        printf("behaviour: %s\n", jv_str(jv_get(ev, "call")) ? jv_str(jv_get(ev, "call")) : "?");
        const jv *loc = jv_get(ev, "location");
        if (!jv_is_null(loc)) {
            const char *fn = jv_str(jv_get(loc, "function"));
            printf("    <- %s:%lld %s()", jv_str(jv_get(loc, "file")) ? jv_str(jv_get(loc, "file")) : "?",
                   (long long)jv_int(jv_get(loc, "line"), 0), fn ? fn : "??");
            const jv *b = jv_get(ev, "blame");
            if (!jv_is_null(b) && !jv_bool(jv_get(b, "uncommitted"), false)) {
                const char *commit = jv_str(jv_get(b, "commit"));
                const char *summary = jv_str(jv_get(b, "summary"));
                const char *author = jv_str(jv_get(b, "author"));
                const char *date = jv_str(jv_get(b, "date"));
                printf("  <- %.7s \"%s\" (%s, %s)", commit ? commit : "?", summary ? summary : "",
                       author ? author : "?", date ? date : "?");
            }
            putchar('\n');
        } else {
            printf("    <- <no frame in repo>\n");
        }
        jv_free(ev);
    }
    fflush(stdout);
}

/* Outcome of `git bisect run`. The answer is read from refs/bisect/bad
 * (per worktree) rather than from git's messages, whose wording changes
 * between versions ("first bad commit", "first 'bad' commit"). Only the
 * "only skipped commits left" case needs the text, to list candidates.
 * Returns 0 with *sha set, 1 if undecidable (candidates printed), -1. */
static int bisect_outcome(const bt_proc_result *r, const char *wt, char **sha)
{
    *sha = NULL;
    const char *out = r->out;
    const char *any = strstr(out, "could be any of:");
    if (any || strstr(out, "skip'ped commits left")) {
        bt_warn("only untestable (skipped) commits are left; the behaviour appeared in one of:");
        const char *start = any ? strchr(any, '\n') : NULL;
        if (start) {
            const char *end = strstr(start, "We cannot bisect more!");
            char *list = xstrndup(start + 1, end ? (size_t)(end - start - 1) : strlen(start + 1));
            print_tail(list, 1000);
            free(list);
        }
        return 1;
    }
    if (!bt_proc_ok(r))
        return -1;
    const char *argv[] = {"git", "rev-parse", "--verify", "--quiet", "refs/bisect/bad", NULL};
    *sha = bt_proc_output(argv, wt, NULL);
    return *sha && strlen(*sha) == 40 ? 0 : -1;
}

static void bisect_usage(void)
{
    fprintf(stderr,
            "usage: blametrace bisect --good REV --bad REV --match ERE [options] -- program [args...]\n"
            "\n"
            "Finds the first commit where the program issues a syscall whose\n"
            "normalized signature (as `diff` prints it, e.g.\n"
            "'connect(127.0.0.1:<eport>) = ok') matches ERE. Runs `git bisect run`\n"
            "in a temporary worktree; the current checkout is not touched.\n"
            "\n"
            "  --good REV            a commit without the behaviour\n"
            "  --bad REV             a commit with the behaviour\n"
            "  --match ERE           POSIX extended regex on the event key\n"
            "  --build CMD           build command, run with `sh -c` in the worktree;\n"
            "                        a failing build skips the commit (exit 125)\n"
            "  --repo DIR            repository (default: the current directory)\n"
            "  --rule, --rules, --no-default-rules   normalization, as for diff\n"
            "  --extra               also trace unlink/rename\n"
            "\n"
            "The program runs from the worktree directory matching the current\n"
            "directory. Exit status: 0 found, 1 no answer, 2 usage error.\n");
}

int bt_cmd_bisect(int argc, char **argv)
{
    enum { OPT_GOOD = 256, OPT_BAD, OPT_BUILD, OPT_MATCH, OPT_REPO, OPT_RULE, OPT_RULES, OPT_NO_DEFAULTS, OPT_EXTRA };
    static const struct option longopts[] = {
        {"good", required_argument, NULL, OPT_GOOD},
        {"bad", required_argument, NULL, OPT_BAD},
        {"build", required_argument, NULL, OPT_BUILD},
        {"match", required_argument, NULL, OPT_MATCH},
        {"repo", required_argument, NULL, OPT_REPO},
        {"rule", required_argument, NULL, OPT_RULE},
        {"rules", required_argument, NULL, OPT_RULES},
        {"no-default-rules", no_argument, NULL, OPT_NO_DEFAULTS},
        {"extra", no_argument, NULL, OPT_EXTRA},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };
    const char *good = NULL, *bad = NULL, *repo = ".";
    bisect_cfg c;
    memset(&c, 0, sizeof c);
    c.defaults = true;
    c.rules = xcalloc((size_t)argc + 1, sizeof *c.rules);
    int status = BT_EXIT_USAGE;
    char *top = NULL, *good_sha = NULL, *bad_sha = NULL, *self = NULL, *tmp = NULL, *cfg_path = NULL;
    char *cwd = NULL, *top_raw = NULL;
    bool wt_added = false, handlers = false;
    struct sigaction old[BT_ARRAY_LEN(handled_signals)];

    optind = 1;
    int opt;
    while ((opt = getopt_long(argc, argv, "+h", longopts, NULL)) != -1) {
        switch (opt) {
        case OPT_GOOD: good = optarg; break;
        case OPT_BAD: bad = optarg; break;
        case OPT_BUILD:
            free(c.build);
            c.build = xstrdup(optarg);
            break;
        case OPT_MATCH:
            free(c.match);
            c.match = xstrdup(optarg);
            break;
        case OPT_REPO: repo = optarg; break;
        case OPT_RULE:
        case OPT_RULES: {
            rule_src *r = &c.rules[c.nrules++];
            r->is_file = opt == OPT_RULES;
            /* Rules files are read by the predicate, from another cwd. */
            r->value = r->is_file ? realpath(optarg, NULL) : xstrdup(optarg);
            if (!r->value) {
                bt_warn_errno("cannot open rules file '%s'", optarg);
                goto out;
            }
            break;
        }
        case OPT_NO_DEFAULTS: c.defaults = false; break;
        case OPT_EXTRA: c.extra = true; break;
        case 'h':
            bisect_usage();
            status = 0;
            goto out;
        default:
            bisect_usage();
            goto out;
        }
    }
    if (!good || !bad || !c.match) {
        bt_warn("bisect: --good, --bad and --match are required");
        bisect_usage();
        goto out;
    }
    if (optind < argc && strcmp(argv[optind - 1], "--") != 0 && argv[optind][0] == '-') {
        bt_warn("unexpected option '%s'", argv[optind]);
        goto out;
    }
    if (optind >= argc) {
        bt_warn("bisect: no program given (use -- program [args...])");
        bisect_usage();
        goto out;
    }
    if (c.build && !*c.build) {
        bt_warn("bisect: --build must not be empty");
        goto out;
    }
    {
        regex_t re;
        if (compile_match(c.match, &re) < 0)
            goto out;
        regfree(&re);
        bt_normalizer *n = make_normalizer(&c);
        if (!n)
            goto out;
        bt_normalizer_free(n);
    }

    char *err = NULL;
    const char *top_argv[] = {"git", "rev-parse", "--show-toplevel", NULL};
    top_raw = bt_proc_output(top_argv, repo, &err);
    if (!top_raw || !(top = realpath(top_raw, NULL))) {
        bt_warn("'%s' is not in a git work tree%s%s", repo, err && *err ? ": " : "", err ? err : "");
        free(err);
        goto out;
    }
    if (!(good_sha = resolve_commit(good, top)) || !(bad_sha = resolve_commit(bad, top)))
        goto out;
    if (strcmp(good_sha, bad_sha) == 0) {
        bt_warn("--good and --bad name the same commit");
        goto out;
    }

    status = BT_EXIT_INTERNAL;
    self = realpath("/proc/self/exe", NULL);
    cwd = getcwd(NULL, 0);
    if (!self || !cwd) {
        bt_warn_errno(!self ? "cannot find the blametrace executable" : "getcwd");
        goto out;
    }
    const char *sub = inside(cwd, top);
    c.subdir = xstrdup(sub ? sub : "");
    const char *lc = getenv("LC_ALL");
    c.lc_all = lc ? xstrdup(lc) : NULL;

    const char *tmpdir = getenv("TMPDIR");
    tmp = xasprintf("%s/blametrace-bisect.XXXXXX", tmpdir && *tmpdir ? tmpdir : "/tmp");
    if (!mkdtemp(tmp)) {
        bt_warn_errno("cannot create a temporary directory");
        free(tmp);
        tmp = NULL;
        goto out;
    }
    c.outdir = xstrdup(tmp);
    c.worktree = xasprintf("%s/worktree", tmp);
    c.argc = (size_t)(argc - optind);
    c.argv = xcalloc(c.argc + 1, sizeof *c.argv);
    c.argv[0] = map_program(argv[optind], top, c.worktree);
    for (size_t i = 1; i < c.argc; i++)
        c.argv[i] = xstrdup(argv[optind + (int)i]);
    cfg_path = xasprintf("%s/config.json", tmp);
    if (cfg_save(&c, cfg_path) < 0)
        goto out;

    /* From here on, an interruption still removes the worktree. */
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    for (size_t i = 0; i < BT_ARRAY_LEN(handled_signals); i++) {
        if (sigaction(handled_signals[i], &sa, &old[i]) < 0) {
            bt_warn_errno("sigaction");
            for (size_t j = 0; j < i; j++)
                sigaction(handled_signals[j], &old[j], NULL);
            goto out;
        }
    }
    handlers = true;

    const char *add_argv[] = {"git", "worktree", "add", "--detach", "--quiet", c.worktree, bad_sha, NULL};
    if (got_signal || git_run(add_argv, top, NULL) < 0)
        goto out;
    wt_added = true;

    /* Check the endpoints first: bisecting with wrong ones would give
     * a meaningless answer. */
    fprintf(stderr, "bisect: checking --bad %s and --good %s\n", bad, good);
    int s = check_endpoint(run_step(self, cfg_path, c.worktree), true, bad);
    if (s) {
        status = s;
        goto out;
    }
    const char *co_argv[] = {"git", "checkout", "--quiet", "--detach", good_sha, "--", NULL};
    if (got_signal || git_run(co_argv, c.worktree, NULL) < 0)
        goto out;
    s = check_endpoint(run_step(self, cfg_path, c.worktree), false, good);
    if (s) {
        status = s;
        goto out;
    }

    const char *start_argv[] = {"git", "bisect", "start", bad_sha, good_sha, "--", NULL};
    if (got_signal || git_run(start_argv, c.worktree, NULL) < 0)
        goto out;
    /* git quotes each argument before handing the command to its shell. */
    const char *run_argv[] = {"git", "bisect", "run", self, "__bisect-step", cfg_path, NULL};
    bt_proc_result r;
    if (got_signal || bt_proc_run(run_argv, c.worktree, BT_PROC_CAPTURE | BT_PROC_PASS_STDERR | BT_PROC_NEWPGRP, &r) < 0)
        goto out;
    if (got_signal) {
        bt_proc_result_free(&r);
        goto out;
    }
    char *first_bad = NULL;
    int p = bisect_outcome(&r, c.worktree, &first_bad);
    if (p == 0) {
        report(first_bad, top, tmp);
        status = 0;
    } else if (p == 1) {
        status = 1;
    } else {
        bt_warn("git bisect run failed (exit %d)", bt_proc_exit_code(&r));
        print_tail(r.out, 20);
    }
    free(first_bad);
    bt_proc_result_free(&r);

out:
    cleaning = 1;
    if (wt_added) {
        const char *rm_argv[] = {"git", "worktree", "remove", "--force", c.worktree, NULL};
        bt_proc_result rr;
        if (bt_proc_run(rm_argv, top, BT_PROC_CAPTURE | BT_PROC_NEWPGRP, &rr) < 0 || !bt_proc_ok(&rr))
            rm_rf(c.worktree);
        bt_proc_result_free(&rr);
        const char *prune_argv[] = {"git", "worktree", "prune", NULL};
        if (bt_proc_run(prune_argv, top, BT_PROC_CAPTURE | BT_PROC_NEWPGRP, &rr) < 0 || !bt_proc_ok(&rr))
            bt_warn("warning: 'git worktree prune' failed in %s", top);
        bt_proc_result_free(&rr);
    }
    if (tmp)
        rm_rf(tmp);
    if (handlers)
        for (size_t i = 0; i < BT_ARRAY_LEN(handled_signals); i++)
            sigaction(handled_signals[i], &old[i], NULL);
    free(top);
    free(top_raw);
    free(good_sha);
    free(bad_sha);
    free(self);
    free(cwd);
    free(tmp);
    free(cfg_path);
    cfg_free(&c);
    if (got_signal) {
        int sig = got_signal;
        bt_warn("interrupted by signal %d; worktree removed", sig);
        signal(sig, SIG_DFL);
        raise(sig);
        return 128 + sig;
    }
    return status;
}
