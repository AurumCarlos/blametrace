/* common.h - error reporting, checked allocation, growable string buffer. */
#ifndef BT_COMMON_H
#define BT_COMMON_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BT_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define BT_PRINTF(f, a) __attribute__((format(printf, f, a)))

/* Exit status used by blametrace for its own failures (the traced
 * program's status is propagated otherwise). */
#define BT_EXIT_INTERNAL 255
#define BT_EXIT_USAGE 2

void bt_set_progname(const char *name);
const char *bt_progname(void);

/* Messages go to stderr, prefixed with the program name. */
void bt_warn(const char *fmt, ...) BT_PRINTF(1, 2);
/* Same, with ": strerror(errno)" appended. */
void bt_warn_errno(const char *fmt, ...) BT_PRINTF(1, 2);
_Noreturn void bt_die(const char *fmt, ...) BT_PRINTF(1, 2);
_Noreturn void bt_die_errno(const char *fmt, ...) BT_PRINTF(1, 2);

/* Allocation helpers: abort the program on exhaustion. */
void *xmalloc(size_t n);
void *xcalloc(size_t nmemb, size_t size);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);
char *xasprintf(const char *fmt, ...) BT_PRINTF(1, 2);

/* Growable, always NUL-terminated byte buffer. */
typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} strbuf;

#define STRBUF_INIT {NULL, 0, 0}

void sb_init(strbuf *sb);
void sb_free(strbuf *sb);
void sb_reset(strbuf *sb);
void sb_grow(strbuf *sb, size_t extra);
void sb_addn(strbuf *sb, const char *s, size_t n);
void sb_adds(strbuf *sb, const char *s);
void sb_addc(strbuf *sb, char c);
void sb_addf(strbuf *sb, const char *fmt, ...) BT_PRINTF(2, 3);
void sb_vaddf(strbuf *sb, const char *fmt, va_list ap);
/* Return the buffer (never NULL) and reset sb; caller frees. */
char *sb_detach(strbuf *sb);
/* Always returns a valid C string ("" when empty). */
const char *sb_str(const strbuf *sb);

/* Write the whole buffer to fd, retrying on EINTR / short writes. */
int bt_write_all(int fd, const void *buf, size_t len);

/* Parse a decimal integer in [min, max]; returns 0 on success. */
int bt_parse_long(const char *s, long min, long max, long *out);

#endif
