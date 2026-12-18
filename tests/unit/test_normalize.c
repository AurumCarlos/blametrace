#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "behaviour.h"
#include "json.h"
#include "minitest.h"
#include "normalize.h"

static void check_norm(const bt_normalizer *n, const char *in, const char *want)
{
    char *got = bt_normalize(n, in);
    CHECK_STREQ(got, want);
    free(got);
}

static void test_defaults(void)
{
    bt_normalizer *n = bt_normalizer_new(true);
    check_norm(n, "openat(\"/proc/1234/status\", O_RDONLY)", "openat(\"/proc/<pid>/status\", O_RDONLY)");
    check_norm(n, "openat(\"/proc/1234\", O_RDONLY)", "openat(\"/proc/<pid>\", O_RDONLY)");
    check_norm(n, "openat(\"/proc/self/maps\", O_RDONLY)", "openat(\"/proc/self/maps\", O_RDONLY)");
    check_norm(n, "openat(\"/proc/12/task/34\", O_RDONLY)", "openat(\"/proc/<pid>/task/34\", O_RDONLY)");
    check_norm(n, "openat(\"/tmp/tmp.Ab12Cd/repo/x\", O_RDONLY)", "openat(\"/tmp/<tmp>/repo/x\", O_RDONLY)");
    check_norm(n, "openat(\"/tmp/sess-1\", O_RDONLY)", "openat(\"/tmp/<tmp>\", O_RDONLY)");
    check_norm(n, "rename(\"/tmp/a1\", \"/tmp/b2\")", "rename(\"/tmp/<tmp>\", \"/tmp/<tmp>\")");
    check_norm(n, "unlink(\"/var/tmp/x.y\")", "unlink(\"/var/tmp/<tmp>\")");
    check_norm(n, "openat(\"/tmpfile\", O_RDONLY)", "openat(\"/tmpfile\", O_RDONLY)");
    /* Ephemeral ports: 32768..65535 only. */
    check_norm(n, "connect(127.0.0.1:47523)", "connect(127.0.0.1:<eport>)");
    check_norm(n, "connect(127.0.0.1:32768)", "connect(127.0.0.1:<eport>)");
    check_norm(n, "connect(127.0.0.1:65535)", "connect(127.0.0.1:<eport>)");
    check_norm(n, "connect(127.0.0.1:60999)", "connect(127.0.0.1:<eport>)");
    check_norm(n, "connect(127.0.0.1:32767)", "connect(127.0.0.1:32767)");
    check_norm(n, "connect(127.0.0.1:8080)", "connect(127.0.0.1:8080)");
    check_norm(n, "connect(127.0.0.1:65536)", "connect(127.0.0.1:65536)");
    check_norm(n, "connect([::1]:50000)", "connect([::1]:<eport>)");
    check_norm(n, "connect(unix:/run/x.sock)", "connect(unix:/run/x.sock)");
    /* Only connect's address, not a path that happens to end like one. */
    check_norm(n, "openat(\"a:40000)\", O_RDONLY)", "openat(\"a:40000)\", O_RDONLY)");
    check_norm(n, "", "");
    bt_normalizer_free(n);

    n = bt_normalizer_new(false);
    check_norm(n, "connect(127.0.0.1:47523)", "connect(127.0.0.1:47523)");
    bt_normalizer_free(n);
}

