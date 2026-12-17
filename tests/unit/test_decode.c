#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "decode.h"
#include "event.h"
#include "minitest.h"
#include "syscalls.h"

static void check_flags(uint64_t flags, const char *want)
{
    strbuf sb = STRBUF_INIT;
    bt_format_open_flags(flags, &sb);
    CHECK_STREQ(sb_str(&sb), want);
    sb_free(&sb);
}

static void test_open_flags(void)
{
    /* Kernel octal values on x86-64. */
    check_flags(0, "O_RDONLY");
    check_flags(01 | 0100 | 01000 | 02000000, "O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC");
    check_flags(02 | 020200000, "O_RDWR|O_TMPFILE");
    check_flags(04010000, "O_RDONLY|O_SYNC");
    check_flags(010000, "O_RDONLY|O_DSYNC");
    check_flags(0200000 | 0400000, "O_RDONLY|O_DIRECTORY|O_NOFOLLOW");
    check_flags(0100000, "O_RDONLY|O_LARGEFILE");
    check_flags(010000000, "O_RDONLY|O_PATH");
    check_flags(03, "O_ACCMODE");
    check_flags(0x80000000u | 01, "O_WRONLY|0x80000000");
    CHECK(bt_open_flags_use_mode(0100));
    CHECK(bt_open_flags_use_mode(020200000));
    CHECK(!bt_open_flags_use_mode(0200000));
    CHECK(!bt_open_flags_use_mode(0));
}

static void check_sa(const void *buf, size_t len, const char *want)
{
    bt_sockaddr sa;
    strbuf sb = STRBUF_INIT;
    bt_decode_sockaddr(buf, len, &sa);
    bt_format_sockaddr(&sa, &sb);
    CHECK_STREQ(sb_str(&sb), want);
    sb_free(&sb);
}

static void test_sockaddr(void)
{
    struct sockaddr_in in4;
    memset(&in4, 0, sizeof in4);
    in4.sin_family = AF_INET;
    in4.sin_port = htons(8080);
    in4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    check_sa(&in4, sizeof in4, "127.0.0.1:8080");
    check_sa(&in4, 4, "AF_INET:?");

    struct sockaddr_in6 in6;
    memset(&in6, 0, sizeof in6);
    in6.sin6_family = AF_INET6;
    in6.sin6_port = htons(22);
    in6.sin6_addr = in6addr_loopback;
    check_sa(&in6, sizeof in6, "[::1]:22");
    check_sa(&in6, 24, "[::1]:22"); /* without sin6_scope_id */
    check_sa(&in6, 10, "AF_INET6:?");
    inet_pton(AF_INET6, "2001:db8::1", &in6.sin6_addr);
    in6.sin6_port = htons(443);
    check_sa(&in6, sizeof in6, "[2001:db8::1]:443");

    struct sockaddr_un un;
    memset(&un, 0, sizeof un);
    un.sun_family = AF_UNIX;
    strcpy(un.sun_path, "/run/app.sock");
    check_sa(&un, offsetof(struct sockaddr_un, sun_path) + strlen(un.sun_path) + 1,
             "unix:/run/app.sock");
    check_sa(&un, sizeof un, "unix:/run/app.sock");
    memset(un.sun_path, 0, sizeof un.sun_path);
    memcpy(un.sun_path, "\0hidden", 7);
    check_sa(&un, offsetof(struct sockaddr_un, sun_path) + 7, "unix:@hidden");
    check_sa(&un, offsetof(struct sockaddr_un, sun_path), "unix:(unnamed)");

    sa_family_t unspec = AF_UNSPEC;
    check_sa(&unspec, sizeof unspec, "AF_UNSPEC");
    sa_family_t weird = 200;
    check_sa(&weird, sizeof weird, "family=200");
    check_sa(&weird, 1, "?");
}

static void test_quoted_and_errno(void)
{
    strbuf sb = STRBUF_INIT;
    bt_format_quoted("a\"b\\c\n\x01", &sb);
    CHECK_STREQ(sb_str(&sb), "\"a\\\"b\\\\c\\n\\x01\"");
    sb_free(&sb);
    char buf[16];
    CHECK_STREQ(bt_errno_name(2, buf), "ENOENT");
    CHECK_STREQ(bt_errno_name(111, buf), "ECONNREFUSED");
    CHECK_STREQ(bt_errno_name(512, buf), "ERESTARTSYS");
}

