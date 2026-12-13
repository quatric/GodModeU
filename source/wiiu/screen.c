/*
 * The YUY2 framebuffer (852 or 640 x 480) on the TV and the GamePad. See screen.h.
 *
 * Each screen has a linear RGBA staging surface the CPU writes, only the rows that changed since the last
 * frame. The GPU copies it into an ordinary colour buffer and from there to the scan buffer every frame,
 * through GX2CopyColorBufferToScanBuffer and GX2SwapScanBuffers, the calls Aroma's plugin menu and plugins
 * such as screenshot tools hook (an OSScreen app never makes them). GX2 only takes calls from the core
 * that started it, so the present thread runs there.
 */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/stat.h>
#include <string.h>
#include <malloc.h>

#include <coreinit/cache.h>
#include <coreinit/memfrmheap.h>
#include <coreinit/memheap.h>
#include <coreinit/mutex.h>
#include <coreinit/core.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <proc_ui/procui.h>
#include <gx2/clear.h>
#include <gx2/context.h>
#include <gx2/display.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/registers.h>
#include <gx2/state.h>
#include <gx2/surface.h>
#include <gx2/swap.h>

#include "screen.h"

#define WIDE_OFF "fs:/vol/external01/wiiu/apps/GodModeU/widescreen_off"   /* GMW_REAL in vfs.h */

int screen_w = SCREEN_W_MAX;

void screen_set_wide(bool wide) { screen_w = wide ? SCREEN_W_MAX : 640; }
bool screen_wide(void) { return screen_w == SCREEN_W_MAX; }
bool screen_saved_wide(void) { return access(WIDE_OFF, F_OK) != 0; }
void screen_load_wide(void) { screen_set_wide(screen_saved_wide()); }

/* takes effect the next time GodModeU starts */
bool screen_save_wide(bool wide)
{
    if (wide) return unlink(WIDE_OFF) == 0 || access(WIDE_OFF, F_OK) != 0;
    mkdir("fs:/vol/external01/wiiu", 0777);
    mkdir("fs:/vol/external01/wiiu/apps", 0777);
    mkdir("fs:/vol/external01/wiiu/apps/GodModeU", 0777);
    FILE *f = fopen(WIDE_OFF, "wb");
    if (!f) return false;
    fclose(f);
    return true;
}

#define TV_W 1280
#define TV_H 720
#define TV_PW (SCREEN_W * 3 / 2)     /* the picture's width on the TV */
#define TV_X0 ((TV_W - TV_PW) / 2)  /* centered */
#define DRC_W 854
#define DRC_H 480
#define HEAP_TAG 0x474D5553

static uint8_t *xfb;
static const uint8_t *volatile src_buf;   /* what is shown: xfb or a video frame */
static volatile bool ready, running;
static volatile bool bg;                    /* the system is taking the foreground: no more frames */
static OSMutex lock;
static OSThread thread;
static uint8_t *stack;
static volatile uint32_t frames;
static volatile int hold;                 /* the app is redrawing the whole frame: keep showing the last one */
static volatile uint32_t border = 0x00800080;
static bool border_dirty[2];              /* per screen: the staging border is stale */

typedef struct {
    GX2Surface stage;                       /* linear, in MEM2: kept while the app is in the background */
    uint32_t hash[SCREEN_H];                /* what the staging surface holds, per framebuffer row */
    bool valid;
    bool copy;                              /* the CPU changed the staging surface since the GPU last read it */
} scr_t;
static scr_t scr[2];
static bool scan_on;                        /* the TV and GamePad were switched to the scan buffers */

/* ---------------------------------------------------------------- colour */

static int16_t t_y[256], t_rv[256], t_gu[256], t_gv[256], t_bu[256];
static uint8_t clamp_tab[1024];
#define CL(v) clamp_tab[(v) + 384]

