#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "pda.h"
#include "vfs.h"

/* The drive's own path is used, as copies use it: writing through wut's sd: device froze the console (#5). */
static int pda_dev(const char *sub, char *out, size_t n, bool create)
{
    static const int order[] = { DEV_SD, DEV_USB0, DEV_USB1, DEV_USB2, DEV_USB3,
                                 DEV_USB4, DEV_USB5, DEV_USB6, DEV_USB7 };
    for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
        const vfs_dev *d = &g_devs[order[i]];
        if (!d->mounted || d->ext || d->readonly) continue;
        char base[VFS_PATH_MAX];
        snprintf(base, sizeof(base), "%s/GodModeU", d->real);
        snprintf(out, n, "%s/%s", base, sub);
        if (create) {                    /* only when something is about to be saved there */
            mkdir(base, 0777);
            mkdir(out, 0777);
        }
        struct stat st;
        if (stat(out, &st) == 0 && S_ISDIR(st.st_mode)) return order[i];
    }
    return -1;
}

bool pda_dir(const char *sub, char *out, size_t n, bool create)
{
    return pda_dev(sub, out, n, create) >= 0;
}

bool pda_dir_shown(const char *sub, char *out, size_t n)
{
    char real[VFS_PATH_MAX];
    int dev = pda_dev(sub, real, sizeof(real), false);
    if (dev < 0) return false;
    snprintf(out, n, "%sGodModeU/%s", g_devs[dev].root, sub);
    return true;
}
