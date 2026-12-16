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
#include <sys/stat.h>
#include <map>
#include <string>
#include <vector>

#include <coreinit/cache.h>
#include <coreinit/time.h>
#include <gx2/context.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/registers.h>
#include <gx2/surface.h>
#include <gx2/texture.h>

#include <gl/gl.h>
#include <gx2gl/present.h>
#include <gx2gl/proc.h>

#include <projectM-4/projectM.h>

extern "C" void pm4_whb_set_target(GX2ContextState *ctx, GX2ColorBuffer *color, GX2DepthBuffer *depth);
extern "C" const unsigned char pm4_presets_bin[], pm4_presets_bin_end[];
extern "C" GX2Texture *gl_get_gx2_texture(GLuint id);   /* gx2gl's own, for reading textures back */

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
    GLuint up_prog, up_vao, up_vbo;
    bool up_tried;
    /* diagnostics */
    std::map<GLuint, std::string> shader_src;   /* until the shader compiles */
    std::map<GLuint, int> tex_fbo;              /* texture -> framebuffer * 16 + attachment it was last put on */
    int shader_failures;
    GLenum gl_err[4];                           /* the different GL errors seen during this preset */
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

/* Diagnostics, through projectM's own GL calls: CafeGLSL can refuse a shader Mesa takes, and projectM's message
 * doesn't say why, so each failure goes to pm4.log with its first error line and its source to pm4-shaders/. */
void shader_failed(const char *what, const char *info, const std::string &src)
{
    const preset_t *p = current();
    std::string first(info, strcspn(info, "\r\n"));
    char line[600];
    snprintf(line, sizeof(line), "%s\t%s failed: %.450s", p ? p->name.c_str() : "(start)", what, first.c_str());
    log_line(line);
    if (++S.shader_failures > 20 || S.log_path.empty()) return;
    std::string dir = S.log_path.substr(0, S.log_path.rfind('/') + 1) + "pm4-shaders";
    mkdir(dir.c_str(), 0777);
    snprintf(line, sizeof(line), "%s/%02d.txt", dir.c_str(), S.shader_failures);
    FILE *f = fopen(line, "w");
    if (!f) return;
    fprintf(f, "%s\n%s\n\n%s\n\n%s\n", p ? p->name.c_str() : "(start)", what, info, src.c_str());
    fclose(f);
}

void shader_source_kept(GLuint shader, GLsizei count, const GLchar *const *str, const GLint *len)
{
    std::string &src = S.shader_src[shader];
    src.clear();
    for (GLsizei i = 0; i < count; i++) src.append(str[i], len && len[i] >= 0 ? (size_t)len[i] : strlen(str[i]));
    glShaderSource(shader, count, str, len);
}

void compile_logged(GLuint shader)
{
    glCompileShader(shader);
    GLint ok = GL_FALSE, type = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char info[1024] = "";
        glGetShaderiv(shader, GL_SHADER_TYPE, &type);
        glGetShaderInfoLog(shader, sizeof(info), nullptr, info);
        shader_failed(type == GL_VERTEX_SHADER ? "vertex shader" : "fragment shader", info, S.shader_src[shader]);
    }
    S.shader_src.erase(shader);
}

void link_logged(GLuint program)
{
    glLinkProgram(program);
    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char info[1024] = "";
        glGetProgramInfoLog(program, sizeof(info), nullptr, info);
        shader_failed("program link", info, "");
    }
}

