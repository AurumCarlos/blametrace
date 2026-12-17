#include "diff.h"

#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common.h"
#include "output.h"
#include "strmap.h"

typedef struct {
    char *key;
    size_t count;
    jv *ev;        /* first occurrence, kept for display */
} entry;

typedef struct {
    entry *v;
    size_t n, cap;
    strmap *index; /* key -> entry index + 1 */
} trace;

static void trace_free(trace *t)
{
    for (size_t i = 0; i < t->n; i++) {
        free(t->v[i].key);
        jv_free(t->v[i].ev);
    }
    free(t->v);
    strmap_free(t->index, NULL);
}

char *bt_diff_key(const jv *ev, const bt_normalizer *n, bool ignore_result)
{
    const char *sig = jv_str(jv_get(ev, "signature"));
    if (!sig)
        return NULL;
    char *norm = bt_normalize(n, sig);
    if (ignore_result)
        return norm;
    const char *outcome;
    const char *err = jv_str(jv_get(ev, "errno"));
    if (err)
        outcome = err;
    else if (jv_is_null(jv_get(ev, "ret")))
        outcome = "?";
    else
        outcome = "ok";
    char *key = xasprintf("%s = %s", norm, outcome);
    free(norm);
    return key;
}

static int load(const char *path, const bt_normalizer *n, bool ignore_result, trace *t)
{
    memset(t, 0, sizeof *t);
    t->index = strmap_new();
    FILE *f = fopen(path, "re");
    if (!f) {
        bt_warn_errno("cannot open '%s'", path);
        return -1;
    }
    char *line = NULL;
    size_t cap = 0;
    ssize_t len;
    long lineno = 0;
    int rc = 0;
    while ((len = getline(&line, &cap, f)) >= 0) {
        lineno++;
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = '\0';
        if (len == 0)
            continue;
        char *err = NULL;
        jv *v = jv_parse(line, &err);
        if (!v) {
            bt_warn("%s:%ld: invalid JSON: %s", path, lineno, err);
            free(err);
            rc = -1;
            break;
        }
        const char *type = jv_str(jv_get(v, "type"));
        if (!type || strcmp(type, "event") != 0) {
            if (type && strcmp(type, "meta") == 0 && jv_int(jv_get(v, "format"), 0) != 1)
                bt_warn("warning: %s: unknown trace format version", path);
            jv_free(v);
            continue;
        }
        char *key = bt_diff_key(v, n, ignore_result);
        if (!key) {
            bt_warn("%s:%ld: event without a signature", path, lineno);
            jv_free(v);
            rc = -1;
            break;
        }
        uintptr_t idx = (uintptr_t)strmap_get(t->index, key);
        if (idx) {
            t->v[idx - 1].count++;
            free(key);
            jv_free(v);
            continue;
        }
        if (t->n == t->cap) {
            t->cap = t->cap ? t->cap * 2 : 64;
            t->v = xrealloc(t->v, t->cap * sizeof *t->v);
        }
        t->v[t->n] = (entry){key, 1, v};
        t->n++;
        strmap_put(t->index, key, (void *)(uintptr_t)t->n);
    }
    if (rc == 0 && ferror(f)) {
        bt_warn("error reading '%s'", path);
        rc = -1;
    }
    free(line);
    fclose(f);
    return rc;
}

#define C_RESET "\033[0m"
#define C_RED "\033[31m"
#define C_GREEN "\033[32m"

static void print_text(FILE *out, bool color, bool added, const entry *e)
{
    strbuf sb = STRBUF_INIT;
    if (color)
        sb_adds(&sb, added ? C_GREEN : C_RED);
    sb_addc(&sb, added ? '+' : '-');
    sb_addc(&sb, ' ');
    sb_adds(&sb, e->key);
    if (e->count > 1)
        sb_addf(&sb, " [x%zu]", e->count);
    if (color)
        sb_adds(&sb, C_RESET);

    const jv *loc = jv_get(e->ev, "location");
    if (jv_is_null(loc)) {
        sb_adds(&sb, "  <- <no frame in repo>");
    } else {
        const char *fn = jv_str(jv_get(loc, "function"));
        sb_addf(&sb, "  <- %s:%lld %s()", jv_str(jv_get(loc, "file")) ? jv_str(jv_get(loc, "file")) : "?",
                (long long)jv_int(jv_get(loc, "line"), 0), fn ? fn : "??");
        const jv *b = jv_get(e->ev, "blame");
        if (added) {
            /* For an addition, the blame says which commit introduced it. */
            if (jv_is_null(b)) {
                sb_adds(&sb, "  <- <blame unavailable>");
            } else if (jv_bool(jv_get(b, "uncommitted"), false)) {
                sb_adds(&sb, "  <- Not Committed Yet");
            } else {
                const char *commit = jv_str(jv_get(b, "commit"));
                sb_addf(&sb, "  <- %.7s \"%s\" (%s, %s)", commit ? commit : "?",
                        jv_str(jv_get(b, "summary")) ? jv_str(jv_get(b, "summary")) : "",
                        jv_str(jv_get(b, "author")) ? jv_str(jv_get(b, "author")) : "?",
                        jv_str(jv_get(b, "date")) ? jv_str(jv_get(b, "date")) : "?");
            }
        }
    }
    sb_addc(&sb, '\n');
    fputs(sb_str(&sb), out);
    sb_free(&sb);
}

