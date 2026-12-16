#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <malloc.h>
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include <coreinit/filesystem_fsa.h>
#include <coreinit/thread.h>
#include <whb/sdcard.h>
#include <mocha/mocha.h>
#include <mocha/fsa.h>

#include "vfs.h"
#include "arcfs.h"
#include "ui.h"
#include "risk.h"
#include "usbfat.h"
#include "usbntfs.h"
#include "usbcd.h"
#include "sdlock.h"
#include "archive.h"
#include <sys/statvfs.h>

vfs_dev g_devs[DEV_COUNT] = {
    { "sd:",   "sd:/",   "SD Card",          "SD",   true,  false, false, 0, 0 },
    { "usb1:", "usb1:/", "USB Drive 1",      "USB1", false, false, false, 0, 0 },
    { "usb2:", "usb2:/", "USB Drive 2",      "USB2", false, false, false, 0, 0 },
    { "usb3:", "usb3:/", "USB Drive 3",      "USB3", false, false, false, 0, 0 },
    { "usb4:", "usb4:/", "USB Drive 4",      "USB4", false, false, false, 0, 0 },
    { "usb5:", "usb5:/", "USB Drive 5",      "USB5", false, false, false, 0, 0 },
    { "usb6:", "usb6:/", "USB Drive 6",      "USB6", false, false, false, 0, 0 },
    { "usb7:", "usb7:/", "USB Drive 7",      "USB7", false, false, false, 0, 0 },
    { "usb8:", "usb8:/", "USB Drive 8",      "USB8", false, false, false, 0, 0 },
    { "mlc:",  "mlc:/",  "Wii U Storage (MLC)", "MLC",  true,  false, false, 0, 0 },
    { "nand:", "nand:/", "vWii NAND (SLCCMPT)", "NAND", true,  false, false, 0, 0 },
    { "slc:",  "slc:/",  "Wii U NAND (SLC)", "SLC",  true,  false, false, 0, 0 },
    /* GodModeWii's Wii-only drives: never mounted on the Wii U */
    [DEV_GCA]     = { "gca:",     "gca:/",     "SD Gecko A",     "GCA" },
    [DEV_GCB]     = { "gcb:",     "gcb:/",     "SD Gecko B",     "GCB" },
    [DEV_SEEPROM] = { "seeprom:", "seeprom:/", "SEEPROM",        "SEEP" },
    [DEV_DISC]    = { "disc:",    "disc:/",    "Wii U Disc",     "DISC" },
    [DEV_MCA]     = { "mca:",     "mca:/",     "Memory Card A",  "MCA" },
    [DEV_MCB]     = { "mcb:",     "mcb:/",     "Memory Card B",  "MCB" },
    [DEV_KEYS]    = { "keys:",    "keys:/",    "Console keys",   "KEYS" },
};

bool g_is_vwii, g_is_dolphin, g_nand_full = true;

const char *g_write_err;
static FSAClientHandle fsa_client;
static bool fsa_ready;
static bool mocha_ready;
static char mocha_name[DEV_COUNT][32];  /* the Mocha devoptab a drive is reached through, if any */

/* ---------------------------------------------------------------- paths */

int vfs_dev_of(const char *path)
{
    for (int i = 0; i < DEV_COUNT; i++)
        if (strncmp(path, g_devs[i].prefix, strlen(g_devs[i].prefix)) == 0)
            return i;
    return -1;
}

bool vfs_is_protected(int dev)
{
    return dev == DEV_MLC || dev == DEV_NAND || dev == DEV_SLC;
}

bool vfs_is_virtual(int dev) { (void)dev; return false; }
bool vfs_is_card(int dev) { (void)dev; return false; }

void vfs_shown_path(const char *path, char *out, size_t n)
{
    size_t k = 0;
    if (!n) return;
    for (const char *q = path; *q && k + 1 < n; q++)
        if (!(q[0] == '|' && q[1] == '/')) out[k++] = *q;
    out[k] = '\0';
}

bool vfs_is_archive(const char *path)
{
    return arcfs_is_path(path);
}

bool vfs_is_readonly(const char *path)
{
    int dev = vfs_dev_of(path);
    return arcfs_is_path(path) || (dev >= 0 && g_devs[dev].readonly);
}

const char *vfs_dev_root(int dev)
{
    return g_devs[dev].root;
}

bool vfs_is_root(const char *path)
{
    int d = vfs_dev_of(path);
    return d >= 0 && strcmp(path, vfs_dev_root(d)) == 0;
}

/* "sd:/games/x" -> "fs:/vol/sdcard01/games/x" */
static bool to_real(const char *path, char *out, size_t outsz)
{
    int d = vfs_dev_of(path);
    if (d < 0 || !g_devs[d].real[0])
        return false;
    const char *rel = path + strlen(g_devs[d].prefix);
    int n = snprintf(out, outsz, "%s%s", g_devs[d].real, rel);
    return n > 0 && (size_t)n < outsz;
}

/* The FSA calls want "/vol/..." without the devoptab prefix. Mocha devoptabs are named after
 * their volume: "storage_usb01:/x" -> "/vol/storage_usb01/x". */
static const char *fsa_path(const char *real, char *buf, size_t n)
{
    if (strncmp(real, "fs:", 3) == 0)
        return real + 3;
    const char *colon = strchr(real, ':');
    if (!colon)
        return real;
    snprintf(buf, n, "/vol/%.*s%s", (int)(colon - real), real, colon + 1);
    return buf;
}

