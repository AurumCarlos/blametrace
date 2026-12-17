#include "decode.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <unistd.h>

static size_t page_size(void)
{
    static size_t ps;
    if (!ps) {
        long v = sysconf(_SC_PAGESIZE);
        ps = v > 0 ? (size_t)v : 4096;
    }
    return ps;
}

ssize_t bt_read_mem(pid_t pid, uint64_t addr, void *buf, size_t len)
{
    size_t done = 0;
    size_t ps = page_size();
    /* Read page by page: process_vm_readv fails as a whole on a partially
     * mapped iovec, so a string ending just before an unmapped page would
     * otherwise be unreadable. */
    while (done < len) {
        uint64_t cur = addr + done;
        size_t chunk = ps - (size_t)(cur % ps);
        if (chunk > len - done)
            chunk = len - done;
        struct iovec local = {(char *)buf + done, chunk};
        struct iovec remote = {(void *)(uintptr_t)cur, chunk};
        ssize_t n = process_vm_readv(pid, &local, 1, &remote, 1, 0);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        done += (size_t)n;
        if ((size_t)n < chunk)
            break;
    }
    return done ? (ssize_t)done : -1;
}

int bt_read_string(pid_t pid, uint64_t addr, size_t max, char **out, bool *truncated)
{
    strbuf sb = STRBUF_INIT;
    char tmp[256];
    *truncated = false;
    *out = NULL;
    while (sb.len < max) {
        size_t want = sizeof tmp;
        if (want > max - sb.len)
            want = max - sb.len;
        ssize_t n = bt_read_mem(pid, addr + sb.len, tmp, want);
        if (n <= 0) {
            if (sb.len == 0) {
                sb_free(&sb);
                return -1;
            }
            *truncated = true; /* unterminated but readable prefix */
            *out = sb_detach(&sb);
            return 0;
        }
        char *nul = memchr(tmp, '\0', (size_t)n);
        if (nul) {
            sb_addn(&sb, tmp, (size_t)(nul - tmp));
            *out = sb_detach(&sb);
            return 0;
        }
        sb_addn(&sb, tmp, (size_t)n);
    }
    *truncated = true;
    *out = sb_detach(&sb);
    return 0;
}

void bt_free_argv(char **argv)
{
    if (!argv)
        return;
    for (char **p = argv; *p; p++)
        free(*p);
    free(argv);
}

int bt_read_argv(pid_t pid, uint64_t addr, char ***out, bool *truncated)
{
    *out = NULL;
    *truncated = false;
    char **v = xcalloc(BT_ARGV_MAX + 1, sizeof *v);
    size_t n = 0;
    for (; n < BT_ARGV_MAX; n++) {
        uint64_t ptr;
        if (bt_read_mem(pid, addr + n * sizeof ptr, &ptr, sizeof ptr) != (ssize_t)sizeof ptr) {
            if (n == 0) {
                free(v);
                return -1;
            }
            *truncated = true;
            break;
        }
        if (!ptr)
            break;
        bool t;
        if (bt_read_string(pid, ptr, BT_STR_MAX, &v[n], &t) < 0) {
            v[n] = xstrdup("?");
            t = true;
        }
        if (t)
            *truncated = true;
    }
    if (n == BT_ARGV_MAX)
        *truncated = true;
    v[n] = NULL;
    *out = v;
    return 0;
}

const char *bt_family_name(int family)
{
    switch (family) {
    case AF_UNSPEC: return "AF_UNSPEC";
    case AF_UNIX: return "AF_UNIX";
    case AF_INET: return "AF_INET";
    case AF_INET6: return "AF_INET6";
    case AF_NETLINK: return "AF_NETLINK";
    case AF_PACKET: return "AF_PACKET";
    default: return NULL;
    }
}

void bt_decode_sockaddr(const void *buf, size_t len, bt_sockaddr *out)
{
    memset(out, 0, sizeof *out);
    sa_family_t fam;
    if (len < sizeof fam) {
        out->family = -1;
        out->truncated = true;
        return;
    }
    memcpy(&fam, buf, sizeof fam);
    out->family = fam;
    switch (fam) {
    case AF_INET: {
        struct sockaddr_in sin;
        if (len < sizeof sin) {
            out->truncated = true;
            return;
        }
        memcpy(&sin, buf, sizeof sin);
        inet_ntop(AF_INET, &sin.sin_addr, out->addr, sizeof out->addr);
        out->port = ntohs(sin.sin_port);
        break;
    }
    case AF_INET6: {
        struct sockaddr_in6 sin6;
        /* RFC 2133 sockaddr_in6 lacks sin6_scope_id: accept 24 bytes. */
        if (len < offsetof(struct sockaddr_in6, sin6_scope_id)) {
            out->truncated = true;
            return;
        }
        memset(&sin6, 0, sizeof sin6);
        memcpy(&sin6, buf, len < sizeof sin6 ? len : sizeof sin6);
        inet_ntop(AF_INET6, &sin6.sin6_addr, out->addr, sizeof out->addr);
        out->port = ntohs(sin6.sin6_port);
        break;
    }
    case AF_UNIX: {
        size_t off = offsetof(struct sockaddr_un, sun_path);
        size_t max = sizeof(((struct sockaddr_un *)0)->sun_path);
        if (len <= off) {
            out->unnamed = true;
            return;
        }
        const char *p = (const char *)buf + off;
        size_t plen = len - off;
        if (plen > max)
            plen = max;
        if (p[0] == '\0') {
            /* Abstract: name is the remaining bytes, not NUL-terminated. */
            out->abstract = true;
            p++;
            plen--;
        } else {
            plen = strnlen(p, plen);
        }
        if (plen >= sizeof out->path)
            plen = sizeof out->path - 1;
        for (size_t i = 0; i < plen; i++)
            out->path[i] = p[i] ? p[i] : '@';
        out->path[plen] = '\0';
        break;
    }
    default:
        break;
    }
}

