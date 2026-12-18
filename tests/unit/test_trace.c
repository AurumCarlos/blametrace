#include <stdlib.h>
#include <string.h>

#include "behaviour.h"
#include "minitest.h"
#include "trace.h"

#define META "{\"type\":\"meta\",\"format\":1,\"argv\":[\"./toy\"],\"repo\":\"/r\"," \
             "\"commit\":\"ff728b1c391db99953b61a32bdfda776d5a8d555\",\"dirty\":false}\n"
#define OPEN "{\"type\":\"event\",\"seq\":1,\"pid\":10,\"tid\":11,\"syscall\":\"openat\"," \
             "\"call\":\"openat(\\\"a.conf\\\", O_RDONLY)\",\"signature\":\"openat(\\\"a.conf\\\", O_RDONLY)\"," \
             "\"args\":[{\"name\":\"dirfd\",\"type\":\"fd\",\"value\":-100}," \
             "{\"name\":\"pathname\",\"type\":\"path\",\"value\":\"a.conf\"}]," \
             "\"ret\":-2,\"errno\":\"ENOENT\",\"flags\":[],\"stack\":[{\"function\":\"open\"}," \
             "{\"function\":\"load\"}],\"frame\":1," \
             "\"location\":{\"file\":\"src/a.c\",\"line\":7,\"function\":\"load\"}," \
             "\"blame\":{\"commit\":\"7f7897e391db99953b61a32bdfda776d5a8d5555\",\"uncommitted\":false," \
             "\"author\":\"Bob\",\"author_time\":100,\"date\":\"2024-03-02\",\"summary\":\"load it\"}}\n"
#define CONNECT "{\"type\":\"event\",\"seq\":2,\"pid\":10,\"tid\":10,\"syscall\":\"connect\"," \
                "\"call\":\"connect([::1]:80)\",\"signature\":\"connect([::1]:80)\"," \
                "\"args\":[{\"name\":\"sockfd\",\"type\":\"fd\",\"value\":3},{\"name\":\"addr\"," \
                "\"type\":\"sockaddr\",\"value\":{\"family\":\"AF_INET6\",\"address\":\"::1\",\"port\":80}}]," \
                "\"ret\":null,\"errno\":null,\"flags\":[\"no_exit\",\"no_debuginfo\"],\"stack\":[]," \
                "\"frame\":null,\"location\":null,\"blame\":null}\n"
#define WARNING "{\"type\":\"warning\",\"pid\":10,\"tid\":10,\"kind\":\"io_uring\",\"message\":\"m\"}\n"
#define EXIT "{\"type\":\"exit\",\"status\":4}\n"

static const char all[] = META OPEN CONNECT WARNING "{\"type\":\"future\"}\n" EXIT;

static void check_all(const bt_trace *t)
{
    CHECK(t->error == NULL);
    CHECK_STREQ(t->repo, "/r");
    CHECK_STREQ(t->commit, "ff728b1c391db99953b61a32bdfda776d5a8d555");
    CHECK(!t->dirty);
    CHECK_INTEQ(t->n, 2);
    CHECK_INTEQ(t->nwarnings, 1);
    CHECK(t->has_exit);
    CHECK_INTEQ(t->exit_status, 4);
    if (t->n != 2)
        return;
    const bt_rec *o = t->ev[0], *c = t->ev[1];
    CHECK_INTEQ(o->seq, 1);
    CHECK_INTEQ(o->pid, 10);
    CHECK_INTEQ(o->tid, 11);
    CHECK_STREQ(o->syscall, "openat");
    CHECK_STREQ(o->target, "a.conf");
    CHECK_STREQ(o->result, "ENOENT");
    CHECK(o->outcome == BT_OUTCOME_ERROR);
    CHECK_INTEQ(o->frame, 1);
    CHECK_STREQ(o->file, "src/a.c");
    CHECK_INTEQ(o->line, 7);
    CHECK_STREQ(o->function, "load");
    CHECK(o->has_blame && !o->uncommitted && !o->no_debuginfo);
    CHECK_STREQ(o->author, "Bob");
    CHECK_STREQ(o->date, "2024-03-02");
    CHECK_INTEQ(o->author_time, 100);
    CHECK_STREQ(c->target, "[::1]:80");
    CHECK_STREQ(c->result, "?");
    CHECK(c->outcome == BT_OUTCOME_NONE);
    CHECK_INTEQ(c->frame, -1);
    CHECK(!c->has_blame && c->commit == NULL && c->no_debuginfo);
}

/* A pipe cuts the stream anywhere: every chunk size gives the same trace. */
static void test_chunks(void)
{
    size_t len = strlen(all);
    for (size_t step = 1; step <= len; step += step < 70 ? 1 : 97) {
        bt_trace t;
        bt_trace_init(&t);
        for (size_t i = 0; i < len; i += step)
            CHECK(bt_trace_feed(&t, all + i, len - i < step ? len - i : step) == 0);
        CHECK(bt_trace_finish(&t) == 0);
        if (step == 1 || step >= len - 97)
            check_all(&t);
        else
            CHECK_INTEQ(t.n, 2);
        bt_trace_clear(&t);
    }
}

static void check_error(const char *text, size_t len, const char *want, size_t events)
{
    bt_trace t;
    bt_trace_init(&t);
    int a = bt_trace_feed(&t, text, len);
    int b = bt_trace_finish(&t);
    CHECK(a < 0 || b < 0);
    CHECK(t.error && strstr(t.error, want) != NULL);
    if (t.error && !strstr(t.error, want))
        fprintf(stderr, "  got: %s\n", t.error);
    CHECK_INTEQ(t.n, events);
    CHECK(bt_trace_feed(&t, "x", 1) < 0); /* stays in error */
    bt_trace_clear(&t);
}