bool vfs_os_path(const char *path, char *out, size_t outsz)
{
    char real[VFS_PATH_MAX], buf[VFS_PATH_MAX];
    if (arcfs_is_path(path) || !to_real(path, real, sizeof(real)))
        return false;
    int n = snprintf(out, outsz, "%s", fsa_path(real, buf, sizeof(buf)));
    return n > 0 && (size_t)n < outsz;
}

bool vfs_parent(const char *path, char *out, size_t outsz)
{
    int d = vfs_dev_of(path);
    if (d < 0 || vfs_is_root(path))
        return false;
    snprintf(out, outsz, "%s", path);
    char *bar = strrchr(out, '|');
    if (bar) {
        char *rest = bar + 1;
        while (*rest == '/') rest++;
        if (!*rest) {                       /* top of an archive: back to the folder holding it */
            char tmp[VFS_PATH_MAX * 2];
            *bar = '\0';
            snprintf(tmp, sizeof(tmp), "%s", out);
            return vfs_parent(tmp, out, outsz);
        }
        char *sl = strrchr(rest, '/');
        if (sl && sl[1]) { *sl = '\0'; return true; }
        if (sl) {                           /* trailing slash */
            *sl = '\0';
            sl = strrchr(rest, '/');
            if (sl) { *sl = '\0'; return true; }
        }
        bar[1] = '/'; bar[2] = '\0';
        return true;
    }
    char *slash = strrchr(out, '/');
    if (!slash)
        return false;
    if (slash == strchr(out, '/'))      /* "sd:/name" -> "sd:/" */
        slash[1] = '\0';
    else
        *slash = '\0';
    return true;
}

const char *vfs_basename(const char *path)
{
    const char *s = strrchr(path, '/');
    return (s && s[1]) ? s + 1 : path;
}

bool vfs_join(char *out, size_t outsz, const char *dir, const char *name)
{
    size_t dl = strlen(dir);
    int n = snprintf(out, outsz, "%s%s%s", dir, (dl && dir[dl - 1] == '/') ? "" : "/", name);
    return n > 0 && (size_t)n < outsz;
}

bool vfs_is_within(const char *path, const char *dir)
{
    size_t dl = strlen(dir);
    while (dl > 1 && dir[dl - 1] == '/' && dir[dl - 2] != ':')
        dl--;
    if (strncasecmp(path, dir, dl) != 0)
        return false;
    return path[dl] == '\0' || path[dl] == '/' || dir[dl - 1] == '/';
}

/* ---------------------------------------------------------------- mounting */

static bool dir_exists(const char *real)
{
    DIR *d = opendir(real);
    if (!d)
        return false;
    closedir(d);
    return true;
}

static void set_real(int dev, const char *vol)
{
    /* "/vol/sdcard01" or "fs:/vol/sdcard01" -> "fs:/vol/sdcard01" */
    if (strncmp(vol, "fs:", 3) == 0)
        snprintf(g_devs[dev].real, sizeof(g_devs[dev].real), "%s", vol);
    else
        snprintf(g_devs[dev].real, sizeof(g_devs[dev].real), "fs:%s", vol);
    size_t l = strlen(g_devs[dev].real);
    while (l > 3 && g_devs[dev].real[l - 1] == '/')
        g_devs[dev].real[--l] = '\0';
}


/* An app may lack permission for a system volume. Aroma's Mocha can then reach it through an
 * unlocked client, as a devoptab named after the volume. */
static bool mocha_try(const char *vol, const char *devpath)
{
    char mnt[32], root[32];
    snprintf(mnt, sizeof(mnt), "/vol/%s", vol);
    snprintf(root, sizeof(root), "%s:/", vol);
    if (Mocha_MountFS(vol, devpath, mnt) != MOCHA_RESULT_SUCCESS)
        return false;
    /* Mocha registers the devoptab even when nothing is mounted there. */
    if (dir_exists(root))
        return true;
    Mocha_UnmountFS(vol);
    return false;
}

/* devpath mounts the volume when nothing has yet; Cafe OS leaves both NANDs unmounted. */
static bool attach_vol(int dev, const char *vol, const char *devpath)
{
    vfs_dev *d = &g_devs[dev];
    snprintf(d->real, sizeof(d->real), "fs:/vol/%s", vol);
    if (dir_exists(d->real))
        return true;
    if (mocha_ready && (mocha_try(vol, NULL) || (devpath && mocha_try(vol, devpath)))) {
        snprintf(mocha_name[dev], sizeof(mocha_name[dev]), "%s", vol);
        snprintf(d->real, sizeof(d->real), "%s:", vol);
        return true;
    }
    d->real[0] = '\0';
    return false;
}

static bool usbfat_on[USB_SLOTS], usbntfs_on[USB_SLOTS];
static char usb_dev_name[USB_SLOTS][32];     /* "USB Drive N", or which drive a further partition is on */

static bool usb_extra[USB_SLOTS];             /* a further partition of another drive */
static int32_t raw_h[USB_SLOTS];
static bool raw_on[USB_SLOTS];
static u64 raw_bytes[USB_SLOTS];
static u8 *raw_buf;                            /* 64-byte aligned, RAW_IO sectors */
#define RAW_IO 128

