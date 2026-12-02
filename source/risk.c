#include <stdio.h>
#include <ctype.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/stat.h>
#include <coreinit/time.h>

#include "risk.h"
#include "ui.h"
#include "input.h"
#include "vfs.h"

static u32 g_unlocked;      /* one bit per protected drive, so each asks for its own code */
static bool g_forced;       /* persistent "always unlocked" switch */
static bool g_slc_warned;   /* the Wii U NAND's own warning, once per session */
static bool g_hax_warned;   /* ISFShax's folder on the Wii U NAND, once per session */

bool risk_any_unlocked(void) { return g_unlocked || g_forced; }
bool risk_dev_unlocked(int dev) { return g_forced || (dev >= 0 && (g_unlocked & (1u << dev))); }
bool risk_dev_writable(int dev)
{
    return !vfs_is_protected(dev) || (risk_dev_unlocked(dev) && (dev != DEV_SLC || g_slc_warned));
}
bool risk_forced(void) { return g_forced; }
void risk_lock(void) { g_unlocked = 0; g_slc_warned = false; }

static const u32 KONAMI[10] = {
    WPAD_BUTTON_UP, WPAD_BUTTON_UP, WPAD_BUTTON_DOWN, WPAD_BUTTON_DOWN,
    WPAD_BUTTON_LEFT, WPAD_BUTTON_RIGHT, WPAD_BUTTON_LEFT, WPAD_BUTTON_RIGHT,
    WPAD_BUTTON_B, WPAD_BUTTON_A,
};
static const char *const KONAMI_GLYPH[10] = { "UP", "UP", "DOWN", "DOWN", "LEFT", "RIGHT", "LEFT", "RIGHT", "B", "A" };

/* Full-screen warning followed by the Konami code. `lines` are the warning
 * text, `title` the red banner. HOME cancels. */
static void draw_gate(const char *title, const char *const *lines, int n, int progress)
{
    int cols = ui_cols();
    ui_clear();
    ui_bg(C_RED);
    ui_color(C_WHITE, true);
    ui_field(0, 0, cols - 1, " !!!  %s  !!!", title);
    ui_reset();

    int r = 2;
    for (int i = 0; i < n; i++) {
        ui_color(i == 0 ? C_RED : C_WHITE, i == 0);
        ui_field(r++, 1, cols - 2, "%s", lines[i]);
    }
    r++;
    ui_color(C_YELLOW, true);
    ui_field(r++, 1, cols - 2, "If you understand and accept this, enter the code:");
    r++;

    int width = -1;
    for (int i = 0; i < 10; i++)
        width += (int)strlen(KONAMI_GLYPH[i]) + 3;
    ui_goto(r, (cols - width) / 2);
    for (int i = 0; i < 10; i++) {
        ui_reset();
        if (i < progress)
            ui_bg(C_GREEN);
        ui_color(C_WHITE, true);
        printf("[%s]", KONAMI_GLYPH[i]);
        ui_reset();
        putchar(' ');
    }
    ui_reset();
    ui_color(C_CYAN, true);
    ui_field(r + 2, 1, cols - 2, "D-Pad, then B and A.  A wrong button starts over.");
    ui_field(r + 3, 1, cols - 2, "HOME: cancel");
    ui_reset();
}

static bool konami_gate(const char *title, const char *const *lines, int n)
{
    int progress = 0;
    draw_gate(title, lines, n, progress);
    const u32 mask = WPAD_BUTTON_UP | WPAD_BUTTON_DOWN | WPAD_BUTTON_LEFT |
                     WPAD_BUTTON_RIGHT | WPAD_BUTTON_A | WPAD_BUTTON_B | WPAD_BUTTON_HOME;
    while (progress < 10) {
        u32 p = DetectInput(IN_DOWN) & mask;
        if (!p)
            continue;
        if (p & WPAD_BUTTON_HOME)
            return false;
        if (p == KONAMI[progress])
            progress++;
        else
            progress = (p == KONAMI[0]) ? 1 : 0;
        draw_gate(title, lines, n, progress);
    }
    return true;
}

/* Asked the first time something tries to change this protected drive. */
bool risk_ensure_unlocked(int dev)
{
    if (risk_dev_unlocked(dev))
        return true;
    char first[96];
    snprintf(first, sizeof(first), "You are about to change the %s, part of the Wii U's protected storage.",
             g_devs[dev].name);
    const char *const lines[] = {
        first,
        "",
        "* A wrong move here can PERMANENTLY BRICK your console.",
        "* Deleting system titles, tickets or the vWii NAND is fatal.",
        "* Make a full NAND or MLC backup BEFORE you continue.",
        "* The vWii NAND is just as fragile as a Wii's.",
        "* No warranty. You are solely responsible for what you do.",
        "* Not sure what a file does? Leave it alone.",
        "* The code unlocks this drive only, until you exit or lock it again.",
    };
    if (!konami_gate("RISKY OPTION - READ THIS", lines, sizeof(lines) / sizeof(lines[0])))
        return false;
    g_unlocked |= 1u << dev;
    return true;
}

