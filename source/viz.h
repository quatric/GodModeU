/* The audio player's visualizers: spectrum bars, an oscilloscope, a spectrogram and a stereo goniometer, and on the
 * Wii U MilkDrop presets through projectM (milkdrop.c). */
#ifndef VIZ_H
#define VIZ_H

#include "gmu_types.h"

#ifdef GMU
enum { VIZ_OFF, VIZ_BARS, VIZ_SCOPE, VIZ_SPECTROGRAM, VIZ_STEREO, VIZ_MILKDROP, VIZ_MODES };
#else
enum { VIZ_OFF, VIZ_BARS, VIZ_SCOPE, VIZ_SPECTROGRAM, VIZ_STEREO, VIZ_MODES };
#endif

/* The stereo frames just handed to the output; `start` is how many came before them since the last seek (a
 * different count than expected starts afresh). */
void viz_feed(const s16 *stereo, u32 frames, u64 start);
/* Draws over text cells [row0, row1) x [col0, col1); `at` is the frame being heard, in viz_feed's count. */
void viz_draw(int mode, int row0, int row1, int col0, int col1, u64 at, u32 rate);
/* The same over the whole screen, out to its edges (full screen: no text). */
void viz_draw_full(int mode, u64 at, u32 rate);
const char *viz_name(int mode);
#ifdef GMU
void viz_next_preset(void);             /* MilkDrop: the next preset now */
#endif
/* Frees the picture, and stops MilkDrop's thread: call it when the player closes. */
void viz_free(void);

#endif