static bool raw_open(int s)
{
    if (raw_on[s]) return true;
    if (!fsa_ready || !mocha_ready || (!raw_buf && !(raw_buf = memalign(0x40, RAW_IO * 512)))) return false;
    char dev[24];
    snprintf(dev, sizeof(dev), "/dev/usb%02d", s + 1);
    if (FSAEx_RawOpenEx(fsa_client, dev, &raw_h[s]) < 0) return false;
    raw_on[s] = true;
    FSADeviceInfo info;
    raw_bytes[s] = FSAGetDeviceInfo(fsa_client, dev, &info) == (FSError)FS_STATUS_OK
                   ? info.deviceSizeInSectors * (info.deviceSectorSize ? info.deviceSectorSize : 512) : 0;
    if (!raw_bytes[s] && FSAEx_RawReadEx(fsa_client, raw_buf, 512, 1, 0, raw_h[s]) >= 0 && !memcmp(raw_buf, "WBFS", 4))
        raw_bytes[s] = (u64)(raw_buf[4] << 24 | raw_buf[5] << 16 | raw_buf[6] << 8 | raw_buf[7]) << raw_buf[8];
    return true;
}

static void raw_close_all(void)
{
    for (int s = 0; s < USB_SLOTS; s++) {
        if (raw_on[s]) FSAEx_RawCloseEx(fsa_client, raw_h[s]);
        raw_on[s] = false;
        raw_bytes[s] = 0;
    }
}

u64 vfs_usb_raw_size(int slot)
{
    return slot >= 0 && slot < USB_SLOTS && raw_open(slot) ? raw_bytes[slot] : 0;
}

bool vfs_usb_raw_read(int slot, u64 off, void *buf, u32 len)
{
    if (!vfs_usb_raw_size(slot)) return false;
    u8 *out = buf;
    while (len) {
        u64 lba = off >> 9;
        u32 in = off & 511, n = (in + len + 511) >> 9;
        if (n > RAW_IO) n = RAW_IO;
        if (FSAEx_RawReadEx(fsa_client, raw_buf, 512, n, lba, raw_h[slot]) < 0) return false;
        u32 k = n * 512 - in < len ? n * 512 - in : len;
        memcpy(out, raw_buf + in, k);
        out += k, off += k, len -= k;
    }
    return true;
}

bool vfs_drive_write(void *slot, u64 lba, u32 n, const void *buf)
{
    int s = (int)(intptr_t)slot;
    if (!raw_open(s)) return false;
    const u8 *p = buf;
    while (n) {                                  /* the formatter's buffers are 64-byte aligned already */
        u32 k = n < RAW_IO ? n : RAW_IO;
        if (FSAEx_RawWriteEx(fsa_client, (void *)p, 512, k, lba, raw_h[s]) < 0) return false;
        p += k * 512, lba += k, n -= k;
    }
    return true;
}

/* The Wii U's own disc drive, read raw through Mocha as wudump does: 0x8000 byte sectors, the disc key from the
 * drive (ODM). Cafe OS only mounts a game disc for the game itself, so its files are read through the WUD
 * reader (wiiu_install.c) and shown as disc:/. */
static int32_t odd_h;
static bool odd_on;

bool vfs_odd_open(void)
{
    if (odd_on) return true;
    if (!fsa_ready || !mocha_ready) return false;
    if (FSAEx_RawOpenEx(fsa_client, "/dev/odd01", &odd_h) < 0) return false;
    odd_on = true;
    return true;
}

void vfs_odd_close(void)
{
    if (odd_on) FSAEx_RawCloseEx(fsa_client, odd_h);
    odd_on = false;
}

/* buf 64-byte aligned, n sectors of VFS_ODD_SECTOR */
bool vfs_odd_read(u32 sector, u32 n, void *buf)
{
    return odd_on && FSAEx_RawReadEx(fsa_client, buf, VFS_ODD_SECTOR, n, sector, odd_h) >= 0;
}

bool vfs_odd_disc_key(u8 key[16])
{
    WUDDiscKey k;
    if (!mocha_ready || Mocha_ODMGetDiscKey(&k) != MOCHA_RESULT_SUCCESS) return false;
    memcpy(key, k.key, 16);
    memset(&k, 0, sizeof(k));
    return true;
}

static bool sdfat_on, sdntfs_on;

/* Cafe OS only mounts FAT32 cards: an exFAT, NTFS or ext card is read through Mocha's raw sector access by the
 * USB drives' own drivers. FAT is left to Cafe OS even then, so two drivers never share a card. */
