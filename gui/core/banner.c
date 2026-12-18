#include "banner.h"

#include <stdlib.h>
#include <string.h>

static void add(strbuf *sb, const char *sentence)
{
    if (sb->len)
        sb_addc(sb, ' ');
    sb_adds(sb, sentence);
}

char *bt_banner_text(const bt_trace *t)
{
    strbuf sb = STRBUF_INIT;
    if (t->meta && !t->repo)
        add(&sb, "Traced without a git repository: events have no commit.");
    /* The first process is the traced program: it is the one that must
     * have debug information, not the tools it runs. */
    for (size_t i = 0; i < t->n; i++) {
        if (t->ev[i]->no_debuginfo && t->ev[i]->pid == t->ev[0]->pid) {
            add(&sb, "The program has no debug information: its frames cannot be attributed.");
            break;
        }
    }
    if (t->dirty) {
        char *s = xasprintf("The work tree differed from %.7s: modified lines are not committed.",
                            t->commit ? t->commit : "HEAD");
        add(&sb, s);
        free(s);
    }
    /* blametrace reports each process once. */
    size_t uring = 0;
    for (size_t i = 0; i < t->nwarnings; i++) {
        if (strcmp(t->warnings[i].kind, "io_uring") == 0)
            uring++;
    }
    if (uring) {
        char *s = uring == 1 ? xstrdup("1 process uses io_uring: its I/O is not visible.")
                             : xasprintf("%zu processes use io_uring: their I/O is not visible.", uring);
        add(&sb, s);
        free(s);
    }
    /* Kinds added by a newer blametrace: show their own message once. */
    for (size_t i = 0; i < t->nwarnings; i++) {
        const bt_trace_warning *w = &t->warnings[i];
        bool seen = strcmp(w->kind, "io_uring") == 0 || !*w->message;
        for (size_t j = 0; j < i && !seen; j++)
            seen = strcmp(w->message, t->warnings[j].message) == 0;
        if (!seen) {
            char *s = xasprintf("%s.", w->message);
            add(&sb, s);
            free(s);
        }
    }
    if (!sb.len) {
        sb_free(&sb);
        return NULL;
    }
    return sb_detach(&sb);
}
