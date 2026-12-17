/* symbolize.h - turns code addresses into (module, function, source file,
 * line) with libdwfl, with a cache keyed by module and module-relative
 * address (so it survives ASLR and is shared between forked processes). */
#ifndef BT_SYMBOLIZE_H
#define BT_SYMBOLIZE_H

#include <elfutils/libdwfl.h>
#include <stdbool.h>

#include "event.h"

typedef struct bt_symbolizer bt_symbolizer;

bt_symbolizer *bt_symbolizer_new(void);
void bt_symbolizer_free(bt_symbolizer *s);

/* Fill module/func/file/line of f from f->pc. Return addresses (frames
 * other than the first) are looked up at pc-1, the call instruction.
 * *no_dwarf is set when the module has no line information. */
void bt_symbolize_frame(bt_symbolizer *s, Dwfl *dwfl, bt_frame *f, bool *no_dwarf);

/* Interned copy of str, valid until bt_symbolizer_free. */
const char *bt_symbolizer_intern(bt_symbolizer *s, const char *str);

/* Canonical source path: file joined to dir when relative, then
 * realpath() when the file exists (cached). Interned. */
const char *bt_symbolizer_canon(bt_symbolizer *s, const char *dir, const char *file);

#endif