static void mount_sd(void)
{
    vfs_dev *d = &g_devs[DEV_SD];
    d->mounted = false;
    d->real[0] = '\0';
    d->note[0] = '\0';
    d->fat = false;
    d->exfat = false;
    d->readonly = false;
    const char *mp = WHBMountSdCard() ? WHBGetSdCardMountPath() : NULL;
    if (mp && *mp) {
        set_real(DEV_SD, mp);
        d->mounted = d->fat = dir_exists(d->real);
    }
    if (!d->mounted && fsa_ready && mocha_ready) {
        int fs = usbfat_mount_dev(fsa_client, "/dev/sdcard01", "sdfat", false);
        if (fs != USBFAT_NONE) {
            sdfat_on = d->mounted = true;
            d->exfat = fs == USBFAT_EXFAT;
            d->readonly = fs >= USBFAT_EXT2;
            snprintf(d->real, sizeof(d->real), "sdfat:");
            if (fs >= USBFAT_EXT2)
                snprintf(d->note, sizeof(d->note), "ext%d  read-only", fs - USBFAT_EXT2 + 2);
            else
                snprintf(d->note, sizeof(d->note), "exFAT");
        } else {
            int nt = usbntfs_mount_dev(fsa_client, USBNTFS_SD_SLOT, "/dev/sdcard01", "sdntfs");
            if (nt == USBNTFS_MOUNTED) {
                sdntfs_on = d->mounted = d->exfat = true;
                snprintf(d->real, sizeof(d->real), "sdntfs:");
                snprintf(d->note, sizeof(d->note), "NTFS");
            } else if (nt != USBNTFS_NONE) {
                snprintf(d->note, sizeof(d->note), "%s",
                         nt == USBNTFS_DIRTY ? "NTFS: shut Windows down fully" : "NTFS: can't mount");
            }
        }
    }
    if (d->mounted || d->note[0])
        return;
    FSADeviceInfo info;
    if (!fsa_ready || FSAGetDeviceInfo(fsa_client, "/dev/sdcard01", &info) != (FSError)FS_STATUS_OK)
        snprintf(d->note, sizeof(d->note), "no SD card (insert one, then Remount)");
    else if (!mocha_ready || sdlock_last == SDLOCK_UNKNOWN_MOCHA)
        snprintf(d->note, sizeof(d->note), "not FAT32, and this Mocha can't open it");
    else if (sdlock_last == SDLOCK_REFUSED)
        snprintf(d->note, sizeof(d->note), "not FAT32, and the card wouldn't open");
    else
        snprintf(d->note, sizeof(d->note), "unreadable");
}

static void sd_count_join(void);

static void detach_all(void)
{
    sd_count_join();
    arcfs_unpin_all();
    usbcd_close();
    raw_close_all();
    vfs_odd_close();
    for (int i = 0; i < DEV_COUNT; i++) {
        if (mocha_name[i][0])
            Mocha_UnmountFS(mocha_name[i]);
        mocha_name[i][0] = '\0';
    }
    for (int i = 0; i < USB_SLOTS; i++) {
        char name[16];
        snprintf(name, sizeof(name), "usbfat%d", i + 1);
        if (usbfat_on[i])
            usbfat_unmount(name);
        usbfat_on[i] = false;
        snprintf(name, sizeof(name), "usbntfs%d", i + 1);
        if (usbntfs_on[i])
            usbntfs_unmount(i, name);
        usbntfs_on[i] = false;
    }
    if (sdfat_on)
        usbfat_unmount("sdfat");
    if (sdntfs_on)
        usbntfs_unmount(USBNTFS_SD_SLOT, "sdntfs");
    sdfat_on = sdntfs_on = false;
}

/* Cafe OS mounts a Wii U-formatted drive as /vol/storage_usb01; external01 is the SD card. */
static void mount_usb(void)
{
    for (int i = 0; i < USB_SLOTS; i++) {
        char vol[16];
        vfs_dev *d = &g_devs[DEV_USB0 + i];
        snprintf(vol, sizeof(vol), "storage_usb%02d", i + 1);
        d->mounted = attach_vol(DEV_USB0 + i, vol, NULL);
        snprintf(usb_dev_name[i], sizeof(usb_dev_name[i]), "USB Drive %d", i + 1);
        d->name = usb_dev_name[i];
        d->note[0] = '\0';
        d->fat = false;
        d->readonly = false;
        d->always_show = false;
        usb_extra[i] = false;
        /* Only a slot Cafe OS didn't mount as WFS is opened raw. */
        char name[16];
        snprintf(name, sizeof(name), "usbfat%d", i + 1);
        int fs = !d->mounted && fsa_ready && mocha_ready ? usbfat_mount(fsa_client, i, name) : USBFAT_NONE;
        if (fs != USBFAT_NONE) {
            usbfat_on[i] = true;
            d->mounted = true;
            d->fat = fs == USBFAT_FAT;
            d->readonly = fs >= USBFAT_EXT2;
            snprintf(d->real, sizeof(d->real), "%s:", name);
            if (fs >= USBFAT_EXT2)
                snprintf(d->note, sizeof(d->note), "ext%d  read-only", fs - USBFAT_EXT2 + 2);
            else
                snprintf(d->note, sizeof(d->note), "%s", fs == USBFAT_EXFAT ? "exFAT" : "FAT32");
        }
        snprintf(name, sizeof(name), "usbntfs%d", i + 1);
        int nt = !d->mounted && fsa_ready && mocha_ready ? usbntfs_mount(fsa_client, i, name) : USBNTFS_NONE;
        if (nt == USBNTFS_MOUNTED) {
            usbntfs_on[i] = true;
            d->mounted = true;
            snprintf(d->real, sizeof(d->real), "%s:", name);
            snprintf(d->note, sizeof(d->note), "NTFS");
        } else if (nt != USBNTFS_NONE) {
            d->always_show = true;
            snprintf(d->note, sizeof(d->note), "%s",
                     nt == USBNTFS_DIRTY ? "NTFS: shut Windows down fully" : "NTFS: can't mount");
        }
        if (!d->mounted && !d->note[0] && fsa_ready && mocha_ready && arcfs_mount_wfs(DEV_USB0 + i, i)) {
            /* WBFS, HFS+, a Wii U drive Cafe OS didn't mount...: read-only through the archive readers */
            d->mounted = d->readonly = true;
            const char *k = arcfs_pin_kind(DEV_USB0 + i);
            snprintf(d->note, sizeof(d->note), !strcmp(k, "WBFS") ? "old WBFS format  read-only" : "%.20s  read-only", k);
        }
    }
}

