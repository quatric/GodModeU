/*
 * libpm4: the libwhb graphics calls gx2gl makes, answered by GodModeU instead of libwhb.
 *
 * gx2gl expects libwhb's WHBGfx to own the screens: its default framebuffer is "the TV colour buffer" and it
 * goes back to "the TV context state" after a copy or a clear. GodModeU drives the screens itself
 * (source/wiiu/screen.c), so here the TV target is projectM's own off-screen picture and its own GX2 context
 * state, set by pm4.cpp with pm4_whb_set_target(). Nothing here touches the scan buffers or swaps.
 * Public domain (this file only).
 */
#include <stddef.h>
#include <gx2/context.h>
#include <gx2/registers.h>
#include <gx2/state.h>
#include <gx2/surface.h>
#include <whb/gfx.h>
#include <whb/proc.h>

static GX2ContextState *t_ctx;
static GX2ColorBuffer *t_color;
static GX2DepthBuffer *t_depth;
static GX2ColorBuffer no_color; /* surface.image NULL: "not there" to gx2gl */
static GX2DepthBuffer no_depth;

void pm4_whb_set_target(GX2ContextState *ctx, GX2ColorBuffer *color, GX2DepthBuffer *depth)
{
    t_ctx = ctx;
    t_color = color;
    t_depth = depth;
}

BOOL WHBGfxInit(void)
{
    return t_ctx != NULL;
}
void WHBGfxShutdown(void) {}
void WHBGfxBeginRender(void) {}
void WHBGfxFinishRender(void) {}
void WHBGfxClearColor(float r, float g, float b, float a)
{
    (void)r;
    (void)g;
    (void)b;
    (void)a;
}

void WHBGfxBeginRenderTV(void)
{
    if (!t_ctx) return;
    GX2SetContextState(t_ctx);
    if (t_color) GX2SetColorBuffer(t_color, GX2_RENDER_TARGET_0);
    if (t_depth) GX2SetDepthBuffer(t_depth);
}
void WHBGfxFinishRenderTV(void) {}
void WHBGfxBeginRenderDRC(void) {}
void WHBGfxFinishRenderDRC(void) {}

GX2ColorBuffer *WHBGfxGetTVColourBuffer(void)
{
    return t_color ? t_color : &no_color;
}
GX2DepthBuffer *WHBGfxGetTVDepthBuffer(void)
{
    return t_depth ? t_depth : &no_depth;
}
GX2ContextState *WHBGfxGetTVContextState(void)
{
    return t_ctx;
}
GX2ColorBuffer *WHBGfxGetDRCColourBuffer(void)
{
    return &no_color;
}
GX2DepthBuffer *WHBGfxGetDRCDepthBuffer(void)
{
    return &no_depth;
}
GX2ContextState *WHBGfxGetDRCContextState(void)
{
    return NULL;
}

/* gx2gl only uses these for precompiled .gsh shader groups, which projectM never hands it */
BOOL WHBGfxLoadGFDShaderGroup(WHBGfxShaderGroup *group, uint32_t index, const void *file)
{
    (void)group;
    (void)index;
    (void)file;
    return FALSE;
}
BOOL WHBGfxFreeShaderGroup(WHBGfxShaderGroup *group)
{
    (void)group;
    return TRUE;
}

/* No WHBProc* here: these would replace libwut's for GodModeU's own main loop too (ProcUI never started, and
 * the exit loop on WHBProcIsRunning() never ended). gx2gl leaves ProcUI to GodModeU (gx2gl_sdl.cpp). */
