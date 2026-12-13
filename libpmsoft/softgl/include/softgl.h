/*
 * softgl context / framebuffer API (not part of OpenGL). Public domain.
 *
 * There is one global context. Call sglInit() before any gl* call.
 * The framebuffer is RGBA8, origin bottom-left like OpenGL.
 */
#ifndef SOFTGL_H
#define SOFTGL_H
#ifdef __cplusplus
extern "C" {
#endif

/* Create (or recreate) the context with a w x h framebuffer (max 2048x2048).
 * Returns 0 on success, -1 on bad size or out of memory. All GL state and
 * texture objects are reset. */
int  sglInit(int w, int h);
void sglShutdown(void);

/* Framebuffer pixels as packed 32-bit values 0xRRGGBBAA (an integer value,
 * independent of byte order), row 0 = bottom. */
const unsigned int *sglFramebuffer(int *w, int *h);

/* Copy a region out as 8-bit RGB triples. If topFirst, the first output row
 * is the top row of the region (y + h - 1), as image files expect. */
void sglReadRGB(unsigned char *dst, int x, int y, int w, int h, int topFirst);

/* Bytes of heap currently held by softgl (framebuffer + textures + scratch). */
unsigned long sglHeapBytes(void);

#ifdef __cplusplus
}
#endif
#endif
