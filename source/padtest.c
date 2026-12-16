/*
 * Controller test, in the style of the Visual Controller Test on WiiBrew. One panel for the controller that was used last
 * (the list above it shows all of them): its buttons light up while held, its sticks show as a dot in a box, the analog
 * triggers as bars, and a Wii Remote's pointer and battery as numbers. The buttons go by the controller's own names (the
 * GamePad's X, Y, L, ZL...; a stick pressed in lights its own name), and the line under them shows what the menus make of them from the folded mask libwiiuinput
 * gives (X is 2, L and ZL are -); the raw bits are printed at the bottom.
 */
#include <stdio.h>
#include <string.h>
#include <gccore.h>
#include <ogc/lwp_watchdog.h>
#include <wiiuse/wpad.h>
#include <input_wii.h>
#include <vpad/input.h>

#include "padtest.h"
#include "input.h"
#include "pointer.h"
#include "ui.h"

#define MAXDEV 12
#define LISTROWS 5                                   /* controllers shown in the list; the panel can show any of them */
#define LEAVE_MS 2000                                /* HOME held this long leaves */
#define BOXW 11
#define BOXH 5

typedef struct { u32 bit; const char *name; bool ext; } btn_t;   /* ext: a bit of the Wii Remote's extension */

/* The mask the menus read (libwiiuinput folds every controller into it) */
static const btn_t MENU[] = {
    { WPAD_BUTTON_A, "A" }, { WPAD_BUTTON_B, "B" }, { WPAD_BUTTON_1, "1" }, { WPAD_BUTTON_2, "2" },
    { WPAD_BUTTON_PLUS, "+" }, { WPAD_BUTTON_MINUS, "-" }, { WPAD_BUTTON_HOME, "HOME" },
    { WPAD_BUTTON_UP, "Up" }, { WPAD_BUTTON_DOWN, "Down" }, { WPAD_BUTTON_LEFT, "Left" }, { WPAD_BUTTON_RIGHT, "Right" },
    { INPUT_BUTTON_Z, "Z" }, { INPUT_BUTTON_C, "C" }, { 0 },
};

/* Each controller's own buttons, by their own names, from its raw bits */
static const btn_t GAMEPAD[] = {
    { VPAD_BUTTON_A, "A" }, { VPAD_BUTTON_B, "B" }, { VPAD_BUTTON_X, "X" }, { VPAD_BUTTON_Y, "Y" },
    { VPAD_BUTTON_L, "L" }, { VPAD_BUTTON_R, "R" }, { VPAD_BUTTON_ZL, "ZL" }, { VPAD_BUTTON_ZR, "ZR" },
    { VPAD_BUTTON_PLUS, "+" }, { VPAD_BUTTON_MINUS, "-" }, { VPAD_BUTTON_HOME, "HOME" },
    { VPAD_BUTTON_UP, "Up" }, { VPAD_BUTTON_DOWN, "Down" }, { VPAD_BUTTON_LEFT, "Left" }, { VPAD_BUTTON_RIGHT, "Right" },
    { VPAD_BUTTON_TV, "TV" }, { 0 },
};
static const btn_t PRO[] = {
    { WPAD_PRO_BUTTON_A, "A" }, { WPAD_PRO_BUTTON_B, "B" }, { WPAD_PRO_BUTTON_X, "X" }, { WPAD_PRO_BUTTON_Y, "Y" },
    { WPAD_PRO_BUTTON_L, "L" }, { WPAD_PRO_BUTTON_R, "R" }, { WPAD_PRO_BUTTON_ZL, "ZL" }, { WPAD_PRO_BUTTON_ZR, "ZR" },
    { WPAD_PRO_BUTTON_PLUS, "+" }, { WPAD_PRO_BUTTON_MINUS, "-" }, { WPAD_PRO_BUTTON_HOME, "HOME" },
    { WPAD_PRO_BUTTON_UP, "Up" }, { WPAD_PRO_BUTTON_DOWN, "Down" }, { WPAD_PRO_BUTTON_LEFT, "Left" },
    { WPAD_PRO_BUTTON_RIGHT, "Right" }, { 0 },
};
static const btn_t CLASSIC[] = {
    { WPAD_CLASSIC_BUTTON_A, "A", true }, { WPAD_CLASSIC_BUTTON_B, "B", true }, { WPAD_CLASSIC_BUTTON_X, "X", true },
    { WPAD_CLASSIC_BUTTON_Y, "Y", true }, { WPAD_CLASSIC_BUTTON_L, "L", true }, { WPAD_CLASSIC_BUTTON_R, "R", true },
    { WPAD_CLASSIC_BUTTON_ZL, "ZL", true }, { WPAD_CLASSIC_BUTTON_ZR, "ZR", true }, { WPAD_CLASSIC_BUTTON_PLUS, "+", true },
    { WPAD_CLASSIC_BUTTON_MINUS, "-", true }, { WPAD_CLASSIC_BUTTON_HOME, "HOME", true },
    { WPAD_CLASSIC_BUTTON_UP, "Up", true }, { WPAD_CLASSIC_BUTTON_DOWN, "Down", true },
    { WPAD_CLASSIC_BUTTON_LEFT, "Left", true }, { WPAD_CLASSIC_BUTTON_RIGHT, "Right", true }, { 0 },
};
static const btn_t REMOTE[] = {
    { WPAD_BUTTON_A, "A" }, { WPAD_BUTTON_B, "B" }, { WPAD_BUTTON_1, "1" }, { WPAD_BUTTON_2, "2" },
    { WPAD_BUTTON_PLUS, "+" }, { WPAD_BUTTON_MINUS, "-" }, { WPAD_BUTTON_HOME, "HOME" },
    { WPAD_BUTTON_UP, "Up" }, { WPAD_BUTTON_DOWN, "Down" }, { WPAD_BUTTON_LEFT, "Left" }, { WPAD_BUTTON_RIGHT, "Right" },
    { WPAD_NUNCHUK_BUTTON_Z, "Z", true }, { WPAD_NUNCHUK_BUTTON_C, "C", true }, { 0 },
};
static const btn_t GCPAD[] = {
    { INPUT_GC_A, "A" }, { INPUT_GC_B, "B" }, { INPUT_GC_X, "X" }, { INPUT_GC_Y, "Y" }, { INPUT_GC_Z, "Z" },
    { INPUT_GC_L, "L" }, { INPUT_GC_R, "R" }, { INPUT_GC_START, "Start" }, { INPUT_GC_UP, "Up" },
    { INPUT_GC_DOWN, "Down" }, { INPUT_GC_LEFT, "Left" }, { INPUT_GC_RIGHT, "Right" }, { 0 },
};
#define CELL 7                                       /* columns a button cell takes */
#define PER_ROW 9