static void tables_init(void)
{
    for (int i = 0; i < 256; i++) {
        t_y[i] = (int16_t)((298 * (i - 16)) >> 8);
        t_rv[i] = (int16_t)((409 * (i - 128)) >> 8);
        t_gu[i] = (int16_t)((100 * (i - 128)) >> 8);
        t_gv[i] = (int16_t)((208 * (i - 128)) >> 8);
        t_bu[i] = (int16_t)((516 * (i - 128)) >> 8);
    }
    for (int i = 0; i < 1024; i++) {
        int v = i - 384;
        clamp_tab[i] = v < 0 ? 0 : v > 255 ? 255 : v;
    }
}

static inline uint32_t rgba(int y, int u, int v)
{
    int yy = t_y[y];
    return (uint32_t)CL(yy + t_rv[v]) << 24 | (uint32_t)CL(yy - t_gu[u] - t_gv[v]) << 16 |
           (uint32_t)CL(yy + t_bu[u]) << 8 | 0xff;
}

static inline uint32_t avg(uint32_t a, uint32_t b)
{
    return ((a >> 1) & 0x7f7f7f7f) + ((b >> 1) & 0x7f7f7f7f) + (a & b & 0x01010101);
}

/* One framebuffer row to SCREEN_W RGBA pixels. */
static void row_rgba(const uint8_t *s, uint32_t *out)
{
    for (int x = 0; x < SCREEN_W; x += 2, s += 4) {
        out[x] = rgba(s[0], s[1], s[3]);
        out[x + 1] = rgba(s[2], s[1], s[3]);
    }
}

static uint32_t row_hash(const uint8_t *row)
{
    /* every bit of every word counts: a row that changes anywhere must hash differently, or it is
     * never redrawn and the old picture shows through as stripes */
    const uint32_t *w = (const uint32_t *)row;
    uint32_t h = 2166136261u;
    for (int i = 0; i < SCREEN_W / 2; i++) {
        h = (h ^ w[i]) * 16777619u;
        h ^= h >> 15;
    }
    return h;
}

static uint32_t border_rgba(void)
{
    uint32_t b = border;
    return rgba(b >> 24, b >> 16 & 0xff, b & 0xff);
}

/* ---------------------------------------------------------------- GX2 targets */

typedef struct {
    GX2ColorBuffer color;
    GX2DepthBuffer depth;
    GX2ContextState *ctx;
} gx2_target;

static gx2_target tgt[2];
static void *tv_scan, *drc_scan;
static bool gx2_on;

static void *fg_alloc(uint32_t size, uint32_t align)
{
    return MEMAllocFromFrmHeapEx(MEMGetBaseHeapHandle(MEM_BASE_HEAP_FG), size, align);
}

static void *mem1_alloc(uint32_t size, uint32_t align)
{
    return MEMAllocFromFrmHeapEx(MEMGetBaseHeapHandle(MEM_BASE_HEAP_MEM1), size, align);
}

static bool target_init(gx2_target *t, uint32_t w, uint32_t h, GX2SurfaceUse use)
{
    memset(t, 0, sizeof(*t));
    GX2Surface *c = &t->color.surface;
    c->use = use;
    c->dim = GX2_SURFACE_DIM_TEXTURE_2D;
    c->width = w;
    c->height = h;
    c->depth = 1;
    c->mipLevels = 1;
    c->format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
    c->aa = GX2_AA_MODE1X;
    c->tileMode = GX2_TILE_MODE_DEFAULT;
    t->color.viewNumSlices = 1;
    GX2CalcSurfaceSizeAndAlignment(c);
    GX2InitColorBufferRegs(&t->color);
    c->image = mem1_alloc(c->imageSize, c->alignment);
    if (!c->image) return false;
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU, c->image, c->imageSize);

    GX2Surface *d = &t->depth.surface;
    d->use = GX2_SURFACE_USE_DEPTH_BUFFER | GX2_SURFACE_USE_TEXTURE;
    d->dim = GX2_SURFACE_DIM_TEXTURE_2D;
    d->width = w;
    d->height = h;
    d->depth = 1;
    d->mipLevels = 1;
    d->format = GX2_SURFACE_FORMAT_FLOAT_D24_S8;
    d->aa = GX2_AA_MODE1X;
    d->tileMode = GX2_TILE_MODE_DEFAULT;
    t->depth.viewNumSlices = 1;
    t->depth.depthClear = 1.0f;
    GX2CalcSurfaceSizeAndAlignment(d);
    GX2InitDepthBufferRegs(&t->depth);
    d->image = mem1_alloc(d->imageSize, d->alignment);
    if (!d->image) return false;
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU, d->image, d->imageSize);

    t->ctx = memalign(GX2_CONTEXT_STATE_ALIGNMENT, sizeof(GX2ContextState));
    if (!t->ctx) return false;
    GX2SetupContextStateEx(t->ctx, TRUE);
    GX2SetContextState(t->ctx);
    GX2SetColorBuffer(&t->color, GX2_RENDER_TARGET_0);
    GX2SetDepthBuffer(&t->depth);
    GX2SetViewport(0, 0, (float)w, (float)h, 0.0f, 1.0f);
    GX2SetScissor(0, 0, w, h);
    return true;
}

