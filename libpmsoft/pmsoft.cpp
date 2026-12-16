/*
 * pmsoft.cpp - C wrapper around projectM 2.0.1 + softgl. Public domain
 * (this file only; libprojectM itself is LGPL 2.1).
 */
#include "include/pmsoft.h"
#include "projectM.hpp"
#include "PCM.hpp"
#include <softgl.h>
#include <string>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <set>
#include <vector>

extern "C" unsigned int (*godmodeu_ticks_hook)(void);   /* projectm/timer.cpp */
extern "C" const unsigned char pmsoft_presets_bin[], pmsoft_presets_bin_end[];   /* presets_blob.c */

namespace {

projectM *g_pm = 0;
int g_w = 0, g_h = 0, g_fbw = 0, g_fbh = 0;
unsigned char *g_rgb = 0;
short g_pcm[2048 * 2];
int g_pcm_pos = 0;          /* ring write position (frames) */
int g_pcm_pending = 0;      /* frames received since last render, capped at 2048 */
std::string g_name;
int g_index = -1;
int g_auto_s = 0;
unsigned long g_frames_in_preset = 0;
float g_fixed_fps = 0.0f;   /* in effect for the open instance */
float g_fixed_req = 0.0f;   /* requested for the next open */
double g_fixed_ms = 0.0;
unsigned int g_fixed_now = 0;

unsigned int fixed_clock(void) { return g_fixed_now; }

void seterr(char *err, size_t errsz, const char *msg)
{
    if (err && errsz) { std::strncpy(err, msg, errsz - 1); err[errsz - 1] = 0; }
}

int nearest_pow2(int v)
{
    int p = 1;
    while (p < v) p <<= 1;
    if (p > 1 && (p - v) > (v - p / 2)) p >>= 1;
    return p;
}

int count_milk(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int n = 0;
    if (!d) return -1;
    while ((e = readdir(d)) != 0) {
        size_t l = std::strlen(e->d_name);
        if (e->d_name[0] == '.') continue;
        if ((l > 5 && strcasecmp(e->d_name + l - 5, ".milk") == 0) ||
            (l > 5 && strcasecmp(e->d_name + l - 5, ".prjm") == 0)) n++;
    }
    closedir(d);
    return n;
}

/* The presets built into the library (presets.bin, see tools/pack-presets.py). */
struct Builtin { std::string name; const char *text; size_t len; };
std::vector<Builtin> g_builtin;
bool g_builtin_parsed = false;

unsigned long be(const unsigned char *p, int n)
{
    unsigned long v = 0;
    while (n--) v = (v << 8) | *p++;
    return v;
}

void parse_builtin(void)
{
    const unsigned char *p = pmsoft_presets_bin, *end = pmsoft_presets_bin_end;
    unsigned long count, i;
    if (g_builtin_parsed) return;
    g_builtin_parsed = true;
    if (end - p < 8 || std::memcmp(p, "PMB1", 4) != 0) return;
    count = be(p + 4, 4);
    p += 8;
    for (i = 0; i < count; i++) {
        Builtin b;
        unsigned long nl, tl;
        if (end - p < 2) break;
        nl = be(p, 2); p += 2;
        if ((unsigned long)(end - p) < nl + 4) break;
        b.name.assign((const char *)p, nl); p += nl;
        tl = be(p, 4); p += 4;
        if ((unsigned long)(end - p) < tl) break;
        b.text = (const char *)p; b.len = tl; p += tl;
        g_builtin.push_back(b);
    }
}

void update_name(void)
{
    unsigned int idx;
    if (g_pm && g_pm->selectedPresetIndex(idx)) {
        g_index = (int)idx;
        g_name = g_pm->getPresetName(idx);
        size_t dot = g_name.rfind('.');
        if (dot != std::string::npos) g_name.erase(dot);
    } else {
        g_index = -1;
        g_name = "idle";
    }
}

/* Try presets starting at 'start' going 'dir' (+1/-1) until one loads.
 * projectM throws when a preset cannot be loaded; the active preset is then
 * left as it was, so just move on. */
void select_from(int start, int dir)
{
    int n, i;
    if (!g_pm) return;
    n = (int)g_pm->getPlaylistSize();
    if (n <= 0) return;
    for (i = 0; i < n; i++) {
        int idx = ((start + dir * i) % n + n) % n;
        try {
            g_pm->selectPreset((unsigned)idx, true);
            g_frames_in_preset = 0;
            update_name();
            return;
        } catch (...) {
            std::fprintf(stderr, "[pmsoft] preset %d failed to load, skipping\n", idx);
        }
    }
}

} // namespace

