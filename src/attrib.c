#include "attrib.h"

#include <string.h>

const char *bt_attrib_relpath(const char *root, const char *file)
{
    if (!root || !file || file[0] != '/')
        return NULL;
    size_t n = strlen(root);
    while (n > 1 && root[n - 1] == '/')
        n--;
    if (n == 1 && root[0] == '/')
        return file[1] ? file + 1 : NULL;
    /* "/repo" must not match "/repo2/x.c": require a separator. */
    if (strncmp(root, file, n) != 0 || file[n] != '/' || !file[n + 1])
        return NULL;
    return file + n + 1;
}

int bt_attrib_choose(const bt_event *ev, const char *root)
{
    for (size_t i = 0; i < ev->nframes; i++) {
        const bt_frame *f = &ev->frames[i];
        if (f->line > 0 && bt_attrib_relpath(root, f->file))
            return (int)i;
    }
    return -1;
}