/* ---------------------------------------------------------------- buffers */

static void fill_border(GX2Surface *st, int w, int h, int x0, int pw)
{
    uint32_t c = border_rgba(), *buf = st->image;
    for (int y = 0; y < h; y++) {
        uint32_t *line = buf + y * st->pitch;
        for (int x = 0; x < x0; x++) line[x] = c;
        for (int x = x0 + pw; x < w; x++) line[x] = c;
    }
}

static uint32_t cur_hash[SCREEN_H];
static uint32_t rowbuf[2][SCREEN_W_MAX];
/* The app draws into the framebuffer while a frame is converted, so each frame is hashed and converted from one
 * copy: a row hashed before a redraw and converted after it would otherwise keep the old picture for good. */
static uint8_t snap[SCREEN_W_MAX * SCREEN_H * 2] __attribute__((aligned(64)));

/* TV: two framebuffer rows -> three screen rows (the middle one their average), and two pixels ->
 * three the same way, so the 1.5 scale stays even. */
static void draw_tv(scr_t *s, const uint8_t *src)
{
    GX2Surface *st = &s->stage;
    uint32_t *buf = st->image;
    if (border_dirty[0]) {
        fill_border(st, TV_W, TV_H, TV_X0, TV_PW);
        border_dirty[0] = false;
        s->copy = true;
    }
    for (int r = 0; r < SCREEN_H; r += 2) {
        if (s->valid && s->hash[r] == cur_hash[r] && s->hash[r + 1] == cur_hash[r + 1])
            continue;
        row_rgba(src + r * SCREEN_W * 2, rowbuf[0]);
        row_rgba(src + (r + 1) * SCREEN_W * 2, rowbuf[1]);
        int y = r * 3 / 2;
        uint32_t *l0 = buf + y * st->pitch + TV_X0, *l1 = l0 + st->pitch, *l2 = l1 + st->pitch;
        for (int x = 0, o = 0; x < SCREEN_W; x += 2, o += 3) {
            uint32_t a = rowbuf[0][x], b = rowbuf[0][x + 1], c = rowbuf[1][x], d = rowbuf[1][x + 1];
            uint32_t ab = avg(a, b), cd = avg(c, d);
            l0[o] = a;          l0[o + 1] = ab;          l0[o + 2] = b;
            l1[o] = avg(a, c);  l1[o + 1] = avg(ab, cd); l1[o + 2] = avg(b, d);
            l2[o] = c;          l2[o + 1] = cd;          l2[o + 2] = d;
        }
        s->hash[r] = cur_hash[r];
        s->hash[r + 1] = cur_hash[r + 1];
        s->copy = true;
    }
    s->valid = true;
}

/* GamePad: 1:1. */
static void draw_drc(scr_t *s, const uint8_t *src)
{
    GX2Surface *st = &s->stage;
    uint32_t *buf = st->image;
    if (border_dirty[1]) {
        fill_border(st, DRC_W, DRC_H, SCREEN_DRC_X0, SCREEN_W);
        border_dirty[1] = false;
        s->copy = true;
    }
    for (int r = 0; r < SCREEN_H; r++) {
        if (s->valid && s->hash[r] == cur_hash[r])
            continue;
        row_rgba(src + r * SCREEN_W * 2, buf + r * st->pitch + SCREEN_DRC_X0);
        s->hash[r] = cur_hash[r];
        s->copy = true;
    }
    s->valid = true;
}

