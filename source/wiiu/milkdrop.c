/*
 * The music player's MilkDrop visualizer, projectM 4 experiment (branch dev/jaxi-projectm4): projectM 4.2 with
 * the presets' own shaders, drawn on the GPU through gx2gl (OpenGL 3.3 on GX2) with CafeGLSL compiling the
 * shaders on the console. The presets are a random 150 from the Cream of the Crop pack, built into libpm4.
 *
 * GX2 calls have to come from the thread that started GX2, so unlike libpmsoft (its own thread on core 2) this
 * draws in the player's own loop, with the present thread held for that long. A slow preset slows the player
 * down: that is part of what the experiment measures. Every preset's timings go to sd:/wiiu/apps/GodModeU/pm4.log.
 */
#include <stdio.h>
#include <string.h>

#include <pm4.h>

#include "milkdrop.h"
#include "screen.h"
#include "vfs.h"

#define AUTO_SECONDS 30                 /* the next preset comes by itself after this */

static bool open_, failed;
static int skip;
static char status[160];

static void close_pm(void)
{
    if (!open_) return;
    if (screen_gx2_lock()) {
        pm4_close();
        screen_gx2_unlock();
    }
    open_ = false;
}

/* projectM draws at the full-screen size whatever the player asks for, so switching to full screen and back
 * doesn't start it again (a second's pause in the music each time); a smaller picture is cut from its middle. */
#define PM_W 426
#define PM_H 240
static u8 full[PM_W * PM_H * 4];

static void cut(const u8 *src, int w, int h, u8 *dst)
{
    float k = (float)PM_W / w;          /* the width fits; the height is the middle band at the same scale */
    for (int y = 0; y < h; y++) {
        int sy = (int)(PM_H / 2 + (y - h / 2) * k);
        if (sy < 0) sy = 0;
        if (sy >= PM_H) sy = PM_H - 1;
        const u32 *s = (const u32 *)(src + sy * PM_W * 4);
        u32 *d = (u32 *)(dst + y * w * 4);
        for (int x = 0; x < w; x++) {
            int sx = (int)(x * k);
            d[x] = s[sx < PM_W ? sx : PM_W - 1];
        }
    }
}

bool md_frame(const s16 *pcm, int frames, int w, int h, u8 *rgba)
{
    if (w > PM_W || h > PM_H)
        return false;
    if (failed || !screen_gx2_lock())
        return false;
    if (!open_) {
        char err[128] = "";
        if (pm4_open(PM_W, PM_H, AUTO_SECONDS, GMW_REAL "/pm4.log", err, sizeof(err)) != 0) {
            snprintf(status, sizeof(status), "could not start: %s (more in pm4.log)", err);
            failed = true;
            screen_gx2_unlock();
            return false;
        }
        open_ = true;
    }
    if (skip) {
        pm4_skip(skip);
        skip = 0;
    }
    bool ok = pm4_frame(pcm, frames, w == PM_W && h == PM_H ? rgba : full) == 0;
    if (ok && (w != PM_W || h != PM_H))
        cut(full, w, h, rgba);
    pm4_status(status, sizeof(status));
    screen_gx2_unlock();
    return ok;
}

void md_skip(int by)
{
    skip += by;
}

void md_status(char *out, int cap)
{
    snprintf(out, cap, "%s", open_ || failed ? status : "");
}

void md_stop(void)
{
    close_pm();
    skip = 0;
    failed = false;
    status[0] = 0;
}
