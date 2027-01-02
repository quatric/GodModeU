/*
 * Text entry with the Wii U's own software keyboard (nn::swkbd, the system keyboard applet that games and
 * the Wii U Menu use), drawn through GX2 while it is up (screen_gx2_*). Started once and kept; if it can't
 * be (no keyboard resources, no memory), ui.c falls back to GodModeWii's character roller.
 */
#include <string.h>
#include <malloc.h>
#include <coreinit/filesystem.h>
#include <coreinit/memdefaultheap.h>
#include <coreinit/mcp.h>
#include <vpad/input.h>
#include <padscore/kpad.h>
#include <nn/swkbd.h>

extern "C" {
#include "screen.h"
#include "../input.h"
}
#include "swkbd.h"

static bool created, failed;
static bool on_tv;                                  /* a Wii Remote opened it: drawn for the TV */
static FSClient *fs;
static void *work;

static nn::swkbd::RegionType region(void)
{
    alignas(0x40) static MCPSysProdSettings set;
    int h = MCP_Open();
    if (h < 0) return nn::swkbd::RegionType::USA;
    MCPError e = MCP_GetSysProdSettings(h, &set);
    MCP_Close(h);
    if (e < 0) return nn::swkbd::RegionType::USA;
    switch (set.product_area) {
    case MCP_REGION_JAPAN:  return nn::swkbd::RegionType::Japan;
    case MCP_REGION_EUROPE: return nn::swkbd::RegionType::Europe;
    case MCP_REGION_CHINA:  return nn::swkbd::RegionType::China;
    case MCP_REGION_KOREA:  return nn::swkbd::RegionType::Korea;
    case MCP_REGION_TAIWAN: return nn::swkbd::RegionType::Taiwan;
    default:                return nn::swkbd::RegionType::USA;
    }
}

static bool start(void)
{
    if (created) return true;
    if (failed) return false;
    failed = true;                                  /* until it works: one try a session */
    FSInit();
    fs = (FSClient *)MEMAllocFromDefaultHeap(sizeof(FSClient));
    if (!fs) return false;
    if (FSAddClient(fs, FS_ERROR_FLAG_NONE) < 0) { MEMFreeToDefaultHeap(fs); fs = nullptr; return false; }
    work = MEMAllocFromDefaultHeap(nn::swkbd::GetWorkMemorySize(0));
    if (!work) {
        FSDelClient(fs, FS_ERROR_FLAG_NONE);
        MEMFreeToDefaultHeap(fs);
        fs = nullptr;
        return false;
    }
    nn::swkbd::CreateArg arg;
    arg.workMemory = work;
    arg.regionType = region();
    arg.fsClient = fs;
    if (!nn::swkbd::Create(arg)) {
        MEMFreeToDefaultHeap(work);
        work = nullptr;
        FSDelClient(fs, FS_ERROR_FLAG_NONE);
        MEMFreeToDefaultHeap(fs);
        fs = nullptr;
        return false;
    }
    created = true;
    failed = false;
    return true;
}

/* UTF-8 -> UTF-16 (BMP only; anything else becomes '?') */
static void to_utf16(const char *s, char16_t *out, size_t n)
{
    if (!n) return;
    if (!s) {
        out[0] = 0;
        return;
    }
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && o + 1 < n) {
        unsigned c = *p++;
        if (c >= 0xF0) { c = '?'; while ((*p & 0xC0) == 0x80) p++; }
        else if (c >= 0xE0 && (p[0] & 0xC0) == 0x80 && (p[1] & 0xC0) == 0x80) {
            c = (c & 0x0F) << 12 | (p[0] & 0x3F) << 6 | (p[1] & 0x3F);
            p += 2;
        } else if (c >= 0xC0 && (p[0] & 0xC0) == 0x80) {
            c = (c & 0x1F) << 6 | (p[0] & 0x3F);
            p += 1;
        } else if (c >= 0x80) c = '?';
        out[o++] = (char16_t)c;
    }
    out[o] = 0;
}