/* Converts what changed, has the GPU copy it to the colour buffers, and shows them. Every frame swaps, even
 * a still one, since plugins act inside the swap (the plugin menu opens there, a screenshot is taken there). */
static void present(void)
{
    if (bg)
        return;
    OSLockMutex(&lock);
    if (!ready || gx2_on || hold || bg) {
        OSUnlockMutex(&lock);
        return;
    }
    memcpy(snap, src_buf ? src_buf : xfb, (size_t)SCREEN_W * SCREEN_H * 2);
    for (int r = 0; r < SCREEN_H; r++)
        cur_hash[r] = row_hash(snap + r * SCREEN_W * 2);
    draw_tv(&scr[0], snap);
    draw_drc(&scr[1], snap);
    /* A flip still pending skips this frame rather than waiting: flips stop while the system takes the
     * foreground away, and released() needs the lock. */
    uint32_t swaps, flips;
    OSTime last_flip, last_vsync;
    GX2GetSwapStatus(&swaps, &flips, &last_flip, &last_vsync);
    if (swaps != flips) {
        OSUnlockMutex(&lock);
        return;
    }
    for (int i = 0; i < 2; i++) {
        GX2SetContextState(tgt[i].ctx);
        if (scr[i].copy) {
            GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, scr[i].stage.image, scr[i].stage.imageSize);
            scr[i].copy = false;
        }
        /* every frame: Aroma's notifications and the plugin menu draw over the colour buffer, as in a game */
        GX2CopySurface(&scr[i].stage, 0, 0, &tgt[i].color.surface, 0, 0);
        GX2CopyColorBufferToScanBuffer(&tgt[i].color, i == 0 ? GX2_SCAN_TARGET_TV : GX2_SCAN_TARGET_DRC);
    }
    GX2SwapScanBuffers();
    GX2Flush();
    if (!scan_on) {
        GX2DrawDone();
        GX2SetTVEnable(TRUE);
        GX2SetDRCEnable(TRUE);
        scan_on = true;
    }
    frames++;
    OSUnlockMutex(&lock);
}

static int present_thread(int argc, const char **argv)
{
    (void)argc;
    (void)argv;
    while (running) {
        OSTime start = OSGetSystemTime();
        present();
        OSTime spent = OSGetSystemTime() - start, frame = OSMicrosecondsToTicks(16667);
        OSSleepTicks(spent < frame ? frame - spent : OSMillisecondsToTicks(1));
    }
    return 0;
}

/* ---------------------------------------------------------------- foreground */

static bool stage_init(GX2Surface *st, uint32_t w, uint32_t h)
{
    memset(st, 0, sizeof(*st));
    st->use = GX2_SURFACE_USE_TEXTURE;
    st->dim = GX2_SURFACE_DIM_TEXTURE_2D;
    st->width = w;
    st->height = h;
    st->depth = 1;
    st->mipLevels = 1;
    st->format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
    st->aa = GX2_AA_MODE1X;
    st->tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
    GX2CalcSurfaceSizeAndAlignment(st);
    st->image = memalign(st->alignment, st->imageSize);
    if (!st->image)
        return false;
    memset(st->image, 0, st->imageSize);
    return true;
}

static void free_targets(void)
{
    for (int i = 0; i < 2; i++) {
        free(tgt[i].ctx);
        tgt[i].ctx = NULL;
    }
    MEMFreeByStateToFrmHeap(MEMGetBaseHeapHandle(MEM_BASE_HEAP_MEM1), HEAP_TAG);
    MEMFreeByStateToFrmHeap(MEMGetBaseHeapHandle(MEM_BASE_HEAP_FG), HEAP_TAG);
    tv_scan = drc_scan = NULL;
}

