/*
 * pmsoft - projectM 2.0.1 rendered on the CPU through softgl.
 * Small C API for GodModeU. Single instance, not thread-safe: call
 * everything from one thread.
 *
 * This wrapper (pmsoft.h / pmsoft.cpp) is public domain; it links against
 * libprojectM, which is LGPL 2.1.
 */
#ifndef PMSOFT_H
#define PMSOFT_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Open with defaults for a small picture: mesh 32x24, texture size the
 * power of two nearest max(w,h) (256 for 256x192 and 320x240), fps 30,
 * presets in file-name order (no shuffle), no automatic preset switching.
 * The playlist is the .milk/.prjm files in preset_dir (which may be NULL,
 * missing or empty), then the presets built into the library, leaving out
 * a built-in one whose file name the folder already has.
 * Returns 0 on success; on failure writes a reason into err. */
int pmsoft_open(const char *preset_dir, int w, int h, char *err, size_t errsz);

/* Same with explicit mesh size and texture size (texsize: power of two,
 * 0 = default). */
int pmsoft_open_ex(const char *preset_dir, int w, int h, int mesh_x, int mesh_y,
                   int texsize, char *err, size_t errsz);
/* A new picture size for the running engine, keeping its preset and its picture's history (projectM's resetGL).
 * -1 when it needs a bigger framebuffer than pmsoft_open made: close and open again then. */
int pmsoft_resize(int w, int h);

/* 16-bit interleaved stereo, any number of frames per call. Only the most
 * recent 2048 frames are kept until the next pmsoft_render(). */
void pmsoft_pcm(const short *stereo, int frames);

/* Render one frame. Returns w*h*3 bytes of RGB, top row first, valid until
 * the next call. Returns NULL if not open. */
const unsigned char *pmsoft_render(void);

void pmsoft_next(void);           /* hard cut to the next preset (wraps) */
void pmsoft_prev(void);           /* hard cut to the previous preset (wraps) */
void pmsoft_select(int index);    /* hard cut to preset index (0-based, file-name order) */
int  pmsoft_preset_count(void);
int  pmsoft_preset_index(void);   /* -1 while the built-in idle preset runs */
const char *pmsoft_preset_name(void);   /* file name without .milk */

/* Extras. */
/* Switch to the next preset after 'seconds' (counted in rendered frames at
 * 30 fps, or at the fixed timestep fps if set; 0 = off, the default). Done
 * by pmsoft as a hard cut, not by projectM's soft blend. */
void pmsoft_set_auto(int seconds);
/* Drive projectM's clock from rendered frames instead of the wall clock:
 * each pmsoft_render() advances time by 1/fps s. fps <= 0 = wall clock
 * (the default). Useful for tests, or to keep animation speed tied to frames
 * when the CPU can't keep up. Call before pmsoft_open(); it applies to the
 * next open. */
void pmsoft_set_fixed_timestep(float fps);
/* Rough bytes of heap used by softgl (framebuffer, textures). */
unsigned long pmsoft_softgl_heap(void);

/* Number of presets built into the library (presets.bin). */
int pmsoft_builtin_count(void);

void pmsoft_close(void);

#ifdef __cplusplus
}
#endif
#endif