/* A USB CD / DVD drive (Cafe OS doesn't mount those) with an audio CD in it: its tracks in the first free USB slot. */
static void mount_cd(void)
{
    if (!usbcd_find()) return;
    int dev = -1;
    for (int i = 0; i < USB_SLOTS && dev < 0; i++) {
        vfs_dev *d = &g_devs[DEV_USB0 + i];
        if (!d->mounted && !d->note[0] && !d->always_show && !usbfat_on[i] && !usbntfs_on[i]) dev = DEV_USB0 + i;
    }
    if (dev < 0) return;
    vfs_dev *d = &g_devs[dev];
    snprintf(usb_dev_name[dev - DEV_USB0], sizeof(usb_dev_name[0]), "USB CD Drive");
    archive_t *a = arc_cdda_open_slot(0);
    if (a && arcfs_pin(dev, a)) {
        d->mounted = d->readonly = true;
        snprintf(d->note, sizeof(d->note), "Audio CD  read-only");
    } else {
        if (a) archive_close(a);
        d->always_show = true;                      /* the drive is there: say why it shows nothing */
        snprintf(d->note, sizeof(d->note), "%.30s: no audio CD", usbcd_name());
    }
}

/* The game disc in the Wii U's own drive, read through Mocha as disc:/ (wiiu_install.c reads it like a WUD image).
 * With no disc in, the drive doesn't open and disc:/ isn't listed; a disc that can't be read is listed with why. */
static void mount_disc(void)
{
    vfs_dev *d = &g_devs[DEV_DISC];
    d->mounted = d->always_show = false;
    d->readonly = true;
    d->note[0] = '\0';
    if (!fsa_ready || !mocha_ready || !vfs_odd_open()) return;
    char label[40];
    archive_t *a = arc_wud_open_drive(label, sizeof(label));
    if (a && arcfs_pin(DEV_DISC, a)) {
        d->mounted = true;
        snprintf(d->note, sizeof(d->note), "%.24s  read-only", label);
        return;
    }
    if (a) archive_close(a);
    vfs_odd_close();
    d->always_show = true;
    snprintf(d->note, sizeof(d->note), "%.46s", label);
}

/* The first partition of a drive is the drive itself; every further FAT32 / exFAT / NTFS partition takes
 * the next free usbN: entry, listed as "USB Drive 1, part. 2". */
static void mount_usb_extras(void)
{
    for (int i = 0; i < USB_SLOTS; i++) {
        if (!usbfat_on[i] && !usbntfs_on[i])
            continue;
        vfs_dev *main = &g_devs[DEV_USB0 + i];
        if (main->readonly)
            continue;                               /* ext: leave the rest alone */
        usbfat_part parts[USBFAT_MAX_PARTS];
        int n = usbfat_list_parts(fsa_client, i, parts, USBFAT_MAX_PARTS);
        bool main_ntfs = usbntfs_on[i], skipped = false;
        for (int p = 0; p < n; p++) {
            /* the first partition of the main volume's kind is the one already mounted */
            if (!skipped && (parts[p].kind == PART_NTFS) == main_ntfs) {
                skipped = true;
                continue;
            }
            int k = -1;
            for (int j = i + 1; j < USB_SLOTS; j++) {
                vfs_dev *c = &g_devs[DEV_USB0 + j];
                if (!c->mounted && !c->always_show && !c->note[0]) {
                    k = j;
                    break;
                }
            }
            if (k < 0)
                return;
            vfs_dev *d = &g_devs[DEV_USB0 + k];
            char name[16];
            bool ok;
            if (parts[p].kind == PART_NTFS) {
                snprintf(name, sizeof(name), "usbntfs%d", k + 1);
                ok = usbntfs_mount_part(fsa_client, i, k, parts[p].start, name) == USBNTFS_MOUNTED;
                usbntfs_on[k] = ok;
            } else {
                snprintf(name, sizeof(name), "usbfat%d", k + 1);
                ok = usbfat_mount_part(fsa_client, i, parts[p].start, name);
                usbfat_on[k] = ok;
            }
            if (!ok)
                continue;
            d->mounted = true;
            usb_extra[k] = true;
            d->fat = parts[p].kind == PART_FAT;
            d->readonly = false;
            snprintf(d->real, sizeof(d->real), "%s:", name);
            snprintf(usb_dev_name[k], sizeof(usb_dev_name[k]), "USB Drive %d, part. %d", i + 1, p + 1);
            d->name = usb_dev_name[k];
            snprintf(d->note, sizeof(d->note), "%s",
                     parts[p].kind == PART_NTFS ? "NTFS" : parts[p].kind == PART_EXFAT ? "exFAT" : "FAT32");
        }
    }
}

static void mount_internal(void)
{
    vfs_dev *mlc = &g_devs[DEV_MLC];
    mlc->mounted = attach_vol(DEV_MLC, "storage_mlc01", NULL);
    if (!mlc->mounted)
        snprintf(mlc->note, sizeof(mlc->note), "not accessible");

    vfs_dev *nand = &g_devs[DEV_NAND];
    nand->mounted = attach_vol(DEV_NAND, "storage_slccmpt01", "/dev/slccmpt01");
    if (!nand->mounted)
        snprintf(nand->note, sizeof(nand->note), "needs system access (Aroma / Mocha)");

    vfs_dev *slc = &g_devs[DEV_SLC];
    slc->mounted = attach_vol(DEV_SLC, "storage_slc01", "/dev/slc01");
    if (!slc->mounted)
        snprintf(slc->note, sizeof(slc->note), "needs system access (Aroma / Mocha)");
}