/* The scan buffers (foreground bucket) and colour buffers (MEM1) are the system's again while the app is in the
 * background, as libwhb's WHBGfx does it. */
static uint32_t acquired(void *ctx)
{
    (void)ctx;
    OSLockMutex(&lock);
    if (ready) {
        OSUnlockMutex(&lock);
        return 0;
    }
    MEMRecordStateForFrmHeap(MEMGetBaseHeapHandle(MEM_BASE_HEAP_MEM1), HEAP_TAG);
    MEMRecordStateForFrmHeap(MEMGetBaseHeapHandle(MEM_BASE_HEAP_FG), HEAP_TAG);
    uint32_t size, unk;
    GX2CalcTVSize(GX2_TV_RENDER_MODE_WIDE_720P, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE,
                  &size, &unk);
    tv_scan = fg_alloc(size, GX2_SCAN_BUFFER_ALIGNMENT);
    if (tv_scan) {
        GX2Invalidate(GX2_INVALIDATE_MODE_CPU, tv_scan, size);
        GX2SetTVBuffer(tv_scan, size, GX2_TV_RENDER_MODE_WIDE_720P, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8,
                       GX2_BUFFERING_MODE_DOUBLE);
        GX2SetTVScale(TV_W, TV_H);
    }
    GX2CalcDRCSize(GX2_DRC_RENDER_MODE_SINGLE, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE,
                   &size, &unk);
    drc_scan = fg_alloc(size, GX2_SCAN_BUFFER_ALIGNMENT);
    if (drc_scan) {
        GX2Invalidate(GX2_INVALIDATE_MODE_CPU, drc_scan, size);
        GX2SetDRCBuffer(drc_scan, size, GX2_DRC_RENDER_MODE_SINGLE, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8,
                        GX2_BUFFERING_MODE_DOUBLE);
        GX2SetDRCScale(DRC_W, DRC_H);
    }
    bg = false;
    ready = tv_scan && drc_scan && target_init(&tgt[0], TV_W, TV_H, GX2_SURFACE_USE_TEXTURE_COLOR_BUFFER_TV) &&
            target_init(&tgt[1], DRC_W, DRC_H, GX2_SURFACE_USE_TEXTURE_COLOR_BUFFER_TV);
    if (!ready)
        free_targets();
    for (int i = 0; i < 2; i++) {
        scr[i].valid = false;
        scr[i].copy = true;
        border_dirty[i] = true;
    }
    scan_on = false;
    OSUnlockMutex(&lock);
    return 0;
}

static uint32_t released(void *ctx)
{
    (void)ctx;
    bg = true;                                      /* before the lock: the present thread stops issuing GX2 work */
    OSLockMutex(&lock);
    if (ready) {
        GX2DrawDone();
        free_targets();
    }
    ready = false;
    OSUnlockMutex(&lock);
    return 0;
}

/* ---------------------------------------------------------------- API */

bool screen_init(void)
{
    tables_init();
    OSInitMutex(&lock);
    xfb = memalign(64, SCREEN_W * SCREEN_H * 2);
    if (!xfb)
        return false;
    screen_clear(0x00800080);
    GX2Init(NULL);
    if (!stage_init(&scr[0].stage, TV_W, TV_H) || !stage_init(&scr[1].stage, DRC_W, DRC_H))
        return false;
    acquired(NULL);
    ProcUIRegisterCallback(PROCUI_CALLBACK_ACQUIRE, acquired, NULL, 100);
    ProcUIRegisterCallback(PROCUI_CALLBACK_RELEASE, released, NULL, 100);

    /* above the app's own priority, so a busy loop in the app can't stall the picture */
    stack = memalign(16, 0x10000);
    running = true;
    if (stack && OSCreateThread(&thread, (OSThreadEntryPointFn)present_thread, 0, NULL, stack + 0x10000, 0x10000, 15,
                                (OSThreadAttributes)(1 << OSGetCoreId()))) {
        OSSetThreadName(&thread, "GodModeU screen");
        OSResumeThread(&thread);
    } else {
        running = false;
    }
    return ready;
}