static void test_rules(void)
{
    bt_normalizer *n = bt_normalizer_new(false);
    char *err = NULL;
    CHECK(bt_normalizer_add(n, "build-[0-9]+=>build-N", &err) == 0);
    check_norm(n, "openat(\"build-12/out-build-7\")", "openat(\"build-N/out-build-N\")");
    CHECK(bt_normalizer_add(n, "([a-z]+)@([a-z]+)=>\\2@\\1", &err) == 0);
    check_norm(n, "x user@host y", "x host@user y");
    CHECK(bt_normalizer_add(n, "^x=>[\\\\]", &err) == 0); /* "\\\\" is \\ : one backslash */
    check_norm(n, "x x", "[\\] x"); /* ^ anchors at the start only */
    bt_normalizer_free(n);
    /* Empty matches of "q*", replaced like a global sed substitution. */
    n = bt_normalizer_new(false);
    CHECK(bt_normalizer_add(n, "q*=>-", &err) == 0);
    check_norm(n, "ab", "-a-b-");
    check_norm(n, "aqqb", "-a-b-");
    check_norm(n, "qq", "-");
    check_norm(n, "", "-");
    bt_normalizer_free(n);

    n = bt_normalizer_new(false);
    CHECK(bt_normalizer_add(n, "no arrow", &err) == -1);
    CHECK(err && strstr(err, "REGEX=>REPLACEMENT"));
    free(err);
    CHECK(bt_normalizer_add(n, "=>x", &err) == -1);
    free(err);
    CHECK(bt_normalizer_add(n, "(unbalanced=>x", &err) == -1);
    CHECK(err && strstr(err, "invalid regex"));
    free(err);
    CHECK(bt_normalizer_add(n, "(a)=>\\2", &err) == -1);
    CHECK(err && strstr(err, "group"));
    free(err);
    /* The first "=>" separates: a replacement may contain "=>". */
    CHECK(bt_normalizer_add(n, "a=>b=>c", &err) == 0);
    check_norm(n, "a", "b=>c");
    bt_normalizer_free(n);

    char path[] = "/tmp/bt-rules.XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0)
        return;
    const char *text = "# comment\n\nfoo=>bar\r\n[0-9]+=>N\n";
    CHECK(write(fd, text, strlen(text)) == (ssize_t)strlen(text));
    close(fd);
    n = bt_normalizer_new(false);
    CHECK(bt_normalizer_load(n, path, &err) == 0);
    check_norm(n, "foo42", "barN");
    bt_normalizer_free(n);

    fd = open(path, O_WRONLY | O_TRUNC);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK(write(fd, "ok=>fine\nbad rule\n", 18) == 18);
        close(fd);
    }
    n = bt_normalizer_new(false);
    CHECK(bt_normalizer_load(n, path, &err) == -1);
    CHECK(err && strstr(err, ":2:"));
    free(err);
    bt_normalizer_free(n);
    unlink(path);

    n = bt_normalizer_new(false);
    CHECK(bt_normalizer_load(n, "/nonexistent/rules", &err) == -1);
    free(err);
    bt_normalizer_free(n);
}

static void test_diff_key(void)
{
    bt_normalizer *n = bt_normalizer_new(true);
    jv *ok = jv_parse("{\"type\":\"event\",\"signature\":\"connect(127.0.0.1:40000)\",\"ret\":0,\"errno\":null}", NULL);
    jv *fail = jv_parse("{\"signature\":\"openat(\\\"x\\\", O_RDONLY)\",\"ret\":-2,\"errno\":\"ENOENT\"}", NULL);
    jv *noexit = jv_parse("{\"signature\":\"execve(\\\"/bin/x\\\", [])\",\"ret\":null,\"errno\":null}", NULL);
    jv *nosig = jv_parse("{\"type\":\"event\"}", NULL);
    char *k;
    k = bt_diff_key(ok, n, false);
    CHECK_STREQ(k, "connect(127.0.0.1:<eport>) = ok");
    free(k);
    k = bt_diff_key(ok, n, true);
    CHECK_STREQ(k, "connect(127.0.0.1:<eport>)");
    free(k);
    k = bt_diff_key(fail, n, false);
    CHECK_STREQ(k, "openat(\"x\", O_RDONLY) = ENOENT");
    free(k);
    k = bt_diff_key(noexit, n, false);
    CHECK_STREQ(k, "execve(\"/bin/x\", []) = ?");
    free(k);
    CHECK(bt_diff_key(nosig, n, false) == NULL);
    jv_free(ok);
    jv_free(fail);
    jv_free(noexit);
    jv_free(nosig);
    bt_normalizer_free(n);
}

void suite_normalize(void)
{
    test_defaults();
    test_rules();
    test_diff_key();
}
