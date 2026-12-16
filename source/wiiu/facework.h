/* Mii pictures drawn on core 2 and kept, so the lists stay quick while the CPU takes a moment over each face. */
#ifndef FACEWORK_H
#define FACEWORK_H

#include <stdbool.h>
#include "gmu_types.h"

/* A Mii drawn as MIIFACE_WIDTH x MIIFACE_HEIGHT YUY2 (malloc'd), or NULL when it can't be. Runs on core 2. */
typedef u32 *(*facework_render)(const u8 *rec, int expression);

typedef struct facework facework;

facework *facework_new(int rec_size, facework_render render);
/* Waits for a picture it's drawing, then frees them all. */
void facework_free(facework *fw);

enum { FACE_NONE, FACE_SHOWN, FACE_LATER };

/* Copies the picture to framebuffer (x, y): FACE_SHOWN. When it isn't drawn yet the area goes black and it's drawn
 * next: FACE_LATER, so call again until it shows. FACE_NONE: this Mii can't be drawn. */
int facework_draw(facework *fw, const u8 *rec, int expression, int x, int y);

/* The pictures likely wanted after it, most likely first: they're drawn while nothing else is. */
void facework_ahead(facework *fw, const u8 *const *recs, const int *expressions, int n);

#endif
