/*
 * pm4 - projectM 4 on the Wii U's GPU, for GodModeU's MilkDrop visualizer. See include/pm4.h.
 *
 * projectM draws into "the default framebuffer", which gx2gl takes from libwhb's TV colour buffer. Here that is
 * an off-screen colour buffer the size of the visualizer, with a GX2 context state of its own, handed to gx2gl
 * through shim/whb_gfx_shim.c. Each frame: the new samples go in, projectM draws (compiling a new preset's
 * shaders with CafeGLSL when it changes), the GPU copies the picture to a linear surface in another context
 * state, and the CPU reads it back. The app's own screens and context states are never touched.
 *
 * Public domain (this file only).
 */
#include "pm4.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#include <coreinit/cache.h>
#include <coreinit/time.h>
#include <gx2/context.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/registers.h>
#include <gx2/surface.h>

#include <gx2gl/present.h>
#include <gx2gl/proc.h>

#include <projectM-4/projectM.h>

extern "C" void pm4_whb_set_target(GX2ContextState *ctx, GX2ColorBuffer *color, GX2DepthBuffer *depth);
extern "C" const unsigned char pm4_presets_bin[], pm4_presets_bin_end[];

namespace {

struct preset_t {
    std::string name;
    const char *data;
    uint32_t len;
};

struct state_t {
    bool open;
    int w, h;
    GX2ContextState *ctx, *copy_ctx;
    GX2ColorBuffer color;
    GX2DepthBuffer depth;
    GX2Surface stage;
    GX2GL_Context gl;
    projectm_handle pm;
    std::vector<preset_t> presets;
    std::vector<int> order;
    int pos;                            /* index into order */
    int skip;
    int auto_seconds;
    OSTime switch_at;
    std::string failed;                 /* set by projectM when a preset can't load */
    std::string log_path;
    std::string note;                   /* gx2gl's or projectM's last message, for a start that fails */
    int since_open;                     /* frames drawn since pm4_open, for the orientation test */
    /* timings */
    double load_ms;
    double frame_ms_sum, frame_ms_max, read_ms_sum;
    int frames;
    double avg_ms;                      /* over the last second, for the status line */
    double win_sum;
    int win_n;
    OSTime win_start;
    int bad;
    char status[200];
};

state_t S;

double ms_since(OSTime t) { return (double)OSTicksToMicroseconds(OSGetSystemTime() - t) / 1000.0; }

uint32_t rd32(const unsigned char *p) { return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

/* libpmsoft's presets.bin (its tools/pack-presets.py has the format) */
bool parse_presets()
{
    const unsigned char *p = pm4_presets_bin, *end = pm4_presets_bin_end;
    if (end - p < 8 || memcmp(p, "PMB1", 4) != 0) return false;
    uint32_t n = rd32(p + 4);
    p += 8;
    S.presets.clear();
    for (uint32_t i = 0; i < n; i++) {
        if (end - p < 2) return false;
        uint32_t nl = (p[0] << 8) | p[1];
        p += 2;
        if ((uint32_t)(end - p) < nl + 4) return false;
        std::string name((const char *)p, nl);
        if (name.size() > 5 && name.compare(name.size() - 5, 5, ".milk") == 0) name.resize(name.size() - 5);
        p += nl;
        uint32_t dl = rd32(p);
        p += 4;
        if ((uint32_t)(end - p) < dl) return false;
        S.presets.push_back({name, (const char *)p, dl});
        p += dl;
    }
    return !S.presets.empty();
}

void *mem2(uint32_t size, uint32_t align)
{
    void *p = memalign(align < 64 ? 64 : align, size);
    if (p) {
        memset(p, 0, size);
        GX2Invalidate(GX2_INVALIDATE_MODE_CPU, p, size);
    }
    return p;
}

bool targets_init(int w, int h)
{
    GX2Surface *c = &S.color.surface;
    memset(&S.color, 0, sizeof(S.color));
    c->use = (GX2SurfaceUse)(GX2_SURFACE_USE_COLOR_BUFFER | GX2_SURFACE_USE_TEXTURE);
    c->dim = GX2_SURFACE_DIM_TEXTURE_2D;
    c->width = w;
    c->height = h;
    c->depth = 1;
    c->mipLevels = 1;
    c->format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
    c->aa = GX2_AA_MODE1X;
    c->tileMode = GX2_TILE_MODE_DEFAULT;
    S.color.viewNumSlices = 1;
    GX2CalcSurfaceSizeAndAlignment(c);
    GX2InitColorBufferRegs(&S.color);
    c->image = mem2(c->imageSize, c->alignment);

    GX2Surface *d = &S.depth.surface;
    memset(&S.depth, 0, sizeof(S.depth));
    d->use = (GX2SurfaceUse)(GX2_SURFACE_USE_DEPTH_BUFFER | GX2_SURFACE_USE_TEXTURE);
    d->dim = GX2_SURFACE_DIM_TEXTURE_2D;
    d->width = w;
    d->height = h;
    d->depth = 1;
    d->mipLevels = 1;
    d->format = GX2_SURFACE_FORMAT_FLOAT_D24_S8;
    d->aa = GX2_AA_MODE1X;
    d->tileMode = GX2_TILE_MODE_DEFAULT;
    S.depth.viewNumSlices = 1;
    S.depth.depthClear = 1.0f;
    GX2CalcSurfaceSizeAndAlignment(d);
    GX2InitDepthBufferRegs(&S.depth);
    d->image = mem2(d->imageSize, d->alignment);

    GX2Surface *st = &S.stage;
    memset(st, 0, sizeof(*st));
    st->use = GX2_SURFACE_USE_TEXTURE;
    st->dim = GX2_SURFACE_DIM_TEXTURE_2D;
    st->width = w;
    st->height = h;
    st->depth = 1;
    st->mipLevels = 1;
    st->format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
    st->aa = GX2_AA_MODE1X;
    st->tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
    GX2CalcSurfaceSizeAndAlignment(st);
    st->image = mem2(st->imageSize, st->alignment);

    S.ctx = (GX2ContextState *)mem2(sizeof(GX2ContextState), GX2_CONTEXT_STATE_ALIGNMENT);
    S.copy_ctx = (GX2ContextState *)mem2(sizeof(GX2ContextState), GX2_CONTEXT_STATE_ALIGNMENT);
    if (!c->image || !d->image || !st->image || !S.ctx || !S.copy_ctx) return false;
    GX2SetupContextStateEx(S.copy_ctx, TRUE);
    GX2SetupContextStateEx(S.ctx, TRUE);
    GX2SetContextState(S.ctx);
    GX2SetColorBuffer(&S.color, GX2_RENDER_TARGET_0);
    GX2SetDepthBuffer(&S.depth);
    GX2SetViewport(0, 0, (float)w, (float)h, 0.0f, 1.0f);
    GX2SetScissor(0, 0, w, h);
    return true;
}

void targets_free()
{
    free(S.color.surface.image);
    free(S.depth.surface.image);
    free(S.stage.image);
    free(S.ctx);
    free(S.copy_ctx);
    S.color.surface.image = S.depth.surface.image = S.stage.image = nullptr;
    S.ctx = S.copy_ctx = nullptr;
}

void on_failed(const char *file, const char *message, void *)
{
    (void)file;
    S.failed = message && *message ? message : "could not load";
}

void *load_proc(const char *name, void *) { return GX2GL_GetProcAddress(name); }

void log_line(const char *line)
{
    if (S.log_path.empty()) return;
    FILE *f = fopen(S.log_path.c_str(), "a");
    if (!f) return;
    fputs(line, f);
    fputc('\n', f);
    fclose(f);
}

/* a message from gx2gl or projectM, on one line (projectM's can hold line breaks) */
void log_tagged(const char *tag, const char *msg)
{
    S.note = msg ? msg : "";
    for (char &c : S.note)
        if (c == '\n' || c == '\r') c = ' ';
    log_line((std::string(tag) + S.note).c_str());
}

void on_log(const char *message, projectm_log_level, void *) { log_tagged("projectM: ", message); }

/* why it couldn't start, on the screen in short and in the log with the last message before it */
int fail(char *err, size_t errsz, int w, int h, const char *why)
{
    snprintf(err, errsz, "%s", why);
    char line[600];
    snprintf(line, sizeof(line), "--- could not start at %dx%d: %s%s%.400s", w, h, why,
             S.note.empty() ? "" : "; the last message before it: ", S.note.c_str());
    log_line(line);
    return -1;
}

const preset_t *current() { return S.order.empty() ? nullptr : &S.presets[S.order[S.pos]]; }

#define UP_TEST_FRAMES 150              /* about five seconds at 30 a second */

/* For the first seconds, a red bar across the bottom quarter, drawn through OpenGL as projectM draws: on the screen
 * it should sit at the bottom too, or the picture is upside down (GX2 and OpenGL count rows from opposite ends). */
void up_test()
{
    typedef void (*enable_fn)(unsigned);
    typedef void (*scissor_fn)(int, int, int, int);
    typedef void (*clear_color_fn)(float, float, float, float);
    typedef void (*clear_fn)(unsigned);
    typedef void (*get_floats_fn)(unsigned, float *);
    typedef void (*get_ints_fn)(unsigned, int *);
    typedef unsigned char (*is_enabled_fn)(unsigned);
    static get_floats_fn get_floats = (get_floats_fn)GX2GL_GetProcAddress("glGetFloatv");
    static get_ints_fn get_ints = (get_ints_fn)GX2GL_GetProcAddress("glGetIntegerv");
    static is_enabled_fn is_enabled = (is_enabled_fn)GX2GL_GetProcAddress("glIsEnabled");
    static enable_fn enable = (enable_fn)GX2GL_GetProcAddress("glEnable");
    static enable_fn disable = (enable_fn)GX2GL_GetProcAddress("glDisable");
    static scissor_fn scissor = (scissor_fn)GX2GL_GetProcAddress("glScissor");
    static clear_color_fn clear_color = (clear_color_fn)GX2GL_GetProcAddress("glClearColor");
    static clear_fn clear = (clear_fn)GX2GL_GetProcAddress("glClear");
    if (!enable || !disable || !scissor || !clear_color || !clear || !get_floats || !get_ints || !is_enabled) return;
    const unsigned scissor_test = 0x0C11, scissor_box = 0x0C10, clear_value = 0x0C22, color_buffer_bit = 0x4000;
    /* projectM's own state put back after: a red clear colour left behind turned the whole picture red */
    float old_color[4];
    int old_box[4];
    get_floats(clear_value, old_color);
    get_ints(scissor_box, old_box);
    bool was_on = is_enabled(scissor_test);
    enable(scissor_test);
    scissor(0, 0, S.w, S.h / 4);        /* OpenGL's y = 0 is the bottom row */
    clear_color(1, 0, 0, 1);
    clear(color_buffer_bit);
    clear_color(old_color[0], old_color[1], old_color[2], old_color[3]);
    scissor(old_box[0], old_box[1], old_box[2], old_box[3]);
    if (!was_on) disable(scissor_test);
}

/* the timings of the preset that is leaving, one line in the log */
void log_preset()
{
    const preset_t *p = current();
    if (!p || !S.frames) return;
    char line[400];
    snprintf(line, sizeof(line), "%s\t%dx%d\tload %.0f ms\t%d frames\tavg %.1f ms\tmax %.1f ms\treadback %.1f ms",
             p->name.c_str(), S.w, S.h, S.load_ms, S.frames, S.frame_ms_sum / S.frames, S.frame_ms_max,
             S.read_ms_sum / S.frames);
    log_line(line);
}

/* loads order[pos], or the next ones that load: hard cuts, so the timings are one preset's */
void load_at(int pos)
{
    int n = (int)S.order.size();
    for (int tries = 0; tries < n; tries++) {
        S.pos = ((pos + tries) % n + n) % n;
        const preset_t *p = current();
        std::string text(p->data, p->len);
        S.failed.clear();
        OSTime t0 = OSGetSystemTime();
        projectm_load_preset_data(S.pm, text.c_str(), false);
        S.load_ms = ms_since(t0);
        S.frames = 0;
        S.frame_ms_sum = S.frame_ms_max = S.read_ms_sum = 0;
        S.switch_at = S.auto_seconds > 0 ? OSGetSystemTime() + OSSecondsToTicks(S.auto_seconds) : 0;
        if (S.failed.empty()) return;
        S.bad++;
        char line[400];
        snprintf(line, sizeof(line), "%s\tFAILED (%.0f ms): %.300s", p->name.c_str(), S.load_ms, S.failed.c_str());
        log_line(line);
    }
}

void step(int by)
{
    log_preset();
    load_at(S.pos + by);
}

} // namespace

extern "C" void pm4_note(const char *line) { log_tagged("gx2gl: ", line); }

extern "C" int pm4_open(int w, int h, int auto_seconds, const char *log_path, char *err, size_t errsz)
{
    if (S.open) pm4_close();
    S.log_path = log_path ? log_path : "";
    S.note.clear();
    S.since_open = 0;
    /* projectM takes an app's own GL loader for an EGL context, and then, finding no EGL on the Wii U, refuses
     * to use it: this check off, it asks gx2gl's loader first. Read once, before projectM's first GL call. */
    setenv("PROJECTM_GLRESOLVER_STRICT_CONTEXT_GATE", "0", 1);
    projectm_set_log_callback(on_log, false, nullptr);
    projectm_set_log_level(PROJECTM_LOG_LEVEL_WARN, false);
    if (w < 16 || h < 16) return fail(err, errsz, w, h, "the picture is too small");
    if (!parse_presets()) return fail(err, errsz, w, h, "the built-in presets are damaged");
    if (!targets_init(w, h)) {
        targets_free();
        return fail(err, errsz, w, h, "not enough memory for the picture");
    }
    S.w = w;
    S.h = h;
    pm4_whb_set_target(S.ctx, &S.color, &S.depth);
    S.gl = GX2GL_CreateContext();
    if (!S.gl) {
        pm4_whb_set_target(nullptr, nullptr, nullptr);
        targets_free();
        return fail(err, errsz, w, h, "gx2gl could not start");
    }
    OSTime t0 = OSGetSystemTime();
    S.pm = projectm_create_with_opengl_load_proc(load_proc, nullptr);
    if (!S.pm) {
        GX2GL_DeleteContext(S.gl);
        pm4_whb_set_target(nullptr, nullptr, nullptr);
        targets_free();
        return fail(err, errsz, w, h, "projectM could not start on gx2gl");
    }
    double start_ms = ms_since(t0);
    projectm_set_window_size(S.pm, (size_t)w, (size_t)h);
    projectm_set_mesh_size(S.pm, 32, 24);
    projectm_set_fps(S.pm, 30);
    projectm_set_preset_locked(S.pm, true);
    projectm_set_preset_duration(S.pm, 100000.0);
    projectm_set_hard_cut_enabled(S.pm, false);
    projectm_set_aspect_correction(S.pm, true);
    projectm_set_preset_switch_failed_event_callback(S.pm, on_failed, nullptr);

    S.order.resize(S.presets.size());
    for (size_t i = 0; i < S.order.size(); i++) S.order[i] = (int)i;
    srand((unsigned)OSGetSystemTick());
    for (size_t i = S.order.size() - 1; i > 0; i--) {
        size_t j = (size_t)rand() % (i + 1);
        int t = S.order[i];
        S.order[i] = S.order[j];
        S.order[j] = t;
    }
    S.auto_seconds = auto_seconds;
    S.skip = 0;
    S.bad = 0;
    S.avg_ms = 0;
    S.win_sum = 0;
    S.win_n = 0;
    S.win_start = OSGetSystemTime();
    S.open = true;

    char line[200];
    char *ver = projectm_get_version_string();
    snprintf(line, sizeof(line), "--- projectM %s on gx2gl, %dx%d, %d presets, started in %.0f ms",
             ver ? ver : "4", w, h, (int)S.presets.size(), start_ms);
    projectm_free_string(ver);
    log_line(line);
    S.pos = 0;
    load_at(0);
    GX2GL_EndFrame();
    return 0;
}

extern "C" int pm4_frame(const int16_t *stereo, int frames, uint8_t *rgba)
{
    if (!S.open) return -1;
    pm4_whb_set_target(S.ctx, &S.color, &S.depth);
    GX2GL_BeginFrame();
    if (S.skip) {
        int by = S.skip;
        S.skip = 0;
        step(by);
    } else if (S.switch_at && OSGetSystemTime() >= S.switch_at) {
        step(1);
    }
    if (frames > 0) projectm_pcm_add_int16(S.pm, stereo, (unsigned)frames, PROJECTM_STEREO);
    OSTime t0 = OSGetSystemTime();
    projectm_opengl_render_frame(S.pm);
    if (S.since_open++ < UP_TEST_FRAMES) up_test();
    GX2GL_EndFrame();

    /* read the picture back through a linear surface, in a context state of its own */
    OSTime t1 = OSGetSystemTime();
    GX2SetContextState(S.copy_ctx);
    GX2Invalidate(GX2_INVALIDATE_MODE_COLOR_BUFFER, S.color.surface.image, S.color.surface.imageSize);
    GX2CopySurface(&S.color.surface, 0, 0, &S.stage, 0, 0);
    GX2DrawDone();
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, S.stage.image, S.stage.imageSize);
    DCInvalidateRange(S.stage.image, S.stage.imageSize);
    const uint8_t *src = (const uint8_t *)S.stage.image;
    size_t row = (size_t)S.w * 4, pitch = (size_t)S.stage.pitch * 4;
    for (int y = 0; y < S.h; y++) {
        uint8_t *d = rgba + y * row;
        memcpy(d, src + y * pitch, row);
        for (int x = 0; x < S.w; x++) d[x * 4 + 3] = 255;
    }
    double read_ms = ms_since(t1);
    double ms = ms_since(t0);

