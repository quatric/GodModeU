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

/* path inside the NAND ("/title/..."), lower-case, without a trailing slash */
const char *risk_brick_reason(const char *path)
{
    const char *r = strchr(path, ':');
    if (!r || vfs_dev_of(path) != DEV_NAND) return NULL;
    r++;
    char p[128];
    size_t n = 0;
    for (; *r && n < sizeof(p) - 1; r++) {                    /* lower case, repeated slashes collapsed ("nand://title") */
        if (*r == '/' && n && p[n - 1] == '/') continue;
        p[n++] = (char)tolower((unsigned char)*r);
    }
    while (n > 1 && p[n - 1] == '/') n--;
    p[n] = 0;
    static const char *const tops[] = { "", "/", "/title", "/title/00000001", "/ticket", "/ticket/00000001", "/shared2",
                                        "/shared2/sys", "/tmp", "/import", "/meta", "/wfs" };
    for (unsigned i = 0; i < sizeof(tops) / sizeof(tops[0]); i++)
        if (!strcmp(p, tops[i])) return "This is one of the NAND's own top folders.";
    #define UNDER(d) (!strncmp(p, d, strlen(d)) && (p[strlen(d)] == 0 || p[strlen(d)] == '/'))
    if (UNDER("/title/00000001/00000002") || !strcmp(p, "/ticket/00000001/00000002.tik"))
        return "This is the Wii Menu. Without it vWii can't start.";
    if (UNDER("/sys")) return "This is /sys (uid.sys, cert.sys...), which vWii needs to start.";
    if (UNDER("/shared1")) return "This is /shared1, the contents the Wii Menu and IOS share.";
    char t[48], k[48];
    snprintf(t, sizeof(t), "/title/00000001/%08x", (unsigned)sm_ios());
    snprintf(k, sizeof(k), "/ticket/00000001/%08x.tik", (unsigned)sm_ios());
    if (UNDER(t) || !strcmp(p, k)) return "This is the IOS the Wii Menu runs on. Without it vWii can't start.";
    #undef UNDER
    return NULL;
}

static bool brick_refused(const char *path, const char *what, const char *more)
{
    const char *why = risk_brick_reason(path);
    if (!why) return false;
    char m[400];
    snprintf(m, sizeof(m), "GodModeU won't %s this:\n\n%s\n\nThis change would brick vWii, so it is refused even in "
             "Risky Mode.%s", what ? what : "change", why, more);
    ui_message("WOULD BRICK VWII", C_RED, m);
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
    if (dev == DEV_SLC && !g_slc_warned)
        g_slc_warned = slc_warning();
    return dev != DEV_SLC || g_slc_warned;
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
