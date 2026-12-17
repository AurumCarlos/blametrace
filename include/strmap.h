/* strmap.h - hash map from strings (copied, owned by the map) to opaque
 * pointers. Used by the caches (symbols, paths, blame) and by diff. */
#ifndef BT_STRMAP_H
#define BT_STRMAP_H

#include <stdbool.h>
#include <stddef.h>

typedef struct strmap strmap;

strmap *strmap_new(void);
/* free_value may be NULL; it is called on every value. */
void strmap_free(strmap *m, void (*free_value)(void *));

/* Value for key, or NULL. */
void *strmap_get(const strmap *m, const char *key);
bool strmap_has(const strmap *m, const char *key);
/* Insert or replace; returns the previous value (or NULL). */
void *strmap_put(strmap *m, const char *key, void *value);
/* The map's own copy of key (inserting it with value NULL if absent):
 * a cheap way to intern strings. */
const char *strmap_intern(strmap *m, const char *key);
size_t strmap_size(const strmap *m);

/* Iteration: for (size_t i = 0; strmap_next(m, &i, &k, &v); ) */
bool strmap_next(const strmap *m, size_t *iter, const char **key, void **value);

#endif