void screen_shutdown(void)
{
    if (running) {
        running = false;
        int r;
        OSJoinThread(&thread, &r);
    }
    released(NULL);
    GX2Shutdown();
}

/* Aroma opens its plugin menu inside GX2SwapScanBuffers, which the present thread calls every frame. The app
 * only waits here until that swap is over, so it doesn't read the controllers while the menu is up. */
void screen_plugin_menu(void)
{
    uint32_t f = frames;
    OSTime until = OSGetSystemTime() + OSMillisecondsToTicks(100);
    while (frames == f && OSGetSystemTime() < until)
        OSSleepTicks(OSMillisecondsToTicks(1));
    OSLockMutex(&lock);
    OSUnlockMutex(&lock);
}

uint8_t *screen_xfb(void) { return xfb; }

void screen_show(const uint8_t *yuy2) { src_buf = yuy2; }

void screen_hold(bool on) { hold += on ? 1 : -1; }

void screen_set_border(uint32_t yuy2_pair)
{
    if (border != yuy2_pair) {
        border = yuy2_pair;
        border_dirty[0] = border_dirty[1] = 3;
    }
}

void screen_clear(uint32_t yuy2_pair)
{
    uint32_t *p = (uint32_t *)xfb;
    for (int i = 0; i < SCREEN_W * SCREEN_H / 2; i++)
        p[i] = yuy2_pair;
}

void screen_vsync(void)
{
    if (!running) {
        present();
        OSSleepTicks(OSMillisecondsToTicks(16));
        return;
    }
    uint32_t f = frames;
    OSTime until = OSGetSystemTime() + OSMillisecondsToTicks(40);
    while (frames == f && OSGetSystemTime() < until)
        OSSleepTicks(OSMicrosecondsToTicks(500));
}

void screen_flush(void)
{
    present();
}

/* ---------------------------------------------------------------- GX2, for the system keyboard */

/* The system keyboard (nn::swkbd) draws into the same colour buffers, so while it is up the present thread is
 * held (the lock) and afterwards the picture is copied over them again. */
bool screen_gx2_begin(void)
{
    if (gx2_on) return true;
    OSLockMutex(&lock);                     /* the present thread waits until screen_gx2_end() */
    if (!ready) { OSUnlockMutex(&lock); return false; }
    gx2_on = true;
    return true;
}

void screen_gx2_frame(void (*draw_tv)(void), void (*draw_drc)(void))
{
    if (!gx2_on) return;
    uint32_t swaps, flips;
    OSTime last_flip, last_vsync;
    GX2GetSwapStatus(&swaps, &flips, &last_flip, &last_vsync);
    if (swaps != flips) GX2WaitForFlip();
    bool none = !draw_tv && !draw_drc;
    for (int i = 0; i < 2; i++) {
        void (*draw)(void) = i == 0 ? draw_tv : draw_drc;
        if (!draw && !none) continue;
        gx2_target *t = &tgt[i];
        GX2CopySurface(&scr[i].stage, 0, 0, &t->color.surface, 0, 0);    /* the app's picture under the keyboard */
        GX2ClearDepthStencilEx(&t->depth, 1.0f, 0, GX2_CLEAR_FLAGS_BOTH);
        GX2SetContextState(t->ctx);         /* the copy and clear change the state */
        if (draw) draw();
    }
    /* A screen with nothing to draw shows the other one, scaled by the copy. */
    GX2CopyColorBufferToScanBuffer(&tgt[draw_tv || none ? 0 : 1].color, GX2_SCAN_TARGET_TV);
    GX2CopyColorBufferToScanBuffer(&tgt[draw_drc || none ? 1 : 0].color, GX2_SCAN_TARGET_DRC);
    GX2SwapScanBuffers();
    GX2Flush();
    GX2DrawDone();
    GX2SetTVEnable(TRUE);
    GX2SetDRCEnable(TRUE);
}

void screen_gx2_end(void)
{
    if (!gx2_on) return;
    GX2DrawDone();
    gx2_on = false;
    OSUnlockMutex(&lock);
}
