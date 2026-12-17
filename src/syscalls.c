#include "syscalls.h"

#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "decode.h"

#define A(k, n) {BT_ARG_##k, n, false, -1}
#define AH(k, n) {BT_ARG_##k, n, true, -1}
#define ASA(n, len) {BT_ARG_SOCKADDR, n, false, len}

/* x86-64 numbers (arch/x86/entry/syscalls/syscall_64.tbl). */
static const bt_syscall_desc table[] = {
    {2, "open", BT_GROUP_CORE, 3, {A(PATH, "pathname"), A(OPEN_FLAGS, "flags"), A(MODE, "mode")}},
    {257, "openat", BT_GROUP_CORE, 4,
     {A(FD, "dirfd"), A(PATH, "pathname"), A(OPEN_FLAGS, "flags"), A(MODE, "mode")}},
    {42, "connect", BT_GROUP_CORE, 3, {AH(FD, "sockfd"), ASA("addr", 2), AH(INT, "addrlen")}},
    {59, "execve", BT_GROUP_CORE, 2, {A(PATH, "pathname"), A(ARGV, "argv")}},
    {322, "execveat", BT_GROUP_CORE, 4,
     {A(FD, "dirfd"), A(PATH, "pathname"), A(ARGV, "argv"), A(HEX, "flags")}},
    {87, "unlink", BT_GROUP_FILE, 1, {A(PATH, "pathname")}},
    {263, "unlinkat", BT_GROUP_FILE, 3, {A(FD, "dirfd"), A(PATH, "pathname"), A(HEX, "flags")}},
    {82, "rename", BT_GROUP_FILE, 2, {A(PATH, "oldpath"), A(PATH, "newpath")}},
    {264, "renameat", BT_GROUP_FILE, 4,
     {A(FD, "olddirfd"), A(PATH, "oldpath"), A(FD, "newdirfd"), A(PATH, "newpath")}},
    {316, "renameat2", BT_GROUP_FILE, 5,
     {A(FD, "olddirfd"), A(PATH, "oldpath"), A(FD, "newdirfd"), A(PATH, "newpath"), A(HEX, "flags")}},
};

const bt_syscall_desc *bt_syscall_lookup(long nr)
{
    for (size_t i = 0; i < BT_ARRAY_LEN(table); i++)
        if (table[i].nr == nr)
            return &table[i];
    return NULL;
}

size_t bt_syscall_count(void)
{
    return BT_ARRAY_LEN(table);
}

const bt_syscall_desc *bt_syscall_at(size_t i)
{
    return i < BT_ARRAY_LEN(table) ? &table[i] : NULL;
}

bool bt_syscall_enabled(const bt_syscall_desc *d, bool file_ops)
{
    return d->group == BT_GROUP_CORE || (d->group == BT_GROUP_FILE && file_ops);
}

const bt_syscall_desc *bt_syscall_by_name(const char *name)
{
    for (size_t i = 0; i < BT_ARRAY_LEN(table); i++)
        if (strcmp(table[i].name, name) == 0)
            return &table[i];
    return NULL;
}

void bt_syscall_decode(const bt_syscall_desc *d, pid_t tid, const uint64_t raw[6], bt_event *ev)
{
    ev->nr = d->nr;
    ev->name = d->name;
    ev->nargs = d->nargs;
    for (int i = 0; i < d->nargs; i++) {
        const bt_argspec *s = &d->args[i];
        bt_arg *a = &ev->args[i];
        memset(a, 0, sizeof *a);
        a->name = s->name;
        a->kind = s->kind;
        a->raw = raw[i];
        a->hidden = s->hidden;
        switch (s->kind) {
        case BT_ARG_PATH:
            if (raw[i] && bt_read_string(tid, raw[i], BT_STR_MAX, &a->str, &a->truncated) < 0)
                a->fault = true;
            break;
        case BT_ARG_ARGV:
            if (raw[i] && bt_read_argv(tid, raw[i], &a->argv, &a->truncated) < 0)
                a->fault = true;
            break;
        case BT_ARG_SOCKADDR: {
            unsigned char buf[sizeof(struct sockaddr_storage)];
            uint64_t len = raw[s->len_arg];
            if (len > sizeof buf)
                len = sizeof buf;
            ssize_t n = raw[i] && len ? bt_read_mem(tid, raw[i], buf, (size_t)len) : -1;
            if (n < 0) {
                a->fault = true;
                break;
            }
            bt_decode_sockaddr(buf, (size_t)n, &a->sa);
            break;
        }
        default:
            break;
        }
    }
    /* open/openat: the mode is garbage unless O_CREAT/O_TMPFILE. */
    if (d->nr == 2 || d->nr == 257) {
        int fi = d->nr == 2 ? 1 : 2;
        if (!bt_open_flags_use_mode(raw[fi]))
            ev->nargs--;
    }
}
