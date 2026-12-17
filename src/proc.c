#include "proc.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common.h"

static void close_fd(int *fd)
{
    if (*fd >= 0) {
        close(*fd);
        *fd = -1;
    }
}

/* In the child: report errno to the parent through the exec-status pipe
 * and leave without running atexit handlers or flushing stdio. */
static _Noreturn void child_fail(int errfd)
{
    int e = errno;
    (void)bt_write_all(errfd, &e, sizeof e);
    _exit(127);
}

volatile sig_atomic_t bt_proc_child_pgrp;

static void child_setup(int in, int out, int err, int errfd, const char *cwd, unsigned flags)
{
    if ((flags & BT_PROC_NEWPGRP) && setpgid(0, 0) < 0)
        child_fail(errfd);
    if (dup2(in, STDIN_FILENO) < 0 || dup2(out, STDOUT_FILENO) < 0 || dup2(err, STDERR_FILENO) < 0)
        child_fail(errfd);
    if (cwd && chdir(cwd) < 0)
        child_fail(errfd);
    /* Stable, parseable messages from git. */
    if (!(flags & BT_PROC_KEEP_ENV) && setenv("LC_ALL", "C", 1) < 0)
        child_fail(errfd);
}

static int drain(int *outfd, int *errfd, strbuf *out, strbuf *err)
{
    while (*outfd >= 0 || *errfd >= 0) {
        struct pollfd p[2];
        nfds_t n = 0;
        int *which[2];
        strbuf *dest[2];
        if (*outfd >= 0) {
            p[n].fd = *outfd;
            p[n].events = POLLIN;
            which[n] = outfd;
            dest[n++] = out;
        }
        if (*errfd >= 0) {
            p[n].fd = *errfd;
            p[n].events = POLLIN;
            which[n] = errfd;
            dest[n++] = err;
        }
        if (poll(p, n, -1) < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        for (nfds_t i = 0; i < n; i++) {
            if (!p[i].revents)
                continue;
            char buf[4096];
            ssize_t r = read(*which[i], buf, sizeof buf);
            if (r < 0) {
                if (errno == EINTR || errno == EAGAIN)
                    continue;
                return -1;
            }
            if (r == 0)
                close_fd(which[i]);
            else
                sb_addn(dest[i], buf, (size_t)r);
        }
    }
    return 0;
}

int bt_proc_run(const char *const argv[], const char *cwd, unsigned flags, bt_proc_result *res)
{
    memset(res, 0, sizeof *res);
    int outp[2] = {-1, -1}, errp[2] = {-1, -1}, execp[2] = {-1, -1};
    int devnull = -1;
    int rc = -1;
    bool capture = flags & BT_PROC_CAPTURE;
    bool capture_err = capture && !(flags & BT_PROC_PASS_STDERR);
    bool newpgrp = flags & BT_PROC_NEWPGRP;
    sigset_t block, oldmask;

    devnull = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (devnull < 0) {
        bt_warn_errno("open /dev/null");
        return -1;
    }
    if ((capture && pipe2(outp, O_CLOEXEC) < 0) || (capture_err && pipe2(errp, O_CLOEXEC) < 0) ||
        pipe2(execp, O_CLOEXEC) < 0) {
        bt_warn_errno("pipe");
        goto out;
    }

    fflush(NULL); /* nothing buffered may be written twice */
    if (newpgrp) {
        /* No termination signal may slip in between fork() and the
         * publication of the child's process group. */
        sigemptyset(&block);
        sigaddset(&block, SIGINT);
        sigaddset(&block, SIGTERM);
        sigaddset(&block, SIGHUP);
        sigaddset(&block, SIGQUIT);
        if (sigprocmask(SIG_BLOCK, &block, &oldmask) < 0) {
            bt_warn_errno("sigprocmask");
            goto out;
        }
    }
    pid_t pid = fork();
    if (pid == 0) {
        if (newpgrp && sigprocmask(SIG_SETMASK, &oldmask, NULL) < 0)
            child_fail(execp[1]);
        int o = STDOUT_FILENO, e = STDERR_FILENO;
        if (capture)
            o = outp[1];
        if (capture_err)
            e = errp[1];
        if (!capture && (flags & BT_PROC_QUIET))
            o = e = devnull;
        child_setup(devnull, o, e, execp[1], cwd, flags);
        execvp(argv[0], (char *const *)argv);
        child_fail(execp[1]);
    }
    if (newpgrp) {
        if (pid > 0) {
            /* Also from the parent, so that the group exists before the
             * handler may signal it (EACCES: the child already exec'd). */
            if (setpgid(pid, pid) < 0 && errno != EACCES && errno != ESRCH)
                bt_warn_errno("setpgid");
            bt_proc_child_pgrp = pid;
        }
        if (sigprocmask(SIG_SETMASK, &oldmask, NULL) < 0)
            bt_warn_errno("sigprocmask");
    }
    if (pid < 0) {
        bt_warn_errno("fork");
        goto out;
    }

    close_fd(&outp[1]);
    close_fd(&errp[1]);
    close_fd(&execp[1]);

    strbuf out = STRBUF_INIT, err = STRBUF_INIT;
    int drained = capture ? drain(&outp[0], &errp[0], &out, &err) : 0;

    /* Exec status: EOF means execvp succeeded (the pipe is CLOEXEC). */
    int child_errno = 0;
    ssize_t n;
    do
        n = read(execp[0], &child_errno, sizeof child_errno);
    while (n < 0 && errno == EINTR);

    int st;
    pid_t w;
    do
        w = waitpid(pid, &st, 0);
    while (w < 0 && errno == EINTR);
    if (newpgrp)
        bt_proc_child_pgrp = 0;
    if (w < 0) {
        bt_warn_errno("waitpid");
        sb_free(&out);
        sb_free(&err);
        goto out;
    }
    if (n == (ssize_t)sizeof child_errno) {
        errno = child_errno;
        bt_warn_errno("cannot run '%s'", argv[0]);
        sb_free(&out);
        sb_free(&err);
        goto out;
    }
    if (drained < 0)
        bt_warn_errno("reading output of '%s'", argv[0]);
    res->status = st;
    res->out_len = out.len;
    res->out = sb_detach(&out);
    res->err_len = err.len;
    res->err = sb_detach(&err);
    rc = 0;

out:
    close_fd(&outp[0]);
    close_fd(&outp[1]);
    close_fd(&errp[0]);
    close_fd(&errp[1]);
    close_fd(&execp[0]);
    close_fd(&execp[1]);
    close_fd(&devnull);
    return rc;
}

void bt_proc_result_free(bt_proc_result *res)
{
    free(res->out);
    free(res->err);
    memset(res, 0, sizeof *res);
}

bool bt_proc_ok(const bt_proc_result *res)
{
    return WIFEXITED(res->status) && WEXITSTATUS(res->status) == 0;
}

int bt_proc_exit_code(const bt_proc_result *res)
{
    if (WIFEXITED(res->status))
        return WEXITSTATUS(res->status);
    if (WIFSIGNALED(res->status))
        return 128 + WTERMSIG(res->status);
    return -1;
}

static char *trimmed(const char *s)
{
    while (*s == ' ' || *s == '\n' || *s == '\t')
        s++;
    size_t len = strlen(s);
    while (len && (s[len - 1] == '\n' || s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r'))
        len--;
    return xstrndup(s, len);
}

char *bt_proc_output(const char *const argv[], const char *cwd, char **errout)
{
    if (errout)
        *errout = NULL;
    bt_proc_result r;
    if (bt_proc_run(argv, cwd, BT_PROC_CAPTURE, &r) < 0)
        return NULL;
    char *ret = NULL;
    if (bt_proc_ok(&r))
        ret = trimmed(r.out);
    else if (errout)
        *errout = trimmed(r.err);
    bt_proc_result_free(&r);
    return ret;
}