    S.frames++;
    S.frame_ms_sum += ms;
    S.read_ms_sum += read_ms;
    if (ms > S.frame_ms_max) S.frame_ms_max = ms;
    S.win_sum += ms;
    S.win_n++;
    if (ms_since(S.win_start) >= 1000.0) {
        S.avg_ms = S.win_sum / S.win_n;
        S.win_sum = 0;
        S.win_n = 0;
        S.win_start = OSGetSystemTime();
    }
    return 0;
}

extern "C" void pm4_skip(int by)
{
    if (S.open) S.skip += by;
}

extern "C" void pm4_status(char *out, size_t cap)
{
    if (!S.open) {
        snprintf(out, cap, "%s", "");
        return;
    }
    const preset_t *p = current();
    const char *name = p ? p->name.c_str() : "";
    const char *slash = strrchr(name, '/');
    if (slash) name = slash + 1;
    if (S.since_open < UP_TEST_FRAMES)
        snprintf(out, cap, "the red bar belongs at the bottom, else it's upside down  %s", name);
    else if (S.avg_ms > 0)
        snprintf(out, cap, "%.1f ms/frame  load %.0f ms  %s", S.avg_ms, S.load_ms, name);
    else
        snprintf(out, cap, "load %.0f ms  %s", S.load_ms, name);
}

extern "C" int pm4_preset_count(void) { return (int)S.presets.size(); }

extern "C" void pm4_close(void)
{
    if (!S.open) return;
    pm4_whb_set_target(S.ctx, &S.color, &S.depth);
    GX2GL_BeginFrame();
    log_preset();
    projectm_destroy(S.pm);
    S.pm = nullptr;
    GX2GL_EndFrame();
    GX2GL_DeleteContext(S.gl);
    S.gl = nullptr;
    GX2DrawDone();
    pm4_whb_set_target(nullptr, nullptr, nullptr);
    targets_free();
    S.open = false;
}