/* Called by MilkdropPreset::loadPresetFile for "builtin:/<file name>" paths. */
extern "C" const char *pmsoft_builtin_preset(const char *path, size_t *len)
{
    size_t i;
    if (!path || std::strncmp(path, "builtin:/", 9) != 0) return 0;
    parse_builtin();
    for (i = 0; i < g_builtin.size(); i++)
        if (g_builtin[i].name == path + 9) { *len = g_builtin[i].len; return g_builtin[i].text; }
    return 0;
}

extern "C" int pmsoft_builtin_count(void)
{
    parse_builtin();
    return (int)g_builtin.size();
}

extern "C" int pmsoft_open_ex(const char *preset_dir, int w, int h, int mesh_x, int mesh_y,
                              int texsize, char *err, size_t errsz)
{
    int npresets;
    pmsoft_close();
    if (w < 16 || h < 16 || w > 2048 || h > 2048) { seterr(err, errsz, "bad picture size"); return -1; }
    parse_builtin();
    /* The folder is optional: its presets are added to the built-in ones. */
    npresets = preset_dir ? count_milk(preset_dir) : -1;
    if (npresets <= 0 && g_builtin.empty()) {
        seterr(err, errsz, npresets < 0 ? "cannot open preset directory" : "no .milk or .prjm presets found in preset directory");
        return -1;
    }
    if (npresets <= 0) preset_dir = 0;   /* nothing for projectM to scan */
    if (texsize <= 0) texsize = nearest_pow2(w > h ? w : h);
    if (texsize & (texsize - 1)) { seterr(err, errsz, "texsize must be a power of two"); return -1; }
    if (texsize > 2048) texsize = 2048;
    if (mesh_x < 2) mesh_x = 32;
    if (mesh_y < 2) mesh_y = 24;

    /* projectM's first pass draws into a texsize x texsize corner of the
     * framebuffer, the second pass into w x h. */
    g_w = w; g_h = h;
    g_fbw = w > texsize ? w : texsize;
    g_fbh = h > texsize ? h : texsize;
    if (sglInit(g_fbw, g_fbh) != 0) { seterr(err, errsz, "out of memory (framebuffer)"); return -1; }
    g_rgb = (unsigned char *)std::malloc((size_t)w * h * 3);
    if (!g_rgb) { sglShutdown(); seterr(err, errsz, "out of memory (output buffer)"); return -1; }
    std::memset(g_rgb, 0, (size_t)w * h * 3);

    projectM::Settings s;
    s.meshX = mesh_x;
    s.meshY = mesh_y;
    s.fps = 30;
    s.textureSize = texsize;
    s.windowWidth = w;
    s.windowHeight = h;
    s.presetURL = preset_dir ? preset_dir : "";
    s.titleFontURL = "";
    s.menuFontURL = "";
    s.smoothPresetDuration = 5;
    s.presetDuration = 30;
    s.beatSensitivity = 10.0f;
    s.aspectCorrection = true;
    s.easterEgg = 0.0f;
    s.shuffleEnabled = false;
    s.softCutRatingsEnabled = false;

    g_fixed_fps = g_fixed_req;
    g_fixed_ms = 0.0;
    g_fixed_now = 0;
    godmodeu_ticks_hook = g_fixed_fps > 0.0f ? fixed_clock : 0;
    try {
        g_pm = new projectM(s, projectM::FLAG_NONE);
    } catch (...) {
        g_pm = 0;
    }
    if (!g_pm) {
        std::free(g_rgb); g_rgb = 0; sglShutdown();
        seterr(err, errsz, "projectM failed to initialise");
        return -1;
    }
    /* No automatic switching inside projectM (its soft cuts render two
     * presets per frame and do not survive a preset that fails to load);
     * pmsoft does hard cuts itself, see pmsoft_set_auto(). */
    g_pm->setPresetLock(true);
    g_pm->setShuffleEnabled(false);
    {
        /* Built-in presets after the folder's, leaving out any the folder already has by file name. */
        std::set<std::string> have;
        unsigned int i, n = g_pm->getPlaylistSize();
        RatingList ratings;
        ratings.push_back(3);
        ratings.push_back(3);
        for (i = 0; i < n; i++) have.insert(g_pm->getPresetName(i));
        for (i = 0; i < g_builtin.size(); i++)
            if (!have.count(g_builtin[i].name))
                g_pm->addPresetURL("builtin:/" + g_builtin[i].name, g_builtin[i].name, ratings);
    }
    if (g_pm->getPlaylistSize() == 0) {
        pmsoft_close();
        seterr(err, errsz, "no loadable presets found");
        return -1;
    }
    select_from(0, 1);
    if (g_index < 0) {
        pmsoft_close();
        seterr(err, errsz, "none of the presets could be loaded");
        return -1;
    }
    seterr(err, errsz, "");
    return 0;
}