static void fsa_start(void)
{
    if (fsa_ready)
        return;
    FSAInit();
    fsa_client = FSAAddClient(NULL);
    fsa_ready = fsa_client != 0;
    if (fsa_ready && mocha_ready)
        Mocha_UnlockFSClientEx(fsa_client);
}

/* Counting free space can mean reading a drive's whole allocation bitmap (two seconds for the system's own count on
 * an SD card), so a count is kept until GodModeU changes the drive; Refresh and Remount count again. */
static bool space_stale[DEV_COUNT];

void vfs_space_changed(int dev)
{
    if (dev >= 0 && dev < DEV_COUNT)
        space_stale[dev] = true;
}

void vfs_refresh_space(int dev)
{
    if (dev >= 0 && dev < DEV_COUNT && g_devs[dev].space_known && space_stale[dev])
        vfs_update_space(dev);
}

/* The system's free-space count for the SD card takes about two seconds, so it starts in the background when the
 * card is mounted, on a client of its own, and the first open waits only for what's left of it. */
static OSThread sd_count_thread;
static bool sd_count_started, sd_count_ok;
static u64 sd_count_free, sd_count_total;

static int sd_count_main(int argc, const char **argv)
{
    (void)argc; (void)argv;
    char buf[VFS_PATH_MAX];
    const char *fp = fsa_path(g_devs[DEV_SD].real, buf, sizeof(buf));
    FSAClientHandle c = FSAAddClient(NULL);
    if (c < 0) return 0;
    FSADeviceInfo info;
    u64 freeb = 0;
    if (FSAGetFreeSpaceSize(c, fp, &freeb) == (FSError)FS_STATUS_OK &&
        FSAGetDeviceInfo(c, fp, &info) == (FSError)FS_STATUS_OK) {
        sd_count_free = freeb;
        sd_count_total = (u64)info.deviceSizeInSectors * info.deviceSectorSize;
        sd_count_ok = sd_count_total > 0;
    }
    FSADelClient(c);
    return 0;
}

static void sd_count_join(void)
{
    if (!sd_count_started) return;
    int r;
    OSJoinThread(&sd_count_thread, &r);
    sd_count_started = false;
}

static void sd_count_begin(void)
{
    static u8 *stack;
    sd_count_join();
    sd_count_ok = false;
    if (!stack) stack = memalign(16, 0x4000);
    if (stack && OSCreateThread(&sd_count_thread, (OSThreadEntryPointFn)sd_count_main, 0, NULL, stack + 0x4000, 0x4000, 20,
                                OS_THREAD_ATTRIB_AFFINITY_ANY)) {
        sd_count_started = true;
        OSResumeThread(&sd_count_thread);
    }
}

void vfs_update_space(int dev)
{
    vfs_dev *d = &g_devs[dev];
    bool own = (dev >= DEV_USB0 && dev < DEV_USB0 + USB_SLOTS && (usbfat_on[dev - DEV_USB0] || usbntfs_on[dev - DEV_USB0])) ||
               (dev == DEV_SD && (sdfat_on || sdntfs_on));
    if (d->mounted && d->space_known && !space_stale[dev])
        return;
    space_stale[dev] = false;
    d->space_known = false;
    if (!d->mounted)
        return;
    if (own) {
        char root[24];
        struct statvfs sv;
        snprintf(root, sizeof(root), "%s/", d->real);
        if (statvfs(root, &sv) != 0)
            return;
        d->total = (u64)sv.f_blocks * sv.f_frsize;
        d->free = (u64)sv.f_bfree * sv.f_frsize;
        d->space_known = d->total > 0;
        return;
    }
    if (dev == DEV_SD && sd_count_started) {
        sd_count_join();
        if (sd_count_ok) {
            d->total = sd_count_total;
            d->free = sd_count_free;
            d->space_known = true;
            return;
        }
    }
    if (!fsa_ready)
        return;
    char buf[VFS_PATH_MAX];
    const char *fp = fsa_path(d->real, buf, sizeof(buf));
    u64 freeb = 0;
    FSADeviceInfo info;
    if (FSAGetFreeSpaceSize(fsa_client, fp, &freeb) != (FSError)FS_STATUS_OK)
        return;
    if (FSAGetDeviceInfo(fsa_client, fp, &info) != (FSError)FS_STATUS_OK)
        return;
    d->total = (u64)info.deviceSizeInSectors * info.deviceSectorSize;
    d->free = freeb;
    d->space_known = d->total > 0;
}

const char *vfs_foreign_fs(int dev)
{
    if (dev < DEV_USB0 || dev >= DEV_USB0 + USB_SLOTS) return NULL;     /* the SD card holds Aroma: FAT32 already */
    int s = dev - DEV_USB0;
    vfs_dev *d = &g_devs[dev];
    if (usb_extra[s]) return NULL;
    if (arcfs_dev_pinned(dev)) return strcmp(arcfs_pin_kind(dev), "WFS") ? arcfs_pin_kind(dev) : NULL;
    if (usbntfs_on[s]) return "NTFS";
    if (usbfat_on[s]) return d->fat ? NULL : d->readonly ? "ext" : "exFAT";
    if (d->mounted) return NULL;                                            /* Wii U formatted, mounted by Cafe OS */
    if (d->note[0]) return "NTFS";                                          /* NTFS that wouldn't mount */
    return raw_open(s) ? "unreadable" : NULL;
}