void bt_format_sockaddr(const bt_sockaddr *sa, strbuf *sb)
{
    switch (sa->family) {
    case AF_INET:
        if (sa->truncated)
            sb_adds(sb, "AF_INET:?");
        else
            sb_addf(sb, "%s:%u", sa->addr, (unsigned)sa->port);
        break;
    case AF_INET6:
        if (sa->truncated)
            sb_adds(sb, "AF_INET6:?");
        else
            sb_addf(sb, "[%s]:%u", sa->addr, (unsigned)sa->port);
        break;
    case AF_UNIX:
        if (sa->unnamed)
            sb_adds(sb, "unix:(unnamed)");
        else
            sb_addf(sb, "unix:%s%s", sa->abstract ? "@" : "", sa->path);
        break;
    case -1:
        sb_adds(sb, "?");
        break;
    default: {
        const char *n = bt_family_name(sa->family);
        if (n)
            sb_adds(sb, n);
        else
            sb_addf(sb, "family=%d", sa->family);
        break;
    }
    }
}

/* x86-64 kernel values (include/uapi/asm-generic/fcntl.h). Hard-coded so
 * that glibc defining O_LARGEFILE as 0 on 64-bit does not hide the bit. */
#define K_O_ACCMODE   00000003
#define K_O_CREAT     00000100
#define K_O_EXCL      00000200
#define K_O_NOCTTY    00000400
#define K_O_TRUNC     00001000
#define K_O_APPEND    00002000
#define K_O_NONBLOCK  00004000
#define K_O_DSYNC     00010000
#define K_FASYNC      00020000
#define K_O_DIRECT    00040000
#define K_O_LARGEFILE 00100000
#define K_O_DIRECTORY 00200000
#define K_O_NOFOLLOW  00400000
#define K_O_NOATIME   01000000
#define K_O_CLOEXEC   02000000
#define K___O_SYNC    04000000
#define K_O_PATH      010000000
#define K___O_TMPFILE 020000000

bool bt_open_flags_use_mode(uint64_t flags)
{
    return (flags & K_O_CREAT) || (flags & K___O_TMPFILE) == K___O_TMPFILE;
}

void bt_format_open_flags(uint64_t flags, strbuf *sb)
{
    static const struct {
        uint64_t mask;
        const char *name;
    } tab[] = {
        /* Composite values first: they include other bits. */
        {K___O_TMPFILE | K_O_DIRECTORY, "O_TMPFILE"},
        {K___O_SYNC | K_O_DSYNC, "O_SYNC"},
        {K_O_CREAT, "O_CREAT"},
        {K_O_EXCL, "O_EXCL"},
        {K_O_NOCTTY, "O_NOCTTY"},
        {K_O_TRUNC, "O_TRUNC"},
        {K_O_APPEND, "O_APPEND"},
        {K_O_NONBLOCK, "O_NONBLOCK"},
        {K_O_DSYNC, "O_DSYNC"},
        {K_FASYNC, "O_ASYNC"},
        {K_O_DIRECT, "O_DIRECT"},
        {K_O_LARGEFILE, "O_LARGEFILE"},
        {K_O_DIRECTORY, "O_DIRECTORY"},
        {K_O_NOFOLLOW, "O_NOFOLLOW"},
        {K_O_NOATIME, "O_NOATIME"},
        {K_O_CLOEXEC, "O_CLOEXEC"},
        {K_O_PATH, "O_PATH"},
    };
    static const char *const acc[] = {"O_RDONLY", "O_WRONLY", "O_RDWR", "O_ACCMODE"};

    uint64_t rest = flags & ~(uint64_t)K_O_ACCMODE;
    sb_adds(sb, acc[flags & K_O_ACCMODE]);
    for (size_t i = 0; i < BT_ARRAY_LEN(tab); i++) {
        if ((rest & tab[i].mask) == tab[i].mask) {
            sb_addc(sb, '|');
            sb_adds(sb, tab[i].name);
            rest &= ~tab[i].mask;
        }
    }
    if (rest)
        sb_addf(sb, "|%#llx", (unsigned long long)rest);
}

void bt_format_quoted(const char *s, strbuf *sb)
{
    sb_addc(sb, '"');
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
        case '"': sb_adds(sb, "\\\""); break;
        case '\\': sb_adds(sb, "\\\\"); break;
        case '\n': sb_adds(sb, "\\n"); break;
        case '\t': sb_adds(sb, "\\t"); break;
        case '\r': sb_adds(sb, "\\r"); break;
        default:
            if (*p < 0x20 || *p == 0x7f)
                sb_addf(sb, "\\x%02x", *p);
            else
                sb_addc(sb, (char)*p);
        }
    }
    sb_addc(sb, '"');
}

const char *bt_errno_name(int err, char buf[16])
{
    /* Kernel-internal restart codes are visible to a tracer. */
    switch (err) {
    case 512: return "ERESTARTSYS";
    case 513: return "ERESTARTNOINTR";
    case 514: return "ERESTARTNOHAND";
    case 516: return "ERESTART_RESTARTBLOCK";
    default: break;
    }
    const char *n = strerrorname_np(err);
    if (n)
        return n;
    snprintf(buf, 16, "E%d", err);
    return buf;
}
