/*
 * Mii faces on the Wii U (miiface.h): the vWii's Miis built by MiiKit (MII_NO_OGC, which still makes
 * the whole model) and drawn on the CPU (rfl/rflsoft.c) the way GodModeWii's GX draws them, head and
 * shoulders. The face models (RFL_Res.dat) come from the Wii Menu on the vWii NAND, and the bodies
 * from the Mii Channel's Character.szs there; sd:/mii/ (where HBC's "Save Mii faces" puts them) when
 * the NAND can't be read. Each picture is kept as YUY2, so drawing it again is a plain copy.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <malloc.h>

#include "miiface.h"
#include "miikit/miidraw.h"
#include "miikit/miisoft.h"
#include "ui.h"
#include "pointer.h"
#include "vfs.h"

#define CACHE_MAX    64
#define MASK_SIZE    256 /* the face texture: sharp at this size */
#define U8_MAGIC     0x55aa382du
#define MAX_TABLE    (256u * 1024)
#define MAX_PART     (8u * 1024 * 1024)
#define MENU_CONTENT "nand:/title/00000001/00000002/content"
#define SHARED       "nand:/shared1"
#define MII_CHANNEL  "nand:/title/00010002/484143" /* "HAC" and a region letter */

typedef struct {
    u8 rec[MII_SIZE];
    int expression;
    u32 *yuy2; /* a word per pixel pair; NULL: this Mii can't be drawn */
} entry_t;

static mii_res res;
static mii_body male, female;
static bool have_res, have_bodies;
static entry_t *cache;
static int ncache;

static const char *const EXPRESSIONS[MIIFACE_EXPRESSIONS] = {"Normal",    "Smile", "Angry",     "Sad",
                                                             "Surprised", "Blink", "Open mouth"};

const char *miiface_expression_name(int expression)
{
    return expression >= 0 && expression < MIIFACE_EXPRESSIONS ? EXPRESSIONS[expression] : "?";
}

bool miiface_dolphin_blank(void)
{
    return false;
}

/* ---- Reading the console's files --------------------------------------------------------- */

static u32 be32(const u8 *p)
{
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}
static u32 be16(const u8 *p)
{
    return (u32)p[0] << 8 | p[1];
}

static bool read_at(vfs_file *f, u64 off, void *buf, u32 len)
{
    if (!vfs_seek(f, off)) return false;
    u32 got = 0;
    while (got < len) {
        s32 r = vfs_read(f, (u8 *)buf + got, len - got);
        if (r <= 0) return false;
        got += r;
    }
    return true;
}

/* A whole file (up to max bytes), or NULL. */
static u8 *read_whole(const char *path, u32 max, u32 *len)
{
    vfs_file f;
    if (!vfs_open_read(&f, path)) return NULL;
    u8 *b = NULL;
    if (f.size && f.size <= max && (b = memalign(32, ((u32)f.size + 31) & ~31u)) && !read_at(&f, 0, b, (u32)f.size)) {
        free(b);
        b = NULL;
    }
    if (b) *len = (u32)f.size;
    vfs_close(&f);
    return b;
}

/* The file `name`, at any depth, among a U8 archive's nodes and names (from the root node on). */
static bool u8_find(const u8 *table, u32 table_len, const char *name, u32 *off, u32 *len)
{
    u32 name_len = strlen(name);
    if (table_len < 12) return false;
    u32 count = be32(table + 8);
    if (count < 2 || count > table_len / 12) return false;
    u32 names = count * 12;
    for (u32 i = 1; i < count; i++) {
        const u8 *n = table + i * 12;
        u32 at = names + (be32(n) & 0xffffff);
        if (!n[0] && at < table_len && table_len - at > name_len &&
            !strncasecmp((const char *)table + at, name, name_len + 1)) {
            *off = be32(n + 4);
            *len = be32(n + 8);
            return true;
        }
    }
    return false;
}

