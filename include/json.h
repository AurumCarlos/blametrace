/* json.h - minimal JSON writer and parser (no external dependency).
 *
 * Strings are byte strings: valid UTF-8 is written as is; a byte that is
 * not part of valid UTF-8 (a path is not required to be UTF-8) is written
 * as the lone surrogate \udcXX ("surrogateescape") and turned back into
 * the same byte by the parser, so that any path round-trips. */
#ifndef BT_JSON_H
#define BT_JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common.h"

/* ---- writer ---------------------------------------------------------- */

#define JW_MAX_DEPTH 32

typedef struct {
    strbuf *sb;
    int depth;
    bool first[JW_MAX_DEPTH]; /* no element written yet at this depth */
    bool after_key;
} bt_jw;

void jw_init(bt_jw *w, strbuf *sb);
void jw_obj_begin(bt_jw *w);
void jw_obj_end(bt_jw *w);
void jw_arr_begin(bt_jw *w);
void jw_arr_end(bt_jw *w);
void jw_key(bt_jw *w, const char *key);
void jw_str(bt_jw *w, const char *s);     /* NULL writes null */
void jw_int(bt_jw *w, int64_t v);
void jw_uint(bt_jw *w, uint64_t v);
void jw_bool(bt_jw *w, bool v);
void jw_null(bt_jw *w);
/* Append s as a quoted JSON string to sb. */
void json_quote(strbuf *sb, const char *s);

/* ---- parser ---------------------------------------------------------- */

typedef enum { JV_NULL, JV_BOOL, JV_NUMBER, JV_STRING, JV_ARRAY, JV_OBJECT } jv_type;

/* A trace kept in memory has hundreds of these per event: keep it small. */
typedef struct jv {
    jv_type type;
    bool is_int;               /* number is an integer that fits int64_t */
    size_t n;                  /* JV_ARRAY / JV_OBJECT: element count */
    union {
        bool b;                /* JV_BOOL */
        struct {               /* JV_NUMBER */
            double num;
            int64_t i;         /* if is_int */
        };
        char *s;               /* JV_STRING */
        struct {
            struct jv *items;  /* elements / member values */
            char **keys;       /* JV_OBJECT: member names, else NULL */
        };
    };
} jv;

/* Parse a complete JSON text. NULL on error, with a message in *err
 * (malloc'd) when err is not NULL. */
jv *jv_parse(const char *text, char **err);
void jv_free(jv *v);

/* Accessors; all tolerate NULL and wrong types (return NULL / default). */
const jv *jv_get(const jv *obj, const char *key);
const jv *jv_at(const jv *arr, size_t i);
size_t jv_len(const jv *v);
const char *jv_str(const jv *v);
bool jv_is_null(const jv *v);
int64_t jv_int(const jv *v, int64_t def);
bool jv_bool(const jv *v, bool def);

/* Write a parsed value back (NULL writes null). */
void jw_value(bt_jw *w, const jv *v);

#endif
