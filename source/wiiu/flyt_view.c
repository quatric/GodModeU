/*
 * The layout viewer on the Wii U: BFLYT layouts drawn in software (wiiufmt/wlayout.c) into the console
 * framebuffer, with the textures and parts found beside them (the archive's timg/ next to its blyt/). The
 * text dump of the panes is one button away.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <malloc.h>
#include <coreinit/time.h>

#include "media.h"
#include "ui.h"
#include "input.h"
#include "pointer.h"
#include "vfs.h"
#include "screen.h"
#include "wiiufmt.h"
#include "wiiufmt/wlayout.h"

#define TOP      48 /* the two text lines above */
#define BOTTOM   32 /* and the key strip below */
#define MAX_FILE (32u << 20)

extern const uint8_t console_font_8x16[4096];

static u8 *load_all(const char *path, u32 *len, u32 min)
{
    vfs_file f;
    if (!vfs_open_read(&f, path)) return NULL;
    if (f.size > MAX_FILE || f.size < min) {
        vfs_close(&f);
        return NULL;
    }
    u32 n = (u32)f.size, got = 0;
    u8 *b = memalign(32, (n + 31) & ~31u);
    while (b && got < n) {
        s32 r = vfs_read(&f, b + got, n - got);
        if (r <= 0) break;
        got += r;
    }
    vfs_close(&f);
    if (b && got != n) {
        free(b);
        return NULL;
    }
    *len = n;
    return b;
}

/* where the layout is: its folder, and the folder above when that is blyt/ */
typedef struct {
    char dir[512], up[512];
} where_t;

static u8 *fetch(void *ctx, const char *name, uint32_t *len)
{
    where_t *w = ctx;
    const char *tries[] = {"%s/timg/%s", "%s/%s", "%s/timg/%s", "%s/blyt/%s", "%s/%s"};
    const char *base[] = {w->up, w->dir, w->dir, w->up, w->up};
    char p[1024];
    for (int i = 0; i < 5; i++) {
        if (!base[i][0]) continue;
        snprintf(p, sizeof(p), tries[i], base[i], name);
        u32 n;
        u8 *b = load_all(p, &n, 8);
        if (b) {
            *len = n;
            return b;
        }
    }
    return NULL;
}

#define MAX_ANIMS 64

/* The layout's animations: the .bflan files of the anim/ folder beside blyt/ that move something in it, and
 * their file names. */
static int find_anims(const where_t *w, const wlayout_t *l, wlanim_t **out, char (*names)[64], int max)
{
    if (!w->up[0]) return 0;
    char dir[600];
    snprintf(dir, sizeof(dir), "%s/anim", w->up);
    vfs_entry *e = NULL;
    int cnt = 0, n = 0;
    if (!vfs_list(dir, &e, &cnt)) return 0;
    for (int i = 0; i < cnt && n < max; i++) {
        size_t nl = strlen(e[i].name);
        if (e[i].is_dir || nl < 6 || strcasecmp(e[i].name + nl - 6, ".bflan")) continue;
        char p[1024];
        snprintf(p, sizeof(p), "%s/%s", dir, e[i].name);
        u32 len;
        u8 *b = load_all(p, &len, 0x14);
        if (!b) continue;
        const char *err;
        wlanim_t *a = wlanim_load(b, len, &err);
        free(b);
        if (!a) continue;
        if (!wlayout_anim_matches(l, a)) {
            wlanim_free(a);
            continue;
        }
        snprintf(names[n], sizeof(names[n]), "%s", e[i].name);
        out[n++] = a;
    }
    free(e);
    return n;
}

/* ITU-R BT.601, TV ranges, as the image viewer converts */
static u32 yuy2_pair(const u8 *a, const u8 *b)
{
    int y0 = 16 + ((66 * a[0] + 129 * a[1] + 25 * a[2] + 128) >> 8);
    int y1 = 16 + ((66 * b[0] + 129 * b[1] + 25 * b[2] + 128) >> 8);
    int r = (a[0] + b[0]) / 2, g = (a[1] + b[1]) / 2, bl = (a[2] + b[2]) / 2;
    int u = 128 + ((-38 * r - 74 * g + 112 * bl + 128) >> 8);
    int v = 128 + ((112 * r - 94 * g - 18 * bl + 128) >> 8);
    return (u32)y0 << 24 | (u32)u << 16 | (u32)y1 << 8 | (u32)v;
}