/* A broken vWii NAND can be repaired from the Wii U side, but a broken Wii U NAND may leave
 * nothing that boots, so it warns once more, even in forced mode. */
static bool slc_warning(void)
{
    static const char *const lines[] = {
        "You are about to change the Wii U NAND (SLC): the Wii U's own system, not the vWii's.",
        "",
        "* It holds IOSU, the system titles, the boot settings and scfm.img (the MLC's cache).",
        "* If a change here goes wrong, the Wii U may not start at all, so Aroma can't fix it.",
        "* A vWii NAND mistake can be repaired from the Wii U side. This one may not be.",
        "* Recovery then needs ISFShax installed beforehand, or a hardware mod (de_Fuse).",
        "* Back up the SLC first, and only change files you know the purpose of.",
        "",
        "This warning appears once per session, even in forced risky mode.",
    };
    int cols = ui_cols(), rows = ui_rows();
    ui_clear();
    ui_bg(C_RED);
    for (int r = 0; r < rows; r++)
        ui_fill(r, 0, cols, ' ');
    ui_field(1, 2, cols - 4, "!!!  WII U NAND  -  YOUR WII U MAY NEVER START AGAIN  !!!");
    for (int i = 0; i < (int)(sizeof(lines) / sizeof(lines[0])); i++)
        ui_field(4 + i, 2, cols - 4, "%s", lines[i]);
    ui_field(rows - 3, 2, cols - 4, "A  I have a backup, change it          B  Cancel");
    ui_reset();
    for (;;) {
        u32 p = DetectInput(IN_DOWN);
        if (p & WPAD_BUTTON_A)
            return true;
        if (p & (WPAD_BUTTON_B | WPAD_BUTTON_HOME))
            return false;
    }
}

/* ---------------------------------------------------------------- the brick guard
 * vWii NAND changes that leave vWii unable to start are refused outright, Risky Mode or not: the Wii Menu (its
 * contents and the rest of its title), the IOS it runs on, their tickets, /sys (uid.sys, cert.sys...),
 * /shared1 (the shared contents and content.map) and the NAND's top folders themselves. SYSCONF isn't here:
 * without it vWii just runs its initial setup again. */
static u32 sm_ios(void)
{
    static u32 ios;
    if (ios) return ios;
    u8 tmd[0x190];
    vfs_file f;
    if (vfs_open_read(&f, "nand:/title/00000001/00000002/content/title.tmd")) {
        if (vfs_read(&f, tmd, sizeof(tmd)) == (s32)sizeof(tmd)) ios = tmd[0x18B];
        vfs_close(&f);
    }
    if (!ios) ios = 80;                                         /* every vWii Wii Menu runs on IOS80 */
    return ios;
}

static bool under(const char *p, const char *d)
{
    size_t l = strlen(d);
    return !strncmp(p, d, l) && (p[l] == 0 || p[l] == '/');
}

static const char *vwii_reason(const char *p)
{
    static const char *const tops[] = { "", "/", "/title", "/title/00000001", "/ticket", "/ticket/00000001", "/shared2",
                                        "/shared2/sys", "/tmp", "/import", "/meta", "/wfs" };
    for (unsigned i = 0; i < sizeof(tops) / sizeof(tops[0]); i++)
        if (!strcmp(p, tops[i])) return "This is one of the NAND's own top folders.";
    if (under(p, "/title/00000001/00000002") || !strcmp(p, "/ticket/00000001/00000002.tik"))
        return "This is the Wii Menu. Without it vWii can't start.";
    if (under(p, "/sys")) return "This is /sys (uid.sys, cert.sys...), which vWii needs to start.";
    if (under(p, "/shared1")) return "This is /shared1, the contents the Wii Menu and IOS share.";
    char t[48], k[48];
    snprintf(t, sizeof(t), "/title/00000001/%08x", (unsigned)sm_ios());
    snprintf(k, sizeof(k), "/ticket/00000001/%08x.tik", (unsigned)sm_ios());
    if (under(p, t) || !strcmp(p, k)) return "This is the IOS the Wii Menu runs on. Without it vWii can't start.";
    return NULL;
}

/* The Wii U's own storage (project-notes/scratch/wiiu-brick-guard.md has the sources). On the SLC: IOSU,
 * system.xml (which title the Wii U starts), the tickets, SCFM and the rest of sys/ except its logs, tmp, import and
 * hax (ISFShax) folders. On the MLC: every system title in sys/ (the Wii U Menu and Health & Safety, Aroma's host,
 * among them) except the update and import folders, and whatever title system.xml starts, even a game. */
