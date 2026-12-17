#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "event.h"
#include "json.h"
#include "minitest.h"
#include "output.h"
#include "syscalls.h"

static void test_writer(void)
{
    strbuf sb = STRBUF_INIT;
    bt_jw w;
    jw_init(&w, &sb);
    jw_obj_begin(&w);
    jw_key(&w, "a");
    jw_int(&w, -3);
    jw_key(&w, "b");
    jw_arr_begin(&w);
    jw_str(&w, "x");
    jw_null(&w);
    jw_bool(&w, true);
    jw_obj_begin(&w);
    jw_obj_end(&w);
    jw_arr_begin(&w);
    jw_arr_end(&w);
    jw_arr_end(&w);
    jw_key(&w, "c");
    jw_str(&w, NULL);
    jw_key(&w, "d");
    jw_uint(&w, 18446744073709551615ULL);
    jw_obj_end(&w);
    CHECK_STREQ(sb_str(&sb), "{\"a\":-3,\"b\":[\"x\",null,true,{},[]],\"c\":null,\"d\":18446744073709551615}");
    sb_free(&sb);

    json_quote(&sb, "q\"b\\s\n\t\x01\x7f é €");
    CHECK_STREQ(sb_str(&sb), "\"q\\\"b\\\\s\\n\\t\\u0001\\u007f é €\"");
    sb_reset(&sb);
    /* Invalid UTF-8: lone continuation byte, truncated sequence,
     * overlong encoding, encoded surrogate. */
    json_quote(&sb, "a\x80" "b\xc3" "c\xc0\xaf" "d\xed\xa0\x80");
    CHECK_STREQ(sb_str(&sb), "\"a\\udc80b\\udcc3c\\udcc0\\udcafd\\udced\\udca0\\udc80\"");
    sb_free(&sb);
}

static void test_parser(void)
{
    char *err = NULL;
    jv *v = jv_parse(" {\"n\": -12, \"f\": 1.5e2, \"s\": \"a\\u00e9\\ud83d\\ude00\\/\\n\","
                     " \"t\": true, \"F\": false, \"z\": null, \"arr\": [1, [2, {}], \"x\"]} ",
                     &err);
    CHECK(v != NULL);
    CHECK(err == NULL);
    if (!v)
        return;
    CHECK_INTEQ(jv_int(jv_get(v, "n"), 0), -12);
    CHECK(jv_get(v, "f")->num == 150.0 && !jv_get(v, "f")->is_int);
    CHECK_STREQ(jv_str(jv_get(v, "s")), "a\xc3\xa9\xf0\x9f\x98\x80/\n");
    CHECK(jv_bool(jv_get(v, "t"), false));
    CHECK(!jv_bool(jv_get(v, "F"), true));
    CHECK(jv_is_null(jv_get(v, "z")));
    CHECK(jv_is_null(jv_get(v, "missing")));
    CHECK_INTEQ(jv_len(jv_get(v, "arr")), 3);
    CHECK_INTEQ(jv_int(jv_at(jv_at(jv_get(v, "arr"), 1), 0), 0), 2);
    CHECK(jv_at(jv_get(v, "arr"), 3) == NULL);
    CHECK(jv_str(jv_get(v, "n")) == NULL);
    jv_free(v);

    /* Round trip of arbitrary bytes. */
    const char *bytes = "p\x80q\xff/\xc3\xa9";
    strbuf sb = STRBUF_INIT;
    json_quote(&sb, bytes);
    v = jv_parse(sb_str(&sb), NULL);
    CHECK(v && strcmp(jv_str(v), bytes) == 0);
    jv_free(v);
    sb_free(&sb);

    static const char *bad[] = {
        "", "{", "[1,]", "{\"a\" 1}", "{\"a\":1,}", "\"abc", "\"a\x01\"", "01", "1.", "-", "1e",
        "tru", "nul", "[1] x", "\"\\q\"", "\"\\u12\"", "\"\\u0000\"", "{1:2}", "[\"a\" \"b\"]",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err = NULL;
        v = jv_parse(bad[i], &err);
        if (v)
            fprintf(stderr, "accepted invalid JSON: %s\n", bad[i]);
        CHECK(v == NULL);
        CHECK(err != NULL);
        free(err);
    }
    /* Depth limit. */
    strbuf deep = STRBUF_INIT;
    for (int i = 0; i < 100; i++)
        sb_addc(&deep, '[');
    for (int i = 0; i < 100; i++)
        sb_addc(&deep, ']');
    CHECK(jv_parse(sb_str(&deep), NULL) == NULL);
    sb_free(&deep);
    /* Lone high surrogate: replaced, not rejected. */
    v = jv_parse("\"\\ud800x\"", NULL);
    CHECK(v && strcmp(jv_str(v), "\xef\xbf\xbdx") == 0);
    jv_free(v);
}

