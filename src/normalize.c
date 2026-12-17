#include "normalize.h"

#include <errno.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"

typedef struct {
    regex_t re;
    char *repl;
    char *text;   /* original rule, for messages */
} rule;

struct bt_normalizer {
    rule *rules;
    size_t n, cap;
};

/* 32768..65535: Linux allocates ephemeral ports in 32768..60999 by
 * default (net.ipv4.ip_local_port_range); anything above is treated alike. */
#define EPHEMERAL "(3276[89]|327[7-9][0-9]|32[89][0-9][0-9]|3[3-9][0-9][0-9][0-9]|[45][0-9][0-9][0-9][0-9]|6[0-4][0-9][0-9][0-9]|65[0-4][0-9][0-9]|655[0-2][0-9]|6553[0-5])"

static const char *const default_rules[] = {
    "/proc/[0-9]+(/|\"|$)=>/proc/<pid>\\1",
    "/tmp/[^/\"]+=>/tmp/<tmp>",
    "/var/tmp/[^/\"]+=>/var/tmp/<tmp>",
    "^(connect\\(.*:)" EPHEMERAL "\\)$=>\\1<eport>)",
};

bt_normalizer *bt_normalizer_new(bool with_defaults)
{
    bt_normalizer *n = xcalloc(1, sizeof *n);
    if (with_defaults) {
        for (size_t i = 0; i < BT_ARRAY_LEN(default_rules); i++) {
            char *err = NULL;
            if (bt_normalizer_add(n, default_rules[i], &err) < 0)
                bt_die("internal error: default rule: %s", err);
        }
    }
    return n;
}

void bt_normalizer_free(bt_normalizer *n)
{
    if (!n)
        return;
    for (size_t i = 0; i < n->n; i++) {
        regfree(&n->rules[i].re);
        free(n->rules[i].repl);
        free(n->rules[i].text);
    }
    free(n->rules);
    free(n);
}

int bt_normalizer_add(bt_normalizer *n, const char *text, char **err)
{
    *err = NULL;
    const char *arrow = strstr(text, "=>");
    if (!arrow) {
        *err = xasprintf("invalid rule '%s': expected REGEX=>REPLACEMENT", text);
        return -1;
    }
    if (arrow == text) {
        *err = xasprintf("invalid rule '%s': empty regex", text);
        return -1;
    }
    char *pattern = xstrndup(text, (size_t)(arrow - text));
    const char *repl = arrow + 2;
    /* Validate back-references against the number of groups. */
    regex_t re;
    int rc = regcomp(&re, pattern, REG_EXTENDED);
    free(pattern);
    if (rc != 0) {
        char msg[256];
        regerror(rc, &re, msg, sizeof msg);
        *err = xasprintf("invalid regex in rule '%s': %s", text, msg);
        return -1;
    }
    for (const char *p = repl; *p; p++) {
        if (*p == '\\' && p[1] >= '1' && p[1] <= '9' && (size_t)(p[1] - '0') > re.re_nsub) {
            regfree(&re);
            *err = xasprintf("invalid rule '%s': \\%c but only %zu group(s)", text, p[1], re.re_nsub);
            return -1;
        }
        if (*p == '\\' && p[1])
            p++;
    }
    if (n->n == n->cap) {
        n->cap = n->cap ? n->cap * 2 : 8;
        n->rules = xrealloc(n->rules, n->cap * sizeof *n->rules);
    }
    rule *r = &n->rules[n->n++];
    r->re = re;
    r->repl = xstrdup(repl);
    r->text = xstrdup(text);
    return 0;
}

int bt_normalizer_load(bt_normalizer *n, const char *path, char **err)
{
    *err = NULL;
    FILE *f = fopen(path, "re");
    if (!f) {
        *err = xasprintf("cannot open rules file '%s': %s", path, strerror(errno));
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
        if (len == 0 || line[0] == '#')
            continue;
        char *e = NULL;
        if (bt_normalizer_add(n, line, &e) < 0) {
            *err = xasprintf("%s:%ld: %s", path, lineno, e);
            free(e);
            rc = -1;
            break;
        }
    }
    if (rc == 0 && ferror(f)) {
        *err = xasprintf("error reading '%s'", path);
        rc = -1;
    }
    free(line);
    fclose(f);
    return rc;
}

/* Global substitution with sed semantics: an empty match is replaced too
 * (also at the end), except right after a non-empty match. */
static void apply(const rule *r, const char *s, strbuf *out)
{
    regmatch_t m[10];
    const char *p = s;
    int eflags = 0;
    bool after_match = false; /* p is where a non-empty match ended */
    for (;;) {
        if (regexec(&r->re, p, BT_ARRAY_LEN(m), m, eflags) != 0) {
            sb_adds(out, p);
            return;
        }
        if (m[0].rm_so == m[0].rm_eo && m[0].rm_so == 0 && after_match) {
            after_match = false;
            if (!*p)
                return;
            sb_addc(out, *p++);
            eflags = REG_NOTBOL;
            continue;
        }
        sb_addn(out, p, (size_t)m[0].rm_so);
        for (const char *q = r->repl; *q; q++) {
            if (*q == '\\' && q[1] >= '0' && q[1] <= '9') {
                int g = q[1] - '0';
                if (m[g].rm_so >= 0)
                    sb_addn(out, p + m[g].rm_so, (size_t)(m[g].rm_eo - m[g].rm_so));
                q++;
            } else if (*q == '\\' && q[1] == '\\') {
                sb_addc(out, '\\');
                q++;
            } else {
                sb_addc(out, *q);
            }
        }
        if (m[0].rm_eo == m[0].rm_so) {
            /* Empty match: copy one character to make progress. */
            if (!p[m[0].rm_eo])
                return;
            sb_addc(out, p[m[0].rm_eo]);
            p += m[0].rm_eo + 1;
            after_match = false;
        } else {
            p += m[0].rm_eo;
            after_match = true;
        }
        eflags = REG_NOTBOL; /* ^ only matches at the real start */
    }
}

char *bt_normalize(const bt_normalizer *n, const char *s)
{
    char *cur = xstrdup(s);
    for (size_t i = 0; i < n->n; i++) {
        strbuf out = STRBUF_INIT;
        apply(&n->rules[i], cur, &out);
        free(cur);
        cur = sb_detach(&out);
    }
    return cur;
}
