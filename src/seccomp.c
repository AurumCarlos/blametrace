#include "seccomp.h"

#include <errno.h>
#include <linux/seccomp.h>
#include <stdlib.h>
#include <sys/prctl.h>

#include "common.h"
#include "syscalls.h"

/* Offsets in struct seccomp_data (linux/seccomp.h). */
#define OFF_NR 0
#define OFF_ARCH 4

static void add_nr(long *v, size_t *n, long nr)
{
    for (size_t i = 0; i < *n; i++)
        if (v[i] == nr)
            return;
    v[(*n)++] = nr;
}

struct sock_filter *bt_seccomp_build(bool file_ops, size_t *len)
{
    size_t count = bt_syscall_count();
    long *nrs = xcalloc(count + 1, sizeof *nrs);
    size_t nnr = 0;
    for (size_t i = 0; i < count; i++) {
        const bt_syscall_desc *d = bt_syscall_at(i);
        if (bt_syscall_enabled(d, file_ops))
            add_nr(nrs, &nnr, d->nr);
    }
    add_nr(nrs, &nnr, BT_NR_IO_URING_SETUP);

    /* Layout:
     *   0  A = arch
     *   1  if A == X86_64 goto 3
     *   2  return TRACE                  (i386 / other ABI)
     *   3  A = nr
     *   4  if A >= X32 bit goto TRACE    (x32: same numbers + 0x40000000)
     *   5.. if A == nr_i goto TRACE
     *   n-2 return ALLOW
     *   n-1 return TRACE
     * Jump offsets are 8-bit: the table is far below that limit. */
    size_t n = 5 + nnr + 2;
    struct sock_filter *f = xcalloc(n, sizeof *f);
    size_t trace = n - 1, k = 0;
    f[k++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, OFF_ARCH);
    f[k++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, BT_AUDIT_ARCH_X86_64, 1, 0);
    f[k++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRACE);
    f[k++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, OFF_NR);
    f[k] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, BT_X32_SYSCALL_BIT, (__u8)(trace - k - 1), 0);
    k++;
    for (size_t i = 0; i < nnr; i++, k++)
        f[k] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (__u32)nrs[i], (__u8)(trace - k - 1), 0);
    f[k++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    f[k++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRACE);
    if (k != n || n > 200)
        bt_die("internal error: seccomp filter layout");
    free(nrs);
    *len = n;
    return f;
}

int bt_seccomp_install(bool file_ops)
{
    size_t n;
    struct sock_filter *f = bt_seccomp_build(file_ops, &n);
    struct sock_fprog prog = {.len = (unsigned short)n, .filter = f};
    /* Required to install a filter without CAP_SYS_ADMIN; it also means
     * that setuid/setgid bits and file capabilities are ignored by every
     * execve that follows (see docs/DESIGN.md). */
    int rc = prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
    if (rc == 0)
        rc = prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog, 0, 0);
    int e = errno;
    free(f);
    errno = e;
    return rc;
}
