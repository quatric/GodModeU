/* Wii U Miis' faces, drawn by MiiKit's FFL renderer from the console's FFLResHigh.dat (ufaces.c). */
#ifndef UFACES_H
#define UFACES_H

#include <stdbool.h>
#include <stddef.h>
#include "gmu_types.h"

#define UFACES_REC 0x5C                 /* a Mii in FFL_ODB.dat */

/* Opens the face library. False with err set when it can't be read; the Miis then go without pictures. Call
 * ufaces_close after, either way. */
bool ufaces_open(char *err, size_t errsz);
void ufaces_close(void);

/* A Mii (its FFL_ODB.dat record) in an expression (0 to MIIFACE_EXPRESSIONS - 1), head and hair, MIIFACE_WIDTH x
 * MIIFACE_HEIGHT at framebuffer pixel (x, y) on black. Kept until ufaces_close. False when there's nothing to show. */
bool ufaces_draw(const u8 *rec, int expression, int x, int y);
/* Draws one ahead into the kept ones without showing it: true when it had to be drawn. */
bool ufaces_prepare(const u8 *rec, int expression);

#endif