static void test_read_mem(void)
{
    pid_t self = getpid();
    long ps = sysconf(_SC_PAGESIZE);
    char *two = mmap(NULL, (size_t)ps * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(two != MAP_FAILED);
    if (two == MAP_FAILED)
        return;
    CHECK(munmap(two + ps, (size_t)ps) == 0);
    char *end = two + ps;

    /* Terminated string ending exactly at the page boundary. */
    memcpy(end - 4, "abc", 4);
    char *s;
    bool trunc;
    CHECK(bt_read_string(self, (uint64_t)(uintptr_t)(end - 4), BT_STR_MAX, &s, &trunc) == 0);
    CHECK_STREQ(s, "abc");
    CHECK(!trunc);
    free(s);

    /* Unterminated: readable prefix, flagged truncated. */
    memcpy(end - 4, "wxyz", 4);
    CHECK(bt_read_string(self, (uint64_t)(uintptr_t)(end - 4), BT_STR_MAX, &s, &trunc) == 0);
    CHECK_STREQ(s, "wxyz");
    CHECK(trunc);
    free(s);

    /* Unmapped address. */
    CHECK(bt_read_string(self, (uint64_t)(uintptr_t)end, BT_STR_MAX, &s, &trunc) == -1);
    CHECK(s == NULL);

    /* Length limit. */
    const char *longstr = "0123456789";
    CHECK(bt_read_string(self, (uint64_t)(uintptr_t)longstr, 4, &s, &trunc) == 0);
    CHECK_STREQ(s, "0123");
    CHECK(trunc);
    free(s);

    /* Short read across into the unmapped page. */
    char buf[16];
    CHECK_INTEQ(bt_read_mem(self, (uint64_t)(uintptr_t)(end - 4), buf, sizeof buf), 4);
    CHECK_INTEQ(bt_read_mem(self, (uint64_t)(uintptr_t)end, buf, sizeof buf), -1);
    munmap(two, (size_t)ps);

    const char *argv[] = {"true", "--from-toy", NULL};
    char **v;
    CHECK(bt_read_argv(self, (uint64_t)(uintptr_t)argv, &v, &trunc) == 0);
    CHECK_STREQ(v[0], "true");
    CHECK_STREQ(v[1], "--from-toy");
    CHECK(v[2] == NULL);
    CHECK(!trunc);
    bt_free_argv(v);
}

static void test_event_format(void)
{
    pid_t self = getpid();
    const char *path = "/etc/x";
    uint64_t raw[6] = {(uint64_t)(int64_t)AT_FDCWD, (uint64_t)(uintptr_t)path, 0, 0, 0, 0};
    bt_event *ev = bt_event_new();
    bt_syscall_decode(bt_syscall_by_name("openat"), self, raw, ev);
    strbuf sb = STRBUF_INIT;
    bt_event_format_call(ev, false, &sb);
    CHECK_STREQ(sb_str(&sb), "openat(\"/etc/x\", O_RDONLY)");
    bt_event_format_ret(ev, &sb);
    CHECK_STREQ(sb_str(&sb), "openat(\"/etc/x\", O_RDONLY) = ?");
    sb_reset(&sb);
    ev->has_ret = true;
    ev->ret = -2;
    bt_event_format_ret(ev, &sb);
    CHECK_STREQ(sb_str(&sb), " = -1 ENOENT");
    bt_event_free(ev);

    /* Real dirfd and O_CREAT (mode shown); normalized hides fd numbers. */
    raw[0] = 3;
    raw[2] = 01 | 0100;
    raw[3] = 0644;
    ev = bt_event_new();
    bt_syscall_decode(bt_syscall_by_name("openat"), self, raw, ev);
    sb_reset(&sb);
    bt_event_format_call(ev, false, &sb);
    CHECK_STREQ(sb_str(&sb), "openat(3, \"/etc/x\", O_WRONLY|O_CREAT, 0644)");
    sb_reset(&sb);
    bt_event_format_call(ev, true, &sb);
    CHECK_STREQ(sb_str(&sb), "openat(<fd>, \"/etc/x\", O_WRONLY|O_CREAT, 0644)");
    bt_event_free(ev);

    struct sockaddr_in in4;
    memset(&in4, 0, sizeof in4);
    in4.sin_family = AF_INET;
    in4.sin_port = htons(8080);
    in4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    uint64_t craw[6] = {5, (uint64_t)(uintptr_t)&in4, sizeof in4, 0, 0, 0};
    ev = bt_event_new();
    bt_syscall_decode(bt_syscall_by_name("connect"), self, craw, ev);
    ev->has_ret = true;
    ev->ret = 0;
    sb_reset(&sb);
    bt_event_format_call(ev, false, &sb);
    bt_event_format_ret(ev, &sb);
    CHECK_STREQ(sb_str(&sb), "connect(127.0.0.1:8080) = 0");
    bt_event_free(ev);

    const char *argv[] = {"ls", "-l", NULL};
    uint64_t eraw[6] = {(uint64_t)(uintptr_t)"/bin/ls", (uint64_t)(uintptr_t)argv, 0, 0, 0, 0};
    ev = bt_event_new();
    bt_syscall_decode(bt_syscall_by_name("execve"), self, eraw, ev);
    sb_reset(&sb);
    bt_event_format_call(ev, false, &sb);
    CHECK_STREQ(sb_str(&sb), "execve(\"/bin/ls\", [\"ls\", \"-l\"])");
    bt_event_free(ev);

    /* Bad pointer: shown as an address, not dereferenced. */
    uint64_t braw[6] = {(uint64_t)(int64_t)AT_FDCWD, 8, 0, 0, 0, 0};
    ev = bt_event_new();
    bt_syscall_decode(bt_syscall_by_name("openat"), self, braw, ev);
    sb_reset(&sb);
    bt_event_format_call(ev, false, &sb);
    CHECK_STREQ(sb_str(&sb), "openat(0x8, O_RDONLY)");
    bt_event_free(ev);
    sb_free(&sb);

    CHECK(bt_syscall_lookup(257) != NULL);
    CHECK(bt_syscall_lookup(0) == NULL);
    CHECK(bt_ret_is_error(-1) && bt_ret_is_error(-4095) && !bt_ret_is_error(-4096));
}

void suite_decode(void)
{
    test_open_flags();
    test_sockaddr();
    test_quoted_and_errno();
    test_read_mem();
    test_event_format();
}
