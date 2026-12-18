#include "describe.h"

#include <stdlib.h>
#include <string.h>

#define AT_FDCWD_VALUE (-100)

static void add_quoted(strbuf *sb, const char *s)
{
    json_quote(sb, s ? s : "");
}

static char *describe_sockaddr(const jv *value)
{
    const char *fam = jv_str(jv_get(value, "family"));
    const char *path = jv_str(jv_get(value, "path"));
    const char *addr = jv_str(jv_get(value, "address"));
    if (path)
        return xasprintf("%s %s%s", fam ? fam : "AF_UNIX",
                         jv_bool(jv_get(value, "abstract"), false) ? "@" : "", path);
    if (addr)
        return xasprintf("%s %s port %lld", fam ? fam : "?", addr,
                         (long long)jv_int(jv_get(value, "port"), 0));
    return fam ? xstrdup(fam) : xasprintf("family %lld", (long long)jv_int(jv_get(value, "family"), 0));
}

char *bt_describe_arg(const jv *arg)
{
    const char *type = jv_str(jv_get(arg, "type"));
    const jv *value = jv_get(arg, "value");
    if (!type)
        type = "";
    if (jv_bool(jv_get(arg, "fault"), false))
        return xstrdup("unreadable address");
    if (jv_is_null(value))
        return xstrdup("NULL");
    strbuf sb = STRBUF_INIT;
    if (strcmp(type, "sockaddr") == 0) {
        char *s = describe_sockaddr(value);
        sb_adds(&sb, s);
        free(s);
    } else if (strcmp(type, "argv") == 0) {
        for (size_t i = 0; i < jv_len(value); i++) {
            if (i)
                sb_addc(&sb, ' ');
            add_quoted(&sb, jv_str(jv_at(value, i)));
        }
    } else if (strcmp(type, "path") == 0) {
        add_quoted(&sb, jv_str(value));
    } else if (jv_str(value)) {
        sb_adds(&sb, jv_str(value));
    } else if (strcmp(type, "fd") == 0 && jv_int(value, 0) == AT_FDCWD_VALUE) {
        sb_adds(&sb, "AT_FDCWD");
    } else if (strcmp(type, "hex") == 0) {
        sb_addf(&sb, "0x%llx", (unsigned long long)jv_int(value, 0));
    } else {
        sb_addf(&sb, "%lld", (long long)jv_int(value, 0));
    }
    if (jv_bool(jv_get(arg, "truncated"), false))
        sb_adds(&sb, " (truncated)");
    return sb_detach(&sb);
}

char *bt_describe_return(const bt_rec *r)
{
    if (r->outcome == BT_OUTCOME_NONE)
        return xstrdup("no return seen");
    if (r->outcome == BT_OUTCOME_OK)
        return xstrdup(r->result);
    int64_t ret = jv_int(jv_get(r->v, "ret"), 0);
    if (ret < 0 && ret > -4096)
        return xasprintf("-1 %s (%s)", r->result, strerror((int)-ret));
    return xasprintf("-1 %s", r->result);
}

char *bt_describe_frame(const bt_trace *t, const jv *frame, bool *in_repo)
{
    const char *file = jv_str(jv_get(frame, "file"));
    long long line = (long long)jv_int(jv_get(frame, "line"), 0);
    size_t n = t->repo ? strlen(t->repo) : 0;
    *in_repo = file && line > 0 && n && strncmp(file, t->repo, n) == 0 && file[n] == '/';
    if (*in_repo)
        return xasprintf("%s:%lld", file + n + 1, line);
    const char *module = jv_str(jv_get(frame, "module"));
    const char *slash = module ? strrchr(module, '/') : NULL;
    return xstrdup(slash ? slash + 1 : module ? module : "?");
}
