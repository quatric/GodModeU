/* Installing Wii U titles: WUP folders through the system's MCP installer (as WUP Installer GX2 does),
 * and WUD / WUX disc images turned into WUP folders first (FIX94's wud2app, MIT). See wiiu_install.h. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <malloc.h>
#include <ctype.h>
#include <stdarg.h>

#include <coreinit/mcp.h>
#include <coreinit/ios.h>
#include <coreinit/thread.h>
#include <coreinit/energysaver.h>
#include <coreinit/time.h>
#include <mocha/mocha.h>
#include <mocha/otp.h>

#include "wiiu_install.h"
#include "vfs.h"
#include "ui.h"
#include "input.h"
#include "ops.h"
#include "aes.h"
#include "sha1.h"
#include "archive.h"
#include "arcfs.h"

#define APP_DIR GMW_DIR

static u64 le64(const u8 *p)
{
    return (u64)le32(p + 4) << 32 | le32(p);
}

static void msg(int color, const char *title, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void msg(int color, const char *title, const char *fmt, ...)
{
    char t[768];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof(t), fmt, ap);
    va_end(ap);
    ui_message(title, color, t);
}

static bool confirmf(const char *title, int color, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static bool confirmf(const char *title, int color, const char *fmt, ...)
{
    char t[768];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof(t), fmt, ap);
    va_end(ap);
    return ui_confirm(title, color, t);
}

/* ================================================================ WUP folders */

bool wup_is_folder(const char *path)
{
    char p[VFS_PATH_MAX];
    if (vfs_is_archive(path)) return false;
    if (!vfs_join(p, sizeof(p), path, "title.tmd") || !vfs_exists(p)) return false;
    return vfs_join(p, sizeof(p), path, "title.tik") && vfs_exists(p);
}

#define MCP_COMMAND_INSTALL_ASYNC 0x81
#define MCP_PATH_MAX              0x27F

static volatile int g_inst_done;
static volatile u32 g_inst_err;

static void install_cb(IOSError err, void *ctx)
{
    (void)ctx;
    g_inst_err = (u32)err;
    g_inst_done = 1;
}

static const char *install_error_text(u32 e, bool usb)
{
    if (e == 0xFFFCFFE9 && usb) return "The USB drive couldn't be reached (is a Wii U formatted drive attached?).";
    if (e == 0xFFFBF446 || e == 0xFFFBF43F) return "title.tik is missing or bad.";
    if (e == 0xFFFBF441) return "The DLC title.tik belongs to another console.";
    if (e == 0xFFFCFFE4) return "Not enough space on the target drive.";
    if (e == 0xFFFFF825)
        return "The SD card couldn't be read. Format it as FAT32 with 32 KB clusters, or try another card.";
    if ((e & 0xFFFF0000) == 0xFFFB0000)
        return "Check that the WUP files are correct and complete. Titles not signed by Nintendo (DLC, "
               "eShop dumps, homebrew) need signature patches.";
    return "The system's installer refused the title.";
}

/* Installs one WUP folder on the SD card. Shows its own errors; true when it worked. */
static bool install_one(const char *path, bool usb)
{
    const char *name = vfs_basename(path);
    if (vfs_dev_of(path) != DEV_SD || vfs_is_archive(path)) {
        msg(C_RED, "INSTALL",
            "%s\n\nThe system installer only reads WUP folders from the SD card. Copy the "
            "folder there (sd:/install/ for example) and install it from there.",
            name);
        return false;
    }
    if (!g_devs[DEV_SD].fat) {
        msg(C_RED, "INSTALL", "%s\n\nThe system installer can only read a FAT32 SD card, and this one is %s.", name,
            g_devs[DEV_SD].note);
        return false;
    }
    /* "sd:/install/x" -> "/vol/app_sd/install/x": how MCP sees the SD card */
    const char *rel = strchr(path, '/');
    while (rel && *rel == '/')
        rel++;
    char mpath[MCP_PATH_MAX];
    snprintf(mpath, sizeof(mpath), "/vol/app_sd/%s", rel ? rel : "");
    size_t ml = strlen(mpath);
    while (ml > 1 && mpath[ml - 1] == '/')
        mpath[--ml] = 0;

    int h = MCP_Open();
    if (h < 0) {
        msg(C_RED, "INSTALL", "%s\n\nCouldn't open the system's installer (MCP).", name);
        return false;
    }
    u32 *info = memalign(0x40, 0x40);
    char *ipath = memalign(0x40, MCP_PATH_MAX + 1);
    IOSVec *vec = memalign(0x40, 0x40);
    bool ok = false;
    uint32_t apd = 0;
    IMIsAPDEnabled(&apd); /* like WUP Installer GX2: no auto power down in the middle of an install */
    if (apd) IMDisableAPD();
    if (!info || !ipath || !vec) {
        msg(C_RED, "INSTALL", "Out of memory.");
        goto out;
    }
    memset(info, 0, 0x40);
    if (MCP_InstallGetInfo(h, mpath, (MCPInstallInfo *)info) != 0) {
        msg(C_RED, "INSTALL",
            "%s\n\nThe installer couldn't read this title. Check that every WUP file (title.tmd, "
            "title.tik, title.cert, the .app and .h3 files) is in the folder.",
            name);
        goto out;
    }
    u32 hi = info[0], lo = info[1];
    if (hi != 0x00050000 && hi != 0x0005000E && hi != 0x0005000C && hi != 0x00050002) {
        msg(C_RED, "INSTALL",
            "%s\n\nTitle %08X-%08X is not a game, update, DLC or demo. GodModeU doesn't "
            "install system titles.",
            name, (unsigned)hi, (unsigned)lo);
        goto out;
    }
    MCPInstallTarget tgt = usb ? MCP_INSTALL_TARGET_USB : MCP_INSTALL_TARGET_MLC;
    if (MCP_InstallSetTargetDevice(h, tgt) != 0 || MCP_InstallSetTargetUsb(h, (int)tgt) != 0) {
        msg(C_RED, "INSTALL", "%s\n\nCouldn't select the %s as the target.", name,
            usb ? "USB drive (is a Wii U formatted drive attached?)" : "internal storage");
        goto out;
    }

    memset(ipath, 0, MCP_PATH_MAX + 1);
    snprintf(ipath, MCP_PATH_MAX, "%s", mpath);
    memset(vec, 0, 0x40);
    vec->vaddr = ipath;
    vec->len = MCP_PATH_MAX;
    info[2] = MCP_COMMAND_INSTALL_ASYNC;
    info[3] = (u32)vec;
    info[4] = 1;
    info[5] = 0;
    g_inst_done = 0;
    g_inst_err = 0;
    if (IOS_IoctlvAsync(h, MCP_COMMAND_INSTALL_ASYNC, 1, 0, vec, install_cb, info) != 0) {
        msg(C_RED, "INSTALL", "%s\n\nThe installer didn't start.", name);
        goto out;
    }

    char label[96];
    snprintf(label, sizeof(label), "Installing %.40s to %s", name, usb ? "USB" : "internal storage");
    ui_busy_begin(label);
    u32 *prog = memalign(0x40, 0x40);
    while (!g_inst_done) {
        if (prog) {
            memset(prog, 0, 0x40);
            MCP_InstallGetProgress(h, (MCPInstallProgress *)prog);
            if (prog[0] == 1) {
                u64 total = (u64)prog[3] << 32 | prog[4];
                u64 done = (u64)prog[5] << 32 | prog[6];
                ui_busy_progress(done, total);
            } else {
                ui_busy_tick();
            }
        }
        OSSleepTicks(OSMillisecondsToTicks(50));
    }
    free(prog);
    ui_busy_end();
    if (g_inst_err) {
        msg(C_RED, "INSTALL FAILED", "%s\n\nError %08X: %s", name, (unsigned)g_inst_err,
            install_error_text(g_inst_err, usb));
        goto out;
    }
    ok = true;
out:
    if (apd) IMEnableAPD();
    free(info);
    free(ipath);
    free(vec);
    MCP_Close(h);
    return ok;
}

/* -1: cancelled, 0: internal, 1: USB */
static int pick_target(const char *what)
{
    const char *items[] = {"Internal storage (MLC)", "USB drive (Wii U formatted)"};
    char title[96];
    snprintf(title, sizeof(title), "INSTALL %.60s TO", what);
    int r = ui_menu(title, items, NULL, 2, 0);
    return r < 0 ? -1 : r;
}

void wup_install_paths(char **paths, int n)
{
    if (n <= 0) return;
    char what[64];
    if (n == 1)
        snprintf(what, sizeof(what), "%s", vfs_basename(paths[0]));
    else
        snprintf(what, sizeof(what), "%d TITLES", n);
    int t = pick_target(what);
    if (t < 0) return;
    int good = 0;
    for (int i = 0; i < n; i++) {
        if (!install_one(paths[i], t == 1)) break; /* WUP Installer GX2 stops at the first failure */
        good++;
    }
    input_flush();
    if (good == n && n == 1)
        msg(C_GREEN, "INSTALL", "%s installed. It shows up on the Wii U Menu.", vfs_basename(paths[0]));
    else if (good == n)
        msg(C_GREEN, "INSTALL", "All %d titles installed. They show up on the Wii U Menu.", n);
    else if (n > 1)
        msg(C_YELLOW, "INSTALL", "%d of %d titles installed.", good, n);
}

/* ================================================================ disc images */

bool wud_is_name(const char *name)
{
    size_t l = strlen(name);
    return l > 4 && (!strcasecmp(name + l - 4, ".wud") || !strcasecmp(name + l - 4, ".wux"));
}