static void test_errors(void)
{
    check_error("", 0, "empty file", 0);
    check_error("hello\n", 6, "line 1: invalid JSON", 0);
    check_error("hello", 5, "line 1: invalid JSON", 0);
    check_error("{\"a\":1}\n", 8, "not a blametrace record", 0);
    check_error("{\"type\":\"other\"}\n", 17, "no blametrace record", 0);
    check_error("\x7f" "ELF\0\0\n", 7, "not a text file", 0);
    static const char v9[] = "{\"type\":\"meta\",\"format\":9}\n";
    check_error(v9, strlen(v9), "unknown trace format", 0);
    /* What comes before the error is kept. */
    static const char bad[] = META OPEN "{oops}\n" CONNECT;
    check_error(bad, strlen(bad), "line 3: invalid JSON", 1);
    static const char nosig[] = META "{\"type\":\"event\",\"syscall\":\"openat\"}\n";
    check_error(nosig, strlen(nosig), "line 2: event without", 0);
}

/* blametrace killed while writing: the last line is incomplete. */
static void test_interrupted(void)
{
    static const char cut[] = META OPEN "{\"type\":\"event\",\"seq\":2,\"pi";
    bt_trace t;
    bt_trace_init(&t);
    CHECK(bt_trace_feed(&t, cut, strlen(cut)) == 0);
    CHECK(bt_trace_finish(&t) == 0);
    CHECK_INTEQ(t.n, 1);
    CHECK(!t.has_exit);
    bt_trace_clear(&t);
    /* Complete last line, without its newline. */
    bt_trace_init(&t);
    CHECK(bt_trace_feed(&t, all, strlen(all) - 1) == 0);
    CHECK(!t.has_exit);
    CHECK(bt_trace_finish(&t) == 0);
    check_all(&t);
    bt_trace_clear(&t);
}

static void check_target(const char *args, const char *want)
{
    char *json = xasprintf("{\"args\":%s}", args);
    jv *v = jv_parse(json, NULL);
    char *got = bt_trace_target(v);
    CHECK_STREQ(got, want);
    free(got);
    jv_free(v);
    free(json);
}

static void test_targets(void)
{
    check_target("[{\"type\":\"sockaddr\",\"value\":{\"family\":\"AF_INET\",\"address\":\"127.0.0.1\",\"port\":8080}}]",
                 "127.0.0.1:8080");
    check_target("[{\"type\":\"sockaddr\",\"value\":{\"family\":\"AF_UNIX\",\"path\":\"/run/x\",\"abstract\":false}}]",
                 "unix:/run/x");
    check_target("[{\"type\":\"sockaddr\",\"value\":{\"family\":\"AF_UNIX\",\"path\":\"x\",\"abstract\":true}}]",
                 "unix:@x");
    check_target("[{\"type\":\"sockaddr\",\"value\":{\"family\":\"AF_NETLINK\"}}]", "AF_NETLINK");
    check_target("[{\"type\":\"sockaddr\",\"value\":null}]", "");
    check_target("[{\"type\":\"path\",\"value\":\"a\"},{\"type\":\"path\",\"value\":\"b\"}]", "a -> b");
    check_target("[{\"type\":\"path\",\"value\":null}]", "");
    check_target("null", "");
}

typedef struct {
    char buf[256];
} log_ctx;

static void log_change(bool added, const bt_behaviour *b, void *p)
{
    log_ctx *l = p;
    size_t n = strlen(l->buf);
    snprintf(l->buf + n, sizeof l->buf - n, "%c%s x%zu;", added ? '+' : '-', b->key, b->count);
}

static void add_sig(bt_behaviours *s, jv **keep, const bt_normalizer *norm, const char *sig, int want)
{
    char *json = xasprintf("{\"signature\":\"%s\",\"ret\":0}", sig);
    *keep = jv_parse(json, NULL);
    CHECK_INTEQ(bt_behaviours_add(s, *keep, norm, false, NULL), want);
    free(json);
}

static void test_behaviours(void)
{
    bt_normalizer *norm = bt_normalizer_new(true);
    bt_behaviours a, b;
    bt_behaviours_init(&a);
    bt_behaviours_init(&b);
    jv *keep[7];
    add_sig(&a, &keep[0], norm, "x", 1);
    add_sig(&a, &keep[1], norm, "connect(127.0.0.1:40000)", 1);
    add_sig(&a, &keep[2], norm, "old", 1);
    add_sig(&b, &keep[3], norm, "new", 1);
    add_sig(&b, &keep[4], norm, "connect(127.0.0.1:50000)", 1);
    add_sig(&b, &keep[5], norm, "new", 0);
    add_sig(&b, &keep[6], norm, "x", 1);
    jv *nosig = jv_parse("{}", NULL);
    CHECK_INTEQ(bt_behaviours_add(&b, nosig, norm, false, NULL), -1);
    log_ctx l = {""};
    bt_diff_counts c = bt_behaviours_diff(&a, &b, log_change, &l);
    CHECK_INTEQ(c.added, 1);
    CHECK_INTEQ(c.removed, 1);
    CHECK_STREQ(l.buf, "+new = ok x2;-old = ok x1;");
    jv_free(nosig);
    for (size_t i = 0; i < 7; i++)
        jv_free(keep[i]);
    bt_behaviours_clear(&a);
    bt_behaviours_clear(&b);
    bt_normalizer_free(norm);
}

void suite_trace(void)
{
    test_chunks();
    test_errors();
    test_interrupted();
    test_targets();
    test_behaviours();
}