/* One file out of a U8 archive on a drive, reading only its header, its node table and that file. */
static u8 *u8_file(const char *path, const char *name, u32 *len)
{
    vfs_file f;
    u8 head[32], *table = NULL, *out = NULL;
    if (!vfs_open_read(&f, path)) return NULL;
    if (f.size < 32 || !read_at(&f, 0, head, sizeof(head)) || be32(head) != U8_MAGIC) goto done;
    u32 root = be32(head + 4), table_len = be32(head + 8), off, size;
    if (table_len < 12 || table_len > MAX_TABLE || (u64)root + table_len > f.size) goto done;
    if (!(table = malloc(table_len)) || !read_at(&f, root, table, table_len)) goto done;
    if (!u8_find(table, table_len, name, &off, &size) || !size || size > MAX_PART || (u64)off + size > f.size)
        goto done;
    if ((out = memalign(32, (size + 31) & ~31u)) && !read_at(&f, off, out, size)) {
        free(out);
        out = NULL;
    }
    if (out) *len = size;
done:
    free(table);
    vfs_close(&f);
    return out;
}

/* `name` from the first .app in a title's content folder that holds it. */
static u8 *content_file(const char *dir, const char *name, u32 *len)
{
    vfs_entry *e = NULL;
    int n = 0;
    u8 *out = NULL;
    if (!vfs_list(dir, &e, &n)) return NULL;
    for (int i = 0; i < n && !out; i++) {
        size_t l = strlen(e[i].name);
        if (e[i].is_dir || l < 4 || strcasecmp(e[i].name + l - 4, ".app")) continue;
        char path[VFS_PATH_MAX];
        if (vfs_join(path, sizeof(path), dir, e[i].name)) out = u8_file(path, name, len);
    }
    free(e);
    return out;
}

/* `name` from one of the Wii Menu's shared contents (RFL_Res.dat is in one): those live in /shared1 under the
 * name content.map gives their hash, as MiiKit's miinand.c finds them on the Wii. */
static u8 *menu_shared_file(const char *name, u32 *len)
{
    u32 tmd_len = 0, map_len = 0;
    u8 *tmd = read_whole(MENU_CONTENT "/title.tmd", 64 * 1024, &tmd_len);
    u8 *map = read_whole(SHARED "/content.map", 64 * 1024, &map_len), *out = NULL;
    /* an RSA-2048 signed TMD: the content count at 0x1DE, then 36-byte records from 0x1E4 */
    if (tmd && map && tmd_len >= 0x1E4 && be32(tmd) == 0x10001) {
        u32 n = be16(tmd + 0x1DE);
        for (u32 i = 0; i < n && !out && 0x1E4 + (i + 1) * 36 <= tmd_len; i++) {
            const u8 *c = tmd + 0x1E4 + i * 36;
            if (!(be16(c + 6) & 0x8000)) continue;
            for (u32 e = 0; e + 28 <= map_len && !out; e += 28) {
                if (memcmp(map + e + 8, c + 16, 20)) continue;
                char path[64];
                snprintf(path, sizeof(path), SHARED "/%.8s.app", (const char *)map + e);
                out = u8_file(path, name, len);
            }
        }
    }
    free(tmd);
    free(map);
    return out;
}

/* Yaz0 (an SZS file), decoded into a new buffer, or NULL. */
static u8 *yaz0_decode(const u8 *in, u32 in_len, u32 *out_len)
{
    if (in_len < 16 || memcmp(in, "Yaz0", 4)) return NULL;
    u32 n = be32(in + 4), i = 16, o = 0;
    u8 *out;
    if (!n || n > MAX_PART || !(out = memalign(32, (n + 31) & ~31u))) return NULL;
    while (o < n) {
        if (i >= in_len) goto bad;
        u8 code = in[i++];
        for (int b = 7; b >= 0 && o < n; b--) {
            if (code >> b & 1) {
                if (i >= in_len) goto bad;
                out[o++] = in[i++];
                continue;
            }
            if (i + 2 > in_len) goto bad;
            u32 dist = ((in[i] & 0x0f) << 8 | in[i + 1]) + 1, count = in[i] >> 4;
            i += 2;
            if (count)
                count += 2;
            else if (i < in_len)
                count = in[i++] + 0x12;
            else
                goto bad;
            if (dist > o || count > n - o) goto bad;
            for (; count; count--, o++)
                out[o] = out[o - dist];
        }
    }
    *out_len = n;
    return out;
bad:
    free(out);
    return NULL;
}

