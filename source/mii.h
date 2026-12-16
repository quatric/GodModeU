#ifndef GMW_MII_H
#define GMW_MII_H

#include <stdbool.h>

/* Lists the Wii's Miis, each drawn by MiiKit, and saves the marked ones (or the highlighted one) to
 * SD / USB. True when left with B, false with HOME. */
bool mii_export(void);

#ifdef GMU
/* One of the console's lists, each Mii drawn with its details: the same keys for all three. True when left with B,
 * false with HOME. */
enum { MIIS_VWII, MIIS_VWII_PARADE, MIIS_WIIU };
bool mii_show(int which);
#endif

/* A Mii file (.miigx / .mii / .rcd / .rsd): its face and details; an RFL_DB.dat: the list. */
bool mii_file_view(const char *path);

#endif