/* UTF-16 -> UTF-8, at most max bytes (whole characters only) */
static void to_utf8(const char16_t *s, char *out, int max)
{
    int o = 0;
    for (; s && *s; s++) {
        unsigned c = *s;
        char b[3];
        int n;
        if (c >= 0xD800 && c < 0xE000) { b[0] = '?'; n = 1; }   /* surrogate pairs: not in file names here */
        else if (c < 0x80) { b[0] = (char)c; n = 1; }
        else if (c < 0x800) { b[0] = (char)(0xC0 | c >> 6); b[1] = (char)(0x80 | (c & 0x3F)); n = 2; }
        else { b[0] = (char)(0xE0 | c >> 12); b[1] = (char)(0x80 | (c >> 6 & 0x3F)); b[2] = (char)(0x80 | (c & 0x3F)); n = 3; }
        if (o + n > max) break;
        memcpy(out + o, b, n);
        o += n;
    }
    out[o] = '\0';
}

/*
 * The keyboard moves its text cursor with the GamePad's right stick only, so a Pro or Classic Controller's is
 * done here. The applet has no way to ask where the cursor is: follow it from how the text changes.
 */
static char16_t seen[512];                          /* the text as of the last frame */
static int caret, held_dir, held_frames;

static int length(const char16_t *s)
{
    int n = 0;
    while (s && s[n] && n < (int)(sizeof(seen) / sizeof(seen[0])) - 1) n++;
    return n;
}

/* The cursor after `was` became `now`. Typing and deleting at `pos` is checked first, so runs of one letter
 * don't throw it off; anything else (the highlighted name typed over) ends where the two stop differing. */
static int caret_after(const char16_t *was, const char16_t *now, int pos)
{
    const int a = length(was), b = length(now), d = b - a;
    const size_t c = sizeof(char16_t);
    if (d > 0 && !memcmp(was, now, pos * c) && !memcmp(was + pos, now + pos + d, (a - pos) * c))
        return pos + d;
    if (d < 0 && pos + d >= 0 && !memcmp(was, now, (pos + d) * c) && !memcmp(was + pos, now + pos + d, (a - pos) * c))
        return pos + d;
    int head = 0, tail = 0;
    while (head < a && head < b && was[head] == now[head]) head++;
    while (tail < a - head && tail < b - head && was[a - 1 - tail] == now[b - 1 - tail]) tail++;
    return head == a && head == b ? pos : b - tail;
}

static void text_changed(void)
{
    const char16_t *now = nn::swkbd::GetInputFormString();
    const int n = length(now);
    if (n == length(seen) && !memcmp(seen, now, n * sizeof(char16_t))) return;
    caret = caret_after(seen, n ? now : u"", caret);
    if (n) memcpy(seen, now, n * sizeof(char16_t));
    seen[n] = 0;
}

/* -1, 0 or 1 from a Pro or Classic Controller's right stick */
static int stick_dir(const KPADStatus &k)
{
    float x = 0;
    if (k.extensionType == WPAD_EXT_PRO_CONTROLLER) x = k.pro.rightStick.x;
    else if (k.extensionType == WPAD_EXT_CLASSIC || k.extensionType == WPAD_EXT_MPLUS_CLASSIC)
        x = k.classic.rightStick.x;
    return x > 0.5f ? 1 : x < -0.5f ? -1 : 0;
}

/* One step when pushed, then repeating while held */
static void move_caret(int dir)
{
    if (dir != held_dir) held_frames = 0;
    held_dir = dir;
    if (!dir) return;
    const int f = held_frames++;
    if (f && (f < 24 || f % 6)) return;
    int pos = caret + dir;
    if (pos < 0 || pos > length(seen)) return;
    caret = pos;
    nn::swkbd::SetCursorPos(caret);
}

static void draw_tv(void) { nn::swkbd::DrawTV(); }
static void draw_drc(void) { nn::swkbd::DrawDRC(); }

