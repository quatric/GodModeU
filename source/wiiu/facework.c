/*
 * Mii pictures drawn on core 2 (the player and the screen are on core 1, the sound on core 0) and kept as YUY2, so
 * showing one again is a plain copy. One thread serves every open facework, nearest wanted first: the picture on
 * the screen, then the ones likely next.
 */
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <coreinit/condition.h>
#include <coreinit/mutex.h>
#include <coreinit/thread.h>

#include "facework.h"
#include "miiface.h"
#include "pointer.h"
#include "ui.h"

#define CACHE_MAX 128                   /* 9 MB: every expression of 18 Miis */
#define AHEAD_MAX 16
#define REC_MAX 96
#define MAX_OPEN 4
#define STACK (512 * 1024)                /* the renderers need about 20 KB: room to spare, as milkdrop.c has */

typedef struct {
    u8 rec[REC_MAX];
    int expression;
} want_t;

typedef struct {
    want_t key;
    u32 *yuy2;                          /* NULL: this Mii can't be drawn */
} entry_t;

struct facework {
    int rec_size;
    facework_render render;
    entry_t cache[CACHE_MAX];
    int ncache;
    want_t now;                         /* the one on the screen */
    bool has_now;
    want_t ahead[AHEAD_MAX];
    int nahead;
};

static OSThread thread;
static u8 *stack;
static OSMutex mtx;
static OSCondition wake, done;
static bool running, quit;
static facework *open_fw[MAX_OPEN];
static int nopen;
static facework *busy;                  /* whose picture the thread is drawing, and which */
static want_t doing;

static bool same(const facework *fw, const want_t *a, const u8 *rec, int expression)
{
    return a->expression == expression && !memcmp(a->rec, rec, fw->rec_size);
}

static int find(const facework *fw, const u8 *rec, int expression)
{
    for (int i = 0; i < fw->ncache; i++)
        if (same(fw, &fw->cache[i].key, rec, expression)) return i;
    return -1;
}

static void insert(facework *fw, const want_t *w, u32 *yuy2)
{
    if (find(fw, w->rec, w->expression) >= 0) {
        free(yuy2);
        return;
    }
    if (fw->ncache == CACHE_MAX) {                  /* full: the oldest goes */
        free(fw->cache[0].yuy2);
        memmove(fw->cache, fw->cache + 1, (CACHE_MAX - 1) * sizeof(entry_t));
        fw->ncache--;
    }
    fw->cache[fw->ncache].key = *w;
    fw->cache[fw->ncache++].yuy2 = yuy2;
}

/* The next picture fw wants that isn't kept yet. */
static bool take(facework *fw, want_t *out)
{
    if (fw->has_now) {
        fw->has_now = false;
        if (find(fw, fw->now.rec, fw->now.expression) < 0) {
            *out = fw->now;
            return true;
        }
    }
    while (fw->nahead) {
        *out = fw->ahead[0];
        memmove(fw->ahead, fw->ahead + 1, --fw->nahead * sizeof(want_t));
        if (find(fw, out->rec, out->expression) < 0) return true;
    }
    return false;
}

static int worker(int argc, void *argv)
{
    (void)argc;
    (void)argv;
    OSLockMutex(&mtx);
    while (!quit) {
        facework *fw = NULL;
        for (int k = 0; k < nopen && !fw; k++)
            if (take(open_fw[k], &doing)) fw = open_fw[k];
        if (!fw) {
            OSWaitCond(&wake, &mtx);
            continue;
        }
        busy = fw;
        OSUnlockMutex(&mtx);
        u32 *yuy2 = fw->render(doing.rec, doing.expression);
        OSLockMutex(&mtx);
        busy = NULL;
        insert(fw, &doing, yuy2);
        OSSignalCond(&done);
    }
    OSUnlockMutex(&mtx);
    return 0;
}

