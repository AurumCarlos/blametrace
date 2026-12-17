/* seccomp.h - the seccomp-BPF filter that makes the kernel stop the
 * tracee only on the syscalls blametrace intercepts, instead of on every
 * syscall entry and exit. The filter is generated from the syscall table
 * (syscalls.h), the same one the decoder uses. */
#ifndef BT_SECCOMP_H
#define BT_SECCOMP_H

#include <linux/filter.h>
#include <stdbool.h>
#include <stddef.h>

#define BT_AUDIT_ARCH_X86_64 0xC000003Eu
#define BT_X32_SYSCALL_BIT 0x40000000u

/* Build the filter program: SECCOMP_RET_TRACE for the enabled syscalls of
 * the table, io_uring_setup, any non-x86-64 ABI (i386, x32: the tracer
 * reports them), SECCOMP_RET_ALLOW otherwise. Returns a malloc'd array of
 * *len instructions. */
struct sock_filter *bt_seccomp_build(bool file_ops, size_t *len);

/* Install the filter on the calling thread (and its future children):
 * PR_SET_NO_NEW_PRIVS, then PR_SET_SECCOMP. Meant for the traced child
 * before execve. Returns 0, or -1 with errno set. */
int bt_seccomp_install(bool file_ops);

#endif
