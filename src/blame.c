#include "blame.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>

#include "common.h"
#include "proc.h"
#include "strmap.h"

struct bt_blamer {
    char *root;
    char commit[41];
    bool dirty;
    strmap *cache;      /* "line:relpath" -> bt_blame* or &failed */
    strmap *warned;     /* relpaths whose blame failed (warn once) */
};

/* Cached negative result. */
static bt_blame failed;

void bt_blame_clear(bt_blame *b)
{
    free(b->author);
    free(b->author_mail);
    free(b->summary);
    free(b->path);
    memset(b, 0, sizeof *b);
}

static void free_cached(void *p)
{
    if (p != &failed) {
        bt_blame_clear(p);
        free(p);
    }
}

static bool is_hex40(const char *s)
{
    for (int i = 0; i < 40; i++)
        if (!isxdigit((unsigned char)s[i]))
            return false;
    return true;
}

int bt_blame_parse_porcelain(const char *text, bt_blame *out)
{
    memset(out, 0, sizeof *out);
    const char *p = text;
    /* Header: "<40-hex> <orig-line> <final-line>[ <count>]" */
    if (strlen(p) < 41 || !is_hex40(p) || p[40] != ' ')
        return -1;
    memcpy(out->commit, p, 40);
    out->commit[40] = '\0';
    char *end;
    long orig = strtol(p + 41, &end, 10);
    if (end == p + 41 || orig <= 0 || orig > INT_MAX)
        return -1;
    out->line = (int)orig;
    p = strchr(p, '\n');
    bool have_author = false, have_time = false;
    while (p && *++p && *p != '\t') {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        const char *sp = memchr(p, ' ', len);
        size_t klen = sp ? (size_t)(sp - p) : len;
        const char *val = sp ? sp + 1 : p + len;
        size_t vlen = len - (size_t)(val - p);
#define KEY(k) (klen == sizeof(k) - 1 && memcmp(p, k, klen) == 0)
        if (KEY("author")) {
            free(out->author);
            out->author = xstrndup(val, vlen);
            have_author = true;
        } else if (KEY("author-mail")) {
            free(out->author_mail);
            out->author_mail = xstrndup(val, vlen);
        } else if (KEY("author-time")) {
            out->author_time = strtoll(val, NULL, 10);
            have_time = true;
        } else if (KEY("author-tz")) {
            snprintf(out->author_tz, sizeof out->author_tz, "%.*s", (int)vlen, val);
        } else if (KEY("summary")) {
            free(out->summary);
            out->summary = xstrndup(val, vlen);
        } else if (KEY("filename")) {
            free(out->path);
            out->path = xstrndup(val, vlen);
        } else if (KEY("boundary")) {
            out->boundary = true;
        }
#undef KEY
        p = eol;
    }
    if (!have_author || !have_time) {
        bt_blame_clear(out);
        return -1;
    }
    if (strspn(out->commit, "0") == 40) {
        /* With --contents git names the author "External file
         * (--contents)": present it like a plain `git blame`. */
        out->uncommitted = true;
        free(out->author);
        out->author = xstrdup(BT_NOT_COMMITTED);
        free(out->summary);
        out->summary = xstrdup(BT_NOT_COMMITTED);
        free(out->author_mail);
        out->author_mail = xstrdup("<not.committed.yet>");
    }
    if (!out->summary)
        out->summary = xstrdup("");
    if (!out->author_mail)
        out->author_mail = xstrdup("");
    return 0;
}

void bt_blame_date(const bt_blame *b, char buf[16])
{
    long off = 0;
    const char *tz = b->author_tz;
    if ((tz[0] == '+' || tz[0] == '-') && strlen(tz) == 5) {
        int hh = (tz[1] - '0') * 10 + (tz[2] - '0');
        int mm = (tz[3] - '0') * 10 + (tz[4] - '0');
        off = (hh * 60L + mm) * 60L;
        if (tz[0] == '-')
            off = -off;
    }
    time_t t = (time_t)(b->author_time + off);
    struct tm tm;
    if (!gmtime_r(&t, &tm) || strftime(buf, 16, "%Y-%m-%d", &tm) == 0)
        snprintf(buf, 16, "?");
}

static char *git_output(const char *root, const char *const *args, char **err)
{
    const char *argv[16];
    size_t n = 0;
    argv[n++] = "git";
    if (root) {
        argv[n++] = "-C";
        argv[n++] = root;
    }
    for (; *args && n < BT_ARRAY_LEN(argv) - 1; args++)
        argv[n++] = *args;
    argv[n] = NULL;
    return bt_proc_output(argv, NULL, err);
}

