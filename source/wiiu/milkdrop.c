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
static int open_w, open_h, skip;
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

bool md_frame(const s16 *pcm, int frames, int w, int h, u8 *rgba)
{
    if (w != open_w || h != open_h) {   /* a new size: projectM starts again at it */
        close_pm();
        open_w = w;
        open_h = h;
        failed = false;
    }
    if (failed || !screen_gx2_lock())
        return false;
    if (!open_) {
        char err[128] = "";
        if (pm4_open(w, h, AUTO_SECONDS, GMW_REAL "/pm4.log", err, sizeof(err)) != 0) {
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
    bool ok = pm4_frame(pcm, frames, rgba) == 0;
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
    open_w = open_h = skip = 0;
    failed = false;
    status[0] = 0;
}