#define PART_SIZE 0x80000000ULL

enum { IMG_PLAIN, IMG_WUX, IMG_PARTS };

typedef struct {
    int kind;
    char dir[VFS_PATH_MAX];
    vfs_file f;
    const src_t *s; /* set when the image is read through an archive source (a mounted image) */
    bool open;
    int part; /* the part open (IMG_PARTS) */
    int nparts;
    u64 size;
    u32 ssz; /* WUX sector size */
    u32 *idx;
    u32 nidx;
    u64 dstart;
} wimg_t;

static bool parts_open(wimg_t *im, int p)
{
    if (im->open && im->part == p) return true;
    if (im->open) vfs_close(&im->f);
    im->open = false;
    char n[32], path[VFS_PATH_MAX];
    snprintf(n, sizeof(n), "game_part%d.wud", p + 1);
    if (!vfs_join(path, sizeof(path), im->dir, n) || !vfs_open_read(&im->f, path)) return false;
    vfs_unbuffered(&im->f);
    im->open = true;
    im->part = p;
    return true;
}

static bool raw_read(vfs_file *f, u64 off, void *buf, u32 len)
{
    return vfs_seek(f, off) && vfs_read(f, buf, len) == (s32)len;
}

static bool im_raw(wimg_t *im, u64 off, void *buf, u32 len)
{
    return im->s ? src_read_full(im->s, off, buf, len) : raw_read(&im->f, off, buf, len);
}

static bool img_read(wimg_t *im, u64 off, void *buf, u32 len)
{
    u8 *o = buf;
    if (im->kind == IMG_PLAIN) return im_raw(im, off, buf, len);
    while (len) {
        u32 n;
        if (im->kind == IMG_PARTS) {
            int p = (int)(off / PART_SIZE);
            u64 within = off % PART_SIZE;
            n = (u32)((PART_SIZE - within) < len ? (PART_SIZE - within) : len);
            if (!parts_open(im, p) || !im_raw(im, within, o, n)) return false;
        } else {
            u64 s = off / im->ssz;
            u32 within = (u32)(off % im->ssz);
            if (s >= im->nidx) return false;
            /* runs of sectors stored one after the other are read at once */
            u64 run = im->ssz - within;
            u64 next = s + 1;
            while (run < len && next < im->nidx && im->idx[next] == im->idx[next - 1] + 1) {
                run += im->ssz;
                next++;
            }
            n = run < len ? (u32)run : len;
            u64 real = im->dstart + (u64)im->idx[s] * im->ssz + within;
            if (!im_raw(im, real, o, n)) return false;
        }
        o += n;
        off += n;
        len -= n;
    }
    return true;
}

static void img_close(wimg_t *im)
{
    if (im->open) vfs_close(&im->f);
    im->open = false;
    free(im->idx);
    im->idx = NULL;
}

static bool is_part_name(const char *name, int *num)
{
    int k;
    char tail[8];
    if (sscanf(name, "game_part%d.%4s", &k, tail) != 2 || strcasecmp(tail, "wud")) return false;
    *num = k;
    return true;
}

static bool img_detect(wimg_t *im, char *err, size_t errn);

static bool img_open(wimg_t *im, const char *path, char *err, size_t errn)
{
    memset(im, 0, sizeof(*im));
    vfs_parent(path, im->dir, sizeof(im->dir));
    const char *base = vfs_basename(path);
    int pn;
    if (is_part_name(base, &pn)) {
        im->kind = IMG_PARTS;
        char p[VFS_PATH_MAX], nm[32];
        for (int i = 0; i < 64; i++) {
            u64 sz;
            bool d;
            snprintf(nm, sizeof(nm), "game_part%d.wud", i + 1);
            if (!vfs_join(p, sizeof(p), im->dir, nm) || !vfs_stat(p, &d, &sz)) break;
            im->nparts = i + 1;
            im->size = (u64)i * PART_SIZE + sz;
        }
        if (!im->nparts) {
            snprintf(err, errn, "game_part1.wud is missing.");
            return false;
        }
        if (!parts_open(im, 0)) {
            snprintf(err, errn, "Couldn't open game_part1.wud.");
            return false;
        }
        return true;
    }
    if (!vfs_open_read(&im->f, path)) {
        snprintf(err, errn, "Couldn't open the file.");
        return false;
    }
    vfs_unbuffered(&im->f);
    im->open = true;
    return img_detect(im, err, errn);
}

/* WUX or plain, by the header. */
static bool img_detect(wimg_t *im, char *err, size_t errn)
{
    u8 h[0x20];
    if (!im_raw(im, 0, h, sizeof(h))) {
        snprintf(err, errn, "Couldn't read the file.");
        img_close(im);
        return false;
    }
    if (le32(h) == 0x30585557 && le32(h + 4) == 0x1099D02E) {
        im->kind = IMG_WUX;
        im->ssz = le32(h + 8);
        im->size = le64(h + 0x10);
        if (im->ssz < 0x100 || im->ssz > 0x10000000 || (im->ssz & (im->ssz - 1)) || !im->size) {
            snprintf(err, errn, "Damaged WUX header.");
            img_close(im);
            return false;
        }
        if (im->size > UINT64_MAX - (im->ssz - 1)) {
            snprintf(err, errn, "Damaged WUX header.");
            img_close(im);
            return false;
        }
        u64 nidx64 = (im->size + im->ssz - 1) / im->ssz;
        if (nidx64 == 0 || nidx64 > (u64)(SIZE_MAX / 4) || nidx64 > 0x04000000ULL) {
            snprintf(err, errn, "Damaged WUX header.");
            img_close(im);
            return false;
        }
        im->nidx = (u32)nidx64;
        im->idx = malloc((size_t)im->nidx * 4);
        if (!im->idx || !im_raw(im, 0x20, im->idx, (size_t)im->nidx * 4)) {
            snprintf(err, errn, "Couldn't read the WUX sector table.");
            img_close(im);
            return false;
        }
        for (u32 i = 0; i < im->nidx; i++)
            im->idx[i] = le32((u8 *)&im->idx[i]);
        im->dstart = (0x20 + (u64)im->nidx * 4 + im->ssz - 1) / im->ssz * im->ssz;
    } else {
        im->kind = IMG_PLAIN;
        im->size = im->s ? im->s->size : im->f.size;
    }
    return true;
}

/* ---------------------------------------------------------------- keys */