/* w x h on screen; half: rgb holds it at half the size, each pixel shown 2 x 2 */
static void show(const u8 *rgb, int w, int h, bool half)
{
    int fw, fh;
    u8 *fb = ui_framebuffer(&fw, &fh);
    if (!fb) return;
    for (int y = 0; y < h && TOP + y < fh; y++) {
        /* uncached: whole words only (see image.c) */
        u32 *row = (u32 *)(fb + (TOP + y) * fw * 2);
        if (half) {
            const u8 *s = rgb + (size_t)(y / 2) * (w / 2) * 3;
            for (int x = 0; x + 1 < w && x + 1 < fw; x += 2)
                row[x / 2] = yuy2_pair(s + x / 2 * 3, s + x / 2 * 3);
            continue;
        }
        const u8 *s = rgb + (size_t)y * w * 3;
        for (int x = 0; x + 1 < w && x + 1 < fw; x += 2)
            row[x / 2] = yuy2_pair(s + x * 3, s + x * 3 + 3);
    }
}

/* with animations: nothing -> outlines -> outlines and hidden panes -> hidden panes */
static int next_flags(int f)
{
    switch (f & (WL_BOXES | WL_HIDDEN)) {
    case 0:
        return WL_BOXES;
    case WL_BOXES:
        return WL_BOXES | WL_HIDDEN;
    case WL_BOXES | WL_HIDDEN:
        return WL_HIDDEN;
    default:
        return 0;
    }
}

/* A .bflan on its own: the layout it moves, from the blyt/ folder beside its anim/ folder. By name first
 * ("lyt_00_In.bflan" moves "lyt_00.bflyt"), else the one it moves the most panes of. */
static bool layout_of_anim(const char *anim_path, const u8 *b, u32 len, char *out, size_t cap)
{
    const char *err;
    wlanim_t *a = wlanim_load(b, len, &err);
    if (!a) return false;
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", anim_path);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    slash = strrchr(dir, '/');
    if (!slash || strcmp(slash, "/anim")) {
        wlanim_free(a);
        return false;
    }
    strcpy(slash, "/blyt");
    const char *aname = vfs_basename(anim_path);
    vfs_entry *e = NULL;
    int cnt = 0, best = 0;
    bool found = false;
    if (vfs_list(dir, &e, &cnt)) {
        for (int i = 0; i < cnt; i++) {
            size_t nl = strlen(e[i].name);
            if (e[i].is_dir || nl < 7 || strcasecmp(e[i].name + nl - 6, ".bflyt")) continue;
            char p[1024];
            snprintf(p, sizeof(p), "%s/%s", dir, e[i].name);
            u32 ll;
            u8 *lb = load_all(p, &ll, 0x14);
            wlayout_t *l = lb ? wlayout_load(lb, ll, NULL, NULL, &err) : NULL; /* no textures: only its panes */
            free(lb);
            if (!l) continue;
            int m = wlayout_anim_matches(l, a);
            wlayout_free(l);
            /* a name match beats any count, the longest name first */
            bool named = !strncasecmp(aname, e[i].name, nl - 6) && aname[nl - 6] == '_';
            int score = named ? (1 << 20) + (int)nl : m;
            if (m > 0 && score > best) {
                best = score;
                snprintf(out, cap, "%s", p);
                found = true;
            }
        }
        free(e);
    }
    wlanim_free(a);
    return found;
}

static bool view(const char *path, const char *play);

bool flyt_view(const char *path)
{
    u32 len;
    u8 *b = load_all(path, &len, 0x14);
    if (!b) return false;
    if (!memcmp(b, "FLAN", 4)) {
        char layout[1024];
        ui_splash("Looking for its layout...");
        bool ok = layout_of_anim(path, b, len, layout, sizeof(layout));
        free(b);
        return ok && view(layout, vfs_basename(path));
    }
    free(b);
    return view(path, NULL);
}

