/*
 * Wii U Miis' faces (Mii Maker's), head and hair, drawn on the CPU by MiiKit's FFL renderer (source/miikit/ffl)
 * from the console's own FFLResHigh.dat, which is read in place, a part at a time, and never copied. Each picture
 * is kept as YUY2 like the vWii faces (miiface_wiiu.c), so drawing it again is a plain copy.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ufaces.h"
#include "miiface.h"
#include "miikit/ffl/miiffl.h"
#include "ui.h"
#include "pointer.h"
#include "vfs.h"

#define FFL_RES_PATH "mlc:/sys/title/0005001b/10056000/content/FFLResHigh.dat"
#define CACHE_MAX 48
#define TEX_RES 256                     /* the face texture: FFL's own size for a picture this big */

typedef struct {
    u8 rec[UFACES_REC];
    int expression;
    u32 *yuy2;                          /* a word per pixel pair; NULL: this Mii can't be drawn */
} entry_t;

static ffl_res *res;
static vfs_file file;
static entry_t *cache;
static int ncache;

static int read_part(void *user, uint32_t off, void *buf, uint32_t size)
{
    vfs_file *f = user;
    if (!vfs_seek(f, off)) return -1;
    for (uint32_t got = 0; got < size;) {
        s32 r = vfs_read(f, (u8 *)buf + got, size - got);
        if (r <= 0) return -1;
        got += r;
    }
    return 0;
}

bool ufaces_open(char *err, size_t errsz)
{
    err[0] = '\0';
    if (res) return true;
    ui_splash("Loading the Wii U's Mii face library...");
    if (!vfs_open_read(&file, FFL_RES_PATH)) {
        snprintf(err, errsz, "Couldn't open the Wii U's Mii face library (%s), so the Miis are shown without "
                 "pictures.", FFL_RES_PATH);
        return false;
    }
    int r = ffl_res_open(&res, read_part, &file);
    if (r != FFL_OK) {
        vfs_close(&file);
        res = NULL;
        snprintf(err, errsz, "Couldn't read the Wii U's Mii face library (%s), so the Miis are shown without "
                 "pictures.", ffl_strerror(r));
        return false;
    }
    return true;
}

void ufaces_close(void)
{
    for (int i = 0; i < ncache; i++) free(cache[i].yuy2);
    free(cache);
    cache = NULL;
    ncache = 0;
    if (res) {
        ffl_res_close(res);
        vfs_close(&file);
        res = NULL;
    }
}

/* The Mii on black, as YUY2, or NULL. FFL's first expressions are the vWii faces' seven, in the same order. */
static u32 *render(const u8 *rec, int expression)
{
    const int w = MIIFACE_WIDTH, h = MIIFACE_HEIGHT;
    ffl_charinfo ci;
    ffl_model model;
    if (ffl_charinfo_from_ver3(rec, UFACES_REC, 0, &ci) != FFL_OK ||   /* FFL_ODB.dat keeps them big-endian */
        ffl_model_build(res, &ci, expression, TEX_RES, &model) != FFL_OK)
        return NULL;
    u8 *rgba = calloc((size_t)w * h, 4);
    u32 *out = rgba ? malloc((size_t)w * h * 2) : NULL;
    ffl_view view = { 0, 0, 0, 1, 0 };
    if (out && ffl_render(&model, &view, w, h, rgba) == FFL_OK) {
        for (int i = 0; i < w * h; i += 2) {
            int y[2], u = 0, v = 0;
            for (int k = 0; k < 2; k++) {
                const u8 *p = rgba + (i + k) * 4;
                int a = p[3], r = p[0] * a / 255, g = p[1] * a / 255, b = p[2] * a / 255;   /* over black */
                y[k] = 16 + ((66 * r + 129 * g + 25 * b + 128) >> 8);
                u += 128 + ((-38 * r - 74 * g + 112 * b + 128) >> 8);
                v += 128 + ((112 * r - 94 * g - 18 * b + 128) >> 8);
            }
            out[i / 2] = (u32)y[0] << 24 | (u32)(u / 2) << 16 | (u32)y[1] << 8 | (u32)(v / 2);
        }
    } else {
        free(out);
        out = NULL;
    }
    free(rgba);
    ffl_model_free(&model);
    return out;
}

static entry_t *find(const u8 *rec, int expression)
{
    for (int i = 0; i < ncache; i++)
        if (cache[i].expression == expression && !memcmp(cache[i].rec, rec, UFACES_REC)) return &cache[i];
    return NULL;
}

static const entry_t *face(const u8 *rec, int expression)
{
    entry_t *e = find(rec, expression);
    if (e) return e;
    if (!cache && !(cache = calloc(CACHE_MAX, sizeof(*cache)))) return NULL;
    if (ncache == CACHE_MAX) {                      /* full: the oldest goes */
        free(cache[0].yuy2);
        memmove(cache, cache + 1, (CACHE_MAX - 1) * sizeof(*cache));
        ncache--;
    }
    e = &cache[ncache++];
    memcpy(e->rec, rec, UFACES_REC);
    e->expression = expression;
    e->yuy2 = render(rec, expression);
    return e;
}

bool ufaces_prepare(const u8 *rec, int expression)
{
    if (!res || find(rec, expression)) return false;
    face(rec, expression);
    return true;
}

bool ufaces_draw(const u8 *rec, int expression, int x, int y)
{
    int fw, fh;
    u8 *fb = ui_framebuffer(&fw, &fh);
    ptr_hide();
    const entry_t *e = res ? face(rec, expression) : NULL;
    const u32 *src = e ? e->yuy2 : NULL;
    if (!fb) return false;
    x &= ~1;                                        /* YUY2: pixels go out in pairs */
    for (int dy = 0; dy < MIIFACE_HEIGHT; dy++) {
        int sy = y + dy;
        if (sy < 0 || sy >= fh) continue;
        u32 *row = (u32 *)(fb + sy * fw * 2) + x / 2;
        for (int i = 0; i < MIIFACE_WIDTH / 2; i++) {
            if (x + i * 2 < 0 || x + i * 2 + 1 >= fw) continue;
            row[i] = src ? src[dy * MIIFACE_WIDTH / 2 + i] : 0x10801080;
        }
    }
    return src != NULL;
}
