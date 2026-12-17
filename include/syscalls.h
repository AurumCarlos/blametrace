/* syscalls.h - table of the x86-64 syscalls blametrace intercepts and the
 * shape of their arguments. */
#ifndef BT_SYSCALLS_H
#define BT_SYSCALLS_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

#include "event.h"

typedef enum {
    BT_GROUP_CORE,  /* openat/open, connect, execve/execveat: always on */
    BT_GROUP_FILE,  /* unlink*, rename*: --extra */
} bt_sys_group;

typedef struct {
    bt_arg_kind kind;
    const char *name;
    bool hidden;     /* omitted from the compact text form */
    int len_arg;     /* BT_ARG_SOCKADDR: index of the length argument */
} bt_argspec;

typedef struct {
    long nr;
    const char *name;
    bt_sys_group group;
    int nargs;
    bt_argspec args[BT_MAX_ARGS];
} bt_syscall_desc;

/* NULL if nr is not a syscall blametrace knows about. */
const bt_syscall_desc *bt_syscall_lookup(long nr);
const bt_syscall_desc *bt_syscall_by_name(const char *name);

/* Fill ev->args from the raw register values, reading pointers from the
 * (stopped) tracee tid. */
void bt_syscall_decode(const bt_syscall_desc *d, pid_t tid, const uint64_t raw[6], bt_event *ev);

#endif
