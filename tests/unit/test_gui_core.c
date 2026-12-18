/* The part of the GUI that does not need GTK (gui/core). */
#include <stdlib.h>
#include <string.h>

#include "banner.h"
#include "commits.h"
#include "describe.h"
#include "excerpt.h"
#include "filter.h"
#include "minitest.h"
#include "trace.h"

#define HASH_A "aaaaaaa391db99953b61a32bdfda776d5a8d5555"
#define HASH_B "bbbbbbb391db99953b61a32bdfda776d5a8d5555"
#define HEAD "ff728b1c391db99953b61a32bdfda776d5a8d555"

static void feed(bt_trace *t, const char *line)
{
    CHECK(bt_trace_feed(t, line, strlen(line)) == 0);
    CHECK(bt_trace_feed(t, "\n", 1) == 0);
    if (t->error)
        fprintf(stderr, "  %s\n", t->error);
}

static void meta(bt_trace *t, const char *repo, bool dirty)
{
    bt_trace_init(t);
    char *s = xasprintf("{\"type\":\"meta\",\"format\":1,\"repo\":%s,\"commit\":\"" HEAD "\",\"dirty\":%s}", repo,
                        dirty ? "true" : "false");
    feed(t, s);
    free(s);
}

/* An event of line 20 of net.c, which was line 5 of old.c in `commit`. */
static void event(bt_trace *t, const char *call, const char *ret, const char *err, const char *commit,
                  const char *author, long when)
{
    char *blame = commit ? xasprintf("{\"commit\":\"%s\",\"uncommitted\":%s,\"author\":\"%s\",\"author_time\":%ld,"
                                     "\"date\":\"2024-01-01\",\"summary\":\"by %s\",\"orig_file\":\"old.c\","
                                     "\"orig_line\":5}",
                                     commit, strspn(commit, "0") == 40 ? "true" : "false", author, when, author)
                         : xstrdup("null");
    char *s = xasprintf("{\"type\":\"event\",\"seq\":%zu,\"pid\":1,\"tid\":1,\"syscall\":\"%.*s\",\"call\":\"%s\","
                        "\"signature\":\"%s\",\"args\":[],\"ret\":%s,\"errno\":%s,\"stack\":[{}],\"frame\":%s,"
                        "\"location\":%s,\"blame\":%s}",
                        t->n + 1, (int)strcspn(call, "("), call, call, call, ret, err, author ? "0" : "null",
                        author ? "{\"file\":\"net.c\",\"line\":20,\"function\":\"send\"}" : "null", blame);
    feed(t, s);
    free(s);
    free(blame);
}

static size_t count(const bt_trace *t, const bt_filter *f)
{
    size_t n = 0;
    for (size_t i = 0; i < t->n; i++)
        n += bt_filter_match(f, t->ev[i]);
    return n;
}

static void sample(bt_trace *t, bool dirty)
{
    meta(t, "\"/r\"", dirty);
    event(t, "openat(/etc/Passwd)", "3", "null", NULL, NULL, 0);
    event(t, "openat(x.conf)", "-2", "\"ENOENT\"", HASH_A, "Alice", 100);
    event(t, "connect(127.0.0.1:40000)", "0", "null", HASH_B, "Bob", 200);
    event(t, "connect(127.0.0.1:50000)", "0", "null", HASH_B, "Bob", 200);
    event(t, "connect(127.0.0.1:80)", "null", "null", "0000000000000000000000000000000000000000",
          "Not Committed Yet", 0);
    event(t, "openat(y.conf)", "4", "null", NULL, "", 0);
}