static void print_json(FILE *out, bool added, const entry *e, bool ignore_result)
{
    strbuf sb = STRBUF_INIT;
    bt_jw w;
    jw_init(&w, &sb);
    jw_obj_begin(&w);
    jw_key(&w, "change");
    jw_str(&w, added ? "added" : "removed");
    jw_key(&w, "key");
    jw_str(&w, e->key);
    jw_key(&w, "syscall");
    jw_value(&w, jv_get(e->ev, "syscall"));
    jw_key(&w, "call");
    jw_value(&w, jv_get(e->ev, "call"));
    if (!ignore_result) {
        jw_key(&w, "errno");
        jw_value(&w, jv_get(e->ev, "errno"));
    }
    jw_key(&w, "count");
    jw_uint(&w, e->count);
    jw_key(&w, "location");
    jw_value(&w, jv_get(e->ev, "location"));
    jw_key(&w, "blame");
    jw_value(&w, jv_get(e->ev, "blame"));
    jw_obj_end(&w);
    sb_addc(&sb, '\n');
    fputs(sb_str(&sb), out);
    sb_free(&sb);
}

static void diff_usage(void)
{
    fprintf(stderr,
            "usage: blametrace diff [options] A.jsonl B.jsonl\n"
            "\n"
            "Reports behaviours present in only one of two traces made with\n"
            "`blametrace run --json`; additions show the blame from B.\n"
            "Exit status: 0 same behaviour, 1 differences, 2 error.\n"
            "\n"
            "  --rule 'REGEX=>REPL'  extra normalization rule (POSIX ERE, \\1..\\9),\n"
            "                        applied to each event signature; repeatable\n"
            "  --rules FILE          rules from FILE, one per line ('#' comments)\n"
            "  --no-default-rules    do not normalize pids, /tmp names, ephemeral ports\n"
            "  --ignore-result       compare calls only, not their success/errno\n"
            "  --json                JSON Lines output\n"
            "  --color WHEN          auto (default), always or never\n");
}

int bt_cmd_diff(int argc, char **argv)
{
    enum { OPT_RULE = 256, OPT_RULES, OPT_NO_DEFAULTS, OPT_IGNORE_RESULT, OPT_JSON, OPT_COLOR };
    static const struct option longopts[] = {
        {"rule", required_argument, NULL, OPT_RULE},
        {"rules", required_argument, NULL, OPT_RULES},
        {"no-default-rules", no_argument, NULL, OPT_NO_DEFAULTS},
        {"ignore-result", no_argument, NULL, OPT_IGNORE_RESULT},
        {"json", no_argument, NULL, OPT_JSON},
        {"color", required_argument, NULL, OPT_COLOR},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };
    /* Rules are collected first so --no-default-rules may come last. */
    const char **rules = xcalloc((size_t)argc, sizeof *rules);
    bool *rule_is_file = xcalloc((size_t)argc, sizeof *rule_is_file);
    size_t nrules = 0;
    bool defaults = true, ignore_result = false, json = false;
    bt_color_mode color = BT_COLOR_AUTO;
    int status = 2;
    bt_normalizer *norm = NULL;

    optind = 1;
    int c;
    while ((c = getopt_long(argc, argv, "h", longopts, NULL)) != -1) {
        switch (c) {
        case OPT_RULE:
        case OPT_RULES:
            rule_is_file[nrules] = c == OPT_RULES;
            rules[nrules++] = optarg;
            break;
        case OPT_NO_DEFAULTS:
            defaults = false;
            break;
        case OPT_IGNORE_RESULT:
            ignore_result = true;
            break;
        case OPT_JSON:
            json = true;
            break;
        case OPT_COLOR:
            if (bt_color_mode_parse(optarg, &color) < 0) {
                bt_warn("invalid --color value '%s'", optarg);
                goto out;
            }
            break;
        case 'h':
            diff_usage();
            status = 0;
            goto out;
        default:
            diff_usage();
            goto out;
        }
    }
    if (argc - optind != 2) {
        bt_warn("diff: expected two trace files");
        diff_usage();
        goto out;
    }

    norm = bt_normalizer_new(defaults);
    for (size_t i = 0; i < nrules; i++) {
        char *err = NULL;
        int rc = rule_is_file[i] ? bt_normalizer_load(norm, rules[i], &err)
                                 : bt_normalizer_add(norm, rules[i], &err);
        if (rc < 0) {
            bt_warn("%s", err);
            free(err);
            goto out;
        }
    }

    trace a, b;
    if (load(argv[optind], norm, ignore_result, &a) < 0) {
        trace_free(&a);
        goto out;
    }
    if (load(argv[optind + 1], norm, ignore_result, &b) < 0) {
        trace_free(&a);
        trace_free(&b);
        goto out;
    }

    bool use_color = !json && (color == BT_COLOR_ALWAYS ||
                               (color == BT_COLOR_AUTO && isatty(STDOUT_FILENO) && !getenv("NO_COLOR")));
    size_t added = 0, removed = 0;
    /* Additions in the order they first happen in B, then removals in
     * the order of A: stable, readable output. */
    for (size_t i = 0; i < b.n; i++) {
        if (strmap_has(a.index, b.v[i].key))
            continue;
        added++;
        if (json)
            print_json(stdout, true, &b.v[i], ignore_result);
        else
            print_text(stdout, use_color, true, &b.v[i]);
    }
    for (size_t i = 0; i < a.n; i++) {
        if (strmap_has(b.index, a.v[i].key))
            continue;
        removed++;
        if (json)
            print_json(stdout, false, &a.v[i], ignore_result);
        else
            print_text(stdout, use_color, false, &a.v[i]);
    }
    if (fflush(stdout) != 0 || ferror(stdout)) {
        bt_warn_errno("error writing the diff");
        status = 2;
    } else {
        fprintf(stderr, "%zu added, %zu removed\n", added, removed);
        status = added || removed ? 1 : 0;
    }
    trace_free(&a);
    trace_free(&b);

out:
    bt_normalizer_free(norm);
    free(rules);
    free(rule_is_file);
    return status;
}
