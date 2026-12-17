#include "event.h"

#include <fcntl.h>
#include <stdlib.h>

#include "decode.h"

bt_event *bt_event_new(void)
{
    bt_event *ev = xcalloc(1, sizeof *ev);
    ev->chosen = -1;
    return ev;
}

void bt_event_free(bt_event *ev)
{
    if (!ev)
        return;
    for (int i = 0; i < BT_MAX_ARGS; i++) {
        free(ev->args[i].str);
        bt_free_argv(ev->args[i].argv);
    }
    free(ev->frames);
    free(ev);
}

bool bt_ret_is_error(int64_t ret)
{
    return ret < 0 && ret >= -4095;
}

static void format_arg(const bt_arg *a, bool normalized, strbuf *sb)
{
    switch (a->kind) {
    case BT_ARG_INT:
        sb_addf(sb, "%lld", (long long)a->raw);
        break;
    case BT_ARG_FD:
        if ((int)a->raw == AT_FDCWD)
            sb_adds(sb, "AT_FDCWD");
        else if (normalized)
            sb_adds(sb, "<fd>");
        else
            sb_addf(sb, "%d", (int)a->raw);
        break;
    case BT_ARG_PATH:
        if (!a->raw)
            sb_adds(sb, "NULL");
        else if (a->fault)
            sb_addf(sb, "%#llx", (unsigned long long)a->raw);
        else {
            bt_format_quoted(a->str, sb);
            if (a->truncated)
                sb_adds(sb, "...");
        }
        break;
    case BT_ARG_OPEN_FLAGS:
        bt_format_open_flags(a->raw, sb);
        break;
    case BT_ARG_MODE:
        sb_addf(sb, "%#04llo", (unsigned long long)a->raw);
        break;
    case BT_ARG_HEX:
        sb_addf(sb, "%#llx", (unsigned long long)a->raw);
        break;
    case BT_ARG_SOCKADDR:
        if (a->fault)
            sb_addf(sb, "%#llx", (unsigned long long)a->raw);
        else
            bt_format_sockaddr(&a->sa, sb);
        break;
    case BT_ARG_ARGV:
        if (!a->raw)
            sb_adds(sb, "NULL");
        else if (a->fault)
            sb_addf(sb, "%#llx", (unsigned long long)a->raw);
        else {
            sb_addc(sb, '[');
            for (char **p = a->argv; *p; p++) {
                if (p != a->argv)
                    sb_adds(sb, ", ");
                bt_format_quoted(*p, sb);
            }
            if (a->truncated)
                sb_adds(sb, ", ...");
            sb_addc(sb, ']');
        }
        break;
    }
}

void bt_event_format_call(const bt_event *ev, bool normalized, strbuf *sb)
{
    sb_adds(sb, ev->name);
    sb_addc(sb, '(');
    bool first = true;
    for (int i = 0; i < ev->nargs; i++) {
        const bt_arg *a = &ev->args[i];
        if (a->hidden)
            continue;
        /* AT_FDCWD carries no information: keep the call short. */
        if (a->kind == BT_ARG_FD && (int)a->raw == AT_FDCWD)
            continue;
        if (!first)
            sb_adds(sb, ", ");
        first = false;
        format_arg(a, normalized, sb);
    }
    sb_addc(sb, ')');
}

void bt_event_format_ret(const bt_event *ev, strbuf *sb)
{
    if (!ev->has_ret) {
        sb_adds(sb, " = ?");
        return;
    }
    if (bt_ret_is_error(ev->ret) || (ev->ret <= -512 && ev->ret >= -516)) {
        char buf[16];
        sb_addf(sb, " = -1 %s", bt_errno_name((int)-ev->ret, buf));
        return;
    }
    sb_addf(sb, " = %lld", (long long)ev->ret);
}