static int hexv(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c = tolower(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* A key file: 16 raw bytes, or 32 hex digits (spaces and line ends ignored). */
static bool read_key(const char *path, u8 key[16])
{
    vfs_file f;
    if (!vfs_open_read(&f, path)) return false;
    u8 buf[128];
    s32 n = f.size <= sizeof(buf) ? vfs_read(&f, buf, (u32)f.size) : -1;
    vfs_close(&f);
    if (n == 16) {
        memcpy(key, buf, 16);
        return true;
    }
    if (n <= 0) return false;
    int d = 0;
    u8 k[16];
    for (s32 i = 0; i < n; i++) {
        int v = hexv(buf[i]);
        if (v < 0) {
            if (isspace(buf[i]) || buf[i] == '-') continue;
            return false;
        }
        if (d >= 32) return false;
        if (d & 1)
            k[d / 2] |= v;
        else
            k[d / 2] = (u8)(v << 4);
        d++;
    }
    if (d != 32) return false;
    memcpy(key, k, 16);
    return true;
}

/* The Wii U common key sits at 0xE0 in a nanddumper / Mocha otp.bin (0x400 bytes). */
static bool read_otp_key(const char *path, u8 key[16])
{
    vfs_file f;
    if (!vfs_open_read(&f, path)) return false;
    bool ok = f.size == 0x400 && raw_read(&f, 0xE0, key, 16);
    vfs_close(&f);
    return ok;
}

/* The console's own Wii U common key, from its OTP (Aroma with Mocha), so no key file is needed on the card. */
static bool console_common_key(u8 key[16])
{
    static WiiUConsoleOTP otp;
    static const u8 zero[16];
    bool ok = Mocha_ReadOTP(&otp) == MOCHA_RESULT_SUCCESS;
    if (ok) memcpy(key, otp.wiiUBank.wiiUCommonKey, 16);
    memset(&otp, 0, sizeof(otp));
    return ok && memcmp(key, zero, 16);
}

/* Every common key we can find, in order; the caller tries each against the title. */
static int common_keys(const char *imgdir, u8 keys[][16], char where[][VFS_PATH_MAX], int max)
{
    const char *dirs[] = {imgdir, APP_DIR, "sd:"};
    int n = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int d = 0; d < 3 && n < max; d++) {
            char p[VFS_PATH_MAX];
            if (!dirs[d][0] || !vfs_join(p, sizeof(p), dirs[d], pass ? "otp.bin" : "common.key")) continue;
            if (pass ? read_otp_key(p, keys[n]) : read_key(p, keys[n])) {
                snprintf(where[n], VFS_PATH_MAX, "%s", p);
                n++;
            }
        }
    if (n < max && console_common_key(keys[n])) {
        snprintf(where[n], VFS_PATH_MAX, "the console's OTP");
        n++;
    }
    return n;
}

/* The disc key: game.key next to the image (wudump), or "<image name>.key". */
static bool disc_key(const char *path, const char *dir, u8 key[16])
{
    char p[VFS_PATH_MAX], stem[VFS_NAME_MAX];
    snprintf(stem, sizeof(stem), "%s", vfs_basename(path));
    char *dot = strrchr(stem, '.');
    if (dot) *dot = 0;
    if (vfs_join(p, sizeof(p), dir, "game.key") && read_key(p, key)) return true;
    strncat(stem, ".key", sizeof(stem) - strlen(stem) - 1);
    if (vfs_join(p, sizeof(p), dir, stem) && read_key(p, key)) return true;
    return vfs_join(p, sizeof(p), APP_DIR, stem) && read_key(p, key);
}

/* No key file: the key typed in (32 hex digits, as wudump writes game.key), saved as "<image name>.key" next to the
 * image, or in the app's folder when that one can't be written. */
static bool ask_key(const char *path, const char *dir)
{
    char text[64] = "";
    if (!ui_text_edit("DISC KEY (32 hex digits, from the disc's game.key)", text, 48)) return false;
    u8 k[16];
    int d = 0;
    for (const char *c = text; *c; c++) {
        int v = hexv((unsigned char)*c);
        if (v < 0) {
            if (isspace((unsigned char)*c) || *c == '-') continue;
            d = -1;
            break;
        }
        if (d >= 32) {
            d = -1;
            break;
        }
        if (d & 1)
            k[d / 2] |= v;
        else
            k[d / 2] = (u8)(v << 4);
        d++;
    }
    if (d != 32) {
        ui_message("DISC KEY", C_YELLOW, "A disc key is 32 hex digits (16 bytes).");
        return false;
    }
    char stem[VFS_NAME_MAX], p[VFS_PATH_MAX];
    snprintf(stem, sizeof(stem), "%s", vfs_basename(path));
    char *dot = strrchr(stem, '.');
    if (dot) *dot = 0;
    strncat(stem, ".key", sizeof(stem) - strlen(stem) - 1);
    const char *where[2] = {dir, APP_DIR};
    for (int i = 0; i < 2; i++) {
        vfs_file f;
        if (!vfs_join(p, sizeof(p), where[i], stem) || vfs_is_readonly(p) || !vfs_open_write(&f, p)) continue;
        bool ok = vfs_write(&f, k, 16) == 16;
        if (vfs_close_checked(&f) && ok) return true;
    }
    ui_message("DISC KEY", C_RED, "Couldn't save the key next to the image or in the app's folder.");
    return false;
}

/* ---------------------------------------------------------------- the disc's layout */

#define TMD_CONTENTS 0xB04
#define TMD_ENTRY    0x30

typedef struct {
    char volname[11];
    u8 *tbl; /* decrypted partition table, 0x8000 */
    int nparts;
    u8 *cert, *tik, *tmd;
    u32 certlen, tiklen, tmdlen;
    u64 tid;
    u16 ncontents;
    u64 gm_off;     /* GM partition */
    u8 hdr[0x8000]; /* its header (h3 hashes) */
    u8 tkey[16];    /* decrypted title key */
    u8 *fst;        /* content 0, decrypted */
    u64 fstsize;
    u64 total; /* everything the WUP folder will hold */
    u64 biggest;
} disc_t;

static void disc_free(disc_t *d)
{
    free(d->tbl);
    free(d->cert);
    free(d->tik);
    free(d->tmd);
    free(d->fst);
}

#define ALIGN16(x) (((x) + 15) & ~(u64)15)

static const u8 *tmd_content(const disc_t *d, int i)
{
    return d->tmd + TMD_CONTENTS + i * TMD_ENTRY;
}

static bool read_dec(wimg_t *im, u64 off, u32 len, const u8 key[16], const u8 iv[16], u8 **out)
{
    u8 *b = memalign(0x40, (size_t)ALIGN16(len));
    if (!b) return false;
    if (!img_read(im, off, b, (u32)ALIGN16(len))) {
        free(b);
        return false;
    }
    aes128_t a;
    aes128_init_dec(&a, key);
    aes128_cbc_decrypt(&a, iv, b, b, (size_t)ALIGN16(len));
    *out = b;
    return true;
}

static int find_part(const disc_t *d, const char *name, size_t n)
{
    for (int i = 0; i < d->nparts; i++)
        if (!strncasecmp((const char *)d->tbl + 0x800 + i * 0x80, name, n)) return i;
    return -1;
}

static u64 part_offset(const disc_t *d, int i)
{
    return (u64)be32(d->tbl + 0x800 + i * 0x80 + 0x20) * 0x8000;
}

static const u8 *drive_dkey; /* the disc in the drive: its key, from the drive itself */

/* Reads the disc's tables, the SI partition's ticket / TMD / certificates and the GM partition's FST. */
static bool disc_open(wimg_t *im, const char *path, disc_t *d, char *err, size_t errn)
{
    memset(d, 0, sizeof(*d));
    u8 dkey[16], zero[16] = {0};
    if (drive_dkey) {
        memcpy(dkey, drive_dkey, 16);
    } else if (!disc_key(path, im->dir, dkey)) {
        snprintf(err, errn,
                 "The disc key wasn't found. Put the game.key from wudump next to the image (or name "
                 "it like the image, with .key).");
        return false;
    }
    if (!img_read(im, 0, d->volname, 10)) {
        snprintf(err, errn, "Couldn't read the image.");
        return false;
    }
    for (int i = 0; i < 10; i++)
        if (!isalnum((unsigned char)d->volname[i]) && d->volname[i] != '-') d->volname[i] = '_';
    if (!read_dec(im, 0x18000, 0x8000, dkey, zero, &d->tbl)) {
        snprintf(err, errn, "Couldn't read the partition table.");
        return false;
    }
    u8 hash[20];
    sha1_t sc;
    sha1_init(&sc);
    sha1_update(&sc, d->tbl + 0x800, 0x7800);
    sha1_final(&sc, hash);
    if (be32(d->tbl) != 0xCCA6E67B || memcmp(hash, d->tbl + 8, 20)) {
        snprintf(err, errn,
                 "The partition table didn't decrypt: the disc key doesn't belong to this image, or it "
                 "isn't a Wii U disc.");
        return false;
    }
    d->nparts = (int)be32(d->tbl + 0x1C);
    if (d->nparts < 0 || d->nparts > 0xF0) d->nparts = 0xF0;

    int si = find_part(d, "SI", 3);
    if (si < 0) {
        snprintf(err, errn, "The disc has no SI partition.");
        return false;
    }
    u64 off = part_offset(d, si) + 0x8000;
    u8 *fst = NULL;
    if (!read_dec(im, off, 0x8000, dkey, zero, &fst)) {
        snprintf(err, errn, "Couldn't read the SI partition.");
        return false;
    }
    u64 ecount = (u64)be32(fst + 8) << 5;
    if (0x20 + ecount + 16 > 0x8000) goto bad_si;
    u64 entries = (u64)be32(fst + 0x20 + ecount + 8);
    if (entries > (0x8000 - 0x20 - ecount) >> 4) goto bad_si;
    u64 nameoff = 0x20 + ecount + (entries << 4);
    if (nameoff >= 0x8000) goto bad_si;
    off += 0x8000;
    for (u64 e = 1; e < entries && !(d->cert && d->tik && d->tmd); e++) {
        const u8 *fe = fst + 0x20 + ecount + e * 16;
        u64 noff = be32(fe) & 0xFFFFFF;
        if (nameoff + noff >= 0x8000) continue;
        size_t max_name = (size_t)(0x8000 - (nameoff + noff));
        const char *raw_name = (const char *)fst + nameoff + noff;
        if (!memchr(raw_name, 0, max_name)) continue;
        const char *name = raw_name;
        if (strncasecmp(name, "title.", 6)) continue;
        u32 len = be32(fe + 8);
        u64 coff = (u64)be32(fe + 4) << 5;
        if (!len || len > 0x100000) continue;
        u8 iv[16] = {0};
        u64 civ = coff >> 16;
        for (int k = 0; k < 8; k++)
            iv[8 + k] = (u8)(civ >> (56 - 8 * k));
        u8 *b;
        if (!read_dec(im, off + coff, len, dkey, iv, &b)) continue;
        if (!strcasecmp(name, "title.cert") && !d->cert) {
            d->cert = b;
            d->certlen = len;
        } else if (!strcasecmp(name, "title.tik") && !d->tik && len >= 0x1E4 && be32(b + 0x1DC) == 0x00050000) {
            d->tik = b;
            d->tiklen = len;
        } else if (!strcasecmp(name, "title.tmd") && !d->tmd && len >= TMD_CONTENTS && be32(b + 0x18C) == 0x00050000) {
            d->tmd = b;
            d->tmdlen = len;
        } else {
            free(b);
        }
    }
    free(fst);
    fst = NULL;
    if (!d->tik || !d->tmd) {
        snprintf(err, errn, "The game's ticket or TMD wasn't found on the disc.");
        return false;
    }
    d->tid = be64(d->tmd + 0x18C);
    d->ncontents = be16(d->tmd + 0x1DE);
    if (!d->ncontents || TMD_CONTENTS + (u32)d->ncontents * TMD_ENTRY > d->tmdlen) {
        snprintf(err, errn, "The game's TMD is damaged.");
        return false;
    }

    char gm[20];
    snprintf(gm, sizeof(gm), "GM%016llX", (unsigned long long)d->tid);
    int gp = find_part(d, gm, 18);
    if (gp < 0) {
        snprintf(err, errn, "The disc has no %s partition.", gm);
        return false;
    }
    d->gm_off = part_offset(d, gp);
    if (!img_read(im, d->gm_off, d->hdr, sizeof(d->hdr))) {
        snprintf(err, errn, "Couldn't read the game partition.");
        return false;
    }
    d->fstsize = be64(tmd_content(d, 0) + 8);
    if (!d->fstsize || d->fstsize > 0x4000000) {
        snprintf(err, errn, "The game's file table is damaged.");
        return false;
    }

    /* the title key, with each common key found until the FST decrypts */
    u8 keys[6][16];
    char where[6][VFS_PATH_MAX];
    int nk = common_keys(im->dir, keys, where, 6);
    if (!nk) {
        snprintf(err, errn,
                 "The Wii U common key wasn't found. Aroma with Mocha reads it from the console; without "
                 "it, put common.key (16 bytes or 32 hex digits) or the otp.bin from nanddumper in " APP_DIR "/.");
        return false;
    }
    u8 *fstenc = memalign(0x40, (size_t)ALIGN16(d->fstsize));
    if (!fstenc || !img_read(im, d->gm_off + 0x8000, fstenc, (u32)ALIGN16(d->fstsize))) {
        free(fstenc);
        snprintf(err, errn, "Couldn't read the game's file table.");
        return false;
    }
    d->fst = memalign(0x40, (size_t)ALIGN16(d->fstsize));
    if (!d->fst) {
        free(fstenc);
        snprintf(err, errn, "Out of memory reading the game's file table.");
        return false;
    }
    bool found = false;
    for (int k = 0; k < nk && !found; k++) {
        u8 iv[16] = {0};
        memcpy(iv, d->tik + 0x1DC, 8);
        aes128_t a;
        aes128_init_dec(&a, keys[k]);
        aes128_cbc_decrypt(&a, iv, d->tik + 0x1BF, d->tkey, 16);
        u8 civ[16] = {0};
        memcpy(civ, tmd_content(d, 0) + 4, 2);
        aes128_init_dec(&a, d->tkey);
        aes128_cbc_decrypt(&a, civ, fstenc, d->fst, (size_t)ALIGN16(d->fstsize));
        found = !memcmp(d->fst, "FST", 3);
    }
    free(fstenc);
    if (!found) {
        snprintf(err, errn,
                 "None of the common keys found (%s%s) decrypts this game. The Wii U common key is "
                 "needed (not the Wii's).",
                 where[0], nk > 1 ? " and others" : "");
        return false;
    }
    if (0x20 + (u64)d->ncontents * 0x20 > d->fstsize) {
        snprintf(err, errn, "The game's file table is too short.");
        return false;
    }
    d->total = d->certlen + d->tiklen + d->tmdlen + ALIGN16(d->fstsize);
    for (int i = 1; i < d->ncontents; i++) {
        u64 s = be64(tmd_content(d, i) + 8);
        d->total += s;
        if (s > d->biggest) d->biggest = s;
    }
    return true;
bad_si:
    free(fst);
    snprintf(err, errn, "The SI partition's file table is damaged.");
    return false;
}

/* ---------------------------------------------------------------- writing the WUP folder */

static bool write_file(const char *dir, const char *name, const void *buf, u32 len)
{
    char p[VFS_PATH_MAX];
    vfs_file f;
    if (!vfs_join(p, sizeof(p), dir, name) || !vfs_open_write(&f, p)) return false;
    bool ok = vfs_write(&f, buf, len) == (s32)len;
    return vfs_close_checked(&f) && ok;
}

#define COPY_CHUNK (4u << 20)

/* 1 done, 0 failed (err set), -1 cancelled */
static int extract(wimg_t *im, disc_t *d, const char *out, char *err, size_t errn)
{
    if (!vfs_exists(out) && !vfs_mkdir(out)) {
        snprintf(err, errn, "Couldn't create %s.", out);
        return 0;
    }
    if ((d->cert && !write_file(out, "title.cert", d->cert, d->certlen)) ||
        !write_file(out, "title.tik", d->tik, d->tiklen) || !write_file(out, "title.tmd", d->tmd, d->tmdlen)) {
        snprintf(err, errn, "Couldn't write the title files to %s.", out);
        return 0;
    }
    u8 *buf = memalign(0x40, COPY_CHUNK);
    if (!buf) {
        snprintf(err, errn, "Out of memory.");
        return 0;
    }
    u32 hcount = be32(d->hdr + 0x10);
    u64 hashpos = 0x40ULL + (u64)hcount * 4;
    u64 done = 0;
    int r = 1;
    ui_busy_begin("Writing the WUP folder");
    for (int i = 0; i < d->ncontents && r == 1; i++) {
        const u8 *c = tmd_content(d, i);
        u32 cid = be32(c);
        u16 type = be16(c + 6);
        u64 size = i ? be64(c + 8) : ALIGN16(d->fstsize);
        u64 src = i ? d->gm_off + (u64)be32(d->fst + 0x20 + i * 0x20) * 0x8000 : d->gm_off + 0x8000;
        char name[24], p[VFS_PATH_MAX];
        snprintf(name, sizeof(name), "%08x.app", (unsigned)cid);
        vfs_file f;
        if (!vfs_join(p, sizeof(p), out, name) || !vfs_open_write(&f, p)) {
            snprintf(err, errn, "Couldn't create %s.", name);
            r = 0;
            break;
        }
        vfs_unbuffered(&f);
        for (u64 left = size; left && r == 1;) {
            u32 n = left > COPY_CHUNK ? COPY_CHUNK : (u32)left;
            if (!img_read(im, src, buf, n)) {
                snprintf(err, errn, "Couldn't read the image at %llX.", (unsigned long long)src);
                r = 0;
            } else if (vfs_write(&f, buf, n) != (s32)n) {
                snprintf(err, errn, "Couldn't write %s%s%s.", name, g_write_err ? ": " : "",
                         g_write_err ? g_write_err : "");
                r = 0;
            } else if (input_cancel_held()) {
                r = -1;
            }
            src += n;
            left -= n;
            done += n;
            ui_busy_progress(done, d->total);
        }
        if (!vfs_close_checked(&f) && r == 1) {
            snprintf(err, errn, "Couldn't finish %s.", name);
            r = 0;
        }
        if (r == 1 && i && (type & 2)) {
            u64 hn = (size / 0x10000000ULL + 1) * 0x14ULL;
            snprintf(name, sizeof(name), "%08x.h3", (unsigned)cid);
            if (hashpos > sizeof(d->hdr) || hn > sizeof(d->hdr) - hashpos ||
                !write_file(out, name, d->hdr + hashpos, (u32)hn)) {
                snprintf(err, errn, "Couldn't write %s.", name);
                r = 0;
            }
            hashpos += hn;
        }
    }
    ui_busy_end();
    free(buf);
    return r;
}


/* ================================================================ mounting a disc image */

/* The game partition's files as an archive, so the image opens like a GameCube / Wii one: the FST (content
 * 0) names each file and the content it lives in; hashed contents are 0x10000 byte blocks (0x400 of hashes,
 * 0xFC00 of data, the data's IV the block's own hash entry), the others plain CBC. Read-only. */

bool arc_wud_probe(const src_t *file, const char *name)
{
    int k;
    return name && wud_is_name(name) && !is_part_name(vfs_basename(name), &k) && file->size >= 0x20000;
}

typedef struct {
    wimg_t im;
    disc_t d;
    aes128_t key;
    int cc; /* the hashed block cached: content, block */
    u64 cb;
    u8 *raw, *plain; /* 0x10000, 0xFC00 */
} wudpriv;

static char wud_err[320];

static bool wud_content(wudpriv *p, int c, u64 *start, u64 *size, bool *hashed)
{
    const u8 *r = tmd_content(&p->d, c);
    *size = be64(r + 8);
    *hashed = (be16(r + 6) & 2) != 0;
    *start = p->d.gm_off + (u64)be32(p->d.fst + 0x20 + c * 0x20) * 0x8000;
    return true;
}

static bool wud_hblock(wudpriv *p, int c, u64 blk)
{
    if (p->cc == c && p->cb == blk) return true;
    u64 start, size;
    bool hashed;
    wud_content(p, c, &start, &size, &hashed);
    if (!img_read(&p->im, start + blk * 0x10000, p->raw, 0x10000)) return false;
    u8 iv[16] = {0};
    aes128_cbc_decrypt(&p->key, iv, p->raw, p->raw, 0x400);
    memcpy(iv, p->raw + (blk % 16) * 20, 16);
    aes128_cbc_decrypt(&p->key, iv, p->raw + 0x400, p->plain, 0xFC00);
    p->cc = c;
    p->cb = blk;
    return true;
}

static int32_t wud_read(archive_t *a, const tnode *n, uint64_t off, void *buf, uint32_t len)
{
    wudpriv *p = a->priv;
    if (off >= n->size) return 0;
    if (len > n->size - off) len = (uint32_t)(n->size - off);
    int c = (int)n->c;
    u64 start, size;
    bool hashed;
    wud_content(p, c, &start, &size, &hashed);
    u64 pos = n->a + off;
    u8 *o = buf;
    u32 done = 0;
    while (done < len) {
        if (hashed) {
            u64 blk = pos / 0xFC00;
            u32 within = (u32)(pos % 0xFC00), take = 0xFC00 - within;
            if (take > len - done) take = len - done;
            if (!wud_hblock(p, c, blk)) return done ? (int32_t)done : -1;
            memcpy(o + done, p->plain + within, take);
            pos += take;
            done += take;
        } else {
            u64 a0 = pos & ~(u64)15;
            u32 skip = (u32)(pos - a0), take = 0x8000 - skip;
            if (take > len - done) take = len - done;
            u32 span = (u32)ALIGN16(skip + take);
            u8 iv[16] = {0};
            if (a0) {
                if (!img_read(&p->im, start + a0 - 16, iv, 16)) return done ? (int32_t)done : -1;
            } else {
                iv[0] = (u8)(c >> 8);
                iv[1] = (u8)c;
            }
            if (!img_read(&p->im, start + a0, p->raw, span)) return done ? (int32_t)done : -1;
            p->cc = -1;
            aes128_cbc_decrypt(&p->key, iv, p->raw, p->plain, span);
            memcpy(o + done, p->plain + skip, take);
            pos += take;
            done += take;
        }
    }
    return (int32_t)done;
}

static void wud_destroy(archive_t *a)
{
    wudpriv *p = a->priv;
    if (!p) return;
    memset(&p->key, 0, sizeof(p->key)); /* keys don't stay in memory */
    memset(p->d.tkey, 0, sizeof(p->d.tkey));
    disc_free(&p->d);
    img_close(&p->im);
    free(p->raw);
    free(p->plain);
    free(p);
}

static archive_t *wud_open_src(const src_t *f, const char *name, bool drive, char *label, size_t ln)
{
    g_archive_err = wud_err;
    wud_err[0] = '\0';
    wudpriv *p = calloc(1, sizeof(*p));
    if (!p) {
        snprintf(wud_err, sizeof(wud_err), "Out of memory");
        return NULL;
    }
    p->raw = memalign(0x40, 0x10000);
    p->plain = memalign(0x40, 0x10000);
    p->cc = -1;
    p->im.s = f;
    if (drive || !archive_opening_dir(p->im.dir, sizeof(p->im.dir))) p->im.dir[0] = '\0';
    if (!p->raw || !p->plain || !img_detect(&p->im, wud_err, sizeof(wud_err)) ||
        !disc_open(&p->im, name, &p->d, wud_err, sizeof(wud_err))) {
        if (!wud_err[0] || (!p->raw || !p->plain)) snprintf(wud_err, sizeof(wud_err), "Out of memory");
        goto fail;
    }
    aes128_init_dec(&p->key, p->d.tkey);

    archive_t *a = archive_alloc("Wii U disc");
    if (!a) goto fail;
    a->base = *f;
    a->src = a->base;
    a->read = wud_read;
    a->destroy = wud_destroy;
    a->priv = p;
    p->im.s = &a->base;

    const u8 *fst = p->d.fst;
    u64 ecount = (u64)be32(fst + 8) << 5;
    if (0x20 + ecount + 16 > p->d.fstsize) {
        snprintf(wud_err, sizeof(wud_err), "The game's file table is damaged");
        goto fail_a;
    }
    const u8 *ents = fst + 0x20 + ecount;
    u32 total = be32(ents + 8);
    u64 nameoff = 0x20 + ecount + (u64)total * 16;
    if (total < 2 || nameoff >= p->d.fstsize) {
        snprintf(wud_err, sizeof(wud_err), "The game's file table is damaged");
        goto fail_a;
    }
    int stk_node[64];
    u32 stk_end[64];
    int sp = 0;
    stk_node[0] = 0;
    stk_end[0] = total;
    for (u32 i = 1; i < total; i++) {
        while (sp > 0 && i >= stk_end[sp])
            sp--;
        const u8 *e = ents + (u64)i * 16;
        if (e + 16 > fst + p->d.fstsize) break;
        u32 no = be32(e) & 0xFFFFFF;
        if (nameoff + no >= p->d.fstsize) continue;
        char nm[200];
        size_t k = 0;
        for (const char *s = (const char *)fst + nameoff + no;
             (const u8 *)s < fst + p->d.fstsize && *s && k < sizeof(nm) - 1; s++)
            nm[k++] = *s;
        nm[k] = '\0';
        if (!k) continue;
        tree_clean_name(nm);
        if (e[0] & 1) {
            u32 next = be32(e + 8);
            int idx = tree_add(&a->tree, stk_node[sp], nm, true, 0, 0, 0, 0);
            if (idx >= 0 && sp < 63 && next > i && next <= total) {
                sp++;
                stk_node[sp] = idx;
                stk_end[sp] = next;
            }
        } else {
            u32 fo = be32(e + 4), sz = be32(e + 8);
            u16 flags = be16(e + 12), ci = be16(e + 14);
            if (ci >= p->d.ncontents) continue;
            tree_add(&a->tree, stk_node[sp], nm, false, sz, (flags & 4) ? fo : (u64)fo << 5, 0, ci);
        }
    }
    if (a->tree.count <= 1) {
        snprintf(wud_err, sizeof(wud_err), "The game partition holds no files");
        goto fail_a;
    }
    if (label) snprintf(label, ln, "%s", p->d.volname);
    return a;
fail_a:
    p->im.s = NULL; /* the caller keeps the file on failure */
    memset(&a->base, 0, sizeof(a->base));
    memset(&a->src, 0, sizeof(a->src));
    archive_close(a); /* frees p through wud_destroy */
    return NULL;
fail:
    wud_destroy(&(archive_t){.priv = p});
    return NULL;
}

archive_t *arc_wud_open(const src_t *f, const char *name)
{
    return wud_open_src(f, name, false, NULL, 0);
}

/* ================================================================ the disc in the drive */

/* The Wii U's own drive read raw through Mocha (as wudump does), with the disc key from the drive and the common key
 * from the console, through the same reader as a WUD image: disc:/ shows its game partition's files. */

#define ODD_RA      16 /* sectors read at once when browsing: 512 KiB */
#define ODD_SECTORS ((u32)(VFS_ODD_SIZE / VFS_ODD_SECTOR))

typedef struct {
    u8 *buf;
    u32 first, count; /* the sectors in buf */
} oddsrc;

static int32_t odd_src_read(void *ctx, uint64_t off, void *buf, uint32_t len)
{
    oddsrc *o = ctx;
    if (off >= VFS_ODD_SIZE) return 0;
    if (len > VFS_ODD_SIZE - off) len = (u32)(VFS_ODD_SIZE - off);
    u8 *out = buf;
    u32 done = 0;
    while (done < len) {
        u32 s = (u32)(off / VFS_ODD_SECTOR), in = (u32)(off % VFS_ODD_SECTOR);
        if (!o->count || s < o->first || s >= o->first + o->count) {
            u32 n = ODD_SECTORS - s < ODD_RA ? ODD_SECTORS - s : ODD_RA;
            o->count = 0;
            if (!vfs_odd_read(s, n, o->buf)) { /* a bad sector further on: just this one */
                n = 1;
                if (!vfs_odd_read(s, 1, o->buf)) return done ? (int32_t)done : -1;
            }
            o->first = s;
            o->count = n;
        }
        u32 avail = (o->first + o->count - s) * VFS_ODD_SECTOR - in;
        u32 k = len - done < avail ? len - done : avail;
        memcpy(out + done, o->buf + (s - o->first) * VFS_ODD_SECTOR + in, k);
        done += k;
        off += k;
    }
    return (int32_t)done;
}

static void odd_src_close(void *ctx)
{
    oddsrc *o = ctx;
    if (!o) return;
    free(o->buf);
    free(o);
    vfs_odd_close();
}

/* The disc's ID ("WUP-P-ARPE"), sanitized for a folder name; false if it isn't a Wii U disc. */
static bool odd_disc_id(u8 *sector, char id[11])
{
    bool ok = false;
    for (int t = 0; t < 5 && !ok; t++) {
        ok = vfs_odd_read(0, 1, sector);
        if (!ok && t < 4) OSSleepTicks(OSMillisecondsToTicks(200));
    }
    if (!ok || memcmp(sector, "WUP-", 4)) return false;
    memcpy(id, sector, 10);
    id[10] = '\0';
    for (int i = 0; i < 10; i++)
        if (!isalnum((unsigned char)id[i]) && id[i] != '-') id[i] = '_';
    return true;
}

archive_t *arc_wud_open_drive(char *label, size_t ln)
{
    snprintf(label, ln, "no disc");
    if (!vfs_odd_open()) return NULL;
    oddsrc *o = calloc(1, sizeof(*o));
    if (o) o->buf = memalign(0x40, ODD_RA * VFS_ODD_SECTOR);
    if (!o || !o->buf) {
        snprintf(label, ln, "out of memory");
        odd_src_close(o);
        if (!o) vfs_odd_close();
        return NULL;
    }
    char id[11];
    if (!odd_disc_id(o->buf, id)) {
        snprintf(label, ln, "not a Wii U disc");
        odd_src_close(o);
        return NULL;
    }
    u8 key[16];
    if (!vfs_odd_disc_key(key)) {
        snprintf(label, ln, "%s: no disc key", id);
        odd_src_close(o);
        return NULL;
    }
    o->count = 0;
    src_t s = {odd_src_read, odd_src_close, o, VFS_ODD_SIZE};
    drive_dkey = key;
    archive_t *a = wud_open_src(&s, "disc.wud", true, label, ln);
    drive_dkey = NULL;
    memset(key, 0, sizeof(key));
    if (!a) {
        if (wud_err[0])
            snprintf(label, ln, "%s: %s", id, wud_err);
        else
            snprintf(label, ln, "%s: can't read it", id);
        odd_src_close(o);
    }
    return a;
}

/* ================================================================ dumping the disc in the drive */

/* As wudump does: wudump/<disc ID>/ on the drive picked, with game.key and the whole disc, either game.wux (every
 * sector of the disc, each distinct sector stored once, so the empty space takes almost nothing) or game.wud.
 * A FAT32 drive gets the WUD in 2 GiB parts, game_part1.wud, game_part2.wud ..., which GodModeU and wudump's own
 * tools open too. An unreadable sector is retried, then zero-filled and listed in dump.log, as wudump does. */

#define DUMP_RUN     32 /* sectors read at once: 1 MiB */
#define PART_SECTORS ((u32)(PART_SIZE / VFS_ODD_SECTOR))
#define WUX_SLOTS    (1u << 20) /* hash table of distinct sectors; a disc has 763,712 */

typedef struct {
    u32 h[3];
    u32 idx1; /* the sector's place in the WUX, plus one; 0 empty */
} wuxslot;

static inline u32 rotl32(u32 x, int r)
{
    return (x << r) | (x >> (32 - r));
}

static inline u32 fmix32(u32 h)
{
    h ^= h >> 16;
    h *= 0x85EBCA6B;
    h ^= h >> 13;
    h *= 0xC2B2AE35;
    return h ^ (h >> 16);
}

/* 128 bits over a sector, four 32-bit lanes mixed as in MurmurHash3. */
static void sector_hash(const u8 *p, u32 out[4])
{
    const u32 *w = (const u32 *)p;
    u32 h1 = 0x9E3779B9, h2 = 0x7F4A7C15, h3 = 0xF39CC060, h4 = 0x5CEDC834;
    const u32 c1 = 0xCC9E2D51, c2 = 0x1B873593;
    for (u32 i = 0; i < VFS_ODD_SECTOR / 4; i += 4) {
        u32 k1 = w[i] * c1, k2 = w[i + 1] * c2, k3 = w[i + 2] * c1, k4 = w[i + 3] * c2;
        h1 = rotl32(h1 ^ (rotl32(k1, 15) * c2), 19) * 5 + 0x561CCD1B;
        h2 = rotl32(h2 ^ (rotl32(k2, 16) * c1), 17) * 5 + 0x0BCAA747;
        h3 = rotl32(h3 ^ (rotl32(k3, 17) * c2), 15) * 5 + 0x96CD1C35;
        h4 = rotl32(h4 ^ (rotl32(k4, 18) * c1), 13) * 5 + 0x32AC3B17;
    }
    h1 += h2 + h3 + h4;
    h2 += h1;
    h3 += h1;
    h4 += h1;
    h1 = fmix32(h1);
    h2 = fmix32(h2);
    h3 = fmix32(h3);
    h4 = fmix32(h4);
    h1 += h2 + h3 + h4;
    h2 += h1;
    h3 += h1;
    h4 += h1;
    out[0] = h1;
    out[1] = h2;
    out[2] = h3;
    out[3] = h4;
}

static bool sector_zero(const u8 *p)
{
    const u32 *w = (const u32 *)p;
    for (u32 i = 0; i < VFS_ODD_SECTOR / 4; i++)
        if (w[i]) return false;
    return true;
}

static void put_le32(u8 *p, u32 v)
{
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16);
    p[3] = (u8)(v >> 24);
}

