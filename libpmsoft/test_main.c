/*
 * test_main.c - host test for pmsoft (public domain).
 * Usage: test_main [preset_dir] [frames_per_preset] [num_presets] [WxH ...]
 * Renders frames_per_preset frames for num_presets presets spread over the
 * directory, at each size, feeding synthetic 48 kHz audio (1600 frames per
 * rendered frame), and writes the last frame of each as out/<W>x<H>_<idx>_<name>.ppm.
 */
#define _POSIX_C_SOURCE 199309L
#include "pmsoft.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#define RATE 48000
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define FRAMES_PER_RENDER 1600

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static unsigned long g_sample = 0;
static unsigned int g_noise = 12345;

/* kick at 120 bpm (pitch sweep 150->45 Hz, fast decay), a bass note,
 * a slowly modulated chord and a little hi-hat noise on the off-beats */
static void synth(short *out, int frames)
{
    int i;
    for (i = 0; i < frames; i++, g_sample++) {
        double t = (double)g_sample / RATE;
        double tb = fmod(t, 0.5);                 /* time since last beat */
        double toff = fmod(t + 0.25, 0.5);        /* time since off-beat */
        double kf = 45.0 + 105.0 * exp(-tb * 30.0);
        double kick = sin(2 * M_PI * (45.0 * tb + 105.0 / 30.0 * (1 - exp(-tb * 30.0)))) * exp(-tb * 7.0);
        double bass = 0.25 * sin(2 * M_PI * 55.0 * t) * (0.5 + 0.5 * sin(2 * M_PI * 0.25 * t));
        double chord = 0.12 * (sin(2 * M_PI * 220.0 * t) + sin(2 * M_PI * 277.2 * t) + sin(2 * M_PI * 329.6 * t))
                       * (0.6 + 0.4 * sin(2 * M_PI * 0.5 * t));
        double lead = 0.10 * sin(2 * M_PI * (880.0 + 40.0 * sin(2 * M_PI * 3.0 * t)) * t);
        double hat;
        double l, r;
        g_noise = g_noise * 1103515245u + 12345u;
        hat = ((double)((g_noise >> 8) & 0xFFFF) / 32768.0 - 1.0) * 0.15 * exp(-toff * 60.0);
        (void)kf;
        l = 0.8 * kick + bass + chord + lead * 0.7 + hat;
        r = 0.8 * kick + bass + chord * 0.8 + lead + hat * 0.7;
        l = l > 1 ? 1 : (l < -1 ? -1 : l);
        r = r > 1 ? 1 : (r < -1 ? -1 : r);
        out[i * 2] = (short)(l * 30000);
        out[i * 2 + 1] = (short)(r * 30000);
    }
}

static void write_ppm(const char *fn, const unsigned char *rgb, int w, int h)
{
    FILE *f = fopen(fn, "wb");
    if (!f) { perror(fn); return; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    fwrite(rgb, 1, (size_t)w * h * 3, f);
    fclose(f);
}

static void sanitize(char *dst, const char *src, size_t n)
{
    size_t i;
    for (i = 0; i + 1 < n && src[i]; i++) {
        char c = src[i];
        dst[i] = ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') ? c : '_';
    }
    dst[i] = 0;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "/home/claude/ext/pm/projectM-2.0.1-Source/presets";
    int frames = argc > 2 ? atoi(argv[2]) : 90;
    int npres = argc > 3 ? atoi(argv[3]) : 10;
    int sizes[8][2] = {{256, 192}, {320, 240}};
    int nsizes = 2, s;
    short audio[FRAMES_PER_RENDER * 2];

    if (argc > 4) {
        int i;
        nsizes = 0;
        for (i = 4; i < argc && nsizes < 8; i++)
            if (sscanf(argv[i], "%dx%d", &sizes[nsizes][0], &sizes[nsizes][1]) == 2) nsizes++;
    }

    for (s = 0; s < nsizes; s++) {
        int w = sizes[s][0], h = sizes[s][1], p, count;
        char err[256];
        double total_ms = 0, worst = 0;
        long total_frames = 0;
        pmsoft_set_fixed_timestep(30.0f);
        /* PMTEST_MESH="MXxMY" and PMTEST_TEXSIZE=N override the defaults (0 = default) */
        int mx = 0, my = 0, ts = 0;
        if (getenv("PMTEST_MESH")) sscanf(getenv("PMTEST_MESH"), "%dx%d", &mx, &my);
        if (getenv("PMTEST_TEXSIZE")) ts = atoi(getenv("PMTEST_TEXSIZE"));
        if (pmsoft_open_ex(dir, w, h, mx, my, ts, err, sizeof(err)) != 0) {
            fprintf(stderr, "pmsoft_open(%dx%d) failed: %s\n", w, h, err);
            return 1;
        }
        count = pmsoft_preset_count();
        printf("== %dx%d: %d presets, softgl heap %lu bytes\n", w, h, count, pmsoft_softgl_heap());
        for (p = 0; p < npres; p++) {
            int idx = (int)((long)p * count / npres), f;
            const char *only = getenv("PMTEST_PRESET");          /* debug: one preset index */
            const char *every = getenv("PMTEST_DUMP_EVERY");     /* debug: dump every N frames */
            const unsigned char *rgb = NULL;
            double pms = 0;
            char fn[512], nm[200];
            g_sample = 0;
            if (only) { idx = atoi(only); if (p > 0) break; }
            pmsoft_select(idx);
            for (f = 0; f < frames; f++) {
                double t0, t1;
                synth(audio, FRAMES_PER_RENDER);
                pmsoft_pcm(audio, FRAMES_PER_RENDER);
                t0 = now_ms();
                rgb = pmsoft_render();
                t1 = now_ms();
                pms += t1 - t0;
                if (t1 - t0 > worst) worst = t1 - t0;
                if (every && atoi(every) > 0 && (f + 1) % atoi(every) == 0 && f + 1 < frames) {
                    snprintf(fn, sizeof(fn), "out/%dx%d_%03d_f%03d.ppm", w, h, idx, f + 1);
                    write_ppm(fn, rgb, w, h);
                }
            }
            total_ms += pms; total_frames += frames;
            sanitize(nm, pmsoft_preset_name(), sizeof(nm));
            snprintf(fn, sizeof(fn), "out/%dx%d_%03d_%s.ppm", w, h, pmsoft_preset_index(), nm);
            if (rgb) write_ppm(fn, rgb, w, h);
            printf("  [%3d] %-60.60s %6.2f ms/frame\n", pmsoft_preset_index(), pmsoft_preset_name(), pms / frames);
            fflush(stdout);
        }
        printf("== %dx%d: average %.2f ms/frame over %ld frames (worst frame %.2f ms), softgl heap %lu bytes\n",
               w, h, total_ms / total_frames, total_frames, worst, pmsoft_softgl_heap());
        pmsoft_close();
    }
    return 0;
}
