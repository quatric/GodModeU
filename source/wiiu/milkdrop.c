/*
 * The music player's MilkDrop visualizer: projectM 2.0.1 presets (the 547 built into libpmsoft, the same set as
 * WiiJukebox, plus any .milk files the user copies to sd:/wiiu/apps/GodModeU/presets/), drawn on the CPU by
 * libpmsoft. projectM runs on its own thread on another
 * core with a big stack (its waveform arrays live on the stack), so the player keeps its pace whatever a preset
 * costs: each call hands over the newest samples and takes the newest finished picture.
 */
#include <coreinit/condition.h>
#include <coreinit/mutex.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <pmsoft.h>

#include "milkdrop.h"
#include "vfs.h"

#define PCM_MAX 2048                    /* stereo frames handed over per picture, at most */
#define STACK (512 * 1024)
#define AUTO_SECONDS 30                 /* the next preset comes by itself after this */

static OSThread thread;
static u8 *stack;
static bool running;
static OSMutex mtx;
static OSCondition cond;

/* handed to the thread (under mtx) */
static s16 pend[PCM_MAX * 2];
static int pend_n, want_w, want_h, skip;
static bool job, quit;
/* handed back (under mtx) */
static u8 *done;                        /* RGBA */
static int done_w, done_h;
static char status[160];

static void set_status(const char *s)
{
    OSLockMutex(&mtx);
    snprintf(status, sizeof(status), "%s", s);
    OSUnlockMutex(&mtx);
}

/* projectM stays loaded for the session: freeing it when the player closed leaked about 100 KB each time */
static int open_w, open_h;
static bool failed;

static void random_preset(void)
{
    if (pmsoft_preset_count() > 1)
        pmsoft_select((int)((u32)OSGetSystemTick() % (u32)pmsoft_preset_count()));
}

static int worker(int argc, void *argv)
{
    (void)argc;
    (void)argv;
    static s16 pcm[PCM_MAX * 2];
    bool fresh = true;                  /* a different preset each time the player opens */
    if (failed)                         /* it couldn't start last time: try again */
        open_w = open_h = 0;
    failed = false;
    for (;;) {
        OSLockMutex(&mtx);
        while (!job && !quit)
            OSWaitCond(&cond, &mtx);
        if (quit) {
            OSUnlockMutex(&mtx);
            break;
        }
        int n = pend_n, w = want_w, h = want_h, sk = skip;
        memcpy(pcm, pend, (size_t)n * 4);
        pend_n = 0;
        skip = 0;
        job = false;
        OSUnlockMutex(&mtx);

        /* a new size (full screen): projectM goes on at it; opening it afresh each time ran the Wii out of memory */
        if ((w != open_w || h != open_h) && open_w && !failed && pmsoft_resize(w, h) == 0) {
            open_w = w;
            open_h = h;
        }
        if (w != open_w || h != open_h) {   /* the first time, or too big for the engine as it is */
            char err[128] = "";
            int keep = open_w && !failed ? pmsoft_preset_index() : -1;
            pmsoft_close();
            open_w = w;
            open_h = h;
            failed = pmsoft_open(GMW_REAL "/presets", w, h, err, sizeof(err)) != 0;
            if (failed) {
                char msg[160];
                snprintf(msg, sizeof(msg), "MilkDrop could not start (%s)", err);
                set_status(msg);
            } else {                    /* the same preset at a new size */
                pmsoft_set_auto(AUTO_SECONDS);
                if (keep >= 0 && !fresh)
                    pmsoft_select(keep);
                else
                    random_preset();
                fresh = false;
            }
        }
        if (failed)
            continue;
        if (fresh) {
            random_preset();
            fresh = false;
        }
        for (; sk > 0; sk--) pmsoft_next();
        for (; sk < 0; sk++) pmsoft_prev();
        pmsoft_pcm(pcm, n);
        const u8 *rgb = pmsoft_render();
        if (!rgb)
            continue;
        OSLockMutex(&mtx);
        if (!done || done_w != w || done_h != h) {
            free(done);
            done = malloc((size_t)w * h * 4);
            done_w = done ? w : 0;
            done_h = done ? h : 0;
        }
        if (done)
            for (int i = 0; i < w * h; i++) {
                done[i * 4] = rgb[i * 3];
                done[i * 4 + 1] = rgb[i * 3 + 1];
                done[i * 4 + 2] = rgb[i * 3 + 2];
                done[i * 4 + 3] = 255;
            }
        snprintf(status, sizeof(status), "%s", pmsoft_preset_name());
        OSUnlockMutex(&mtx);
    }
    return 0;
}

static bool start(void)
{
    if (running)
        return true;
    OSInitMutex(&mtx);
    OSInitCond(&cond);
    if (!stack)
        stack = memalign(16, STACK);
    if (!stack)
        return false;
    quit = job = false;
    pend_n = skip = 0;
    want_w = want_h = 0;
    snprintf(status, sizeof(status), "Loading the presets...");
    /* core 2: the player and the screen are on core 1 and the sound on core 0 */
    if (!OSCreateThread(&thread, worker, 0, NULL, stack + STACK, STACK, 20, OS_THREAD_ATTRIB_AFFINITY_CPU2))
        return false;
    OSSetThreadName(&thread, "MilkDrop");
    OSResumeThread(&thread);
    running = true;
    return true;
}

bool md_frame(const s16 *pcm, int frames, int w, int h, u8 *rgba)
{
    if (!start())
        return false;
    OSLockMutex(&mtx);
    if (frames > PCM_MAX) {
        pcm += (frames - PCM_MAX) * 2;
        frames = PCM_MAX;
    }
    if (pend_n + frames > PCM_MAX) {    /* the thread is behind: keep the newest */
        int drop = pend_n + frames - PCM_MAX;
        memmove(pend, pend + drop * 2, (size_t)(pend_n - drop) * 4);
        pend_n -= drop;
    }
    memcpy(pend + pend_n * 2, pcm, (size_t)frames * 4);
    pend_n += frames;
    want_w = w;
    want_h = h;
    job = true;
    OSSignalCond(&cond);
    bool have = done && done_w == w && done_h == h;
    if (have)
        memcpy(rgba, done, (size_t)w * h * 4);
    OSUnlockMutex(&mtx);
    return have;
}

void md_skip(int by)
{
    if (!running)
        return;
    OSLockMutex(&mtx);
    skip += by;
    OSUnlockMutex(&mtx);
}

void md_status(char *out, int cap)
{
    if (!running) {
        snprintf(out, cap, "%s", "");
        return;
    }
    OSLockMutex(&mtx);
    snprintf(out, cap, "%s", status);
    OSUnlockMutex(&mtx);
}

void md_stop(void)
{
    if (!running)
        return;
    OSLockMutex(&mtx);
    quit = true;
    OSSignalCond(&cond);
    OSUnlockMutex(&mtx);
    OSJoinThread(&thread, NULL);
    running = false;
    free(done);
    done = NULL;
    done_w = done_h = 0;
}
