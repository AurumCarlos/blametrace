/* jsonl_query FILE PATH... - test helper. Parses every line of a JSON
 * Lines file (exit 1 with a message on the first invalid line) and prints,
 * for each line, the values at the given dotted paths, tab-separated.
 * Path components are member names or array indexes: "blame.author",
 * "args.1.value.port", "stack.0.function". Missing values print as "-",
 * null as "null", containers as "<object>" / "<array:N>". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"
#include "json.h"

static const jv *lookup(const jv *v, const char *path)
{
    char *copy = xstrdup(path);
    char *save = NULL;
    for (char *tok = strtok_r(copy, ".", &save); tok && v; tok = strtok_r(NULL, ".", &save)) {
        if (v->type == JV_ARRAY) {
            char *end;
            long i = strtol(tok, &end, 10);
            v = *end || i < 0 ? NULL : jv_at(v, (size_t)i);
        } else {
            v = jv_get(v, tok);
        }
    }
    free(copy);
    return v;
}

static void print_value(const jv *v)
{
    if (!v) {
        fputs("-", stdout);
        return;
    }
    switch (v->type) {
    case JV_NULL: fputs("null", stdout); break;
    case JV_BOOL: fputs(v->b ? "true" : "false", stdout); break;
    case JV_NUMBER:
        if (v->is_int)
            printf("%lld", (long long)v->i);
        else
            printf("%g", v->num);
        break;
    case JV_STRING: fputs(v->s, stdout); break;
    case JV_ARRAY: printf("<array:%zu>", v->n); break;
    case JV_OBJECT: fputs("<object>", stdout); break;
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: jsonl_query FILE [PATH...]\n");
        return 2;
    }
    FILE *f = fopen(argv[1], "r");
    if (!f) {
        perror(argv[1]);
        return 2;
    }
    char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    long lineno = 0;
    int rc = 0;
    while ((n = getline(&line, &cap, f)) > 0) {
        lineno++;
        if (line[n - 1] != '\n') {
            fprintf(stderr, "%s:%ld: missing newline\n", argv[1], lineno);
            rc = 1;
            break;
        }
        line[n - 1] = '\0';
        char *err = NULL;
        jv *v = jv_parse(line, &err);
        if (!v || v->type != JV_OBJECT) {
            fprintf(stderr, "%s:%ld: invalid JSON object: %s\n", argv[1], lineno, err ? err : "not an object");
            free(err);
            jv_free(v);
            rc = 1;
            break;
        }
        for (int i = 2; i < argc; i++) {
            if (i > 2)
                fputc('\t', stdout);
            print_value(lookup(v, argv[i]));
        }
        if (argc > 2)
            fputc('\n', stdout);
        jv_free(v);
    }
    free(line);
    fclose(f);
    return rc;
}
