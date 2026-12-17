#include "symbolize.h"

#include <stdlib.h>
#include <string.h>

#include "common.h"
#include "strmap.h"

typedef struct {
    const char *module;
    const char *func;
    const char *file;
    int line;
    bool no_dwarf;
} sym_entry;

struct bt_symbolizer {
    strmap *strings;  /* interned strings */
    strmap *canon;    /* joined path -> interned canonical path */
    strmap *syms;     /* "module@reladdr" -> sym_entry */
};

bt_symbolizer *bt_symbolizer_new(void)
{
    bt_symbolizer *s = xcalloc(1, sizeof *s);
    s->strings = strmap_new();
    s->canon = strmap_new();
    s->syms = strmap_new();
    return s;
}

void bt_symbolizer_free(bt_symbolizer *s)
{
    if (!s)
        return;
    strmap_free(s->syms, free);
    strmap_free(s->canon, NULL); /* values are interned strings */
    strmap_free(s->strings, NULL);
    free(s);
}

const char *bt_symbolizer_intern(bt_symbolizer *s, const char *str)
{
    return str ? strmap_intern(s->strings, str) : NULL;
}

const char *bt_symbolizer_canon(bt_symbolizer *s, const char *dir, const char *file)
{
    if (!file)
        return NULL;
    char *joined = (file[0] == '/' || !dir || !*dir) ? xstrdup(file) : xasprintf("%s/%s", dir, file);
    const char *hit = strmap_get(s->canon, joined);
    if (!hit) {
        char *real = realpath(joined, NULL);
        hit = bt_symbolizer_intern(s, real ? real : joined);
        free(real);
        strmap_put(s->canon, joined, (void *)hit);
    }
    free(joined);
    return hit;
}

static void resolve(bt_symbolizer *s, Dwfl_Module *mod, Dwarf_Addr addr, sym_entry *e)
{
    const char *name = dwfl_module_info(mod, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    e->module = bt_symbolizer_intern(s, name);
    e->func = bt_symbolizer_intern(s, dwfl_module_addrname(mod, addr));
    Dwfl_Line *line = dwfl_module_getsrc(mod, addr);
    if (!line) {
        Dwarf_Addr bias;
        e->no_dwarf = dwfl_module_getdwarf(mod, &bias) == NULL;
        return;
    }
    int lineno = 0;
    const char *src = dwfl_lineinfo(line, NULL, &lineno, NULL, NULL, NULL);
    if (src) {
        e->file = bt_symbolizer_canon(s, dwfl_line_comp_dir(line), src);
        e->line = lineno;
    }
}

void bt_symbolize_frame(bt_symbolizer *s, Dwfl *dwfl, bt_frame *f, bool *no_dwarf)
{
    *no_dwarf = false;
    f->module = f->func = f->file = NULL;
    f->line = 0;
    /* A return address points after the call: look at the call itself. */
    Dwarf_Addr addr = f->activation || f->pc == 0 ? f->pc : f->pc - 1;
    Dwfl_Module *mod = dwfl_addrmodule(dwfl, addr);
    if (!mod)
        return;
    Dwarf_Addr start;
    const char *name = dwfl_module_info(mod, NULL, &start, NULL, NULL, NULL, NULL, NULL);
    /* Key: path + build-id (a file rebuilt in place gets a new id) +
     * module-relative address (independent of the load address). */
    strbuf key = STRBUF_INIT;
    sb_adds(&key, name ? name : "?");
    sb_addc(&key, '#');
    GElf_Addr bias;
    const unsigned char *bits;
    GElf_Addr vaddr;
    int idlen = dwfl_module_getelf(mod, &bias) ? dwfl_module_build_id(mod, &bits, &vaddr) : 0;
    for (int i = 0; i < idlen; i++)
        sb_addf(&key, "%02x", bits[i]);
    sb_addf(&key, "@%llx", (unsigned long long)(addr - start));
    sym_entry *e = strmap_get(s->syms, sb_str(&key));
    if (!e) {
        e = xcalloc(1, sizeof *e);
        resolve(s, mod, addr, e);
        strmap_put(s->syms, sb_str(&key), e);
    }
    sb_free(&key);
    f->module = e->module;
    f->func = e->func;
    f->file = e->file;
    f->line = e->line;
    *no_dwarf = e->no_dwarf;
}