u64 vfs_drive_sectors(int dev)
{
    return vfs_usb_raw_size(dev - DEV_USB0) >> 9;
}

void vfs_unmount_all(void)
{
    arcfs_flush();
    detach_all();
}

static void mount_all(void)
{
    detach_all();
    mount_sd();
    mount_usb();
    mount_usb_extras();
    mount_cd();
    mount_disc();
    mount_internal();
    /* Counted when a drive is opened, not for every drive at startup. */
    for (int i = 0; i < DEV_COUNT; i++)
        g_devs[i].space_known = false;
    if (g_devs[DEV_SD].mounted && !sdfat_on && !sdntfs_on && fsa_ready)
        sd_count_begin();
}

void vfs_init(void)
{
    mocha_ready = Mocha_InitLibrary() == MOCHA_RESULT_SUCCESS;
    fsa_start();
    mount_all();
}

void vfs_remount(void)
{
    arcfs_flush();
    WHBUnmountSdCard();
    mount_all();
}

void vfs_shutdown(void)
{
    arcfs_flush();
    WHBUnmountSdCard();
    detach_all();
    for (int i = 0; i < DEV_COUNT; i++)
        g_devs[i].mounted = false;
    if (fsa_ready) {
        FSADelClient(fsa_client);
        fsa_ready = false;
    }
    if (mocha_ready) {
        Mocha_DeInitLibrary();
        mocha_ready = false;
    }
}

/* ---------------------------------------------------------------- listing */

static int entry_cmp(const void *a, const void *b)
{
    const vfs_entry *x = a, *y = b;
    if (x->is_dir != y->is_dir)
        return x->is_dir ? -1 : 1;
    return strcasecmp(x->name, y->name);
}

bool vfs_list(const char *path, vfs_entry **out, int *count)
{
    *out = NULL;
    *count = 0;
    int dev = vfs_dev_of(path);
    if (dev < 0 || !g_devs[dev].mounted)
        return false;

    if (arcfs_is_path(path)) {
        if (!arcfs_list(path, out, count))
            return false;
        if (*count > 1)
            qsort(*out, *count, sizeof(vfs_entry), entry_cmp);
        return true;
    }

    char real[VFS_PATH_MAX];
    if (!to_real(path, real, sizeof(real)))
        return false;
    DIR *dir = opendir(real);
    if (!dir)
        return false;

    int cap = 0, n = 0;
    vfs_entry *list = NULL;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 64;
            vfs_entry *nl = realloc(list, cap * sizeof(vfs_entry));
            if (!nl) {
                free(list);
                closedir(dir);
                return false;
            }
            list = nl;
        }
        vfs_entry *e = &list[n];
        memset(e, 0, sizeof(*e));
        snprintf(e->name, sizeof(e->name), "%s", de->d_name);
        char child[VFS_PATH_MAX];
        struct stat st;
        if (vfs_join(child, sizeof(child), real, de->d_name) && stat(child, &st) == 0) {
            e->is_dir = S_ISDIR(st.st_mode);
            e->size = e->is_dir ? 0 : (u64)st.st_size;
        }
        n++;
    }
    closedir(dir);

    if (n > 1)
        qsort(list, n, sizeof(vfs_entry), entry_cmp);
    *out = list;
    *count = n;
    return true;
}

/* Files the operating systems drop on FAT volumes: not worth showing. */
bool vfs_is_hidden_name(const char *name)
{
    static const char *const junk[] = {
        "thumbs.db", "desktop.ini", ".ds_store", "system volume information", "$recycle.bin",
        ".trashes", ".spotlight-v100", ".fseventsd", ".temporaryitems", ".apdisk",
        "__macosx", "ehthumbs.db", "found.000",
    };
    if (name[0] == '.')                             /* dotfiles: .DS_Store, ._*, .Trashes, ... */
        return true;
    for (size_t i = 0; i < sizeof(junk) / sizeof(junk[0]); i++)
        if (!strcasecmp(name, junk[i]))
            return true;
    return false;
}

bool vfs_list_visible(const char *path, vfs_entry **out, int *count)
{
    if (!vfs_list(path, out, count))
        return false;
    if (arcfs_is_path(path))
        return true;
    int k = 0;
    for (int i = 0; i < *count; i++)
        if (!vfs_is_hidden_name((*out)[i].name))
            (*out)[k++] = (*out)[i];
    *count = k;
    return true;
}

bool vfs_stat(const char *path, bool *is_dir, u64 *size)
{
    int dev = vfs_dev_of(path);
    if (dev < 0 || !g_devs[dev].mounted)
        return false;
    if (vfs_is_root(path)) {
        if (is_dir) *is_dir = true;
        if (size) *size = 0;
        return true;
    }
    if (arcfs_is_path(path))
        return arcfs_stat(path, is_dir, size);
    char real[VFS_PATH_MAX];
    if (!to_real(path, real, sizeof(real)))
        return false;
    struct stat st;
    if (stat(real, &st) != 0)
        return false;
    if (is_dir) *is_dir = S_ISDIR(st.st_mode);
    if (size) *size = S_ISDIR(st.st_mode) ? 0 : (u64)st.st_size;
    return true;
}

bool vfs_exists(const char *path)
{
    return vfs_stat(path, NULL, NULL);
}

/* ---------------------------------------------------------------- modify */

