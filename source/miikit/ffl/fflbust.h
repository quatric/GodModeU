/*
 * fflbust.h - an FFL head on the Wii's Mii body, head and shoulders, drawn
 * on the CPU. Unlike the rest of ffl/, it needs MiiKit's mii.c, miidraw.c
 * and miibody.c (built with MII_NO_OGC away from the Wii) for the body.
 * CC0 1.0; see miiffl.h.
 */
#ifndef FFLBUST_H
#define FFLBUST_H

#include <stdint.h>
#include "miiffl.h"
#include "miikit/miidraw.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The Mii's head and shoulders, framed as mii_capture_bust frames a Wii Mii:
 * the model's head on the head bone of body (the Mii Channel's, from
 * mii_body_load or mii_body_attach), the body posed by pose (NULL: standing
 * still; the expression is the model's) and sized by the Mii's height and
 * build. The shirt is the favorite color, the trousers gray, and all of it
 * is lit by FFL's shader. Into rgba as ffl_render draws; fast as ffl_view's.
 * Posing writes the body's pose memo, so draw with a body from one thread at
 * a time. FFL_OK or an FFL_E_* error. */
int ffl_render_bust(const ffl_model *model, const mii_body *body, const mii_pose *pose, int fast, int w, int h,
	uint8_t *rgba);

#ifdef __cplusplus
}
#endif

#endif