static char boot_dir[48];                   /* that title's folder on the MLC ("/usr/title/00050000/1012c000") */
static bool boot_read;

void risk_boot_title_reload(void)
{
    boot_read = false;
    boot_dir[0] = '\0';
}

static const char *boot_title_dir(void)
{
    if (boot_read) return boot_dir;
    boot_read = true;
    char x[2048];
    vfs_file f;
    s32 n = -1;
    if (vfs_open_read(&f, "slc:/sys/config/system.xml")) {
        n = vfs_read(&f, x, sizeof(x) - 1);
        vfs_close(&f);
    }
    if (n <= 0) return boot_dir;
    x[n] = '\0';
    const char *t = strstr(x, "<default_title_id");
    t = t ? strchr(t, '>') : NULL;
    if (!t) return boot_dir;
    char hi[9], lo[9];
    if (sscanf(t + 1, "%8[0-9a-fA-F]%8[0-9a-fA-F]", hi, lo) != 2 || strlen(hi) != 8 || strlen(lo) != 8) return boot_dir;
    for (int k = 0; k < 8; k++) {
        hi[k] = (char)tolower((unsigned char)hi[k]);
        lo[k] = (char)tolower((unsigned char)lo[k]);
    }
    bool sys = !strcmp(hi, "00050010") || !strcmp(hi, "0005001b") || !strcmp(hi, "00050030");
    snprintf(boot_dir, sizeof(boot_dir), "/%s/title/%s/%s", sys ? "sys" : "usr", hi, lo);
    return boot_dir;
}

/* q: a path below the system volume (/vol/system). */
static const char *slc_core(const char *q)
{
    if (under(q, "/title/00050010/1000400a"))
        return "This is IOSU, the Wii U's operating system (OSv10). Without it the Wii U can't start, and only "
               "ISFShax or hardware can bring it back.";
    if (!strcmp(q, "/config/system.xml"))
        return "This is system.xml, which says what the Wii U starts. A wrong one leaves it starting nothing.";
    if (under(q, "/rights"))
        return "This is the ticket store of every installed title, system titles included.";
    return NULL;
}

static const char *slc_reason(const char *p)
{
    if (!p[0] || !strcmp(p, "/")) return "This is the Wii U NAND's top folder.";
    if (!strcmp(p, "/scfm.img"))
        return "This is scfm.img, the SLC's cache of the MLC. The two have to stay a matching pair.";
    const char *why;
    if (!under(p, "/sys"))                  /* the same files if this drive is the system volume itself */
        return slc_core(p);
    const char *q = p + 4;
    if (!q[0]) return "This is sys, the Wii U's system folder.";
    if ((why = slc_core(q))) return why;
    if (under(q, "/logs") || under(q, "/tmp") || under(q, "/import") || under(q, "/hax")) return NULL;
    return "This is part of the Wii U's system (slc:/sys), which nothing should change by hand.";
}

static const char *mlc_reason(const char *p)
{
    static const char *const tops[] = { "", "/", "/sys", "/sys/title", "/usr" };
    for (unsigned i = 0; i < sizeof(tops) / sizeof(tops[0]); i++)
        if (!strcmp(p, tops[i])) return "This is one of the Wii U storage's own top folders.";
    const char *boot = boot_title_dir();
    if (boot[0] && under(p, boot))
        return "This is the title the Wii U starts (system.xml). Without it the Wii U starts nothing.";
    if (under(p, "/sys/title/00050010/10040000") || under(p, "/sys/title/00050010/10040100") ||
        under(p, "/sys/title/00050010/10040200"))
        return "This is the Wii U Menu. Without it the Wii U can't start.";
    if (under(p, "/sys/title/00050010/1004e000") || under(p, "/sys/title/00050010/1004e100") ||
        under(p, "/sys/title/00050010/1004e200"))
        return "This is Health & Safety, which Aroma starts from (and boots into when autoboot is on).";
    if (!under(p, "/sys") || under(p, "/sys/update") || under(p, "/sys/import")) return NULL;
    return "This is a Wii U system title or system folder (mlc:/sys), which nothing should change by hand.";
}

/* path inside the drive ("/title/..."), lower-case, without a trailing slash */
const char *risk_brick_reason(const char *path)
{
    int dev = vfs_dev_of(path);
    const char *r = strchr(path, ':');
    if (!r || (dev != DEV_NAND && dev != DEV_SLC && dev != DEV_MLC)) return NULL;
    r++;
    char p[256];
    size_t n = 0;
    for (; *r && n < sizeof(p) - 1; r++) {                    /* lower case, repeated slashes collapsed ("nand://title") */
        if (*r == '/' && n && p[n - 1] == '/') continue;
        p[n++] = (char)tolower((unsigned char)*r);
    }
    while (n > 1 && p[n - 1] == '/') n--;
    p[n] = 0;
    return dev == DEV_NAND ? vwii_reason(p) : dev == DEV_SLC ? slc_reason(p) : mlc_reason(p);
}