bt_blamer *bt_blamer_open(const char *dir, const char *rev, char **err)
{
    *err = NULL;
    char *gerr = NULL;
    const char *a1[] = {"rev-parse", "--show-toplevel", NULL};
    char *top = git_output(dir, a1, &gerr);
    if (!top) {
        /* git's own message only matters when it is not the usual one. */
        bool plain = !gerr || strstr(gerr, "not a git repository");
        *err = xasprintf("'%s' is not in a git work tree%s%s", dir, plain ? "" : ": ",
                         plain ? "" : gerr);
        free(gerr);
        return NULL;
    }
    char *root = realpath(top, NULL);
    free(top);
    if (!root) {
        *err = xasprintf("cannot resolve repository root of '%s'", dir);
        return NULL;
    }

    /* --end-of-options: a revision starting with '-' is not an option. */
    char *spec = xasprintf("%s^{commit}", rev ? rev : "HEAD");
    const char *a2[] = {"rev-parse", "--verify", "--quiet", "--end-of-options", spec, NULL};
    char *hash = git_output(root, a2, &gerr);
    free(spec);
    free(gerr);
    gerr = NULL;
    if (!hash || strlen(hash) != 40 || !is_hex40(hash)) {
        *err = xasprintf("'%s' is not a valid revision in %s", rev ? rev : "HEAD", root);
        free(hash);
        free(root);
        return NULL;
    }

    bt_blamer *b = xcalloc(1, sizeof *b);
    b->root = root;
    memcpy(b->commit, hash, 41);
    free(hash);
    b->cache = strmap_new();
    b->warned = strmap_new();

    /* Tracked files differing from the revision (untracked ones are
     * reported as uncommitted anyway). */
    const char *argv[] = {"git", "-C", root, "diff", "--quiet", b->commit, "--", NULL};
    bt_proc_result r;
    if (bt_proc_run(argv, NULL, BT_PROC_CAPTURE, &r) == 0) {
        b->dirty = bt_proc_exit_code(&r) == 1;
        bt_proc_result_free(&r);
    }
    return b;
}

void bt_blamer_free(bt_blamer *b)
{
    if (!b)
        return;
    strmap_free(b->cache, free_cached);
    strmap_free(b->warned, NULL);
    free(b->root);
    free(b);
}

const char *bt_blamer_root(const bt_blamer *b)
{
    return b->root;
}

const char *bt_blamer_commit(const bt_blamer *b)
{
    return b->commit;
}

bool bt_blamer_dirty(const bt_blamer *b)
{
    return b->dirty;
}

static bt_blame *run_blame(bt_blamer *b, const char *relpath, int line)
{
    char range[48];
    snprintf(range, sizeof range, "%d,%d", line, line);
    char *abs = xasprintf("%s/%s", b->root, relpath);
    /* --contents: annotate the file as it is on disk (what was compiled),
     * starting from the recorded revision. Lines differing from it come
     * back with the null commit. */
    const char *argv[] = {"git", "-C", b->root, "blame", "--porcelain", "-L", range,
                          "--contents", abs, b->commit, "--", relpath, NULL};
    bt_proc_result r;
    int rc = bt_proc_run(argv, NULL, BT_PROC_CAPTURE, &r);
    free(abs);
    if (rc < 0)
        return NULL;

    bt_blame *res = NULL;
    if (bt_proc_ok(&r)) {
        res = xcalloc(1, sizeof *res);
        if (bt_blame_parse_porcelain(r.out, res) < 0) {
            free(res);
            res = NULL;
            if (!strmap_has(b->warned, relpath)) {
                strmap_put(b->warned, relpath, NULL);
                bt_warn("cannot parse git blame output for %s:%d", relpath, line);
            }
        }
    } else if (strstr(r.err, "no such path")) {
        /* File not in the revision (new, untracked): every line of it is
         * uncommitted. */
        res = xcalloc(1, sizeof *res);
        memset(res->commit, '0', 40);
        res->uncommitted = true;
        res->author = xstrdup(BT_NOT_COMMITTED);
        res->author_mail = xstrdup("<not.committed.yet>");
        res->author_time = (int64_t)time(NULL);
        snprintf(res->author_tz, sizeof res->author_tz, "+0000");
        res->summary = xstrdup(BT_NOT_COMMITTED);
        res->path = xstrdup(relpath);
        res->line = line;
    } else if (!strmap_has(b->warned, relpath)) {
        strmap_put(b->warned, relpath, NULL);
        size_t len = strcspn(r.err, "\n");
        bt_warn("git blame failed for %s:%d: %.*s", relpath, line, (int)len, r.err);
    }
    bt_proc_result_free(&r);
    return res;
}

const bt_blame *bt_blamer_line(bt_blamer *b, const char *relpath, int line)
{
    if (line <= 0)
        return NULL;
    char *key = xasprintf("%d:%s", line, relpath);
    bt_blame *hit = strmap_get(b->cache, key);
    if (!hit) {
        hit = run_blame(b, relpath, line);
        strmap_put(b->cache, key, hit ? hit : &failed);
    }
    free(key);
    return hit == &failed ? NULL : hit;
}
