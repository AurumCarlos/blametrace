#include <stdlib.h>
#include <string.h>

#include "attrib.h"
#include "blame.h"
#include "minitest.h"
#include "proc.h"

static const char committed[] =
    "7f7897e2b1c4d5e6f708192a3b4c5d6e7f809102 10 10 1\n"
    "author Bob\n"
    "author-mail <bob@example.com>\n"
    "author-time 1709386200\n"
    "author-tz +0100\n"
    "committer Bob\n"
    "committer-mail <bob@example.com>\n"
    "committer-time 1709386200\n"
    "committer-tz +0100\n"
    "summary load config file\n"
    "previous 4fe68a4aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa config.c\n"
    "filename src/config.c\n"
    "\t    int fd = open(path, O_RDONLY);\n";

static const char uncommitted[] =
    "0000000000000000000000000000000000000000 3 3 1\n"
    "author External file (--contents)\n"
    "author-mail <external.file>\n"
    "author-time 1797546622\n"
    "author-tz +0100\n"
    "committer External file (--contents)\n"
    "summary Version of config.c from config.c\n"
    "filename config.c\n"
    "\tnew line\n";

static const char boundary[] =
    "4fe68a4bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb 5 7 1\n"
    "author Alice Smith\n"
    "author-mail <alice@example.com>\n"
    "author-time 1704873600\n"
    "author-tz -0500\n"
    "summary initial skeleton: with \"quotes\"\n"
    "boundary\n"
    "filename main.c\n"
    "\tint main(void)\n";

static void test_porcelain(void)
{
    bt_blame b;
    CHECK(bt_blame_parse_porcelain(committed, &b) == 0);
    CHECK_STREQ(b.commit, "7f7897e2b1c4d5e6f708192a3b4c5d6e7f809102");
    CHECK_STREQ(b.author, "Bob");
    CHECK_STREQ(b.author_mail, "<bob@example.com>");
    CHECK_INTEQ(b.author_time, 1709386200);
    CHECK_STREQ(b.author_tz, "+0100");
    CHECK_STREQ(b.summary, "load config file");
    CHECK_STREQ(b.path, "src/config.c");
    CHECK_INTEQ(b.line, 10);
    CHECK(!b.uncommitted && !b.boundary);
    char date[16];
    bt_blame_date(&b, date);
    CHECK_STREQ(date, "2024-03-02");
    bt_blame_clear(&b);

    CHECK(bt_blame_parse_porcelain(uncommitted, &b) == 0);
    CHECK(b.uncommitted);
    CHECK_STREQ(b.author, "Not Committed Yet");
    CHECK_STREQ(b.summary, "Not Committed Yet");
    CHECK_INTEQ(b.line, 3);
    bt_blame_clear(&b);

    CHECK(bt_blame_parse_porcelain(boundary, &b) == 0);
    CHECK(b.boundary);
    CHECK_STREQ(b.author, "Alice Smith");
    CHECK_STREQ(b.summary, "initial skeleton: with \"quotes\"");
    CHECK_INTEQ(b.line, 5); /* original line number */
    /* 2024-01-10 08:00 UTC is still 2024-01-10 03:00 in -0500... */
    bt_blame_date(&b, date);
    CHECK_STREQ(date, "2024-01-10");
    /* ...but 03:00 UTC is the previous day there. */
    b.author_time = 1704855600; /* 2024-01-10 03:00:00 UTC */
    bt_blame_date(&b, date);
    CHECK_STREQ(date, "2024-01-09");
    strcpy(b.author_tz, "+1400");
    b.author_time = 1704883000; /* 2024-01-10 10:36:40 UTC */
    bt_blame_date(&b, date);
    CHECK_STREQ(date, "2024-01-11");
    bt_blame_clear(&b);

    /* Malformed inputs. */
    CHECK(bt_blame_parse_porcelain("", &b) == -1);
    CHECK(bt_blame_parse_porcelain("fatal: no such path\n", &b) == -1);
    CHECK(bt_blame_parse_porcelain("7f7897e 10 10 1\nauthor x\n", &b) == -1);
    CHECK(bt_blame_parse_porcelain("7f7897e2b1c4d5e6f708192a3b4c5d6e7f809102 x 10\n", &b) == -1);
    /* Missing author-time. */
    CHECK(bt_blame_parse_porcelain("7f7897e2b1c4d5e6f708192a3b4c5d6e7f809102 1 1 1\n"
                                   "author A\nsummary s\n\tx\n",
                                   &b) == -1);
    /* No trailing newline, no content line. */
    CHECK(bt_blame_parse_porcelain("7f7897e2b1c4d5e6f708192a3b4c5d6e7f809102 1 1 1\n"
                                   "author A\nauthor-time 0",
                                   &b) == 0);
    CHECK_STREQ(b.summary, "");
    bt_blame_clear(&b);
}

