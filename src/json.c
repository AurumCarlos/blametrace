#include "json.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* ---- writer ---------------------------------------------------------- */

/* Length of the valid UTF-8 sequence at p (1..4), or 0 if invalid. */
static size_t utf8_len(const unsigned char *p)
{
    unsigned c = p[0];
    if (c < 0x80)
        return 1;
    size_t n;
    unsigned min;
    if ((c & 0xE0) == 0xC0) {
        n = 2;
        min = 0x80;
        c &= 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
        n = 3;
        min = 0x800;
        c &= 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
        n = 4;
        min = 0x10000;
        c &= 0x07;
    } else {
        return 0;
    }
    for (size_t i = 1; i < n; i++) {
        if ((p[i] & 0xC0) != 0x80)
            return 0;
        c = (c << 6) | (p[i] & 0x3F);
    }
    if (c < min || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF))
        return 0;
    return n;
}

void json_quote(strbuf *sb, const char *s)
{
    sb_addc(sb, '"');
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        unsigned char c = *p;
        switch (c) {
        case '"': sb_adds(sb, "\\\""); p++; continue;
        case '\\': sb_adds(sb, "\\\\"); p++; continue;
        case '\n': sb_adds(sb, "\\n"); p++; continue;
        case '\r': sb_adds(sb, "\\r"); p++; continue;
        case '\t': sb_adds(sb, "\\t"); p++; continue;
        case '\b': sb_adds(sb, "\\b"); p++; continue;
        case '\f': sb_adds(sb, "\\f"); p++; continue;
        default: break;
        }
        if (c < 0x20 || c == 0x7f) {
            sb_addf(sb, "\\u%04x", c);
            p++;
            continue;
        }
        size_t n = utf8_len(p);
        if (n == 0) {
            sb_addf(sb, "\\u%04x", 0xDC00 + c); /* surrogateescape */
            p++;
            continue;
        }
        sb_addn(sb, (const char *)p, n);
        p += n;
    }
    sb_addc(sb, '"');
}

void jw_init(bt_jw *w, strbuf *sb)
{
    memset(w, 0, sizeof *w);
    w->sb = sb;
    w->first[0] = true;
}

static void before_value(bt_jw *w)
{
    if (w->after_key) {
        w->after_key = false;
        return;
    }
    if (!w->first[w->depth])
        sb_addc(w->sb, ',');
    w->first[w->depth] = false;
}

static void open_container(bt_jw *w, char c)
{
    before_value(w);
    sb_addc(w->sb, c);
    if (w->depth + 1 >= JW_MAX_DEPTH)
        bt_die("internal error: JSON nesting too deep");
    w->first[++w->depth] = true;
}

void jw_obj_begin(bt_jw *w) { open_container(w, '{'); }
void jw_arr_begin(bt_jw *w) { open_container(w, '['); }

void jw_obj_end(bt_jw *w)
{
    w->depth--;
    sb_addc(w->sb, '}');
}

void jw_arr_end(bt_jw *w)
{
    w->depth--;
    sb_addc(w->sb, ']');
}

void jw_key(bt_jw *w, const char *key)
{
    before_value(w);
    json_quote(w->sb, key);
    sb_addc(w->sb, ':');
    w->after_key = true;
}

void jw_str(bt_jw *w, const char *s)
{
    before_value(w);
    if (s)
        json_quote(w->sb, s);
    else
        sb_adds(w->sb, "null");
}

void jw_int(bt_jw *w, int64_t v)
{
    before_value(w);
    sb_addf(w->sb, "%lld", (long long)v);
}

void jw_uint(bt_jw *w, uint64_t v)
{
    before_value(w);
    sb_addf(w->sb, "%llu", (unsigned long long)v);
}

void jw_bool(bt_jw *w, bool v)
{
    before_value(w);
    sb_adds(w->sb, v ? "true" : "false");
}

void jw_null(bt_jw *w)
{
    before_value(w);
    sb_adds(w->sb, "null");
}

/* ---- parser ---------------------------------------------------------- */

#define JP_MAX_DEPTH 64

typedef struct {
    const char *p;
    const char *start;
    char *err;
} parser;

static int perr(parser *ps, const char *msg)
{
    if (!ps->err)
        ps->err = xasprintf("%s at offset %zu", msg, (size_t)(ps->p - ps->start));
    return -1;
}

static void skip_ws(parser *ps)
{
    while (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r')
        ps->p++;
}

static void jv_clear(jv *v)
{
    if (v->type == JV_STRING) {
        free(v->s);
    } else if (v->type == JV_ARRAY || v->type == JV_OBJECT) {
        for (size_t i = 0; i < v->n; i++) {
            jv_clear(&v->items[i]);
            if (v->keys)
                free(v->keys[i]);
        }
        free(v->items);
        free(v->keys);
    }
    memset(v, 0, sizeof *v);
}

void jv_free(jv *v)
{
    if (!v)
        return;
    jv_clear(v);
    free(v);
}

static int hex4(parser *ps, unsigned *out)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = ps->p[i];
        v <<= 4;
        if (c >= '0' && c <= '9')
            v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f')
            v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            v |= (unsigned)(c - 'A' + 10);
        else
            return perr(ps, "bad \\u escape");
    }
    ps->p += 4;
    *out = v;
    return 0;
}