typedef struct {
    int fmt; /* DUMP_WUX, DUMP_WUD, DUMP_PARTS */
    char dir[VFS_PATH_MAX];
    vfs_file f;
    bool open;
    int part;
    u64 written; /* bytes in the output files */
    /* WUX */
    u32 *idx;
    wuxslot *tab;
    u32 unique, zero1; /* distinct sectors so far; the zero sector's place, plus one */
    u64 dstart;
    char err[VFS_PATH_MAX + 128];
} dumper;

enum { DUMP_WUX, DUMP_WUD, DUMP_PARTS };

static bool dump_open(dumper *w, const char *name)
{
    char p[VFS_PATH_MAX];
    if (!vfs_join(p, sizeof(p), w->dir, name) || !vfs_open_write(&w->f, p)) {
        snprintf(w->err, sizeof(w->err), "Couldn't create %s%s%s.", name, g_write_err ? ": " : "",
                 g_write_err ? g_write_err : "");
        return false;
    }
    vfs_unbuffered(&w->f);
    w->open = true;
    return true;
}

static bool dump_write(dumper *w, const void *buf, u32 len)
{
    if (vfs_write(&w->f, buf, len) == (s32)len) {
        w->written += len;
        return true;
    }
    snprintf(w->err, sizeof(w->err), "Couldn't write to %s%s%s.", w->dir, g_write_err ? ": " : "",
             g_write_err ? g_write_err : " (is the drive full?)");
    return false;
}