/* One frame of the keyboard: the GamePad's buttons and touch screen and the Wii Remotes, then the picture. */
static void frame(void)
{
    VPADStatus vpad;
    VPADReadError err = VPAD_READ_SUCCESS;
    memset(&vpad, 0, sizeof(vpad));
    VPADRead(VPAD_CHAN_0, &vpad, 1, &err);
    VPADGetTPCalibratedPoint(VPAD_CHAN_0, &vpad.tpNormal, &vpad.tpNormal);
    nn::swkbd::ControllerInfo info;
    info.vpad = err == VPAD_READ_SUCCESS ? &vpad : nullptr;
    static KPADStatus kpad[4];
    static int dir[4];                              /* kept over frames with no new sample */
    for (int ch = 0; ch < 4; ch++) {
        KPADError kerr = KPAD_ERROR_OK;
        memset(&kpad[ch], 0, sizeof(kpad[ch]));
        if (KPADReadEx((KPADChan)ch, &kpad[ch], 1, &kerr) > 0 && kerr == KPAD_ERROR_OK) {
            info.kpad[ch] = &kpad[ch];
            dir[ch] = stick_dir(kpad[ch]);
        } else if (kerr != KPAD_ERROR_NO_SAMPLES) {
            dir[ch] = 0;
        }
    }
    nn::swkbd::Calc(info);
    if (nn::swkbd::GetStateInputForm() == nn::swkbd::State::Visible) {
        text_changed();
        int any = 0;
        for (int ch = 0; ch < 4 && !any; ch++) any = dir[ch];
        move_caret(any);
    }
    if (nn::swkbd::IsNeedCalcSubThreadFont()) nn::swkbd::CalcSubThreadFont();
    if (nn::swkbd::IsNeedCalcSubThreadPredict()) nn::swkbd::CalcSubThreadPredict();
    /* drawn once, for the screen its controller uses, and shown on both */
    screen_gx2_frame(on_tv ? draw_tv : nullptr, on_tv ? nullptr : draw_drc);
}

extern "C" int swkbd_input(const char *hint, char *buf, int maxlen)
{
    if (!start()) return -1;
    if (!screen_gx2_begin()) return -1;

    static char16_t init[512], hint16[128];
    to_utf16(buf, init, sizeof(init) / sizeof(init[0]));
    to_utf16(hint, hint16, sizeof(hint16) / sizeof(hint16[0]));
    nn::swkbd::AppearArg arg;
    arg.keyboardArg.configArg.languageType = nn::swkbd::LanguageType::English;
    int remote = input_last_remote();               /* a Wii Remote's keyboard is on the TV, with its pointer */
    on_tv = remote >= 0;
    if (remote >= 0) {
        arg.keyboardArg.configArg.controllerType = (nn::swkbd::ControllerType)remote;
        arg.keyboardArg.configArg.drawSysWiiPointer = true;
    }
    arg.inputFormArg.initialText = init;
    arg.inputFormArg.hintText = hint16;
    arg.inputFormArg.maxTextLength = maxlen;
    arg.inputFormArg.higlightInitialText = true;
    if (!nn::swkbd::AppearInputForm(arg)) {
        screen_gx2_end();
        return -1;
    }
    nn::swkbd::MuteAllSound(false);
    caret = length(init);                           /* it opens with the cursor at the end */
    memcpy(seen, init, caret * sizeof(char16_t));
    seen[caret] = 0;
    held_dir = 0;

    int result;
    for (;;) {
        frame();
        if (nn::swkbd::IsDecideOkButton(nullptr)) { result = 1; break; }
        if (nn::swkbd::IsDecideCancelButton(nullptr)) { result = 0; break; }
    }
    if (result == 1) to_utf8(nn::swkbd::GetInputFormString(), buf, maxlen);
    nn::swkbd::DisappearInputForm();
    for (int i = 0; i < 120 && nn::swkbd::GetStateInputForm() != nn::swkbd::State::Hidden; i++)
        frame();                                    /* let it slide away */
    screen_gx2_end();
    return result;
}