void attach_noted(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level)
{
    GLint fbo = 0;
    glGetIntegerv(target == GL_READ_FRAMEBUFFER ? GL_READ_FRAMEBUFFER_BINDING : GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
    if (texture) S.tex_fbo[texture] = fbo * 16 + (int)(attachment - GL_COLOR_ATTACHMENT0);
    glFramebufferTexture2D(target, attachment, textarget, texture, level);
}

void *load_proc(const char *name, void *)
{
    if (!strcmp(name, "glShaderSource")) return (void *)shader_source_kept;
    if (!strcmp(name, "glCompileShader")) return (void *)compile_logged;
    if (!strcmp(name, "glLinkProgram")) return (void *)link_logged;
    if (!strcmp(name, "glFramebufferTexture2D")) return (void *)attach_noted;
    return GX2GL_GetProcAddress(name);
}

void note_gl_errors()
{
    for (int n = 0; n < 8; n++) {
        GLenum e = glGetError();
        if (e == GL_NO_ERROR) return;
        for (GLenum &slot : S.gl_err) {
            if (slot == e) break;
            if (!slot) {
                slot = e;
                break;
            }
        }
    }
}

/* the mean of each channel, read through a linear copy as the picture is; false for formats not decoded here */
bool surface_mean(const GX2Surface *src, float mean[4])
{
    GX2Surface lin = *src;
    lin.use = GX2_SURFACE_USE_TEXTURE;
    lin.aa = GX2_AA_MODE1X;
    lin.depth = 1;
    lin.mipLevels = 1;
    lin.tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
    lin.swizzle = 0;
    lin.image = lin.mipmaps = nullptr;
    GX2CalcSurfaceSizeAndAlignment(&lin);
    uint32_t bpp = src->format == GX2_SURFACE_FORMAT_FLOAT_R16_G16_B16_A16 ? 8
                 : src->format == GX2_SURFACE_FORMAT_UNORM_R8 ? 1 : 4;
    switch (src->format) {
    case GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8: case GX2_SURFACE_FORMAT_SRGB_R8_G8_B8_A8:
    case GX2_SURFACE_FORMAT_UNORM_R10_G10_B10_A2: case GX2_SURFACE_FORMAT_FLOAT_R16_G16:
    case GX2_SURFACE_FORMAT_FLOAT_R16_G16_B16_A16: case GX2_SURFACE_FORMAT_UNORM_R8: break;
    default: return false;
    }
    lin.image = mem2(lin.imageSize, lin.alignment);
    if (!lin.image) return false;
    GX2Invalidate((GX2InvalidateMode)(GX2_INVALIDATE_MODE_COLOR_BUFFER | GX2_INVALIDATE_MODE_TEXTURE), src->image,
                  src->imageSize);
    GX2CopySurface(src, 0, 0, &lin, 0, 0);
    GX2DrawDone();
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, lin.image, lin.imageSize);
    DCInvalidateRange(lin.image, lin.imageSize);
    auto half = [](const uint8_t *b) {
        uint16_t h = b[0] | (b[1] << 8);    /* the GPU's byte order */
        int e = (h >> 10) & 31, m = h & 1023;
        float v = e == 0 ? m / 16777216.0f : e == 31 ? 65504.0f : (1024 + m) * (float)(1 << e) / 33554432.0f;
        return h & 0x8000 ? -v : v;
    };
    double sum[4] = {0, 0, 0, 0};
    for (uint32_t y = 0; y < src->height; y++) {
        const uint8_t *row = (const uint8_t *)lin.image + (size_t)y * lin.pitch * bpp;
        for (uint32_t x = 0; x < src->width; x++) {
            const uint8_t *px = row + x * bpp;
            switch (src->format) {
            case GX2_SURFACE_FORMAT_UNORM_R10_G10_B10_A2: {
                uint32_t v = px[0] | (px[1] << 8) | (px[2] << 16) | ((uint32_t)px[3] << 24);
                sum[0] += (v & 1023) / 1023.0;
                sum[1] += ((v >> 10) & 1023) / 1023.0;
                sum[2] += ((v >> 20) & 1023) / 1023.0;
                sum[3] += (v >> 30) / 3.0;
                break;
            }
            case GX2_SURFACE_FORMAT_FLOAT_R16_G16: sum[0] += half(px); sum[1] += half(px + 2); break;
            case GX2_SURFACE_FORMAT_FLOAT_R16_G16_B16_A16:
                for (int c = 0; c < 4; c++) sum[c] += half(px + c * 2);
                break;
            case GX2_SURFACE_FORMAT_UNORM_R8: sum[0] += px[0] / 255.0; break;
            default:
                for (int c = 0; c < 4; c++) sum[c] += px[c] / 255.0;
            }
        }
    }
    free(lin.image);
    for (int c = 0; c < 4; c++) mean[c] = (float)(sum[c] / ((double)src->width * src->height));
    return true;
}

/* Once per preset, every 2D texture's mean colour, read straight from GX2. projectM's two main images and its
 * flip copy should look like the picture; black ones under a picture with waves mean the feedback chain broke. */
void probe_textures()
{
    const preset_t *p = current();
    char line[300];
    snprintf(line, sizeof(line), "  textures after %d frames of %s (id size format [fbo.attachment]: mean r g b a)",
             S.frames, p ? p->name.c_str() : "");
    std::string all = line;     /* one write: a line at a time to the SD card would stall the music */
    for (GLuint id = 1; id < 2048; id++) {
        if (!glIsTexture(id)) continue;
        GX2Texture *t = gl_get_gx2_texture(id);
        if (!t || !t->surface.image || t->surface.dim != GX2_SURFACE_DIM_TEXTURE_2D) continue;
        char where[24] = "";
        auto it = S.tex_fbo.find(id);
        if (it != S.tex_fbo.end()) snprintf(where, sizeof(where), " [%d.%d]", it->second / 16, it->second % 16);
        float m[4];
        if (surface_mean(&t->surface, m))
            snprintf(line, sizeof(line), "  tex %u %ux%u %x%s: %.3f %.3f %.3f %.3f", id, t->surface.width,
                     t->surface.height, (unsigned)t->surface.format, where, m[0], m[1], m[2], m[3]);
        else
            snprintf(line, sizeof(line), "  tex %u %ux%u %x%s: format not read", id, t->surface.width,
                     t->surface.height, (unsigned)t->surface.format, where);
        all += '\n';
        all += line;
    }
    log_line(all.c_str());
}