static bool dump_begin(dumper *w)
{
    if (w->fmt == DUMP_PARTS) {
        w->part = -1;
        return true;
    }
    if (w->fmt == DUMP_WUD) return dump_open(w, "game.wud");
    w->idx = malloc((size_t)ODD_SECTORS * 4);
    w->tab = calloc(WUX_SLOTS, sizeof(wuxslot));
    if (!w->idx || !w->tab) {
        snprintf(w->err, sizeof(w->err), "Out of memory.");
        return false;
    }
    if (!dump_open(w, "game.wux")) return false;
    /* the header and the sector table are written for real at the end */
    w->dstart = (0x20 + (u64)ODD_SECTORS * 4 + VFS_ODD_SECTOR - 1) / VFS_ODD_SECTOR * VFS_ODD_SECTOR;
    u8 *z = calloc(1, 0x10000);
    bool ok = z != NULL;
    for (u64 left = w->dstart; ok && left;) {
        u32 n = left > 0x10000 ? 0x10000 : (u32)left;
        ok = dump_write(w, z, n);
        left -= n;
    }
    free(z);
    return ok;
}

/* n sectors starting at sector s */
static bool dump_put(dumper *w, u32 s, const u8 *buf, u32 n)
{
    if (w->fmt == DUMP_WUD) return dump_write(w, buf, n * VFS_ODD_SECTOR);
    if (w->fmt == DUMP_PARTS) {
        while (n) {
            int part = (int)(s / PART_SECTORS);
            if (part != w->part) {
                if (w->open && !vfs_close_checked(&w->f)) {
                    snprintf(w->err, sizeof(w->err), "Couldn't finish game_part%d.wud.", w->part + 1);
                    w->open = false;
                    return false;
                }
                w->open = false;
                char name[32];
                snprintf(name, sizeof(name), "game_part%d.wud", part + 1);
                if (!dump_open(w, name)) return false;
                w->part = part;
            }
            u32 k = (part + 1) * PART_SECTORS - s;
            if (k > n) k = n;
            if (!dump_write(w, buf, k * VFS_ODD_SECTOR)) return false;
            s += k;
            buf += (size_t)k * VFS_ODD_SECTOR;
            n -= k;
        }
        return true;
    }
    /* WUX: each sector once; runs of new sectors are written together */
    u32 run0 = 0, runn = 0;
    for (u32 i = 0; i < n; i++) {
        const u8 *sec = buf + (size_t)i * VFS_ODD_SECTOR;
        u32 place1 = 0;
        if (sector_zero(sec)) {
            place1 = w->zero1;
            if (!place1) w->zero1 = w->unique + 1;
        } else {
            u32 h[4];
            sector_hash(sec, h);
            u32 slot = h[0] & (WUX_SLOTS - 1);
            for (;;) {
                wuxslot *t = &w->tab[slot];
                if (!t->idx1) {
                    t->h[0] = h[1];
                    t->h[1] = h[2];
                    t->h[2] = h[3];
                    t->idx1 = w->unique + 1;
                    break;
                }
                if (t->h[0] == h[1] && t->h[1] == h[2] && t->h[2] == h[3]) {
                    place1 = t->idx1;
                    break;
                }
                slot = (slot + 1) & (WUX_SLOTS - 1);
            }
        }
        if (place1) {
            w->idx[s + i] = place1 - 1;
            if (runn && !dump_write(w, buf + (size_t)run0 * VFS_ODD_SECTOR, runn * VFS_ODD_SECTOR)) return false;
            runn = 0;
        } else {
            w->idx[s + i] = w->unique++;
            if (!runn) run0 = i;
            runn++;
        }
    }
    return !runn || dump_write(w, buf + (size_t)run0 * VFS_ODD_SECTOR, runn * VFS_ODD_SECTOR);
}

