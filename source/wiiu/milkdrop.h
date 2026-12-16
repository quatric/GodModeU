/* The music player's MilkDrop visualizer: projectM presets from sd:/wiiu/apps/GodModeU/presets/, drawn on core 2. */
#ifndef MILKDROP_H
#define MILKDROP_H

#include "gmu_types.h"

/* Hands over `frames` new stereo samples and asks for a w x h picture; copies the newest finished one of that
 * size into rgba (w * h * 4) and returns true, or false while there is none yet (or no presets). */
bool md_frame(const s16 *pcm, int frames, int w, int h, u8 *rgba);
/* Moves `by` presets on (or back) at the next picture. */
void md_skip(int by);
/* The preset playing, or why none is. */
void md_status(char *out, int cap);
/* Stops the thread and frees everything. */
void md_stop(void);

#endif
