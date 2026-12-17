/* uring - test program: calls io_uring_setup twice from the main thread,
 * once from another thread and once from a child process. The calls are
 * made directly, without liburing. Their result does not matter: io_uring
 * may be disabled on the test machine.
 *
 * uring --refused: exit 0 if a seccomp filter already in place refuses
 * io_uring_setup, 1 if not. */
#include <errno.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <pthread.h>
#include <stddef.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef SYS_io_uring_setup
#define SYS_io_uring_setup 425
#endif

static void *setup(void *arg)
{
    char params[120]; /* struct io_uring_params */
    memset(params, 0, sizeof params);
    long fd = syscall(SYS_io_uring_setup, 1, params);
    if (fd >= 0)
        close((int)fd);
    return arg;
}

/* Without a tracer, SECCOMP_RET_TRACE fails with ENOSYS, unless another
 * filter has a stronger answer (an errno of its own, or a kill). */
static int refused(void)
{
    struct sock_filter f[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_io_uring_setup, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRACE),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog prog = {sizeof f / sizeof f[0], f};
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) < 0 ||
        prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog) < 0)
        return 0;
    errno = 0;
    return syscall(SYS_io_uring_setup, 0, NULL) == -1 && errno != ENOSYS;
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--refused") == 0)
        return refused() ? 0 : 1;
    setup(NULL);
    setup(NULL);
    pthread_t th;
    if (pthread_create(&th, NULL, setup, NULL) != 0)
        return 1;
    pthread_join(th, NULL);
    pid_t pid = fork();
    if (pid < 0)
        return 1;
    if (pid == 0) {
        setup(NULL);
        _exit(0);
    }
    int st;
    return waitpid(pid, &st, 0) == pid && st == 0 ? 0 : 1;
}