static bool dump_finish(dumper *w)
{
    bool ok = true;
    if (w->fmt == DUMP_WUX && w->open) {
        u8 h[0x20] = {0};
        put_le32(h, 0x30585557); /* "WUX0" */
        put_le32(h + 4, 0x1099D02E);
        put_le32(h + 8, VFS_ODD_SECTOR);
        put_le32(h + 0x10, (u32)VFS_ODD_SIZE);
        put_le32(h + 0x14, (u32)(VFS_ODD_SIZE >> 32));
        for (u32 i = 0; i < ODD_SECTORS; i++)
            put_le32((u8 *)&w->idx[i], w->idx[i]);
        ok = vfs_seek(&w->f, 0) && vfs_write(&w->f, h, sizeof(h)) == (s32)sizeof(h) &&
             vfs_write(&w->f, w->idx, ODD_SECTORS * 4) == (s32)(ODD_SECTORS * 4);
        if (!ok) snprintf(w->err, sizeof(w->err), "Couldn't write the WUX's sector table.");
    }
    if (w->open && !vfs_close_checked(&w->f) && ok) {
        snprintf(w->err, sizeof(w->err), "Couldn't finish writing the image.");
        ok = false;
    }
    w->open = false;
    return ok;
}

static void dump_free(dumper *w)
{
    if (w->open) vfs_close(&w->f);
    w->open = false;
    free(w->idx);
    free(w->tab);
    w->idx = NULL;
    w->tab = NULL;
}