/* A body out of the decoded Character.szs, taken over by MiiKit on success. */
static bool attach_body(mii_body *body, const u8 *arc, u32 arc_len, const char *name)
{
    u32 root = be32(arc + 4), off, len;
    if (root >= arc_len || !u8_find(arc + root, arc_len - root, name, &off, &len) || off > arc_len ||
        len > arc_len - off)
        return false;
    u8 *copy = memalign(32, (len + 31) & ~31u);
    if (!copy) return false;
    memcpy(copy, arc + off, len);
    if (mii_body_attach(body, copy, len) < 0) {
        free(copy);
        return false;
    }
    return true;
}

/* The Mii Channel's bodies from the vWii NAND (any region). */
static bool bodies_from_nand(void)
{
    static const char regions[] = "AEJPK";
    u8 *arc = NULL;
    u32 len = 0;
    for (int k = 0; regions[k] && !arc; k++) {
        char dir[64];
        snprintf(dir, sizeof(dir), MII_CHANNEL "%02x/content", (unsigned)(u8)regions[k]);
        u32 szs_len = 0;
        u8 *szs = content_file(dir, "Character.szs", &szs_len);
        if (szs) {
            arc = yaz0_decode(szs, szs_len, &len);
            free(szs);
        }
    }
    if (!arc) return false;
    bool ok = len >= 0x20 && be32(arc) == U8_MAGIC && attach_body(&male, arc, len, "maleBody.brres");
    if (ok && !attach_body(&female, arc, len, "femaleBody.brres")) {
        mii_body_free(&male);
        ok = false;
    }
    free(arc);
    return ok;
}

static bool body_from_sd(mii_body *body, const char *path)
{
    u32 len = 0;
    u8 *b = read_whole(path, MAX_PART, &len);
    if (!b) return false;
    if (mii_body_attach(body, b, len) < 0) {
        free(b);
        return false;
    }
    return true;
}

/* RFL_Res.dat into res: the Wii Menu's own copy, else sd:/mii/. 0 or MII_E_*. */
static int load_res(const char *where)
{
    u32 len = 0;
    u8 *b;
    if (!strcmp(where, "nand")) {
        b = menu_shared_file("RFL_Res.dat", &len);
        if (!b) b = content_file(MENU_CONTENT, "RFL_Res.dat", &len);
    } else {
        b = read_whole(MII_RES_PATH, MAX_PART, &len);
    }
    if (!b) return MII_E_NO_FILE;
    int r = mii_res_attach(&res, b, len);
    if (r < 0)
        free(b);
    else
        res.owned = b;
    return r;
}

bool miiface_open(char *err, size_t errsz)
{
    err[0] = '\0';
    if (have_res) return true;
    ui_splash("Loading the Mii face models...");
    memset(&res, 0, sizeof(res));
    int nand = load_res("nand");
    int sd = nand < 0 ? load_res("sd") : MII_OK;
    have_res = sd == MII_OK;
    /* without the Mii Channel's bodies, MiiKit builds a plainer one of its own */
    if (have_res) {
        have_bodies = bodies_from_nand();
        if (!have_bodies && body_from_sd(&male, MII_BODY_MALE_PATH)) {
            have_bodies = body_from_sd(&female, MII_BODY_FEMALE_PATH);
            if (!have_bodies) mii_body_free(&male);
        }
    }
    if (!have_res)
        snprintf(err, errsz,
                 "Couldn't read the Mii face models (RFL_Res.dat) from the vWii's Wii Menu "
                 "(error %d) or from " MII_RES_PATH " (error %d), so the Miis are shown without pictures.",
                 nand, sd);
    return have_res;
}