/* Callers ask for the Konami code first; this keeps a locked drive unwritable even if one forgets. */
static bool unlocked_for_write(const char *path)
{
    int dev = vfs_dev_of(path);
    if (dev >= 0 && g_devs[dev].readonly) {
        g_write_err = "Read-only drive (ext)";
        return false;
    }
    if (risk_dev_writable(dev))
        return true;
    g_write_err = "Protected drive is locked (Konami code not entered)";
    return false;
}

bool vfs_mkdir(const char *path)
{
    g_write_err = NULL;
    int dev = vfs_dev_of(path);
    char real[VFS_PATH_MAX];
    if (dev < 0 || arcfs_is_path(path) || !unlocked_for_write(path) || !to_real(path, real, sizeof(real)))
        return false;
    arcfs_flush();
    vfs_space_changed(dev);
    return mkdir(real, 0777) == 0;
}

bool vfs_remove(const char *path, bool is_dir)
{
    g_write_err = NULL;
    char real[VFS_PATH_MAX];
    if (arcfs_is_path(path) || !unlocked_for_write(path) || !to_real(path, real, sizeof(real)))
        return false;
    arcfs_flush();
    vfs_space_changed(vfs_dev_of(path));
    if (is_dir ? rmdir(real) == 0 : unlink(real) == 0)
        return true;
    /* FAT refuses to delete a read-only entry: make it writable and try again */
    char buf[VFS_PATH_MAX];
    if (!fsa_ready || FSAChangeMode(fsa_client, fsa_path(real, buf, sizeof(buf)), 0x666) != (FSError)FS_STATUS_OK)
        return false;
    return is_dir ? rmdir(real) == 0 : unlink(real) == 0;
}

bool vfs_rename(const char *from, const char *to)
{
    g_write_err = NULL;
    int a = vfs_dev_of(from), b = vfs_dev_of(to);
    if (a < 0 || a != b || arcfs_is_path(from) || arcfs_is_path(to) || !unlocked_for_write(from))
        return false;
    char rf[VFS_PATH_MAX], rt[VFS_PATH_MAX];
    if (!to_real(from, rf, sizeof(rf)) || !to_real(to, rt, sizeof(rt)))
        return false;
    arcfs_flush();
    vfs_space_changed(a);
    return rename(rf, rt) == 0;
}

/* ---------------------------------------------------------------- files */

bool vfs_open_read(vfs_file *f, const char *path)
{
    memset(f, 0, sizeof(*f));
    f->dev = vfs_dev_of(path);
    if (f->dev < 0)
        return false;
    if (arcfs_is_path(path))
        return arcfs_open(f, path);
    char real[VFS_PATH_MAX];
    if (!to_real(path, real, sizeof(real)))
        return false;
    f->fp = fopen(real, "rb");
    if (!f->fp)
        return false;
    /* off_t is 64 bits: images over 2 GiB read to their end */
    if (fseeko(f->fp, 0, SEEK_END) != 0) {
        fclose(f->fp);
        f->fp = NULL;
        return false;
    }
    off_t sz = ftello(f->fp);
    if (sz < 0) {
        fclose(f->fp);
        f->fp = NULL;
        return false;
    }
    f->size = (u64)sz;
    fseeko(f->fp, 0, SEEK_SET);
    return true;
}

bool vfs_open_write(vfs_file *f, const char *path)
{
    memset(f, 0, sizeof(*f));
    f->dev = vfs_dev_of(path);
    g_write_err = NULL;
    if (arcfs_is_path(path) || f->dev < 0 || !unlocked_for_write(path))
        return false;
    char real[VFS_PATH_MAX];
    if (!to_real(path, real, sizeof(real)))
        return false;
    arcfs_flush();
    vfs_space_changed(f->dev);
    f->fp = fopen(real, "wb");
    return f->fp != NULL;
}

/* wut reports 512-byte blocks, so stdio would split every copy chunk into 512-byte requests. */
void vfs_unbuffered(vfs_file *f)
{
    if (f->fp)
        setvbuf(f->fp, NULL, _IONBF, 0);
}

s32 vfs_read(vfs_file *f, void *buf, u32 len)
{
    ui_busy_tick();
    if (f->arc)
        return arcfs_read(f, buf, len);
    size_t n = fread(buf, 1, len, f->fp);
    /* the error flag is cleared, as stdio would otherwise fail every later read too, even after a
     * seek: a looping stream would go silent after one bad read near the end of the file */
    if (ferror(f->fp)) {
        clearerr(f->fp);
        return -1;
    }
    return (s32)n;
}

s32 vfs_write(vfs_file *f, const void *buf, u32 len)
{
    if (f->arc)
        return -1;
    size_t n = fwrite(buf, 1, len, f->fp);
    return (n == len) ? (s32)n : -1;
}

bool vfs_seek(vfs_file *f, u64 off)
{
    if (f->arc)
        return arcfs_seek(f, off);
    clearerr(f->fp);
    return fseeko(f->fp, (off_t)off, SEEK_SET) == 0;
}

bool vfs_close_checked(vfs_file *f)
{
    if (f->arc) {
        arcfs_close(f);
        return true;
    }
    bool ok = true;
    if (f->fp) {
        if (fflush(f->fp) != 0)
            ok = false;
        if (fclose(f->fp) != 0)
            ok = false;
    }
    f->fp = NULL;
    return ok;
}

void vfs_close(vfs_file *f)
{
    vfs_close_checked(f);
}