/* A sector the drive won't read in a run: each one on its own, a few tries, reopening the drive between them. */
static bool odd_read_retry(u32 s, u8 *buf, bool *lost)
{
    for (int t = 0; t < 4; t++) {
        if (vfs_odd_read(s, 1, buf)) return true;
        vfs_odd_close();
        OSSleepTicks(OSMillisecondsToTicks(200));
        if (!vfs_odd_open()) {
            *lost = true;
            return false;
        }
    }
    return false;
}

static int dump_pick_drive(void)
{
    const char *items[1 + USB_SLOTS];
    char labels[1 + USB_SLOTS][64];
    int devs[1 + USB_SLOTS], n = 0;
    for (int d = DEV_SD; d < DEV_USB0 + USB_SLOTS; d++) {
        if (!g_devs[d].mounted || g_devs[d].readonly || vfs_is_archive(g_devs[d].root)) continue;
        snprintf(labels[n], sizeof(labels[n]), "%s (%s)%s", g_devs[d].name, g_devs[d].root,
                 g_devs[d].fat ? "  FAT32" : "");
        items[n] = labels[n];
        devs[n++] = d;
    }
    if (!n) {
        msg(C_YELLOW, "DUMP THE WII U DISC", "No SD card or USB drive to write to.");
        return -1;
    }
    int r = ui_menu("WRITE THE DUMP TO", items, NULL, n, 0);
    return r < 0 ? -1 : devs[r];
}

void wud_dump_drive(void)
{
    const char *T = "DUMP THE WII U DISC";
    bool was_open = arcfs_dev_pinned(DEV_DISC); /* disc:/ keeps the drive open */
    if (!vfs_odd_open()) {
        msg(C_YELLOW, T,
            "No disc in the drive, or the drive can't be read. This needs Aroma with Mocha.\n\n"
            "Put the game disc in, wait for the drive to stop, then try again.");
        return;
    }
    u8 *buf = memalign(0x40, DUMP_RUN * VFS_ODD_SECTOR);
    dumper *w = calloc(1, sizeof(*w));
    char id[11];
    u8 key[16];
    bool have_key = false;
    if (!buf || !w) {
        msg(C_RED, T, "Out of memory.");
        goto out;
    }
    /* the drive opens with no disc in it too: only reading the disc tells */
    if (!vfs_odd_read(0, 1, buf)) {
        msg(C_YELLOW, T,
            "There's no disc in the drive, or it can't be read yet.\n\n"
            "Put the game disc in, wait for the drive to stop, then try again.");
        goto out;
    }
    if (!odd_disc_id(buf, id)) {
        msg(C_YELLOW, T,
            "The disc in the drive isn't a Wii U disc. Wii and GameCube discs can be dumped with "
            "GodModeWii in vWii.");
        goto out;
    }
    have_key = vfs_odd_disc_key(key);
    if (!have_key && !ui_confirm(T, C_YELLOW,
                                 "The disc key couldn't be read from the drive, so the image couldn't "
                                 "be opened or installed later. Dump the disc anyway?"))
        goto out;

    int dev = dump_pick_drive();
    if (dev < 0) goto out;
    vfs_update_space(dev);
    vfs_dev *d = &g_devs[dev];
    char total[24], fr[24];
    ui_fmt_size(total, sizeof(total), VFS_ODD_SIZE);
    ui_fmt_size(fr, sizeof(fr), d->free);
    if (d->fat) {
        w->fmt = DUMP_PARTS;
        if (!confirmf(T, C_CYAN,
                      "%s is FAT32, which can't hold a file over 4 GB, so the whole disc (%s) is written "
                      "as game_part1.wud, game_part2.wud ... of 2 GB each.\n\nFor a smaller game.wux, use an exFAT, "
                      "NTFS or Wii U drive. Go on?",
                      d->name, total))
            goto out;
    } else {
        const char *items[] = {
            "WUX: the whole disc, its empty space stored once (smaller)",
            "WUD: the whole disc, sector for sector",
        };
        int c = ui_menu("FORMAT", items, NULL, 2, 0);
        if (c < 0) goto out;
        w->fmt = c ? DUMP_WUD : DUMP_WUX;
    }
    if (d->space_known && w->fmt != DUMP_WUX && d->free < VFS_ODD_SIZE + (1 << 20)) {
        msg(C_RED, T, "The dump needs %s; %s has %s free.", total, d->name, fr);
        goto out;
    }
    if (d->space_known && w->fmt == DUMP_WUX && d->free < VFS_ODD_SIZE &&
        !confirmf(T, C_YELLOW,
                  "%s has %s free. A WUX is as big as the data on the disc, up to %s, so it may "
                  "not fit. Go on?",
                  d->name, fr, total))
        goto out;

    char top[VFS_PATH_MAX];
    if (!vfs_join(top, sizeof(top), d->root, "wudump") || !vfs_join(w->dir, sizeof(w->dir), top, id)) goto out;
    if (vfs_exists(w->dir) && !confirmf(T, C_YELLOW, "%s already exists. Write over the dump in it?", w->dir)) goto out;
    if ((!vfs_exists(top) && !vfs_mkdir(top)) || (!vfs_exists(w->dir) && !vfs_mkdir(w->dir))) {
        msg(C_RED, T, "Couldn't create %s.", w->dir);
        goto out;
    }
    if (have_key && !write_file(w->dir, "game.key", key, 16)) {
        msg(C_RED, T, "Couldn't write game.key to %s.", w->dir);
        goto out;
    }

    uint32_t apd = 0;
    IMIsAPDEnabled(&apd); /* no auto power down halfway through */
    if (apd) IMDisableAPD();
    u32 *bad = NULL, nbad = 0, capbad = 0;
    bool lost = false, ok = dump_begin(w), cancelled = false;
    char what[64], gb[24];
    ui_busy_begin("Dumping the disc");
    for (u32 s = 0; ok && s < ODD_SECTORS;) {
        u32 n = ODD_SECTORS - s < DUMP_RUN ? ODD_SECTORS - s : DUMP_RUN;
        if (!vfs_odd_read(s, n, buf)) {
            for (u32 i = 0; i < n && !lost; i++) {
                u8 *sec = buf + (size_t)i * VFS_ODD_SECTOR;
                if (odd_read_retry(s + i, sec, &lost)) continue;
                if (lost) break;
                memset(sec, 0, VFS_ODD_SECTOR);
                if (nbad == capbad) {
                    u32 *nb = realloc(bad, (capbad = capbad ? capbad * 2 : 64) * 4);
                    if (!nb) {
                        capbad = nbad;
                        continue;
                    }
                    bad = nb;
                }
                bad[nbad++] = s + i;
            }
            if (lost) {
                snprintf(w->err, sizeof(w->err), "The drive stopped answering at sector %u. Was the disc taken out?",
                         (unsigned)s);
                ok = false;
                break;
            }
        }
        ok = dump_put(w, s, buf, n);
        s += n;
        ui_fmt_size(gb, sizeof(gb), (u64)s * VFS_ODD_SECTOR);
        snprintf(what, sizeof(what), "Dumping %s: %s%s", id, gb, nbad ? "  (bad sectors)" : "");
        ui_busy_text(what);
        ui_busy_progress(s, ODD_SECTORS);
        if (ok && input_cancel_held()) {
            cancelled = true;
            break;
        }
    }
    if (ok && !cancelled) ok = dump_finish(w);
    ui_busy_end();
    if (apd) IMEnableAPD();
    dump_free(w);
    input_flush();

    if (nbad) { /* like wudump: which sectors were zero-filled */
        char p[VFS_PATH_MAX];
        vfs_file lf;
        if (vfs_join(p, sizeof(p), w->dir, "dump.log") && vfs_open_write(&lf, p)) {
            char line[96];
            for (u32 i = 0; i < nbad; i++) {
                int k = snprintf(line, sizeof(line), "Skipped sector %u: 0x%011llX-0x%011llX, filled with zeros\n",
                                 (unsigned)bad[i], (unsigned long long)bad[i] * VFS_ODD_SECTOR,
                                 (unsigned long long)(bad[i] + 1) * VFS_ODD_SECTOR);
                if (k > 0) vfs_write(&lf, line, (u32)((size_t)k < sizeof(line) ? (size_t)k : sizeof(line) - 1));
            }
            vfs_close_checked(&lf);
        }
    }
    free(bad);
    if (cancelled) {
        msg(C_YELLOW, T, "Stopped. The dump in %s is incomplete.", w->dir);
    } else if (!ok) {
        msg(C_RED, T, "%s\n\nThe dump in %s is incomplete.", w->err, w->dir);
    } else {
        char sz[24];
        ui_fmt_size(sz, sizeof(sz), w->written);
        msg(nbad ? C_YELLOW : C_GREEN, T,
            "Dumped %s to %s: %s (%s)%s.%s\n\nPress A on it to install the game or "
            "browse its files.",
            id, w->dir,
            w->fmt == DUMP_WUX   ? "game.wux"
            : w->fmt == DUMP_WUD ? "game.wud"
                                 : "game_part1.wud and the rest",
            sz, have_key ? " and game.key" : "",
            nbad ? "\n\nSome sectors couldn't be read and were filled with zeros; dump.log lists them. Cleaning the "
                   "disc and dumping again may help."
                 : "");
    }
out:
    memset(key, 0, sizeof(key));
    if (!was_open && !arcfs_dev_pinned(DEV_DISC)) vfs_odd_close();
    free(buf);
    if (w) dump_free(w);
    free(w);
}