static void test_filter(void)
{
    bt_trace t;
    sample(&t, false);
    bt_filter f = {0};
    CHECK(!bt_filter_active(&f));
    CHECK_INTEQ(count(&t, &f), 6);

    bt_filter_set(&f.text, "passWD"); /* ASCII case does not matter */
    CHECK(bt_filter_active(&f));
    CHECK_INTEQ(count(&t, &f), 1);
    bt_filter_set(&f.text, "net.c");
    CHECK_INTEQ(count(&t, &f), 5);
    bt_filter_set(&f.text, "bbbbbbb");
    CHECK_INTEQ(count(&t, &f), 2);
    bt_filter_set(&f.text, "enoent");
    CHECK_INTEQ(count(&t, &f), 1);
    bt_filter_set(&f.text, "no such thing");
    CHECK_INTEQ(count(&t, &f), 0);
    bt_filter_set(&f.text, "");
    CHECK(!bt_filter_active(&f));

    f.result = BT_SHOW_ERRORS;
    CHECK(bt_filter_active(&f));
    CHECK_INTEQ(count(&t, &f), 1);
    f.result = BT_SHOW_OK; /* a call without a return is neither */
    CHECK_INTEQ(count(&t, &f), 4);
    bt_filter_set(&f.syscall, "connect");
    CHECK_INTEQ(count(&t, &f), 2);
    f.result = BT_SHOW_ANY;
    CHECK_INTEQ(count(&t, &f), 3);
    bt_filter_set(&f.author, "Bob");
    CHECK_INTEQ(count(&t, &f), 2);
    bt_filter_set(&f.author, "Bo"); /* exact, unlike the text */
    CHECK_INTEQ(count(&t, &f), 0);
    bt_filter_clear(&f);
    CHECK(!bt_filter_active(&f));
    bt_trace_clear(&t);

    bt_values v = {0};
    CHECK(bt_values_add(&v, "openat"));
    CHECK(bt_values_add(&v, "connect"));
    CHECK(bt_values_add(&v, "execve"));
    CHECK(!bt_values_add(&v, "connect"));
    CHECK(!bt_values_add(&v, NULL));
    CHECK_INTEQ(v.n, 3);
    CHECK_STREQ(v.v[0], "connect");
    CHECK_STREQ(v.v[1], "execve");
    CHECK_STREQ(v.v[2], "openat");
    bt_values_clear(&v);

    char *s = bt_filter_status(14, 3, true);
    CHECK_STREQ(s, "14 events, 3 shown, filtered");
    free(s);
    s = bt_filter_status(14, 14, false);
    CHECK_STREQ(s, "14 events");
    free(s);
    s = bt_filter_status(1, 1, false);
    CHECK_STREQ(s, "1 event");
    free(s);
}

static void test_commits(void)
{
    bt_trace t;
    sample(&t, false);
    event(&t, "openat(z)", "3", "null", HASH_A, "Alice", 100);
    bt_commits *c = bt_commits_new();
    bt_commit_group *addr = NULL;
    for (size_t i = 0; i < t.n; i++) {
        bt_commit_group *g = bt_commits_add(c, t.ev[i]);
        if (i == 1)
            addr = g;
        size_t n;
        bt_commits_sorted(c, &n); /* sorting while it grows changes nothing */
        if (i == 6)
            CHECK(g == addr);
    }
    size_t n;
    bt_commit_group *const *g = bt_commits_sorted(c, &n);
    CHECK_INTEQ(n, 5);
    if (n == 5) {
        CHECK(g[0]->kind == BT_GROUP_UNCOMMITTED);
        CHECK(g[1]->kind == BT_GROUP_COMMIT);
        CHECK_STREQ(g[1]->first->commit, HASH_B); /* newest first */
        CHECK_INTEQ(g[1]->events, 2);
        CHECK_INTEQ(g[1]->set.n, 1); /* same behaviour, two ephemeral ports */
        CHECK_INTEQ(g[1]->set.v[0].count, 2);
        CHECK(g[1]->set.v[0].data == t.ev[2]);
        CHECK_STREQ(g[2]->first->commit, HASH_A);
        CHECK_INTEQ(g[2]->set.n, 2);
        CHECK(g[3]->kind == BT_GROUP_NO_BLAME);
        CHECK(g[4]->kind == BT_GROUP_NO_FRAME);
        CHECK_INTEQ(g[4]->events, 1);
    }
    bt_commits_free(c);
    bt_commits_free(NULL);
    bt_trace_clear(&t);
    c = bt_commits_new();
    bt_commits_sorted(c, &n);
    CHECK_INTEQ(n, 0);
    bt_commits_free(c);
}

static void check_source(const bt_trace *t, size_t i, bt_source_kind kind, const char *title, int line)
{
    bt_source s = bt_source_of(t, t->ev[i]);
    CHECK(s.kind == kind);
    CHECK_INTEQ(s.line, line);
    char *got = bt_source_title(&s);
    CHECK_STREQ(got, title);
    free(got);
    bt_source_clear(&s);
}