#define UP_TEST_FRAMES 150              /* about five seconds at 30 a second */
#define PROBE_FRAME 30                  /* frames into each preset when its textures are read */

/* For the first seconds, a red quad over the bottom quarter in OpenGL's coordinates (y = -1 is the bottom), drawn
 * into the picture as projectM draws: on the screen it should sit at the bottom too, or the picture is upside down.
 * A scissored glClear can't do this on gx2gl, whose clears fill the whole buffer. */
void up_test()
{
    if (!S.up_tried) {
        S.up_tried = true;
        static const char *vs = "#version 330\nlayout(location = 0) in vec2 pos;\n"
                                "void main() { gl_Position = vec4(pos, 0.0, 1.0); }\n";
        static const char *fs = "#version 330\nout vec4 color;\nvoid main() { color = vec4(1.0, 0.0, 0.0, 1.0); }\n";
        static const float quad[8] = {-1, -1, 1, -1, -1, -0.5f, 1, -0.5f};
        GLuint v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(v, 1, &vs, nullptr);
        glShaderSource(f, 1, &fs, nullptr);
        glCompileShader(v);
        glCompileShader(f);
        GLuint prog = glCreateProgram();
        glAttachShader(prog, v);
        glAttachShader(prog, f);
        glLinkProgram(prog);
        glDeleteShader(v);
        glDeleteShader(f);
        GLint ok = GL_FALSE, old_vao = 0, old_buf = 0;
        glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        if (!ok) {
            glDeleteProgram(prog);
            log_line("--- the up test's shader didn't build, so there's no red bar");
            return;
        }
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &old_vao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &old_buf);
        glGenVertexArrays(1, &S.up_vao);
        glGenBuffers(1, &S.up_vbo);
        glBindVertexArray(S.up_vao);
        glBindBuffer(GL_ARRAY_BUFFER, S.up_vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
        glEnableVertexAttribArray(0);
        glBindVertexArray((GLuint)old_vao);
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint)old_buf);
        S.up_prog = prog;
    }
    if (!S.up_prog) return;
    /* projectM's state goes back as it was: what it leaves set, it counts on */
    GLint old_prog = 0, old_vao = 0, old_fb = 0, vp[4];
    glGetIntegerv(GL_CURRENT_PROGRAM, &old_prog);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &old_vao);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &old_fb);
    glGetIntegerv(GL_VIEWPORT, vp);
    const GLenum caps[] = {GL_BLEND, GL_DEPTH_TEST, GL_SCISSOR_TEST, GL_CULL_FACE, GL_STENCIL_TEST};
    GLboolean was[5];
    for (int i = 0; i < 5; i++) {
        was[i] = glIsEnabled(caps[i]);
        glDisable(caps[i]);
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glViewport(0, 0, S.w, S.h);
    glUseProgram(S.up_prog);
    glBindVertexArray(S.up_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray((GLuint)old_vao);
    glUseProgram((GLuint)old_prog);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)old_fb);
    for (int i = 0; i < 5; i++)
        if (was[i]) glEnable(caps[i]);
}

void up_test_free()
{
    if (S.up_prog) glDeleteProgram(S.up_prog);
    if (S.up_vao) glDeleteVertexArrays(1, &S.up_vao);
    if (S.up_vbo) glDeleteBuffers(1, &S.up_vbo);
    S.up_prog = S.up_vao = S.up_vbo = 0;
    S.up_tried = false;
}

/* the timings of the preset that is leaving, one line in the log */
void log_preset()
{
    const preset_t *p = current();
    if (!p || !S.frames) return;
    char line[400], errs[80] = "";
    for (int i = 0; i < 4 && S.gl_err[i]; i++)
        snprintf(errs + strlen(errs), sizeof(errs) - strlen(errs), "%sGL error %#x", i ? ", " : "\t",
                 (unsigned)S.gl_err[i]);
    snprintf(line, sizeof(line), "%s\t%dx%d\tload %.0f ms\t%d frames\tavg %.1f ms\tmax %.1f ms\treadback %.1f ms%s",
             p->name.c_str(), S.w, S.h, S.load_ms, S.frames, S.frame_ms_sum / S.frames, S.frame_ms_max,
             S.read_ms_sum / S.frames, errs);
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
        memset(S.gl_err, 0, sizeof(S.gl_err));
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
    S.up_prog = S.up_vao = S.up_vbo = 0;
    S.up_tried = false;
    S.shader_src.clear();
    S.tex_fbo.clear();
    S.shader_failures = 0;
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
    note_gl_errors();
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
    if (S.frames == PROBE_FRAME) probe_textures();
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
    up_test_free();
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
