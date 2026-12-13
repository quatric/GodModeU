/*
 * miisoft.h - a MiiKit Mii drawn on the CPU, for a console without GX (the Wii U). Public domain.
 *
 * MiiKit built with MII_NO_OGC still makes the whole model: the head's parts as RFL places them,
 * the face composited for each expression, and the body (its own, or the Mii Channel's, skinned by
 * mii_body_skin). This draws that model the way miidraw.c's GX path does: the same bust camera as
 * mii_capture_bust, one white light from the upper left with a grey ambient (per vertex, as GX
 * lights), texture times light, the face, nose line and glasses over the head without writing
 * depth, and with a Wii body the Mii Channel's look (each part's colour plus the env texel squared).
 */

#ifndef MIISOFT_H
#define MIISOFT_H

#include <stdint.h>

#include "miidraw.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The Mii, head and shoulders as mii_capture_bust frames it, posed (pose NULL: standing still),
 * into rgb (w * h * 3 bytes, top row first) on black, its edges mixed into the black.
 * Drawn at twice the size and filtered down. 0 or MII_E_*. */
int mii_soft_bust(mii_model *model, const mii_pose *pose, int w, int h, uint8_t *rgb);

#ifdef __cplusplus
}
#endif

#endif
