#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "minitest.h"
#include "strmap.h"
#include "symbolize.h"

static void test_strmap(void)
{
    strmap *m = strmap_new();
    CHECK(strmap_get(m, "a") == NULL);
    CHECK(!strmap_has(m, "a"));
    int vals[200];
    char key[32];
    for (int i = 0; i < 200; i++) {
        vals[i] = i;
        snprintf(key, sizeof key, "key%d", i);
        CHECK(strmap_put(m, key, &vals[i]) == NULL);
    }
    CHECK_INTEQ(strmap_size(m), 200);
    int ok = 1;
    for (int i = 0; i < 200; i++) {
        snprintf(key, sizeof key, "key%d", i);
        int *v = strmap_get(m, key);
        if (!v || *v != i)
            ok = 0;
    }
    CHECK(ok);
    CHECK(strmap_put(m, "key7", &vals[8]) == &vals[7]);
    CHECK(strmap_get(m, "key7") == &vals[8]);
    CHECK_INTEQ(strmap_size(m), 200);

    const char *a = strmap_intern(m, "interned");
    CHECK(a == strmap_intern(m, "interned"));
    CHECK(strmap_has(m, "interned") && strmap_get(m, "interned") == NULL);

    size_t it = 0, n = 0;
    const char *k;
    void *v;
    while (strmap_next(m, &it, &k, &v))
        n++;
    CHECK_INTEQ(n, 201);
    strmap_free(m, NULL);

    strmap *owned = strmap_new();
    strmap_put(owned, "x", xstrdup("value"));
    strmap_free(owned, free); /* leak-checked by ASan/valgrind */
}

static void test_canon(void)
{
    bt_symbolizer *s = bt_symbolizer_new();
    char tmpl[] = "/tmp/bt-unit.XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL);
    if (!dir) {
        bt_symbolizer_free(s);
        return;
    }
    char real[PATH_MAX];
    CHECK(realpath(dir, real) != NULL);
    char *file = xasprintf("%s/src.c", dir);
    FILE *f = fopen(file, "w");
    CHECK(f != NULL);
    if (f)
        fclose(f);
    char *link = xasprintf("%s/link", dir);
    CHECK(symlink(dir, link) == 0);

    char *want = xasprintf("%s/src.c", real);
    CHECK_STREQ(bt_symbolizer_canon(s, link, "src.c"), want);
    CHECK_STREQ(bt_symbolizer_canon(s, link, "./src.c"), want);
    CHECK_STREQ(bt_symbolizer_canon(s, "/ignored", file), want);
    /* Cached and interned: same pointer. */
    CHECK(bt_symbolizer_canon(s, link, "src.c") == bt_symbolizer_canon(s, link, "src.c"));
    /* Missing file: joined path kept as is. */
    CHECK_STREQ(bt_symbolizer_canon(s, "/nonexistent", "a.c"), "/nonexistent/a.c");
    CHECK_STREQ(bt_symbolizer_canon(s, NULL, "rel.c"), "rel.c");
    CHECK(bt_symbolizer_canon(s, "/x", NULL) == NULL);

    unlink(link);
    unlink(file);
    rmdir(dir);
    free(want);
    free(link);
    free(file);
    bt_symbolizer_free(s);
}

void suite_symbolize(void)
{
    test_strmap();
    test_canon();
}