void miiface_close(void)
{
    for (int i = 0; i < ncache; i++)
        free(cache[i].yuy2);
    free(cache);
    cache = NULL;
    ncache = 0;
    if (have_res) mii_res_free(&res);
    if (have_bodies) {
        mii_body_free(&male);
        mii_body_free(&female);
    }
    have_res = have_bodies = false;
}

/* ---- Drawing ----------------------------------------------------------------------------- */

static void yuv(int r, int g, int b, int *y, int *u, int *v)
{
    *y = 16 + ((66 * r + 129 * g + 25 * b + 128) >> 8);
    *u = 128 + ((-38 * r - 74 * g + 112 * b + 128) >> 8);
    *v = 128 + ((112 * r - 94 * g - 18 * b + 128) >> 8);
}

static u32 *rgb_to_yuy2(const u8 *rgb)
{
    const int w = MIIFACE_WIDTH, h = MIIFACE_HEIGHT;
    u32 *out = malloc(w * h * 2);
    if (!out) return NULL;
    for (int i = 0; i < w * h; i += 2) {
        int y0, u0, v0, y1, u1, v1;
        yuv(rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2], &y0, &u0, &v0);
        yuv(rgb[i * 3 + 3], rgb[i * 3 + 4], rgb[i * 3 + 5], &y1, &u1, &v1);
        out[i / 2] = (u32)y0 << 24 | (u32)((u0 + u1) / 2) << 16 | (u32)y1 << 8 | (u32)((v0 + v1) / 2);
    }
    return out;
}

/* The Mii drawn on the CPU, or NULL. */
static u32 *render(const u8 *rec, int expression)
{
    mii m;
    mii_model model;
    mii_pose pose = {0};
    mii_unpack(rec, &m);
    mii_model_opts o = {MASK_SIZE, MII_EXPR_BIT(expression), NULL, 0, 0};
    if (mii_model_build(&res, &m, &o, &model) != MII_OK) return NULL;
    if (have_bodies) {
        const mii_body *body = m.sex == MII_FEMALE ? &female : &male;
        int wait = mii_body_anim(body, "bodyWait"); /* standing as in the Mii Channel, arms down */
        if (mii_model_set_body(&model, body) == MII_OK && wait >= 0) pose.anim = 1 + wait;
    }
    pose.expression = expression;
    u32 *yuy2 = NULL;
    u8 *rgb = malloc(MIIFACE_WIDTH * MIIFACE_HEIGHT * 3);
    if (rgb && mii_soft_bust(&model, &pose, MIIFACE_WIDTH, MIIFACE_HEIGHT, rgb) == MII_OK) yuy2 = rgb_to_yuy2(rgb);
    free(rgb);
    mii_model_free(&model);
    return yuy2;
}

static const entry_t *face(const u8 *rec, int expression)
{
    for (int i = 0; i < ncache; i++)
        if (cache[i].expression == expression && !memcmp(cache[i].rec, rec, MII_SIZE)) return &cache[i];
    if (!cache && !(cache = calloc(CACHE_MAX, sizeof(*cache)))) return NULL;
    if (ncache == CACHE_MAX) { /* full: the oldest goes */
        free(cache[0].yuy2);
        memmove(cache, cache + 1, (CACHE_MAX - 1) * sizeof(*cache));
        ncache--;
    }
    entry_t *e = &cache[ncache++];
    memcpy(e->rec, rec, MII_SIZE);
    e->expression = expression;
    e->yuy2 = render(rec, expression);
    return e;
}

bool miiface_prepare(const u8 *rec, int expression)
{
    if (!have_res) return false;
    for (int i = 0; i < ncache; i++)
        if (cache[i].expression == expression && !memcmp(cache[i].rec, rec, MII_SIZE)) return false;
    face(rec, expression);
    return true;
}

bool miiface_draw(const u8 *rec, int expression, int x, int y)
{
    int fw, fh;
    u8 *fb = ui_framebuffer(&fw, &fh);
    ptr_hide();
    const entry_t *e = have_res ? face(rec, expression) : NULL;
    const u32 *src = e ? e->yuy2 : NULL;
    if (!fb) return false;
    x &= ~1; /* YUY2: pixels go out in pairs */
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
    return src != NULL;
}
