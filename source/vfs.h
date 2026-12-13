#ifndef VFS_H
#define VFS_H

#include <stdio.h>
#include <stdbool.h>
#include <gccore.h>
#include <sys/stat.h>

/* One flat namespace for every storage device the Wii U can mount (GodModeWii's interface, so the
 * code shared with it works unchanged):
 *   sd:/path          SD card                         (read / write)
 *   usb1:/..usb8:/    USB drives: Wii U formatted (WFS), or FAT32 / exFAT / NTFS (read / write) and
 *                     ext2/3/4 (read-only) through Mocha's raw sector access, one entry per partition
 *   mlc:/path         Wii U internal storage (MLC)    (protected: Konami code to change anything)
 *   nand:/path        vWii NAND (SLCCMPT)             (protected, 12 character names)
 *   slc:/path         Wii U system NAND (SLC)         (protected, with an extra warning)
 *   disc:/path        the game disc in the Wii U's drive (read-only: its game partition's files)
 * Each drive is reached through its Cafe OS mount point ("fs:/vol/...") via wut's FSA devoptab, or
 * through a Mocha devoptab when the app lacks permission, so the normal stdio calls work on it. GodModeWii's Wii-only drives (Gecko, memory cards, SEEPROM,
 * keys) keep their names below so the shared code compiles, but are never mounted here. */

#define USB_SLOTS 8

enum {
    DEV_SD,
    DEV_USB0,
    DEV_USB1,
    DEV_USB2,
    DEV_USB3,
    DEV_USB4,
    DEV_USB5,
    DEV_USB6,
    DEV_USB7,
    DEV_MLC,
    DEV_NAND,
    DEV_SLC,
    /* GodModeWii's, never present on the Wii U */
    DEV_GCA,
    DEV_GCB,
    DEV_SEEPROM,
    DEV_DISC,
    DEV_MCA,
    DEV_MCB,
    DEV_KEYS,
    DEV_COUNT
};

#define VFS_PATH_MAX 512
/* where GodModeU keeps its settings, as the file browser names it */
#define GMW_DIR "sd:/wiiu/apps/GodModeU"
/* The same folder for fopen and mkdir, through the SD card's system mount as copies are: writing through wut's
 * own sd: device froze the whole console (issue #5). */
#define GMW_SD_REAL "fs:/vol/external01"
#define GMW_REAL GMW_SD_REAL "/wiiu/apps/GodModeU"
/* mkdir for a settings folder, only when it is missing: mkdir on one that exists is how the freeze in #5 started. */
static inline void gmw_mkdir(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0)
        mkdir(path, 0777);
}
#define VFS_NAME_MAX 256
#define NAND_NAME_MAX 12

typedef struct {
    char name[VFS_NAME_MAX];
    bool is_dir;
    u64 size;
} vfs_entry;

typedef struct {
    int dev;
    FILE *fp;
    s32 fd;
    u64 size;
    int vkind;
    u64 pos;       /* archive reads keep their own position */
    u64 base;
    void *ctx;     /* archive entry */
    bool arc;      /* a file inside an archive (read-only) */
} vfs_file;

typedef struct {
    const char *prefix;  /* "sd:" */
    const char *root;    /* "sd:/" */
    const char *name;    /* "SD Card" */
    const char *tag;     /* "SD" */
    bool always_show;    /* listed on the home screen even when not mounted */
    bool mounted;
    bool space_known;
    u64 total;
    u64 free;
    char note[48];
    bool exfat;          /* no 4 GiB file limit */
    bool maybe_wiiu;
    bool ntfs;
    u8 ext;
    char real[VFS_PATH_MAX];  /* "fs:/vol/..." or a Mocha / USB devoptab, "storage_usb01:" (no trailing slash) */
    bool fat;                 /* FAT32, with its 4 GiB file size limit */
    bool readonly;            /* ext2/3/4: mounted read-only */
} vfs_dev;

extern vfs_dev g_devs[DEV_COUNT];
extern bool g_is_vwii;      /* always false on the Wii U side */
extern bool g_is_dolphin;
extern bool g_nand_full;
extern const char *g_write_err; /* why the last write / close failed, if a backend says so */