static const btn_t *own_buttons(const input_device *d)
{
    switch (d->kind) {
    case INPUT_DEV_GAMEPAD: return GAMEPAD;
    case INPUT_DEV_PRO: return PRO;
    case INPUT_DEV_WIIMOTE: return strcmp(d->name, "Classic") ? REMOTE : CLASSIC;
    case INPUT_DEV_GCADAPTER: case INPUT_DEV_USBPAD: return GCPAD;
    default: return MENU;
    }
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static void centred(char *dst, size_t n, const char *s, int w)
{
    int l = (int)strlen(s), left = (w - l) / 2;
    if (left < 0) left = 0;
    snprintf(dst, n, "%*s%s%*s", left, "", s, w - left - l > 0 ? w - left - l : 0, "");
}

static void draw_buttons(int row, int col, const input_device *d)
{
    const btn_t *b = own_buttons(d);
    for (int i = 0; b[i].bit; i++) {
        int r = row + i / PER_ROW, c = col + i % PER_ROW * CELL;
        char t[CELL + 1];
        centred(t, sizeof(t), b[i].name, CELL - 1);
        bool on = b == MENU ? (d->held & b[i].bit) : ((b[i].ext ? d->raw_ext : d->raw) & b[i].bit);
        if (on) {
            ui_bg(C_GREEN);
            ui_color(C_BLACK, true);
        } else {
            ui_color(C_WHITE, false);
        }
        ui_field(r, c, CELL - 1, "%s", t);
        ui_reset();
    }
}

/* A stick as a dot in a square box, its centre marked and x/y printed under it. The dots inside it trace a round
 * gate, as on the GamePad, Pro and Classic sticks, whose diagonals stop near 0.7 on each axis; a stick that does
 * reach the corners (a GameCube pad's octagon) still shows there. Its name lights up while it's pressed in. */
static void draw_stick(int row, int col, const char *name, float x, float y, bool pressed)
{
    if (pressed) {
        ui_bg(C_GREEN);
        ui_color(C_BLACK, true);
    } else {
        ui_color(C_CYAN, true);
    }
    ui_field(row, col, 22, "%s%s", name, pressed ? " (pressed)" : "");
    ui_reset();
    int dx = (int)((clampf(x, -1, 1) + 1) * (BOXW - 1) / 2 + 0.5f);
    int dy = (int)((1 - clampf(y, -1, 1)) * (BOXH - 1) / 2 + 0.5f);
    for (int r = 0; r < BOXH; r++) {
        char line[BOXW + 3];
        line[0] = line[BOXW + 1] = '|';
        for (int c = 0; c < BOXW; c++) {
            float nx = (c - BOXW / 2) / (float)(BOXW / 2), ny = (r - BOXH / 2) / (float)(BOXH / 2);
            line[1 + c] = r == BOXH / 2 && c == BOXW / 2 ? '+' : nx * nx + ny * ny <= 1.05f ? '.' : ' ';
        }
        line[BOXW + 2] = 0;
        ui_color(C_WHITE, false);
        ui_field(row + 1 + r, col, BOXW + 2, "%s", line);
        if (r == dy) {
            ui_color(C_GREEN, true);
            ui_field(row + 1 + r, col + 1 + dx, 1, "O");
        }
        ui_reset();
    }
    ui_field(row + 1 + BOXH, col, 22, "x %+.2f  y %+.2f", (double)x, (double)y);
}

static void draw_trigger(int row, int col, const char *name, float v)
{
    int pct = (int)(clampf(v, 0, 1) * 100 + 0.5f);
    ui_field(row, col, 4, "%s", name);
    ui_bar(row, col + 4, 20, pct, C_GREEN);
    ui_field(row, col + 26, 4, "%3d%%", pct);
}

static void draw_panel(const input_device *d, int n, int focus, const char *leave, int leave_pct)
{
    int cols = ui_cols(), rows = ui_rows();
    ui_clear();
    ui_color(C_CYAN, true);
    ui_field(0, 1, cols - 2, "Controller test");
    ui_reset();

    if (n == 0) {
        ui_field(3, 2, cols - 4, "No controller found.");
        ui_field(4, 2, cols - 4, "Press a button on a Wii Remote, or plug in a pad.");
    }
    int first = focus >= LISTROWS ? focus - LISTROWS + 1 : 0;       /* the list scrolls to keep the one shown in view */
    for (int i = 0; i < LISTROWS && first + i < n; i++) {
        const input_device *x = &d[first + i];
        char bat[24] = "";
        if (x->battery >= 0) snprintf(bat, sizeof(bat), "battery %d%%", x->battery);
        if (first + i == focus) {
            ui_bg(C_CYAN);
            ui_color(C_BLACK, true);
        }
        ui_field(2 + i, 1, cols - 2, "%c %-12s port %d   %s", first + i == focus ? '>' : ' ', x->name, x->port + 1, bat);
        ui_reset();
    }
    if (n > LISTROWS) ui_field(2 + LISTROWS, 1, cols - 2, "%d controllers", n);

    if (n) {
        const input_device *x = &d[focus];
        const int top = 9;
        ui_color(C_WHITE, true);
        ui_field(top, 1, cols - 2, "%s (port %d)", x->name, x->port + 1);
        ui_reset();
        draw_buttons(top + 2, 1, x);
        /* what the menus make of it: the GamePad's X is 2, its L and ZL are - */
        char menus[80] = "";
        for (int i = 0; MENU[i].bit; i++)
            if (x->held & MENU[i].bit)
                snprintf(menus + strlen(menus), sizeof(menus) - strlen(menus), " %s", MENU[i].name);
        ui_field(top + 4, 1, cols - 2, "In menus:%s", menus[0] ? menus : " -");
        bool pad = x->kind == INPUT_DEV_GAMEPAD, pro = x->kind == INPUT_DEV_PRO;
        draw_stick(top + 5, 1, "Left stick", x->lx, x->ly,
                   (pad && (x->raw & VPAD_BUTTON_STICK_L)) || (pro && (x->raw & WPAD_PRO_BUTTON_STICK_L)));
        draw_stick(top + 5, 26, "Right stick", x->rx, x->ry,
                   (pad && (x->raw & VPAD_BUTTON_STICK_R)) || (pro && (x->raw & WPAD_PRO_BUTTON_STICK_R)));
        /* the GamePad's and Pro Controller's triggers are ZL and ZR, on / off */
        bool z = x->kind == INPUT_DEV_GAMEPAD || x->kind == INPUT_DEV_PRO;
        draw_trigger(top + 5 + BOXH + 3, 1, z ? "ZL" : "L", x->lt);
        draw_trigger(top + 5 + BOXH + 3, 36, z ? "ZR" : "R", x->rt);
        if (x->pointer) ui_field(top + 5 + BOXH + 4, 1, cols - 2, "Pointer x %4d  y %4d", (int)x->px, (int)x->py);
        else ui_field(top + 5 + BOXH + 4, 1, cols - 2, "Pointer: not pointing at the screen");
        ui_field(top + 5 + BOXH + 5, 1, cols - 2, "Raw buttons %08X   extension %08X", (unsigned)x->raw, (unsigned)x->raw_ext);
    }
    ui_color(C_CYAN, true);
    ui_field(rows - 2, 1, cols - 2, "%s", leave);
    ui_reset();
    if (leave_pct > 0) ui_bar(rows - 3, 1, 30, leave_pct, C_YELLOW);
}

static unsigned hash_step(unsigned h, unsigned v) { return (h ^ v) * 16777619u; }

void padtest_run(void)
{
    input_device dev[MAXDEV];
    u32 last_held[MAXDEV] = { 0 };
    float last_stick[MAXDEV][4] = { { 0 } };
    int n = 0, focus = 0;
    unsigned shown = 0;
    bool first = true;
    u64 home_at = 0;
    int shown_pct = -1;

    for (;;) {
        DetectInput(IN_HELD);                                   /* waits for the frame, shows it, polls the controllers */
        int count = INPUT_DeviceCount();
        if (count > MAXDEV) count = MAXDEV;
        int old_n = n;
        n = 0;
        for (int i = 0; i < count; i++)
            if (INPUT_DeviceGet(i, &dev[n])) n++;
        if (n != old_n) memset(last_held, 0, sizeof(last_held));   /* the list changed: positions don't match the old ones */
        if (focus >= n) focus = n ? n - 1 : 0;

        for (int i = 0; i < n; i++) {                           /* the panel follows the controller that was just used */
            float *s = last_stick[i];
            bool moved = (dev[i].lx - s[0]) * (dev[i].lx - s[0]) + (dev[i].ly - s[1]) * (dev[i].ly - s[1]) +
                         (dev[i].rx - s[2]) * (dev[i].rx - s[2]) + (dev[i].ry - s[3]) * (dev[i].ry - s[3]) > 0.04f;
            if ((dev[i].held != last_held[i] && dev[i].held) || moved) focus = i;
            last_held[i] = dev[i].held;
            s[0] = dev[i].lx; s[1] = dev[i].ly; s[2] = dev[i].rx; s[3] = dev[i].ry;
        }

        /* HOME held for two seconds, on any controller or the keyboard, leaves; a shorter press is just a button to test */
        int pct = 0;
        if (INPUT_ButtonsHeld() & WPAD_BUTTON_HOME) {
            u64 now = ticks_to_millisecs(gettime());
            if (!home_at) home_at = now;
            if (now - home_at >= LEAVE_MS) break;
            pct = (int)((now - home_at) * 100 / LEAVE_MS);
            if (pct < 1) pct = 1;
        } else {
            home_at = 0;
        }

        /* redraw only when something on screen changes: the sticks to a coarse step, so noise doesn't make it flicker */
        unsigned sig = 2166136261u;
        sig = hash_step(sig, (unsigned)n);
        sig = hash_step(sig, (unsigned)focus);
        sig = hash_step(sig, (unsigned)(pct / 5));
        for (int i = 0; i < n; i++) {
            sig = hash_step(sig, (unsigned)dev[i].battery);
            if (i != focus) continue;
            sig = hash_step(sig, dev[i].held);
            sig = hash_step(sig, dev[i].raw);
            sig = hash_step(sig, dev[i].raw_ext);
            sig = hash_step(sig, (unsigned)(int)(dev[i].lx * 8));
            sig = hash_step(sig, (unsigned)(int)(dev[i].ly * 8));
            sig = hash_step(sig, (unsigned)(int)(dev[i].rx * 8));
            sig = hash_step(sig, (unsigned)(int)(dev[i].ry * 8));
            sig = hash_step(sig, (unsigned)(int)(dev[i].lt * 50));
            sig = hash_step(sig, (unsigned)(int)(dev[i].rt * 50));
            sig = hash_step(sig, (unsigned)dev[i].pointer);
            sig = hash_step(sig, (unsigned)(int)(dev[i].px / 8));
            sig = hash_step(sig, (unsigned)(int)(dev[i].py / 8));
        }
        if (first || sig != shown || pct != shown_pct) {
            first = false;
            shown = sig;
            shown_pct = pct;
            ptr_hide();
            draw_panel(dev, n, focus, "Hold HOME for 2 seconds to leave. Press everything to test it.", pct);
        }
    }
    ui_wipe();
}
