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

/* Draws on core 2 (facework.h); NULL until ufaces_open has worked. */
struct facework *ufaces_work(void);

#endif
