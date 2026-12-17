#include "strmap.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"

typedef struct {
    char *key;      /* NULL: empty slot */
    uint64_t hash;
    void *value;
} slot;

struct strmap {
    slot *slots;
    size_t cap;     /* power of two */
    size_t n;
};

static uint64_t hash_str(const char *s)
{
    uint64_t h = 1469598103934665603ULL; /* FNV-1a */
    for (; *s; s++) {
        h ^= (unsigned char)*s;
        h *= 1099511628211ULL;
    }
    return h;
}

strmap *strmap_new(void)
{
    strmap *m = xcalloc(1, sizeof *m);
    m->cap = 16;
    m->slots = xcalloc(m->cap, sizeof *m->slots);
    return m;
}

void strmap_free(strmap *m, void (*free_value)(void *))
{
    if (!m)
        return;
    for (size_t i = 0; i < m->cap; i++) {
        if (m->slots[i].key) {
            free(m->slots[i].key);
            if (free_value && m->slots[i].value)
                free_value(m->slots[i].value);
        }
    }
    free(m->slots);
    free(m);
}

static slot *find(const strmap *m, const char *key, uint64_t h)
{
    size_t mask = m->cap - 1;
    for (size_t i = (size_t)h & mask;; i = (i + 1) & mask) {
        slot *s = &m->slots[i];
        if (!s->key || (s->hash == h && strcmp(s->key, key) == 0))
            return s;
    }
}

static void grow(strmap *m)
{
    slot *old = m->slots;
    size_t oldcap = m->cap;
    m->cap *= 2;
    m->slots = xcalloc(m->cap, sizeof *m->slots);
    for (size_t i = 0; i < oldcap; i++) {
        if (old[i].key) {
            slot *s = find(m, old[i].key, old[i].hash);
            *s = old[i];
        }
    }
    free(old);
}

void *strmap_get(const strmap *m, const char *key)
{
    slot *s = find(m, key, hash_str(key));
    return s->key ? s->value : NULL;
}

bool strmap_has(const strmap *m, const char *key)
{
    return find(m, key, hash_str(key))->key != NULL;
}

static slot *insert(strmap *m, const char *key)
{
    uint64_t h = hash_str(key);
    slot *s = find(m, key, h);
    if (s->key)
        return s;
    if ((m->n + 1) * 4 > m->cap * 3) {
        grow(m);
        s = find(m, key, h);
    }
    s->key = xstrdup(key);
    s->hash = h;
    s->value = NULL;
    m->n++;
    return s;
}

void *strmap_put(strmap *m, const char *key, void *value)
{
    slot *s = insert(m, key);
    void *old = s->value;
    s->value = value;
    return old;
}

const char *strmap_intern(strmap *m, const char *key)
{
    return insert(m, key)->key;
}

size_t strmap_size(const strmap *m)
{
    return m->n;
}

bool strmap_next(const strmap *m, size_t *iter, const char **key, void **value)
{
    for (; *iter < m->cap; (*iter)++) {
        slot *s = &m->slots[*iter];
        if (s->key) {
            *key = s->key;
            if (value)
                *value = s->value;
            (*iter)++;
            return true;
        }
    }
    return false;
}