void vfs_init(void);
void vfs_shutdown(void);
void vfs_remount(void);                 /* re-detect SD / USB / internal storage */
void vfs_update_space(int dev);         /* counts free space if unknown or changed since */
void vfs_space_changed(int dev);        /* count it again next time */
void vfs_refresh_space(int dev);        /* recount a drive already counted, if it changed */

int  vfs_dev_of(const char *path);      /* -1 if unknown */
bool vfs_is_protected(int dev);         /* MLC / NAND / SLC: changing anything asks for the Konami code */
bool vfs_is_virtual(int dev);           /* GodModeWii's virtual drives: none here */
bool vfs_is_card(int dev);
bool vfs_is_readonly(const char *path); /* archives and ext drives are read-only */
bool vfs_is_archive(const char *path);  /* inside an archive: "sd:/a.wad|/x" */
/* The path as the user sees it: "sd:/a.wad|/x" -> "sd:/a.wad/x" (the '|' only marks an archive). */
void vfs_shown_path(const char *path, char *out, size_t n);
const char *vfs_dev_root(int dev);      /* "sd:/" */
bool vfs_is_root(const char *path);     /* "sd:/" */
bool vfs_parent(const char *path, char *out, size_t outsz);
const char *vfs_basename(const char *path);
bool vfs_join(char *out, size_t outsz, const char *dir, const char *name);
bool vfs_is_within(const char *path, const char *dir); /* path == dir or below */
/* The Cafe OS path ("/vol/...") of a vfs path on a real drive, for the system calls that want one. */
bool vfs_os_path(const char *path, char *out, size_t outsz);

bool vfs_list(const char *path, vfs_entry **out, int *count);      /* everything, for copy / delete */
bool vfs_list_visible(const char *path, vfs_entry **out, int *count); /* without OS junk, for display */
bool vfs_is_hidden_name(const char *name);
bool vfs_stat(const char *path, bool *is_dir, u64 *size);
bool vfs_exists(const char *path);
bool vfs_mkdir(const char *path);
bool vfs_remove(const char *path, bool is_dir);   /* empty dirs only */
bool vfs_rename(const char *from, const char *to);

/* Raw sectors of a USB drive Cafe OS, FatFs and NTFS-3G all left alone (WBFS, HFS+, ...), through Mocha. */
bool vfs_usb_raw_read(int slot, u64 off, void *buf, u32 len);
u64 vfs_usb_raw_size(int slot);

/* The Wii U disc drive, raw (Aroma with Mocha): open fails with no disc in it. */
#define VFS_ODD_SECTOR 0x8000
#define VFS_ODD_SIZE   0x5D3A00000ULL     /* a whole Wii U disc, as wudump writes it */
bool vfs_odd_open(void);
void vfs_odd_close(void);
bool vfs_odd_read(u32 sector, u32 n, void *buf);
bool vfs_odd_disc_key(u8 key[16]);

/* Formatting: the file system on a USB drive the Homebrew Launcher and the vWii loaders can't use (exFAT, NTFS,
 * ext, WBFS, unreadable...), or NULL (FAT32, Wii U formatted, a further partition, nothing there). */
const char *vfs_foreign_fs(int dev);
u64 vfs_drive_sectors(int dev);                 /* 512-byte sectors, 0 if unknown */
void vfs_unmount_all(void);                     /* before writing to a drive raw; vfs_remount() after */
bool vfs_drive_write(void *slot, u64 lba, u32 n, const void *buf);   /* slot: (void *)(intptr_t)usb slot */

bool vfs_open_read(vfs_file *f, const char *path);
bool vfs_open_write(vfs_file *f, const char *path);   /* create / truncate */
void vfs_unbuffered(vfs_file *f);                     /* for big sequential copies */
s32  vfs_read(vfs_file *f, void *buf, u32 len);
s32  vfs_write(vfs_file *f, const void *buf, u32 len);
bool vfs_seek(vfs_file *f, u64 off);
void vfs_close(vfs_file *f);
bool vfs_close_checked(vfs_file *f);
static inline void vfs_clone_attrs(const char *from, const char *to) { (void)from; (void)to; }

#endif