static void test_source(void)
{
    bt_trace t;
    sample(&t, false);
    check_source(&t, 0, BT_SOURCE_NONE, "", 0);
    check_source(&t, 1, BT_SOURCE_REVISION, "net.c at ff728b1", 20);
    check_source(&t, 4, BT_SOURCE_WORK_TREE, "net.c in the work tree", 20);
    bt_trace_clear(&t);
    /* Modified tree: line 20 may be another line in HEAD. */
    sample(&t, true);
    check_source(&t, 1, BT_SOURCE_REVISION, "old.c at aaaaaaa", 5);
    check_source(&t, 4, BT_SOURCE_WORK_TREE, "net.c in the work tree", 20);
    /* Values of a hostile trace never reach git or leave the repository. */
    event(&t, "openat(h)", "3", "null", "--output=/tmp/x", "Eve", 1);
    check_source(&t, 6, BT_SOURCE_NONE, "", 0);
    bt_rec *r = t.ev[4];
    static const char *const outside[] = {"../x", "a/../../x", "/etc/passwd", "", ".."};
    for (size_t i = 0; i < sizeof outside / sizeof outside[0]; i++) {
        r->file = outside[i];
        check_source(&t, 4, BT_SOURCE_NONE, "", 0);
    }
    r->file = "a..b/..c";
    check_source(&t, 4, BT_SOURCE_WORK_TREE, "a..b/..c in the work tree", 20);
    bt_trace_clear(&t);

    CHECK(bt_is_hash(HASH_A));
    CHECK(!bt_is_hash("HEAD"));
    CHECK(!bt_is_hash("aaaaaaa"));
    CHECK(!bt_is_hash(HASH_A "x"));
    CHECK(!bt_is_hash(NULL));
}

static void check_excerpt(const char *text, int line, int context, int first, const char *joined)
{
    bt_excerpt e;
    CHECK(bt_excerpt_cut(text, strlen(text), line, context, &e) == 0);
    CHECK_INTEQ(e.first, first);
    CHECK_INTEQ(e.current, line);
    strbuf sb = STRBUF_INIT;
    for (size_t i = 0; i < e.n; i++)
        sb_addf(&sb, "%s|", e.lines[i]);
    CHECK_STREQ(sb_str(&sb), joined);
    sb_free(&sb);
    bt_excerpt_clear(&e);
}

static void test_excerpt(void)
{
    check_excerpt("a\nb\nc\nd\ne\n", 3, 1, 2, "b|c|d|");
    check_excerpt("a\nb\nc\nd\ne\n", 1, 2, 1, "a|b|c|");
    check_excerpt("a\nb\nc\nd\ne\n", 5, 2, 3, "c|d|e|");
    check_excerpt("a\r\nb\r\n\r\nd", 4, 10, 1, "a|b||d|");
    check_excerpt("a", 1, 0, 1, "a|");
    bt_excerpt e;
    CHECK(bt_excerpt_cut("a\nb\n", 4, 3, 10, &e) < 0); /* file shorter than expected */
    CHECK(bt_excerpt_cut("", 0, 1, 10, &e) < 0);
    CHECK(bt_excerpt_cut("a\nb\n", 4, 0, 10, &e) < 0);
    CHECK(bt_excerpt_cut("a\0b\n", 4, 1, 10, &e) < 0);
    char *big = xmalloc(5001);
    memset(big, 'x', 5000);
    big[5000] = '\0';
    CHECK(bt_excerpt_cut(big, 5000, 1, 10, &e) == 0);
    CHECK_INTEQ(strlen(e.lines[0]), 1000);
    bt_excerpt_clear(&e);
    free(big);
}

static void check_banner(const bt_trace *t, const char *want)
{
    char *s = bt_banner_text(t);
    if (want)
        CHECK_STREQ(s, want);
    else
        CHECK(s == NULL);
    free(s);
}

