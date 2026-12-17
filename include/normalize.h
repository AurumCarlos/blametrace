/* normalize.h - rewrite event signatures so that run-specific details
 * (pids, temporary file names, ephemeral ports) do not count as a change
 * of behaviour. Rules are POSIX extended regexes with a replacement, applied
 * in order, each to every match. */
#ifndef BT_NORMALIZE_H
#define BT_NORMALIZE_H

#include <stdbool.h>

typedef struct bt_normalizer bt_normalizer;

/* with_defaults: start with the built-in rules (pids in /proc, /tmp and
 * /var/tmp entries, ephemeral ports >= 32768 in connect). */
bt_normalizer *bt_normalizer_new(bool with_defaults);
void bt_normalizer_free(bt_normalizer *n);

/* Add "REGEX=>REPLACEMENT". In the replacement, \1..\9 insert a group and
 * \\ a backslash. Returns 0, or -1 with a message in *err (malloc'd). */
int bt_normalizer_add(bt_normalizer *n, const char *rule, char **err);
/* One rule per line; blank lines and lines starting with '#' ignored. */
int bt_normalizer_load(bt_normalizer *n, const char *path, char **err);

/* Normalized copy of s (malloc'd). */
char *bt_normalize(const bt_normalizer *n, const char *s);

#endif
