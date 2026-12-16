/*
 * Wii U Miis (Mii Maker's), head and shoulders, drawn on the CPU by MiiKit's FFL renderer (source/miikit/ffl) from
 * the console's own FFLResHigh.dat, read into memory and never copied anywhere, on the Mii Channel's bodies as the
 * vWii Miis are. They're drawn on core 2 and kept (facework.c), like the vWii faces.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ufaces.h"
#include "facework.h"
#include "miiface.h"
#include "miikit/ffl/miiffl.h"
#include "miikit/ffl/fflbust.h"
#include "ui.h"
#include "vfs.h"

#define FFL_RES_PATH "mlc:/sys/title/0005001b/10056000/content/FFLResHigh.dat"
#define MAX_RES (16u * 1024 * 1024)
#define TEX_RES 256                     /* the face texture: FFL's own size for a picture this big */

static ffl_res *res;
static u8 *res_data;                    /* the whole file (about 4 MB): reading it part by part off the MLC was slow */
static facework *work;

static u32 *render(const u8 *rec, int expression);

bool ufaces_open(char *err, size_t errsz)
{
    err[0] = '\0';
    if (res) return true;
    ui_splash("Loading the Wii U's Mii face library...");
    vfs_file f;
    if (!vfs_open_read(&f, FFL_RES_PATH)) {
        snprintf(err, errsz, "Couldn't open the Wii U's Mii face library (%s), so the Miis are shown without "
                 "pictures.", FFL_RES_PATH);
        return false;
    }
    u64 size = f.size;
    res_data = size && size <= MAX_RES ? malloc(size) : NULL;
    u64 got = 0;
    while (res_data && got < size) {
        s32 r = vfs_read(&f, res_data + got, size - got > 0x100000 ? 0x100000 : (u32)(size - got));
        if (r <= 0) break;
        got += r;
    }
    vfs_close(&f);
    int r = got != size ? FFL_E_IO : ffl_res_open_mem(&res, res_data, size);
    if (r != FFL_OK) {
        ufaces_close();
        snprintf(err, errsz, "Couldn't read the Wii U's Mii face library (%s), so the Miis are shown without "
                 "pictures.", ffl_strerror(r));
        return false;
    }
    miiface_bodies_open();                          /* without them, heads only */
    work = facework_new(UFACES_REC, render);
    return true;
}

facework *ufaces_work(void)
{
    return work;
}

void ufaces_close(void)
{
    facework_free(work);                            /* first: it may be drawing with the library */
    work = NULL;
    if (res) {
        ffl_res_close(res);
        miiface_bodies_close();
    }
    res = NULL;
    free(res_data);
    res_data = NULL;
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
    const mii_body *body = miiface_body(ci.sex);
    mii_pose pose = { 0 };
    int wait = body ? mii_body_anim(body, "bodyWait") : -1;   /* standing as in the Mii Channel, arms down */
    if (wait >= 0) pose.anim = 1 + wait;
    ffl_view view = { 0, 0, 0, 1, 0, 0 };
    int r = !out ? FFL_E_MEM : body ? ffl_render_bust(&model, body, &pose, 0, w, h, rgba)
                                    : ffl_render(&model, &view, w, h, rgba);
    if (r == FFL_OK) {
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
