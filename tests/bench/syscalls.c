/* Benchmark workload: many syscalls blametrace does not intercept (a file
 * read in 16-byte blocks, then getpid in a loop) and a few openat.
 * usage: bench_syscalls [READS [GETPIDS [OPENS]]] */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/syscall.h>
#include <unistd.h>

static long arg(int argc, char **argv, int i, long def)
{
    return i < argc ? strtol(argv[i], NULL, 10) : def;
}

int main(int argc, char **argv)
{
    long reads = arg(argc, argv, 1, 200000);
    long getpids = arg(argc, argv, 2, 200000);
    long opens = arg(argc, argv, 3, 100);
    char buf[16];

    int fd = open("/dev/zero", O_RDONLY);
    if (fd < 0) {
        perror("/dev/zero");
        return 1;
    }
    for (long i = 0; i < reads; i++) {
        if (read(fd, buf, sizeof buf) != (ssize_t)sizeof buf) {
            perror("read");
            return 1;
        }
    }
    close(fd);
    for (long i = 0; i < getpids; i++)
        syscall(SYS_getpid);
    for (long i = 0; i < opens; i++) {
        fd = open("/dev/null", O_RDONLY);
        if (fd < 0) {
            perror("/dev/null");
            return 1;
        }
        close(fd);
    }
    return 0;
}
