/* uring - test program: calls io_uring_setup twice from the main thread,
 * once from another thread and once from a child process. The calls are
 * made directly, without liburing. Their result does not matter: io_uring
 * may be disabled on the test machine. */
#include <pthread.h>
#include <string.h>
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

int main(void)
{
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