bool wud_menu(const char *path)
{
    bool mount = false;
    wimg_t im;
    char err[384];
    char kdir[VFS_PATH_MAX];
    u8 key[16];
    if (vfs_parent(path, kdir, sizeof(kdir)) && !disc_key(path, kdir, key)) ask_key(path, kdir);
    ui_busy_begin("Reading the disc image");
    bool ok = img_open(&im, path, err, sizeof(err));
    disc_t *d = ok ? calloc(1, sizeof(disc_t)) : NULL;
    if (ok && !d) {
        snprintf(err, sizeof(err), "Out of memory.");
        ok = false;
    }
    if (ok) ok = disc_open(&im, path, d, err, sizeof(err));
    ui_busy_end();
    if (!ok) {
        msg(C_RED, "WII U DISC IMAGE", "%s\n\n%s", vfs_basename(path), err);
        goto done;
    }

    char out[VFS_PATH_MAX], sz[24], big[24];
    snprintf(out, sizeof(out), "sd:/install/%s", d->volname[0] ? d->volname : "disc");
    ui_fmt_size(sz, sizeof(sz), d->total);
    ui_fmt_size(big, sizeof(big), d->biggest);
    for (;;) {
        char title[96], info[160];
        snprintf(info, sizeof(info), "%s  %016llX  %d contents, %s", d->volname, (unsigned long long)d->tid,
                 d->ncontents, sz);
        snprintf(title, sizeof(title), "%.70s", info);
        const char *items[] = {
            "Install to the internal storage (MLC)",
            "Install to a USB drive",
            "Only write the WUP folder to sd:/install/",
            "Show the partitions",
            "Mount it and browse the files",
        };
        int c = ui_menu(title, items, NULL, 5, 0);
        if (c < 0) break;
        if (c == 4) {
            mount = true;
            break;
        }
        if (c == 3) {
            char t[1536] = "";
            size_t n = 0;
            for (int i = 0; i < d->nparts && n < sizeof(t) - 80; i++) {
                char pn[0x20];
                memcpy(pn, d->tbl + 0x800 + i * 0x80, 0x1F);
                pn[0x1F] = 0;
                n += snprintf(t + n, sizeof(t) - n, "%-20s at %011llX\n", pn, (unsigned long long)part_offset(d, i));
            }
            ui_message("PARTITIONS", C_CYAN, t);
            continue;
        }
        vfs_update_space(DEV_SD);
        if (!g_devs[DEV_SD].mounted || !g_devs[DEV_SD].fat) {
            msg(C_RED, "WII U DISC IMAGE",
                "Insert a FAT32 SD card: the WUP folder is written there, and the system "
                "installer only reads FAT32 cards.");
            continue;
        }
        if (g_devs[DEV_SD].space_known && g_devs[DEV_SD].free < d->total + (1 << 20)) {
            char fr[24];
            ui_fmt_size(fr, sizeof(fr), g_devs[DEV_SD].free);
            msg(C_RED, "WII U DISC IMAGE", "The WUP folder needs %s; the SD card has %s free.", sz, fr);
            continue;
        }
        if (!g_devs[DEV_SD].exfat && d->biggest >= 0x100000000ULL) {
            msg(C_RED, "WII U DISC IMAGE",
                "One of the game's contents is %s, more than a FAT32 SD card can hold "
                "in one file.",
                big);
            continue;
        }
        if (vfs_exists(out) &&
            !ui_confirm("WII U DISC IMAGE", C_YELLOW, "The folder already exists. Write over the files in it?"))
            continue;
        vfs_mkdir("sd:/install");
        int r = extract(&im, d, out, err, sizeof(err));
        input_flush();
        if (r == 0) {
            msg(C_RED, "WII U DISC IMAGE", "%s\n\nThe folder %s is incomplete.", err, out);
            continue;
        }
        if (r < 0) {
            msg(C_YELLOW, "WII U DISC IMAGE", "Cancelled. The folder %s is incomplete.", out);
            continue;
        }
        if (c == 2) {
            msg(C_GREEN, "WII U DISC IMAGE", "Written to %s. Press A on its title.tmd to install it.", out);
            break;
        }
        bool inst = install_one(out, c == 1);
        input_flush();
        if (inst) {
            char *p = out;
            if (ui_confirm("INSTALLED", C_GREEN, "The game is installed. Delete the WUP folder from the SD card?"))
                ops_delete(&p, 1);
        }
        break;
    }
done:
    if (d) disc_free(d);
    free(d);
    img_close(&im);
    return mount;
}

/* ================================================================ help */

void nand_backup_help(void)
{
    static const char *const pages[] = {
        "Make a NAND backup before installing anything to the\n"
        "system. It's the only way back from most bricks, and it\n"
        "holds your console's keys.\n\n"
        "Cafe OS doesn't let programs read the NAND chips raw, so\n"
        "GodModeU can't dump them itself (it can copy files off\n"
        "mlc:/, slc:/ and nand:/). Use nanddumper under Aroma:\n\n"
        "1. Get nanddumper (the .rpx / .wuhb from its GitHub\n"
        "   releases) and put it in sd:/wiiu/apps/.\n"
        "2. Check the SD card's free space: the MLC dump needs\n"
        "   8 GB (Basic) or 32 GB (Deluxe) more than the rest.",

        "3. Launch nanddumper from the Wii U Menu or HBL.\n"
        "4. Set SLC: Yes, SLCCMPT: Yes, OTP: Yes, SEEPROM: Yes.\n"
        "   MLC: Yes if the card has room (recommended), else No.\n"
        "5. Press A and wait. The MLC takes a long time; don't\n"
        "   turn the console off.\n"
        "6. The dump is written to the root of the SD card:\n"
        "   slc.bin, slccmpt.bin, otp.bin, seeprom.bin and\n"
        "   mlc.bin.part01, mlc.bin.part02, ...\n"
        "7. Copy them to a computer (two places is better), then\n"
        "   delete them from the SD card.",

        "Keep otp.bin and seeprom.bin safe: the backup only works\n"
        "on the console it came from, and those hold its keys.\n"
        "Restoring a NAND needs ISFShax / recovery tools or a\n"
        "hardmod: see wiiu.hacks.guide.\n\n"
        "GodModeU uses otp.bin too: copy it to\n"
        "  " APP_DIR "/otp.bin\n"
        "and it has the Wii U common key for turning WUD / WUX\n"
        "disc images into WUP folders.\n\n"
        "vWii: nand:/ here is the vWii NAND (files). For a raw\n"
        "vWii NAND image, use GodModeWii in vWii.",
    };
    ui_message_pages("NAND BACKUP", C_CYAN, pages, 3);
}

void wup_help(void)
{
    static const char *const pages[] = {
        "A WUP folder holds title.tmd, title.tik, title.cert\n"
        "and the contents (00000000.app ... and .h3 files).\n\n"
        "1. Copy the folder to the SD card, sd:/install/<name>.\n"
        "2. Open the folder and press A on title.tmd, or pick the\n"
        "   folder (several can be marked) and choose \"Install\n"
        "   Wii U title (WUP)\" in the action menu.\n"
        "3. Choose the internal storage or a USB drive. The USB\n"
        "   drive must already be formatted by the Wii U.\n\n"
        "Games, updates, DLC and demos can be installed; system\n"
        "titles can't.",

        "Requirements:\n"
        "- Aroma with signature patches (the sigpatches module /\n"
        "  Mocha), as WUP Installer GX2 needs, for anything not\n"
        "  signed by Nintendo for this console.\n"
        "- An SD card formatted FAT32 with 32 KB clusters.\n\n"
        "Errors:\n"
        "FFFCFFE9  no USB drive        FFFCFFE4  not enough space\n"
        "FFFBF446  bad title.tik       FFFBF441  DLC ticket from\n"
        "FFFFF825  SD card problem               another console\n"
        "FFFBxxxx  incomplete files or no signature patches",

        "Disc images (.wud, .wux, wudump's game_part1.wud):\n"
        "press A on one to install it. GodModeU writes its game\n"
        "partition out as a WUP folder in sd:/install/ (as\n"
        "wud2app does) and installs that.\n\n"
        "Keys:\n"
        "- the disc key: wudump's game.key next to the image, or\n"
        "  <image name>.key\n"
        "- the Wii U common key: read from the console under\n"
        "  Aroma with Mocha, or common.key (16 bytes or 32 hex\n"
        "  digits) or nanddumper's otp.bin, in " APP_DIR "/,\n"
        "  sd:/ or the image's folder.\n\n"
        "The SD card needs room for the whole game.",

        "Game discs: put a Wii U disc in the console's drive and\n"
        "choose Remount drives. It shows up as Wii U Disc\n"
        "(disc:/), its game's files read-only, to browse and copy.\n\n"
        "To dump it: SYSTEM menu, Titles and saves, Dump the\n"
        "Wii U disc. It's written to wudump/<disc ID>/ on the SD\n"
        "card or USB drive you pick, as wudump does: game.key and\n"
        "game.wux (the disc's empty space stored once) or\n"
        "game.wud. A FAT32 drive gets game_part1.wud and so on,\n"
        "2 GB each, 23.3 GB in all. Press A on the dump to\n"
        "install the game or browse it.\n\n"
        "Both need Aroma with Mocha.",
    };
    ui_message_pages("INSTALLING WII U TITLES", C_CYAN, pages, 4);
}
