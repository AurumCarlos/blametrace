/* decode.h - decoding syscall arguments: reading tracee memory with
 * process_vm_readv, and pure formatters (open flags, sockaddr, errno)
 * that are unit-tested without any tracee. */
#ifndef BT_DECODE_H
#define BT_DECODE_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "common.h"
#include "event.h"

#define BT_STR_MAX 4096   /* longest string read from the tracee */
#define BT_ARGV_MAX 64    /* most execve arguments recorded */

/* Read up to len bytes at addr in pid. Never crosses into an unreadable
 * page: returns the number of bytes read (possibly short), or -1 if not
 * even the first byte is readable. */
ssize_t bt_read_mem(pid_t pid, uint64_t addr, void *buf, size_t len);

/* Read a NUL-terminated string of at most max bytes. Returns 0 and a
 * malloc'd string (*truncated set if cut), or -1 on fault. */
int bt_read_string(pid_t pid, uint64_t addr, size_t max, char **out, bool *truncated);

/* Read a NULL-terminated array of string pointers (execve argv). */
int bt_read_argv(pid_t pid, uint64_t addr, char ***out, bool *truncated);
void bt_free_argv(char **argv);

/* Decode a raw sockaddr buffer of len bytes. */
void bt_decode_sockaddr(const void *buf, size_t len, bt_sockaddr *out);
/* "127.0.0.1:8080", "[::1]:22", "unix:/run/x.sock", "unix:@abstract" */
void bt_format_sockaddr(const bt_sockaddr *sa, strbuf *sb);
const char *bt_family_name(int family);

/* "O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC" (x86-64 kernel values). */
void bt_format_open_flags(uint64_t flags, strbuf *sb);
/* True if the open flags make the kernel look at the mode argument. */
bool bt_open_flags_use_mode(uint64_t flags);

/* C-style quoted string with escapes for non-printable bytes. */
void bt_format_quoted(const char *s, strbuf *sb);

/* "ENOENT" (or "E123" when unknown). */
const char *bt_errno_name(int err, char buf[16]);

#endif