/* The layout at path; play: the file name of one of its animations to start with, or NULL. */
static bool view(const char *path, const char *play)
{
    u32 len;
    u8 *b = load_all(path, &len, 0x14);
    if (!b) return false;
    if (memcmp(b, "FLYT", 4)) {
        free(b);
        return false;
    }
    ui_splash("Loading layout...");
    where_t w;
    snprintf(w.dir, sizeof(w.dir), "%s", path);
    char *slash = strrchr(w.dir, '/');
    if (slash)
        *slash = 0;
    else
        w.dir[0] = 0;
    snprintf(w.up, sizeof(w.up), "%s", w.dir);
    slash = strrchr(w.up, '/');
    if (slash && !strcmp(slash, "/blyt"))
        *slash = 0;
    else
        w.up[0] = 0;

    const char *err = NULL;
    wlayout_t *l = wlayout_load(b, len, fetch, &w, &err);
    free(b);
    if (!l) return false; /* the text dump instead */

    int fw, fh;
    ui_framebuffer(&fw, &fh);
    int vw = fw & ~1, vh = fh - TOP - BOTTOM;
    u8 *rgb = malloc((size_t)vw * vh * 3);
    if (!rgb) {
        wlayout_free(l);
        ui_message("LAYOUT", C_RED, "Not enough memory to draw this layout.");
        return true;
    }

    wlanim_t *anims[MAX_ANIMS];
    static char anim_names[MAX_ANIMS][64];
    int nanim = 0, anim = -1; /* the animation playing, or none */
    {
        ui_splash("Looking for animations...");
        nanim = find_anims(&w, l, anims, anim_names, MAX_ANIMS);
    }
    for (int i = 0; play && i < nanim; i++)
        if (!strcasecmp(anim_names[i], play)) {
            anim = i;
            wlayout_set_anim(l, anims[anim], fetch, &w);
        }
    OSTime t0 = OSGetSystemTime();
    float frame = 0;
    wlayout_info_t in;
    wlayout_info(l, &in);
    float zoom = 1, px = 0, py = 0;
    int flags = 0;
    bool redraw = true;
    /* slow: a whole frame took long enough to lag, so while it moves it is drawn at half size, then whole */
    bool slow = false, last_half = false, active = false;
    ptr_drag drag = {0};
    ptr_begin();
    ui_clear();

    for (;;) {
        if (anim >= 0) {
            frame = (float)OSTicksToMilliseconds(OSGetSystemTime() - t0) * 0.03f;
            wlayout_pose(l, frame);
            redraw = true;
        }
        if (!redraw && last_half && !active) redraw = true;
        if (redraw) {
            ptr_hide();
            bool half = slow && (anim >= 0 || active);
            OSTime t = OSGetSystemTime();
            wlayout_render(l, rgb, half ? vw / 2 : vw, half ? vh / 2 : vh, zoom, px, py, flags, console_font_8x16);
            if (!half) slow = OSTicksToMilliseconds(OSGetSystemTime() - t) > 50;
            last_half = half;
            screen_hold(true); /* shown half copied, a moving picture tears */
            show(rgb, vw, vh, half);
            if (!(in.pictures + in.texts + in.windows + in.parts) && !(flags & WL_BOXES)) {
                /* over the picture, which ui_field's cache doesn't know it covered */
                static const char none[] = "Nothing to draw: this layout has only empty panes. A shows their outlines.";
                ui_color(C_WHITE, true);
                ui_goto(ui_rows() / 2, (ui_cols() - (int)strlen(none)) / 2);
                fputs(none, stdout);
                ui_reset();
            }
            ui_color(C_WHITE, true);
            ui_field(0, 0, ui_cols() - 1, " LAYOUT  %s  %gx%g  x%.2g%s%s", vfs_basename(path), (double)in.w,
                     (double)in.h, (double)zoom, flags & WL_HIDDEN ? "  +hidden" : "",
                     flags & WL_BOXES ? "  +boxes" : "");
            if (anim >= 0) {
                int fr = wlanim_frames(anims[anim]);
                ui_field(1, 0, ui_cols() - 1, " BFLAN  animation %d/%d  %s  frame %d/%d%s", anim + 1, nanim,
                         wlanim_name(anims[anim]), fr > 0 ? (int)frame % fr : 0, fr, "");
            } else {
                ui_field(1, 0, ui_cols() - 1,
                         " BFLYT  %d panes: %d pictures, %d texts, %d windows, %d parts (%d hidden)  %d/%d textures%s",
                         in.panes, in.pictures, in.texts, in.windows, in.parts, in.hidden, in.textures - in.missing,
                         in.textures, nanim ? "  (not animated)" : "");
            }
            ui_color(C_CYAN, true);
            ui_field(ui_rows() - 1, 0, ui_cols() - 1,
                     nanim
                         ? " D-Pad/L stick/drag Move  +/- Zoom  A Outlines / hidden  1 Animation  2 Pane list  B Close"
                         : " D-Pad/L stick/drag Move  +/- Zoom  A Outlines  1 Hidden panes  2 Pane list  B Close");
            ui_reset();
            screen_hold(false);
            redraw = false;
        }

        ptr_show();
        u32 p = DetectInput(IN_DOWN), held = INPUT_ButtonsHeld();
        if (p & (WPAD_BUTTON_B | WPAD_BUTTON_HOME)) break;

        float fit = (vw / in.w < vh / in.h ? vw / in.w : vh / in.h) * zoom;
        int pdx, pdy, pev = ptr_drag_update(&drag, held, &pdx, &pdy);
        float sx, sy;
        bool stick = input_stick(INPUT_STICK_LEFT, &sx, &sy);
        active = pev == PD_MOVE || stick ||
                 (held & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT | WPAD_BUTTON_UP | WPAD_BUTTON_DOWN | WPAD_BUTTON_PLUS |
                          WPAD_BUTTON_MINUS));
        if (stick) { /* moves the view as the D-Pad does */
            px += sx * 12 / fit;
            py += sy * 12 / fit;
            redraw = true;
        }
        if (pev == PD_MOVE) {
            px -= pdx / fit;
            py += pdy / fit;
            redraw = true;
        }
        if (pev == PD_TAP) {
            flags = nanim ? next_flags(flags) : flags ^ WL_BOXES;
            redraw = true;
        }
        int wheel = ptr_wheel();
        if (wheel) {
            zoom *= wheel < 0 ? 1.1f : 0.9f;
            redraw = true;
        }
        if (held & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT | WPAD_BUTTON_UP | WPAD_BUTTON_DOWN | WPAD_BUTTON_PLUS |
                    WPAD_BUTTON_MINUS)) {
            float step = 12 / fit;
            if (held & WPAD_BUTTON_LEFT) px -= step;
            if (held & WPAD_BUTTON_RIGHT) px += step;
            if (held & WPAD_BUTTON_UP) py += step;
            if (held & WPAD_BUTTON_DOWN) py -= step;
            if (held & WPAD_BUTTON_PLUS) zoom *= 1.05f;
            if (held & WPAD_BUTTON_MINUS) zoom /= 1.05f;
            redraw = true;
        }
        if (zoom < 0.25f) zoom = 0.25f;
        if (zoom > 16) zoom = 16;

        if ((p & WPAD_BUTTON_A) && !ptr_drag_owns_a(&drag)) {
            flags = nanim ? next_flags(flags) : flags ^ WL_BOXES;
            redraw = true;
        }
        if ((p & WPAD_BUTTON_1) && nanim) {
            /* the layout as it is, then each animation in turn */
            if (++anim >= nanim) anim = -1;
            wlayout_set_anim(l, anim >= 0 ? anims[anim] : NULL, fetch, &w);
            t0 = OSGetSystemTime();
            frame = 0;
            redraw = true;
        } else if (p & WPAD_BUTTON_1) {
            flags ^= WL_HIDDEN;
            redraw = true;
        }
        if (p & WPAD_BUTTON_2) {
            ptr_hide();
            wiiu_text_view(path);
            ptr_begin();
            ui_clear();
            redraw = true;
        }
    }

    ptr_hide();
    free(rgb);
    wlayout_free(l);
    for (int i = 0; i < nanim; i++)
        wlanim_free(anims[i]);
    ui_clear();
    return true;
}