static void put_utf8(strbuf *sb, unsigned cp)
{
    char b[4];
    if (cp < 0x80) {
        b[0] = (char)cp;
        sb_addn(sb, b, 1);
    } else if (cp < 0x800) {
        b[0] = (char)(0xC0 | (cp >> 6));
        b[1] = (char)(0x80 | (cp & 0x3F));
        sb_addn(sb, b, 2);
    } else if (cp < 0x10000) {
        b[0] = (char)(0xE0 | (cp >> 12));
        b[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[2] = (char)(0x80 | (cp & 0x3F));
        sb_addn(sb, b, 3);
    } else {
        b[0] = (char)(0xF0 | (cp >> 18));
        b[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        b[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[3] = (char)(0x80 | (cp & 0x3F));
        sb_addn(sb, b, 4);
    }
}

static int parse_string(parser *ps, char **out)
{
    strbuf sb = STRBUF_INIT;
    ps->p++; /* opening quote */
    for (;;) {
        unsigned char c = (unsigned char)*ps->p;
        if (c == '"') {
            ps->p++;
            break;
        }
        if (c == '\0' || c < 0x20) {
            sb_free(&sb);
            return perr(ps, c ? "control character in string" : "unterminated string");
        }
        if (c != '\\') {
            sb_addc(&sb, (char)c);
            ps->p++;
            continue;
        }
        ps->p++;
        char e = *ps->p++;
        switch (e) {
        case '"': sb_addc(&sb, '"'); break;
        case '\\': sb_addc(&sb, '\\'); break;
        case '/': sb_addc(&sb, '/'); break;
        case 'b': sb_addc(&sb, '\b'); break;
        case 'f': sb_addc(&sb, '\f'); break;
        case 'n': sb_addc(&sb, '\n'); break;
        case 'r': sb_addc(&sb, '\r'); break;
        case 't': sb_addc(&sb, '\t'); break;
        case 'u': {
            unsigned cp;
            if (hex4(ps, &cp) < 0) {
                sb_free(&sb);
                return -1;
            }
            if (cp == 0) {
                sb_free(&sb);
                return perr(ps, "\\u0000 not supported");
            }
            if (cp >= 0xDC80 && cp <= 0xDCFF) {
                sb_addc(&sb, (char)(cp - 0xDC00)); /* surrogateescape */
            } else if (cp >= 0xD800 && cp <= 0xDBFF && ps->p[0] == '\\' && ps->p[1] == 'u') {
                ps->p += 2;
                unsigned lo;
                if (hex4(ps, &lo) < 0) {
                    sb_free(&sb);
                    return -1;
                }
                if (lo < 0xDC00 || lo > 0xDFFF) {
                    sb_free(&sb);
                    return perr(ps, "bad surrogate pair");
                }
                put_utf8(&sb, 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00));
            } else if (cp >= 0xD800 && cp <= 0xDFFF) {
                put_utf8(&sb, 0xFFFD);
            } else {
                put_utf8(&sb, cp);
            }
            break;
        }
        default:
            sb_free(&sb);
            return perr(ps, "bad escape");
        }
    }
    size_t size = sb.len + 1;
    *out = xrealloc(sb_detach(&sb), size);
    return 0;
}

static int parse_number(parser *ps, jv *v)
{
    const char *s = ps->p;
    const char *q = s;
    bool integral = true;
    if (*q == '-')
        q++;
    if (*q == '0')
        q++;
    else if (*q >= '1' && *q <= '9')
        while (*q >= '0' && *q <= '9')
            q++;
    else
        return perr(ps, "bad number");
    if (*q == '.') {
        integral = false;
        q++;
        if (!(*q >= '0' && *q <= '9'))
            return perr(ps, "bad number");
        while (*q >= '0' && *q <= '9')
            q++;
    }
    if (*q == 'e' || *q == 'E') {
        integral = false;
        q++;
        if (*q == '+' || *q == '-')
            q++;
        if (!(*q >= '0' && *q <= '9'))
            return perr(ps, "bad number");
        while (*q >= '0' && *q <= '9')
            q++;
    }
    char *text = xstrndup(s, (size_t)(q - s));
    v->type = JV_NUMBER;
    v->num = strtod(text, NULL);
    if (integral) {
        errno = 0;
        long long ll = strtoll(text, NULL, 10);
        if (errno == 0) {
            v->is_int = true;
            v->i = ll;
        }
    }
    free(text);
    ps->p = q;
    return 0;
}

static int parse_value(parser *ps, jv *v, int depth);

static int parse_container(parser *ps, jv *v, int depth, bool object)
{
    v->type = object ? JV_OBJECT : JV_ARRAY;
    char close = object ? '}' : ']';
    ps->p++;
    skip_ws(ps);
    size_t cap = 0;
    if (*ps->p == close) {
        ps->p++;
        return 0;
    }
    for (;;) {
        if (v->n == cap) {
            cap = cap ? cap * 2 : 8;
            v->items = xrealloc(v->items, cap * sizeof *v->items);
            if (object)
                v->keys = xrealloc(v->keys, cap * sizeof *v->keys);
        }
        jv *item = &v->items[v->n];
        memset(item, 0, sizeof *item);
        if (object) {
            skip_ws(ps);
            if (*ps->p != '"')
                return perr(ps, "expected member name");
            if (parse_string(ps, &v->keys[v->n]) < 0)
                return -1;
            skip_ws(ps);
            if (*ps->p != ':') {
                free(v->keys[v->n]);
                return perr(ps, "expected ':'");
            }
            ps->p++;
        }
        if (parse_value(ps, item, depth + 1) < 0) {
            jv_clear(item);
            if (object)
                free(v->keys[v->n]);
            return -1;
        }
        v->n++;
        skip_ws(ps);
        if (*ps->p == ',') {
            ps->p++;
            continue;
        }
        if (*ps->p == close) {
            ps->p++;
            v->items = xrealloc(v->items, v->n * sizeof *v->items);
            if (object)
                v->keys = xrealloc(v->keys, v->n * sizeof *v->keys);
            return 0;
        }
        return perr(ps, object ? "expected ',' or '}'" : "expected ',' or ']'");
    }
}

static int parse_value(parser *ps, jv *v, int depth)
{
    if (depth > JP_MAX_DEPTH)
        return perr(ps, "nesting too deep");
    skip_ws(ps);
    switch (*ps->p) {
    case '{':
        return parse_container(ps, v, depth, true);
    case '[':
        return parse_container(ps, v, depth, false);
    case '"':
        v->type = JV_STRING;
        return parse_string(ps, &v->s);
    case 't':
        if (strncmp(ps->p, "true", 4) != 0)
            return perr(ps, "bad literal");
        ps->p += 4;
        v->type = JV_BOOL;
        v->b = true;
        return 0;
    case 'f':
        if (strncmp(ps->p, "false", 5) != 0)
            return perr(ps, "bad literal");
        ps->p += 5;
        v->type = JV_BOOL;
        return 0;
    case 'n':
        if (strncmp(ps->p, "null", 4) != 0)
            return perr(ps, "bad literal");
        ps->p += 4;
        v->type = JV_NULL;
        return 0;
    default:
        if (*ps->p == '-' || (*ps->p >= '0' && *ps->p <= '9'))
            return parse_number(ps, v);
        return perr(ps, *ps->p ? "unexpected character" : "unexpected end of input");
    }
}

jv *jv_parse(const char *text, char **err)
{
    parser ps = {text, text, NULL};
    jv *v = xcalloc(1, sizeof *v);
    if (parse_value(&ps, v, 0) == 0) {
        skip_ws(&ps);
        if (*ps.p == '\0') {
            if (err)
                *err = NULL;
            return v;
        }
        perr(&ps, "trailing characters");
    }
    jv_free(v);
    if (err)
        *err = ps.err;
    else
        free(ps.err);
    return NULL;
}

const jv *jv_get(const jv *obj, const char *key)
{
    if (!obj || obj->type != JV_OBJECT)
        return NULL;
    for (size_t i = 0; i < obj->n; i++)
        if (strcmp(obj->keys[i], key) == 0)
            return &obj->items[i];
    return NULL;
}

const jv *jv_at(const jv *arr, size_t i)
{
    if (!arr || arr->type != JV_ARRAY || i >= arr->n)
        return NULL;
    return &arr->items[i];
}

size_t jv_len(const jv *v)
{
    return v && (v->type == JV_ARRAY || v->type == JV_OBJECT) ? v->n : 0;
}

const char *jv_str(const jv *v)
{
    return v && v->type == JV_STRING ? v->s : NULL;
}

bool jv_is_null(const jv *v)
{
    return !v || v->type == JV_NULL;
}

int64_t jv_int(const jv *v, int64_t def)
{
    return v && v->type == JV_NUMBER && v->is_int ? v->i : def;
}

bool jv_bool(const jv *v, bool def)
{
    return v && v->type == JV_BOOL ? v->b : def;
}

void jw_value(bt_jw *w, const jv *v)
{
    if (!v) {
        jw_null(w);
        return;
    }
    switch (v->type) {
    case JV_NULL:
        jw_null(w);
        break;
    case JV_BOOL:
        jw_bool(w, v->b);
        break;
    case JV_NUMBER:
        if (v->is_int) {
            jw_int(w, v->i);
        } else {
            before_value(w);
            sb_addf(w->sb, "%.17g", v->num);
        }
        break;
    case JV_STRING:
        jw_str(w, v->s);
        break;
    case JV_ARRAY:
        jw_arr_begin(w);
        for (size_t i = 0; i < v->n; i++)
            jw_value(w, &v->items[i]);
        jw_arr_end(w);
        break;
    case JV_OBJECT:
        jw_obj_begin(w);
        for (size_t i = 0; i < v->n; i++) {
            jw_key(w, v->keys[i]);
            jw_value(w, &v->items[i]);
        }
        jw_obj_end(w);
        break;
    }
}
