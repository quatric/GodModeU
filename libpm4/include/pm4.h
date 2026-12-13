/*
 * pm4 - projectM 4 (MilkDrop presets with their shaders) drawn on the Wii U's GPU through gx2gl, an OpenGL 3.3
 * layer on GX2, with CafeGLSL compiling the shaders on the console. Small C API for GodModeU.
 *
 * Single instance. Every call makes GX2 calls, so call everything from the thread that started GX2 (the one
 * that called screen_init()), with the present thread kept out (screen_gx2_lock()).
 *
 * This wrapper (pm4.h / pm4.cpp) is part of GodModeU (GPL 3); it links against projectM 4 (LGPL 2.1), gx2gl (MIT) and
 * CafeGLSL (MIT, built on Mesa).
 */
#ifndef PM4_H
#define PM4_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Starts projectM at w x h with the presets built into the library, in a shuffled order, and a new preset
 * every auto_seconds (0: only when asked). log_path: a file each preset's timings are added to (NULL: none).
 * Returns 0, or -1 with the reason in err. */
int pm4_open(int w, int h, int auto_seconds, const char *log_path, char *err, size_t errsz);

/* 16-bit interleaved stereo, then one frame drawn and read back: w * h * 4 bytes of RGBA, top row first.
 * Returns 0, or -1 if not open. */
int pm4_frame(const int16_t *stereo, int frames, uint8_t *rgba);

/* Moves `by` presets on (or back), at the next frame. */
void pm4_skip(int by);

/* The preset playing and how fast the last frames went, for the player's status line. */
void pm4_status(char *out, size_t cap);

int pm4_preset_count(void);
void pm4_close(void);

#ifdef __cplusplus
}
#endif
#endif