static bool brick_refused(const char *path, const char *what, const char *more)
{
    const char *why = risk_brick_reason(path);
    if (!why) return false;
    char m[400];
    bool vwii = vfs_dev_of(path) == DEV_NAND;
    snprintf(m, sizeof(m), "GodModeU won't %s this:\n\n%s\n\nThis change could brick %s, so it is refused even in "
             "Risky Mode.%s", what ? what : "change", why, vwii ? "vWii" : "the Wii U", vwii ? more : "");
    ui_message(vwii ? "WOULD BRICK VWII" : "WOULD BRICK THE WII U", C_RED, m);
    return true;
}

bool risk_authorize_brick_only(const char *path, const char *what)
{
    return !brick_refused(path, what, "");
}

bool risk_authorize(const char *path, const char *what)
{
    if (brick_refused(path, what, " (Installing a Wii Menu or IOS WAD is for a WAD manager that checks it first.)"))
        return false;
    int dev = vfs_dev_of(path);
    if (!vfs_is_protected(dev))
        return true;
    if (!risk_ensure_unlocked(dev))
        return false;
    if (dev != DEV_SLC)
        return true;
    if (!g_slc_warned)
        g_slc_warned = slc_warning();
    if (!g_slc_warned)
        return false;
    const char *in = strchr(path, ':');
    if (in && in[1] == '/') in++;
    bool hax = in && !strncasecmp(in + 1, "sys/hax", 7) && (in[8] == '\0' || in[8] == '/');
    if (hax && !g_hax_warned)
        g_hax_warned = ui_confirm("ISFSHAX", C_YELLOW,
                                  "This is ISFShax's folder (minute, its fw.img, plugins), the recovery layer that can "
                                  "bring the Wii U back if its system is ever damaged.\n\nChanging it won't brick the "
                                  "Wii U, but a mistake here can take away your way to unbrick it later.\n\nChange it?");
    return !hax || g_hax_warned;
}

/* ---------------------------------------------------------------- forced mode */

/* The switch lives in a small file on the SD card. */
static bool force_real(const char *sub, char *out, size_t n)
{
    const vfs_dev *d = &g_devs[DEV_SD];
    return d->mounted && snprintf(out, n, "%s/wiiu/apps/GodModeU%s", d->real, sub) < (int)n;
}

void risk_load_forced(void)
{
    char p[VFS_PATH_MAX];
    struct stat st;
    g_forced = force_real("/force.cfg", p, sizeof(p)) && stat(p, &st) == 0;
}

static bool force_store(bool on)
{
    char p[VFS_PATH_MAX];
    if (!force_real("/force.cfg", p, sizeof(p)))
        return false;
    if (!on) {
        struct stat st;
        unlink(p);
        return stat(p, &st) != 0;
    }
    char dir[VFS_PATH_MAX];
    if (force_real("", dir, sizeof(dir))) {
        char up[VFS_PATH_MAX];
        snprintf(up, sizeof(up), "%s/wiiu", g_devs[DEV_SD].real);
        mkdir(up, 0777);
        snprintf(up, sizeof(up), "%s/wiiu/apps", g_devs[DEV_SD].real);
        mkdir(up, 0777);
        mkdir(dir, 0777);
    }
    FILE *f = fopen(p, "wb");
    if (!f)
        return false;
    bool ok = fputs("1\n", f) >= 0;
    return (fclose(f) == 0) && ok;
}

/* Keeps listening until at least `min_ms` after begin, then reports whether the code went in. */
bool risk_startup_poll(u32 min_ms, u64 began_ms)
{
    int progress = 0;
    bool hit = false;
    const u32 mask = WPAD_BUTTON_UP | WPAD_BUTTON_DOWN | WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT | WPAD_BUTTON_A | WPAD_BUTTON_B;
    while (OSTicksToMilliseconds(OSGetSystemTime()) - began_ms < min_ms) {
        u32 p = input_poll_nowait() & mask;     /* waits one frame */
        if (!p)
            continue;
        if (p == KONAMI[progress])
            progress++;
        else
            progress = (p == KONAMI[0]) ? 1 : 0;
        if (progress == 10) {
            hit = true;
            progress = 0;
        }
    }
    return hit;
}

/* Flips the persistent switch; returns false if it could not be saved. */
bool risk_toggle_forced(void)
{
    bool want = !g_forced;
    if (!force_store(want))
        return false;
    g_forced = want;
    return true;
}