static void test_banner(void)
{
    bt_trace t;
    bt_trace_init(&t);
    check_banner(&t, NULL);
    meta(&t, "\"/r\"", false);
    check_banner(&t, NULL);
    feed(&t, "{\"type\":\"warning\",\"kind\":\"io_uring\",\"message\":\"m\",\"pid\":1}");
    check_banner(&t, "1 process uses io_uring: its I/O is not visible.");
    feed(&t, "{\"type\":\"warning\",\"kind\":\"io_uring\",\"message\":\"m\",\"pid\":2}");
    feed(&t, "{\"type\":\"warning\",\"kind\":\"new\",\"message\":\"Something else\"}");
    feed(&t, "{\"type\":\"warning\",\"kind\":\"new\",\"message\":\"Something else\"}");
    check_banner(&t, "2 processes use io_uring: their I/O is not visible. Something else.");
    bt_trace_clear(&t);

    meta(&t, "null", false);
    check_banner(&t, "Traced without a git repository: events have no commit.");
    bt_trace_clear(&t);

    meta(&t, "\"/r\"", true);
    feed(&t, "{\"type\":\"event\",\"pid\":1,\"syscall\":\"execve\",\"signature\":\"e\",\"flags\":[\"launcher\"]}");
    feed(&t, "{\"type\":\"event\",\"pid\":2,\"syscall\":\"openat\",\"signature\":\"o\",\"flags\":[\"no_debuginfo\"]}");
    /* /bin/true, run by the program, is stripped: nothing to say. */
    check_banner(&t, "The work tree differed from ff728b1: modified lines are not committed.");
    feed(&t, "{\"type\":\"event\",\"pid\":1,\"syscall\":\"openat\",\"signature\":\"o\",\"flags\":[\"no_debuginfo\"]}");
    check_banner(&t, "The program has no debug information: its frames cannot be attributed. "
                     "The work tree differed from ff728b1: modified lines are not committed.");
    bt_trace_clear(&t);
}

static void check_arg(const char *json, const char *want)
{
    jv *v = jv_parse(json, NULL);
    char *s = bt_describe_arg(v);
    CHECK_STREQ(s, want);
    free(s);
    jv_free(v);
}

static void check_frame(const bt_trace *t, const char *json, const char *want, bool want_in)
{
    jv *v = jv_parse(json, NULL);
    bool in;
    char *s = bt_describe_frame(t, v, &in);
    CHECK_STREQ(s, want);
    CHECK(in == want_in);
    free(s);
    jv_free(v);
}

static void test_describe(void)
{
    check_arg("{\"type\":\"fd\",\"value\":-100}", "AT_FDCWD");
    check_arg("{\"type\":\"fd\",\"value\":3}", "3");
    check_arg("{\"type\":\"int\",\"value\":-100}", "-100");
    check_arg("{\"type\":\"hex\",\"value\":256}", "0x100");
    check_arg("{\"type\":\"open_flags\",\"value\":\"O_RDONLY\",\"raw\":0}", "O_RDONLY");
    check_arg("{\"type\":\"path\",\"value\":\"a\\nb\",\"truncated\":true}", "\"a\\nb\" (truncated)");
    check_arg("{\"type\":\"path\",\"value\":null}", "NULL");
    check_arg("{\"type\":\"path\",\"value\":null,\"fault\":true}", "unreadable address");
    check_arg("{\"type\":\"argv\",\"value\":[\"true\",\"a b\"]}", "\"true\" \"a b\"");
    check_arg("{\"type\":\"sockaddr\",\"value\":{\"family\":\"AF_INET\",\"address\":\"127.0.0.1\",\"port\":80}}",
              "AF_INET 127.0.0.1 port 80");
    check_arg("{\"type\":\"sockaddr\",\"value\":{\"family\":\"AF_UNIX\",\"path\":\"/run/x\",\"abstract\":false}}",
              "AF_UNIX /run/x");
    check_arg("{\"type\":\"sockaddr\",\"value\":{\"family\":99}}", "family 99");
    check_arg("{}", "NULL");

    bt_trace t;
    sample(&t, false);
    char *s = bt_describe_return(t.ev[0]);
    CHECK_STREQ(s, "3");
    free(s);
    s = bt_describe_return(t.ev[1]);
    CHECK_STREQ(s, "-1 ENOENT (No such file or directory)");
    free(s);
    s = bt_describe_return(t.ev[4]);
    CHECK_STREQ(s, "no return seen");
    free(s);
    check_frame(&t, "{\"file\":\"/r/src/a.c\",\"line\":3,\"module\":\"/r/x\"}", "src/a.c:3", true);
    check_frame(&t, "{\"file\":\"/r2/a.c\",\"line\":3,\"module\":\"/r2/x\"}", "x", false);
    check_frame(&t, "{\"file\":null,\"line\":null,\"module\":\"/usr/lib/libc.so.6\"}", "libc.so.6", false);
    check_frame(&t, "{}", "?", false);
    bt_trace_clear(&t);
}

void suite_gui_core(void)
{
    test_describe();
    test_filter();
    test_commits();
    test_source();
    test_excerpt();
    test_banner();
}