facework *facework_new(int rec_size, facework_render render)
{
    if (rec_size > REC_MAX || nopen == MAX_OPEN) return NULL;
    facework *fw = calloc(1, sizeof(*fw));
    if (!fw) return NULL;
    fw->rec_size = rec_size;
    fw->render = render;
    if (!running) {
        OSInitMutex(&mtx);
        OSInitCond(&wake);
        OSInitCond(&done);
        if (!stack) stack = memalign(16, STACK);
        quit = false;
        if (!stack || !OSCreateThread(&thread, worker, 0, NULL, stack + STACK, STACK, 20,
                                      OS_THREAD_ATTRIB_AFFINITY_CPU2)) {
            free(fw);
            return NULL;
        }
        OSSetThreadName(&thread, "Mii faces");
        OSResumeThread(&thread);
        running = true;
    }
    OSLockMutex(&mtx);
    open_fw[nopen++] = fw;
    OSUnlockMutex(&mtx);
    return fw;
}

void facework_free(facework *fw)
{
    if (!fw) return;
    OSLockMutex(&mtx);
    for (int k = 0; k < nopen; k++)
        if (open_fw[k] == fw) {
            memmove(open_fw + k, open_fw + k + 1, (nopen - k - 1) * sizeof(*open_fw));
            nopen--;
            break;
        }
    while (busy == fw)
        OSWaitCond(&done, &mtx);
    bool last = nopen == 0;
    if (last) {
        quit = true;
        OSSignalCond(&wake);
    }
    OSUnlockMutex(&mtx);
    if (last) {
        int r;
        OSJoinThread(&thread, &r);
        running = false;
    }
    for (int i = 0; i < fw->ncache; i++) free(fw->cache[i].yuy2);
    free(fw);
}

static void blit(const u32 *src, int x, int y)
{
    int fw, fh;
    u8 *fb = ui_framebuffer(&fw, &fh);
    ptr_hide();
    if (!fb) return;
    x &= ~1;                                        /* YUY2: pixels go out in pairs */
    for (int dy = 0; dy < MIIFACE_HEIGHT; dy++) {
        int sy = y + dy;
        if (sy < 0 || sy >= fh) continue;
        /* the framebuffer is uncached: whole 32-bit words only */
        u32 *row = (u32 *)(fb + sy * fw * 2) + x / 2;
        for (int i = 0; i < MIIFACE_WIDTH / 2; i++) {
            if (x + i * 2 < 0 || x + i * 2 + 1 >= fw) continue;
            row[i] = src ? src[dy * MIIFACE_WIDTH / 2 + i] : 0x10801080;
        }
    }
}

int facework_draw(facework *fw, const u8 *rec, int expression, int x, int y)
{
    if (!fw) return FACE_NONE;
    OSLockMutex(&mtx);
    int i = find(fw, rec, expression);
    blit(i >= 0 ? fw->cache[i].yuy2 : NULL, x, y);  /* under the lock: the thread can't drop it meanwhile */
    int r = i < 0 ? FACE_LATER : fw->cache[i].yuy2 ? FACE_SHOWN : FACE_NONE;
    if (i < 0 && !(busy == fw && same(fw, &doing, rec, expression))) {
        memcpy(fw->now.rec, rec, fw->rec_size);
        fw->now.expression = expression;
        fw->has_now = true;
        OSSignalCond(&wake);
    }
    OSUnlockMutex(&mtx);
    return r;
}

void facework_ahead(facework *fw, const u8 *const *recs, const int *expressions, int n)
{
    if (!fw) return;
    OSLockMutex(&mtx);
    fw->nahead = 0;
    for (int k = 0; k < n && fw->nahead < AHEAD_MAX; k++) {
        memcpy(fw->ahead[fw->nahead].rec, recs[k], fw->rec_size);
        fw->ahead[fw->nahead++].expression = expressions[k];
    }
    OSSignalCond(&wake);
    OSUnlockMutex(&mtx);
}