extern "C" int pmsoft_open(const char *preset_dir, int w, int h, char *err, size_t errsz)
{
    return pmsoft_open_ex(preset_dir, w, h, 32, 24, 0, err, errsz);
}

extern "C" int pmsoft_resize(int w, int h)
{
    if (!g_pm || w < 16 || h < 16 || w > g_fbw || h > g_fbh) return -1;
    unsigned char *rgb = (unsigned char *)std::realloc(g_rgb, (size_t)w * h * 3);
    if (!rgb) return -1;
    g_rgb = rgb;
    std::memset(g_rgb, 0, (size_t)w * h * 3);
    g_w = w;
    g_h = h;
    g_pm->projectM_resetGL(w, h);
    return 0;
}

extern "C" void pmsoft_pcm(const short *stereo, int frames)
{
    int i;
    if (!stereo || frames <= 0) return;
    if (frames > 2048) { stereo += (size_t)(frames - 2048) * 2; frames = 2048; }
    for (i = 0; i < frames; i++) {
        g_pcm[g_pcm_pos * 2] = stereo[i * 2];
        g_pcm[g_pcm_pos * 2 + 1] = stereo[i * 2 + 1];
        g_pcm_pos = (g_pcm_pos + 1) & 2047;
    }
    g_pcm_pending += frames;
    if (g_pcm_pending > 2048) g_pcm_pending = 2048;
}

extern "C" const unsigned char *pmsoft_render(void)
{
    if (!g_pm) return 0;
    if (g_pcm_pending > 0) {
        /* hand projectM the newest frames, oldest first, in one call so its
         * FFT runs once per rendered frame */
        static short lin[2048 * 2];
        int n = g_pcm_pending, start = (g_pcm_pos - n) & 2047, i;
        for (i = 0; i < n; i++) {
            int k = (start + i) & 2047;
            lin[i * 2] = g_pcm[k * 2];
            lin[i * 2 + 1] = g_pcm[k * 2 + 1];
        }
        g_pm->pcm()->addPCM16Data(lin, (short)n);
        g_pcm_pending = 0;
    }
    if (g_fixed_fps > 0.0f) {
        g_fixed_ms += 1000.0 / g_fixed_fps;
        g_fixed_now = (unsigned int)g_fixed_ms;
    }
    if (g_auto_s > 0) {
        float fps = g_fixed_fps > 0.0f ? g_fixed_fps : 30.0f;   /* frame count based */
        if (g_frames_in_preset >= (unsigned long)(g_auto_s * fps)) pmsoft_next();
    }
    try {
        g_pm->renderFrame();
    } catch (...) {
        std::fprintf(stderr, "[pmsoft] exception while rendering\n");
    }
    g_frames_in_preset++;
    sglReadRGB(g_rgb, 0, 0, g_w, g_h, 1);
    return g_rgb;
}

extern "C" void pmsoft_next(void) { if (g_pm) select_from(g_index < 0 ? 0 : g_index + 1, 1); }
extern "C" void pmsoft_prev(void) { if (g_pm) select_from(g_index < 0 ? 0 : g_index - 1, -1); }
extern "C" void pmsoft_select(int index) { if (g_pm) select_from(index, 1); }
extern "C" int pmsoft_preset_count(void) { return g_pm ? (int)g_pm->getPlaylistSize() : 0; }
extern "C" int pmsoft_preset_index(void) { return g_index; }
extern "C" const char *pmsoft_preset_name(void) { return g_pm ? g_name.c_str() : ""; }
extern "C" void pmsoft_set_auto(int seconds) { g_auto_s = seconds > 0 ? seconds : 0; }
extern "C" void pmsoft_set_fixed_timestep(float fps)
{
    /* applied by the next pmsoft_open(); the clock cannot jump while open */
    g_fixed_req = fps > 0.0f ? fps : 0.0f;
}
extern "C" unsigned long pmsoft_softgl_heap(void) { return sglHeapBytes(); }

extern "C" void pmsoft_close(void)
{
    if (g_pm) {
        try { delete g_pm; } catch (...) {}
        g_pm = 0;
    }
    godmodeu_ticks_hook = 0;
    if (g_rgb) { std::free(g_rgb); g_rgb = 0; }
    sglShutdown();
    g_pcm_pos = g_pcm_pending = 0;
    g_index = -1;
    g_name.clear();
    g_frames_in_preset = 0;
}