static void test_event_json(void)
{
    struct sockaddr_in in4;
    memset(&in4, 0, sizeof in4);
    in4.sin_family = AF_INET;
    in4.sin_port = htons(8080);
    in4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    uint64_t raw[6] = {5, (uint64_t)(uintptr_t)&in4, sizeof in4, 0, 0, 0};
    bt_event *ev = bt_event_new();
    bt_syscall_decode(bt_syscall_by_name("connect"), getpid(), raw, ev);
    ev->seq = 4;
    ev->pid = 100;
    ev->tid = 101;
    ev->has_ret = true;
    ev->ret = -111;
    bt_frame frames[2] = {
        {0x7f00, true, "/usr/lib/libc.so.6", "connect", NULL, 0},
        {0x5500, false, "/r/toy", "send_metrics", "/r/src/net.c", 23},
    };
    ev->frames = frames;
    ev->nframes = 2;
    ev->chosen = 1;
    bt_blame b;
    memset(&b, 0, sizeof b);
    strcpy(b.commit, "be2a798a51051e3cbee5c9cf521a2da9b14712bb");
    b.author = "Carol";
    b.author_mail = "<carol@example.com>";
    b.author_time = 1718442000;
    strcpy(b.author_tz, "+0200");
    b.summary = "add telemetry";
    b.path = "src/net.c";
    b.line = 23;
    ev->blame = &b;

    strbuf sb = STRBUF_INIT;
    bt_event_to_json(ev, "/r", &sb);
    char *err = NULL;
    jv *v = jv_parse(sb_str(&sb), &err);
    CHECK(v != NULL);
    if (!v) {
        fprintf(stderr, "%s\n%s\n", err, sb_str(&sb));
        free(err);
    } else {
        CHECK_STREQ(jv_str(jv_get(v, "type")), "event");
        CHECK_STREQ(jv_str(jv_get(v, "syscall")), "connect");
        CHECK_STREQ(jv_str(jv_get(v, "call")), "connect(127.0.0.1:8080)");
        CHECK_STREQ(jv_str(jv_get(v, "signature")), "connect(127.0.0.1:8080)");
        CHECK_INTEQ(jv_int(jv_get(v, "pid"), 0), 100);
        CHECK_INTEQ(jv_int(jv_get(v, "tid"), 0), 101);
        CHECK_INTEQ(jv_int(jv_get(v, "ret"), 0), -111);
        CHECK_STREQ(jv_str(jv_get(v, "errno")), "ECONNREFUSED");
        const jv *addr = jv_get(jv_at(jv_get(v, "args"), 1), "value");
        CHECK_STREQ(jv_str(jv_get(addr, "family")), "AF_INET");
        CHECK_STREQ(jv_str(jv_get(addr, "address")), "127.0.0.1");
        CHECK_INTEQ(jv_int(jv_get(addr, "port"), 0), 8080);
        CHECK_INTEQ(jv_len(jv_get(v, "stack")), 2);
        CHECK(jv_is_null(jv_get(jv_at(jv_get(v, "stack"), 0), "file")));
        CHECK_INTEQ(jv_int(jv_get(v, "frame"), -1), 1);
        CHECK_STREQ(jv_str(jv_get(jv_get(v, "location"), "file")), "src/net.c");
        CHECK_STREQ(jv_str(jv_get(jv_get(v, "blame"), "author")), "Carol");
        CHECK_STREQ(jv_str(jv_get(jv_get(v, "blame"), "date")), "2024-06-15");
        CHECK(!jv_bool(jv_get(jv_get(v, "blame"), "uncommitted"), true));
    }
    jv_free(v);
    sb_free(&sb);

    /* No attribution, no exit. */
    ev->chosen = -1;
    ev->blame = NULL;
    ev->has_ret = false;
    ev->flags = BT_EV_NO_EXIT;
    bt_event_to_json(ev, NULL, &sb);
    v = jv_parse(sb_str(&sb), NULL);
    CHECK(v != NULL);
    CHECK(jv_get(v, "ret") && jv_is_null(jv_get(v, "ret")));
    CHECK(jv_get(v, "location") && jv_is_null(jv_get(v, "location")));
    CHECK(jv_get(v, "blame") && jv_is_null(jv_get(v, "blame")));
    CHECK_STREQ(jv_str(jv_at(jv_get(v, "flags"), 0)), "no_exit");
    jv_free(v);
    sb_free(&sb);

    ev->frames = NULL; /* not owned */
    bt_event_free(ev);
}

void suite_json(void)
{
    test_writer();
    test_parser();
    test_event_json();
}
