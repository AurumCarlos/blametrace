#include <errno.h>
#include <fcntl.h>
#include <linux/seccomp.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include "minitest.h"
#include "seccomp.h"
#include "syscalls.h"

#define AUDIT_ARCH_I386_ 0x40000003u

/* Minimal classic-BPF interpreter for the instructions the generator
 * emits (LD W ABS, JEQ/JGE K, RET K), so every path of the filter can be
 * checked without the kernel. Returns 0xdead on anything unexpected. */
static uint32_t run_filter(const struct sock_filter *f, size_t n, uint32_t arch, uint32_t nr)
{
    uint32_t data[2] = {nr, arch}; /* struct seccomp_data: nr, arch, ... */
    uint32_t a = 0;
    for (size_t pc = 0; pc < n; pc++) {
        const struct sock_filter *i = &f[pc];
        switch (i->code) {
        case BPF_LD | BPF_W | BPF_ABS:
            if (i->k != 0 && i->k != 4)
                return 0xdead;
            a = data[i->k / 4];
            break;
        case BPF_JMP | BPF_JEQ | BPF_K:
            pc += a == i->k ? i->jt : i->jf;
            break;
        case BPF_JMP | BPF_JGE | BPF_K:
            pc += a >= i->k ? i->jt : i->jf;
            break;
        case BPF_RET | BPF_K:
            return i->k;
        default:
            return 0xdead;
        }
    }
    return 0xdead; /* fell off the end */
}

static void test_filter_paths(void)
{
    for (int file_ops = 0; file_ops <= 1; file_ops++) {
        size_t n;
        struct sock_filter *f = bt_seccomp_build(file_ops, &n);
        /* Every syscall of the table: traced iff enabled. */
        for (size_t i = 0; i < bt_syscall_count(); i++) {
            const bt_syscall_desc *d = bt_syscall_at(i);
            uint32_t want = bt_syscall_enabled(d, file_ops) ? SECCOMP_RET_TRACE : SECCOMP_RET_ALLOW;
            uint32_t got = run_filter(f, n, BT_AUDIT_ARCH_X86_64, (uint32_t)d->nr);
            if (got != want)
                fprintf(stderr, "%s (file_ops=%d): got %#x\n", d->name, file_ops, got);
            CHECK(got == want);
        }
        CHECK(run_filter(f, n, BT_AUDIT_ARCH_X86_64, BT_NR_IO_URING_SETUP) == SECCOMP_RET_TRACE);
        /* Untraced syscalls run freely. */
        static const uint32_t free_nrs[] = {0 /* read */, 1 /* write */, 39 /* getpid */, 60, 231, 56, 435};
        for (size_t i = 0; i < sizeof free_nrs / sizeof free_nrs[0]; i++)
            CHECK(run_filter(f, n, BT_AUDIT_ARCH_X86_64, free_nrs[i]) == SECCOMP_RET_ALLOW);
        /* x32 (same numbers | 0x40000000) and i386 never slip through as
         * ALLOW: the tracer gets to see (and report) them. */
        CHECK(run_filter(f, n, BT_AUDIT_ARCH_X86_64, 257 | BT_X32_SYSCALL_BIT) == SECCOMP_RET_TRACE);
        CHECK(run_filter(f, n, BT_AUDIT_ARCH_X86_64, 39 | BT_X32_SYSCALL_BIT) == SECCOMP_RET_TRACE);
        CHECK(run_filter(f, n, BT_AUDIT_ARCH_X86_64, 0xffffffffu) == SECCOMP_RET_TRACE);
        CHECK(run_filter(f, n, AUDIT_ARCH_I386_, 5 /* i386 open */) == SECCOMP_RET_TRACE);
        CHECK(run_filter(f, n, AUDIT_ARCH_I386_, 20 /* i386 getpid */) == SECCOMP_RET_TRACE);
        free(f);
    }
}

/* In a child without a tracer, SECCOMP_RET_TRACE makes the syscall fail
 * with ENOSYS: shows which syscalls the real kernel filter catches. */
static int child_check(int file_ops)
{
    /* An outer filter (a container's) that refuses a syscall wins over
     * SECCOMP_RET_TRACE: the refusal must then be unchanged. */
    errno = 0;
    long before = syscall(BT_NR_IO_URING_SETUP, 0, NULL);
    int refused = before == -1 && errno == EPERM;
    if (bt_seccomp_install(file_ops) < 0)
        return 10;
    errno = 0;
    if (syscall(SYS_openat, AT_FDCWD, "/", O_RDONLY) != -1 || errno != ENOSYS)
        return 11;
    if (syscall(SYS_getpid) <= 0)
        return 12;
    errno = 0;
    if (syscall(BT_NR_IO_URING_SETUP, 0, NULL) != -1 ||
        (errno != ENOSYS && !(refused && errno == EPERM)))
        return 13;
    errno = 0;
    long r = syscall(SYS_unlink, "/nonexistent/bt-seccomp-test");
    if (file_ops ? (r != -1 || errno != ENOSYS) : (r != -1 || errno != ENOENT))
        return 14;
    return 0;
}

static void test_filter_kernel(void)
{
    for (int file_ops = 0; file_ops <= 1; file_ops++) {
        pid_t pid = fork();
        CHECK(pid >= 0);
        if (pid == 0)
            _exit(child_check(file_ops));
        int st = 0;
        CHECK(waitpid(pid, &st, 0) == pid);
        if (!WIFEXITED(st) || WEXITSTATUS(st) != 0)
            fprintf(stderr, "seccomp child (file_ops=%d): status %#x\n", file_ops, (unsigned)st);
        CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    }
}

void suite_seccomp(void)
{
    test_filter_paths();
    test_filter_kernel();
}