static void test_attrib(void)
{
    CHECK_STREQ(bt_attrib_relpath("/a/repo", "/a/repo/src/net.c"), "src/net.c");
    CHECK_STREQ(bt_attrib_relpath("/a/repo/", "/a/repo/net.c"), "net.c");
    CHECK(bt_attrib_relpath("/a/repo", "/a/repo2/net.c") == NULL);
    CHECK(bt_attrib_relpath("/a/repo", "/a/repo") == NULL);
    CHECK(bt_attrib_relpath("/a/repo", "/a/repo/") == NULL);
    CHECK(bt_attrib_relpath("/a/repo", "relative/x.c") == NULL);
    CHECK(bt_attrib_relpath("/a/repo", NULL) == NULL);
    CHECK_STREQ(bt_attrib_relpath("/", "/x.c"), "x.c");

    bt_frame frames[4] = {
        {0x1, true, "libc.so.6", "__open64", NULL, 0},
        {0x2, false, "toy", "vendored", "/other/lib.c", 3},
        {0x3, false, "toy", "load_config", "/a/repo/config.c", 10},
        {0x4, false, "toy", "main", "/a/repo/main.c", 21},
    };
    bt_event ev;
    memset(&ev, 0, sizeof ev);
    ev.frames = frames;
    ev.nframes = 4;
    CHECK_INTEQ(bt_attrib_choose(&ev, "/a/repo"), 2);
    CHECK_INTEQ(bt_attrib_choose(&ev, "/other"), 1);
    CHECK_INTEQ(bt_attrib_choose(&ev, "/elsewhere"), -1);
    frames[2].line = 0; /* no line information: skipped */
    CHECK_INTEQ(bt_attrib_choose(&ev, "/a/repo"), 3);
    ev.nframes = 0;
    CHECK_INTEQ(bt_attrib_choose(&ev, "/a/repo"), -1);
}

static void test_proc(void)
{
    const char *echo[] = {"printf", "%s|%s", "a b", "$(id)", NULL};
    char *out = bt_proc_output(echo, NULL, NULL);
    /* Arguments are passed verbatim: no shell expansion. */
    CHECK_STREQ(out, "a b|$(id)");
    free(out);

    const char *pwd[] = {"pwd", NULL};
    out = bt_proc_output(pwd, "/tmp", NULL);
    CHECK_STREQ(out, "/tmp");
    free(out);

    const char *fail[] = {"ls", "/nonexistent-bt-dir", NULL};
    char *err = NULL;
    CHECK(bt_proc_output(fail, NULL, &err) == NULL);
    CHECK(err && strstr(err, "No such file") != NULL);
    free(err);

    bt_proc_result r;
    const char *f[] = {"false", NULL};
    CHECK(bt_proc_run(f, NULL, BT_PROC_CAPTURE, &r) == 0);
    CHECK(!bt_proc_ok(&r));
    CHECK_INTEQ(bt_proc_exit_code(&r), 1);
    bt_proc_result_free(&r);

    /* Large output: no pipe deadlock. */
    const char *big[] = {"head", "-c", "1000000", "/dev/zero", NULL};
    CHECK(bt_proc_run(big, NULL, BT_PROC_CAPTURE, &r) == 0);
    CHECK_INTEQ(r.out_len, 1000000);
    bt_proc_result_free(&r);

    const char *missing[] = {"bt-no-such-program", NULL};
    CHECK(bt_proc_run(missing, NULL, BT_PROC_CAPTURE, &r) == -1);
}

void suite_blame(void)
{
    test_porcelain();
    test_attrib();
    test_proc();
}
