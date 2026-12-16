/*
 * softgl.c - software OpenGL 1.x subset for projectM 2.0.1 on slow CPUs.
 *
 * This file is released into the public domain. Anyone is free to copy,
 * modify, publish, use, compile, sell, or distribute it for any purpose,
 * commercial or non-commercial, and by any means. No warranty.
 *
 * Design notes
 *  - One global context, one RGBA8 framebuffer, origin bottom-left.
 *  - Pixels and texels are 32-bit integers 0xRRGGBBAA. They are only ever
 *    accessed as whole words and taken apart with shifts, so nothing here
 *    depends on byte order (works the same on big-endian PowerPC).
 *  - Triangles: vertices sorted by y, edges walked in 16.16 fixed point with
 *    the usual pixel-centre fill rule (no double hits on shared edges).
 *    Attributes are affine (no perspective correction needed: projectM is
 *    orthographic; a w != 1 is divided out per vertex).
 *  - Per-span setup is float; the per-pixel loop is integer only. The span
 *    loop is one always-inline template specialised at compile time for
 *    {texture mode} x {flat/smooth colour} x {blend mode}; the specialised
 *    function is picked once per triangle (no per-pixel function pointers).
 *  - Lines are drawn as GL-style aliased wide lines (parallelograms widened
 *    along the minor axis), points as squares, both through the same spans.
 *  - Texture env is MODULATE. Filters LINEAR (bilinear) and NEAREST, wraps
 *    REPEAT (power-of-two sizes) and CLAMP / CLAMP_TO_EDGE (both treated as
 *    clamp-to-edge, like MilkDrop's D3D clamp; build with -DSGL_TRUE_GL_CLAMP
 *    for spec GL_CLAMP, which blends in a black border as Mesa does). No mipmaps (mipmap min filters fall back to their base
 *    filter).
 */
#include <GL/gl.h>
#include <softgl.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>

#define SGL_MAXDIM 2048
#define SGL_GUARD  4096.0f

#if defined(__GNUC__)
#define SGL_INLINE static inline __attribute__((always_inline))
#else
#define SGL_INLINE static inline
#endif

/* ------------------------------------------------------------------ */
/* types                                                               */

typedef struct { float m[16]; } Mat;   /* column-major, like OpenGL */

typedef struct {        /* a vertex in window space */
    float x, y;
    float r, g, b, a;   /* 0..255 */
    float s, t;         /* normalised texture coords (after texture matrix) */
} SV;

enum { FMT_RGBA, FMT_RGB, FMT_LUM, FMT_LUMA, FMT_ALPHA };

typedef struct {
    uint32_t *data;
    int w, h, wmask, hmask, wshift, pow2;
    GLenum minf, magf, wraps, wrapt;
    int fmt;
    int used;           /* name is allocated */
} Tex;

typedef struct {
    GLint size; GLenum type; GLsizei stride; const unsigned char *ptr;
} Arr;

enum { TM_NONE, TM_LREP, TM_LCLAMP, TM_NEAR, TM_COUNT };
enum { B_SA_ISA, B_SA_ONE, B_SA_ZERO, B_ONE_ZERO, B_IDC_ZERO, B_ZERO_DC,
       B_ZERO_IDC, B_DC_ONE, B_ONE_ONE, B_GENERIC, B_COUNT };

typedef struct {
    uint32_t *d; int n;
    int32_t r, g, b, a, dr, dg, db, da;     /* smooth colour, 16.16 of 0..255 */
    uint32_t fr, fg, fb, fa, white;         /* flat colour */
    uint32_t u, v; int32_t du, dv;          /* texel coords, 16.16 */
    const uint32_t *T; int tw, th, twm, thm, tsh, trep;
    int tborder; uint32_t bordercol;        /* SGL_TRUE_GL_CLAMP only */
    GLenum bs, bd;                          /* generic blend factors */
} Span;

typedef void (*SpanFn)(const Span *);

typedef struct {        /* raster state for one draw call */
    int blend;
    Tex *tex;
    int stipple;
} RS;

static struct {
    int init;
    uint32_t *fb; int fbw, fbh;
    int vx, vy, vw, vh;
    int cx0, cy0, cx1, cy1;     /* clip rect = viewport & framebuffer */
    GLenum matmode;
    Mat mv[32]; int mvsp;
    Mat pr[8];  int prsp;
    Mat tx[8];  int txsp;
    int tex2d, blend, stipple;
    int va, ca, ta;
    Arr vp, cp, tp;
    float cur[4];               /* current colour, 0..1 */
    float curst[2];
    float linew, ptsize;
    int stipfactor; unsigned stippat; float stippos;
    GLenum bsrc, bdst;
    Tex *texs; int ntex; GLuint bound;
    uint32_t clear;
    int unpack_align, pack_align;
    SV *vbuf; int vcap;
    unsigned long texbytes;
    float recip[SGL_MAXDIM + 1];
} G;

/* ------------------------------------------------------------------ */
/* pixel helpers                                                       */

#define RB(p) (((p) >> 8) & 0x00FF00FFu)
#define GA(p) ((p) & 0x00FF00FFu)

SGL_INLINE uint32_t pack4(uint32_t r, uint32_t g, uint32_t b, uint32_t a)
{
    return (r << 24) | (g << 16) | (b << 8) | a;
}

/* round(x*y/255) for x,y in 0..255 */
SGL_INLINE uint32_t mul8(uint32_t x, uint32_t y)
{
    uint32_t t = x * y + 128;
    return (t + (t >> 8)) >> 8;
}

/* packed round(field/255) for two 16-bit fields each <= 65025 */
SGL_INLINE uint32_t div255p(uint32_t x)
{
    x += 0x00800080u;
    return ((x + ((x >> 8) & 0x00FF00FFu)) >> 8) & 0x00FF00FFu;
}

/* packed saturate of two fields each <= 510 to 255 */
SGL_INLINE uint32_t sat2(uint32_t x)
{
    uint32_t m = x & 0x01000100u;
    return (x | (m - (m >> 8))) & 0x00FF00FFu;
}

/* lerp two packed pixels, f = 0..256 weight of b */
SGL_INLINE uint32_t lerp2(uint32_t a, uint32_t b, uint32_t f)
{
    uint32_t nf = 256 - f;
    /* +128 per field: round, so repeated filtering in the feedback loop does
     * not drift darker (fields stay < 65536) */
    uint32_t rb = (RB(a) * nf + RB(b) * f + 0x00800080u) & 0xFF00FF00u;
    uint32_t ga = ((GA(a) * nf + GA(b) * f + 0x00800080u) >> 8) & 0x00FF00FFu;
    return rb | ga;
}

SGL_INLINE int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

static uint32_t blend_factor(GLenum f, int c, uint32_t s, uint32_t d, uint32_t sa, uint32_t da)
{
    /* factor for channel value s (src) / d (dst); c = 3 for the alpha channel */
    switch (f) {
    case GL_ZERO: return 0;
    case GL_ONE: return 255;
    case GL_SRC_COLOR: return s;
    case GL_ONE_MINUS_SRC_COLOR: return 255 - s;
    case GL_DST_COLOR: return d;
    case GL_ONE_MINUS_DST_COLOR: return 255 - d;
    case GL_SRC_ALPHA: return sa;
    case GL_ONE_MINUS_SRC_ALPHA: return 255 - sa;
    case GL_DST_ALPHA: return da;
    case GL_ONE_MINUS_DST_ALPHA: return 255 - da;
    case GL_SRC_ALPHA_SATURATE:
        if (c == 3) return 255;
        return sa < 255 - da ? sa : 255 - da;
    default: return 255;
    }
}

static uint32_t blend_generic(uint32_t src, uint32_t dst, GLenum bs, GLenum bd)
{
    uint32_t sc[4], dc[4], out = 0;
    int i;
    sc[0] = src >> 24; sc[1] = (src >> 16) & 255; sc[2] = (src >> 8) & 255; sc[3] = src & 255;
    dc[0] = dst >> 24; dc[1] = (dst >> 16) & 255; dc[2] = (dst >> 8) & 255; dc[3] = dst & 255;
    for (i = 0; i < 4; i++) {
        uint32_t fs = blend_factor(bs, i, sc[i], dc[i], sc[3], dc[3]);
        uint32_t fd = blend_factor(bd, i, sc[i], dc[i], sc[3], dc[3]);
        uint32_t v = mul8(sc[i], fs) + mul8(dc[i], fd);
        if (v > 255) v = 255;
        out = (out << 8) | v;
    }
    return out;
}

/* ------------------------------------------------------------------ */
/* the span template                                                   */

SGL_INLINE void span_t(const Span *sp, const int TM, const int SM, const int BL)
{
    uint32_t *d = sp->d;
    int n = sp->n;
    int32_t r = sp->r, g = sp->g, b = sp->b, a = sp->a;
    const int32_t dr = sp->dr, dg = sp->dg, db = sp->db, da = sp->da;
    uint32_t u = sp->u, v = sp->v;
    const int32_t du = sp->du, dv = sp->dv;
    const uint32_t fr = sp->fr, fg = sp->fg, fbl = sp->fb, fa = sp->fa, white = sp->white;
    const uint32_t *T = sp->T;
    const int tw = sp->tw, th = sp->th, twm = sp->twm, thm = sp->thm, tsh = sp->tsh, trep = sp->trep;
    const GLenum bs = sp->bs, bd = sp->bd;

    for (; n > 0; --n, ++d) {
        uint32_t cr, cg, cb, ca, src;
        if (SM) {
            cr = (uint32_t)r >> 16; cg = (uint32_t)g >> 16; cb = (uint32_t)b >> 16; ca = (uint32_t)a >> 16;
            r += dr; g += dg; b += db; a += da;
        } else {
            cr = fr; cg = fg; cb = fbl; ca = fa;
        }
        if (TM == TM_NONE) {
            src = pack4(cr, cg, cb, ca);
        } else {
            uint32_t tex;
            if (TM == TM_LREP) {
                uint32_t x0 = (u >> 16) & twm, x1 = (x0 + 1) & twm;
                uint32_t y0 = (v >> 16) & thm, y1 = (y0 + 1) & thm;
                uint32_t fu = (u >> 8) & 255, fv = (v >> 8) & 255;
                const uint32_t *r0 = T + (y0 << tsh), *r1 = T + (y1 << tsh);
                tex = lerp2(lerp2(r0[x0], r0[x1], fu), lerp2(r1[x0], r1[x1], fu), fv);
            } else if (TM == TM_LCLAMP) {
                int32_t iu = (int32_t)u >> 16, iv = (int32_t)v >> 16;
                int x0 = iu, x1 = iu + 1, y0 = iv, y1 = iv + 1;
                uint32_t fu = (u >> 8) & 255, fv = (v >> 8) & 255;
                const uint32_t *r0, *r1;
#ifdef SGL_TRUE_GL_CLAMP
                if (sp->tborder) {
                    /* GL_CLAMP as the GL spec has it: the coordinate is
                     * clamped to [0,1], then the filter reads the border
                     * colour (black) for the texels beyond the edge, so
                     * off-edge samples are half edge texel, half border */
                    const uint32_t bc = sp->bordercol;
                    int32_t cu = (int32_t)u, cv = (int32_t)v;
                    uint32_t t00, t10, t01, t11, fu2, fv2;
                    if (cu < -32768) cu = -32768; else if (cu > (twm << 16) + 32768) cu = (twm << 16) + 32768;
                    if (cv < -32768) cv = -32768; else if (cv > (thm << 16) + 32768) cv = (thm << 16) + 32768;
                    x0 = cu >> 16; x1 = x0 + 1; y0 = cv >> 16; y1 = y0 + 1;
                    fu2 = ((uint32_t)cu >> 8) & 255; fv2 = ((uint32_t)cv >> 8) & 255;
                    t00 = (x0 >= 0 && y0 >= 0) ? T[y0 * tw + x0] : bc;
                    t10 = (x1 <= twm && y0 >= 0) ? T[y0 * tw + x1] : bc;
                    t01 = (x0 >= 0 && y1 <= thm) ? T[y1 * tw + x0] : bc;
                    t11 = (x1 <= twm && y1 <= thm) ? T[y1 * tw + x1] : bc;
                    tex = lerp2(lerp2(t00, t10, fu2), lerp2(t01, t11, fu2), fv2);
                } else
#endif
                {
                if (x0 < 0) x0 = 0; else if (x0 > twm) x0 = twm;
                if (x1 < 0) x1 = 0; else if (x1 > twm) x1 = twm;
                if (y0 < 0) y0 = 0; else if (y0 > thm) y0 = thm;
                if (y1 < 0) y1 = 0; else if (y1 > thm) y1 = thm;
                r0 = T + y0 * tw; r1 = T + y1 * tw;
                tex = lerp2(lerp2(r0[x0], r0[x1], fu), lerp2(r1[x0], r1[x1], fu), fv);
                }
            } else { /* TM_NEAR */
                int32_t iu = (int32_t)u >> 16, iv = (int32_t)v >> 16;
                if (trep) { iu &= twm; iv &= thm; }
                else {
                    if (iu < 0) iu = 0; else if (iu > twm) iu = twm;
                    if (iv < 0) iv = 0; else if (iv > thm) iv = thm;
                }
                tex = T[iv * tw + iu];
            }
            u += du; v += dv;
            if (!SM && white)
                src = (tex & 0xFFFFFF00u) | mul8(tex & 255, ca);
            else
                src = pack4(mul8(tex >> 24, cr), mul8((tex >> 16) & 255, cg),
                            mul8((tex >> 8) & 255, cb), mul8(tex & 255, ca));
        }

        if (BL == B_ONE_ZERO) {
            *d = src;
        } else if (BL == B_SA_ISA) {
            uint32_t sa = src & 255;
            if (sa == 255) *d = src;
            else if (sa != 0) {
                uint32_t dst = *d, ia = 255 - sa;
                *d = (div255p(RB(src) * sa + RB(dst) * ia) << 8) |
                      div255p(GA(src) * sa + GA(dst) * ia);
            }
        } else if (BL == B_SA_ONE) {
            uint32_t sa = src & 255;
            if (sa != 0) {
                uint32_t dst = *d;
                *d = (sat2(div255p(RB(src) * sa) + RB(dst)) << 8) |
                      sat2(div255p(GA(src) * sa) + GA(dst));
            }
        } else if (BL == B_SA_ZERO) {
            uint32_t sa = src & 255;
            *d = (div255p(RB(src) * sa) << 8) | div255p(GA(src) * sa);
        } else if (BL == B_ONE_ONE) {
            uint32_t dst = *d;
            *d = (sat2(RB(src) + RB(dst)) << 8) | sat2(GA(src) + GA(dst));
        } else if (BL == B_IDC_ZERO) {   /* src * (1 - dst) */
            uint32_t dst = *d;
            *d = pack4(mul8(src >> 24, 255 - (dst >> 24)), mul8((src >> 16) & 255, 255 - ((dst >> 16) & 255)),
                       mul8((src >> 8) & 255, 255 - ((dst >> 8) & 255)), mul8(src & 255, 255 - (dst & 255)));
        } else if (BL == B_ZERO_DC) {    /* dst * dst */
            uint32_t dst = *d, c0 = dst >> 24, c1 = (dst >> 16) & 255, c2 = (dst >> 8) & 255, c3 = dst & 255;
            *d = pack4(mul8(c0, c0), mul8(c1, c1), mul8(c2, c2), mul8(c3, c3));
        } else if (BL == B_ZERO_IDC) {   /* dst * (1 - dst) */
            uint32_t dst = *d, c0 = dst >> 24, c1 = (dst >> 16) & 255, c2 = (dst >> 8) & 255, c3 = dst & 255;
            *d = pack4(mul8(c0, 255 - c0), mul8(c1, 255 - c1), mul8(c2, 255 - c2), mul8(c3, 255 - c3));
        } else if (BL == B_DC_ONE) {     /* src * dst + dst */
            uint32_t dst = *d, o0, o1, o2, o3;
            uint32_t c0 = dst >> 24, c1 = (dst >> 16) & 255, c2 = (dst >> 8) & 255, c3 = dst & 255;
            o0 = mul8(src >> 24, c0) + c0; o1 = mul8((src >> 16) & 255, c1) + c1;
            o2 = mul8((src >> 8) & 255, c2) + c2; o3 = mul8(src & 255, c3) + c3;
            *d = pack4(o0 > 255 ? 255 : o0, o1 > 255 ? 255 : o1, o2 > 255 ? 255 : o2, o3 > 255 ? 255 : o3);
        } else {
            *d = blend_generic(src, *d, bs, bd);
        }
    }
    (void)th;
}

#define SPAN_DEF(TM, SM, BL) static void span_##TM##_##SM##_##BL(const Span *s) { span_t(s, TM, SM, BL); }
#define SPAN_DEF_BL(TM, SM) SPAN_DEF(TM,SM,0) SPAN_DEF(TM,SM,1) SPAN_DEF(TM,SM,2) SPAN_DEF(TM,SM,3) \
    SPAN_DEF(TM,SM,4) SPAN_DEF(TM,SM,5) SPAN_DEF(TM,SM,6) SPAN_DEF(TM,SM,7) SPAN_DEF(TM,SM,8) SPAN_DEF(TM,SM,9)
#define SPAN_DEF_SM(TM) SPAN_DEF_BL(TM, 0) SPAN_DEF_BL(TM, 1)
SPAN_DEF_SM(0) SPAN_DEF_SM(1) SPAN_DEF_SM(2) SPAN_DEF_SM(3)

#define SPAN_REF_BL(TM, SM) { span_##TM##_##SM##_0, span_##TM##_##SM##_1, span_##TM##_##SM##_2, \
    span_##TM##_##SM##_3, span_##TM##_##SM##_4, span_##TM##_##SM##_5, span_##TM##_##SM##_6, \
    span_##TM##_##SM##_7, span_##TM##_##SM##_8, span_##TM##_##SM##_9 }
#define SPAN_REF_SM(TM) { SPAN_REF_BL(TM, 0), SPAN_REF_BL(TM, 1) }
static const SpanFn span_tab[TM_COUNT][2][B_COUNT] = {
    SPAN_REF_SM(0), SPAN_REF_SM(1), SPAN_REF_SM(2), SPAN_REF_SM(3)
};

/* ------------------------------------------------------------------ */
/* matrices                                                            */

static void mat_ident(Mat *m)
{
    memset(m, 0, sizeof(*m));
    m->m[0] = m->m[5] = m->m[10] = m->m[15] = 1.0f;
}

static int mat_is_ident(const Mat *m)
{
    static const float id[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    return memcmp(m->m, id, sizeof(id)) == 0;
}

/* r = a * b */
static void mat_mul(Mat *r, const Mat *a, const Mat *b)
{
    Mat t; int i, j;
    for (j = 0; j < 4; j++)
        for (i = 0; i < 4; i++)
            t.m[j * 4 + i] = a->m[i] * b->m[j * 4] + a->m[4 + i] * b->m[j * 4 + 1] +
                             a->m[8 + i] * b->m[j * 4 + 2] + a->m[12 + i] * b->m[j * 4 + 3];
    *r = t;
}

static Mat *cur_mat(void)
{
    switch (G.matmode) {
    case GL_PROJECTION: return &G.pr[G.prsp];
    case GL_TEXTURE: return &G.tx[G.txsp];
    default: return &G.mv[G.mvsp];
    }
}

static void mult_cur(const Mat *m)
{
    Mat *c = cur_mat();
    mat_mul(c, c, m);
}

void glMatrixMode(GLenum mode) { G.matmode = mode; }
void glLoadIdentity(void) { mat_ident(cur_mat()); }
void glLoadMatrixf(const GLfloat *m) { memcpy(cur_mat()->m, m, sizeof(float) * 16); }
void glMultMatrixf(const GLfloat *m) { Mat t; memcpy(t.m, m, sizeof(t.m)); mult_cur(&t); }

void glPushMatrix(void)
{
    switch (G.matmode) {
    case GL_PROJECTION: if (G.prsp < 7) { G.pr[G.prsp + 1] = G.pr[G.prsp]; G.prsp++; } break;
    case GL_TEXTURE: if (G.txsp < 7) { G.tx[G.txsp + 1] = G.tx[G.txsp]; G.txsp++; } break;
    default: if (G.mvsp < 31) { G.mv[G.mvsp + 1] = G.mv[G.mvsp]; G.mvsp++; } break;
    }
}

void glPopMatrix(void)
{
    switch (G.matmode) {
    case GL_PROJECTION: if (G.prsp > 0) G.prsp--; break;
    case GL_TEXTURE: if (G.txsp > 0) G.txsp--; break;
    default: if (G.mvsp > 0) G.mvsp--; break;
    }
}

void glOrthof(GLfloat l, GLfloat r, GLfloat b, GLfloat t, GLfloat n, GLfloat f)
{
    Mat m; mat_ident(&m);
    if (r == l || t == b || f == n) return;
    m.m[0] = 2.0f / (r - l);
    m.m[5] = 2.0f / (t - b);
    m.m[10] = -2.0f / (f - n);
    m.m[12] = -(r + l) / (r - l);
    m.m[13] = -(t + b) / (t - b);
    m.m[14] = -(f + n) / (f - n);
    mult_cur(&m);
}

void glOrtho(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f)
{
    glOrthof((float)l, (float)r, (float)b, (float)t, (float)n, (float)f);
}

void glFrustum(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f)
{
    Mat m;
    if (r == l || t == b || f == n) return;
    memset(&m, 0, sizeof(m));
    m.m[0] = (float)(2 * n / (r - l));
    m.m[5] = (float)(2 * n / (t - b));
    m.m[8] = (float)((r + l) / (r - l));
    m.m[9] = (float)((t + b) / (t - b));
    m.m[10] = (float)(-(f + n) / (f - n));
    m.m[11] = -1.0f;
    m.m[14] = (float)(-2 * f * n / (f - n));
    mult_cur(&m);
}

void glTranslatef(GLfloat x, GLfloat y, GLfloat z)
{
    Mat m; mat_ident(&m);
    m.m[12] = x; m.m[13] = y; m.m[14] = z;
    mult_cur(&m);
}
void glTranslated(GLdouble x, GLdouble y, GLdouble z) { glTranslatef((float)x, (float)y, (float)z); }

void glScalef(GLfloat x, GLfloat y, GLfloat z)
{
    Mat m; mat_ident(&m);
    m.m[0] = x; m.m[5] = y; m.m[10] = z;
    mult_cur(&m);
}
void glScaled(GLdouble x, GLdouble y, GLdouble z) { glScalef((float)x, (float)y, (float)z); }

void glRotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z)
{
    Mat m;
    float len = sqrtf(x * x + y * y + z * z), c, s, ic;
    if (len == 0.0f) return;
    x /= len; y /= len; z /= len;
    angle *= 3.14159265358979f / 180.0f;
    c = cosf(angle); s = sinf(angle); ic = 1.0f - c;
    mat_ident(&m);
    m.m[0] = x * x * ic + c;     m.m[4] = x * y * ic - z * s; m.m[8]  = x * z * ic + y * s;
    m.m[1] = y * x * ic + z * s; m.m[5] = y * y * ic + c;     m.m[9]  = y * z * ic - x * s;
    m.m[2] = x * z * ic - y * s; m.m[6] = y * z * ic + x * s; m.m[10] = z * z * ic + c;
    mult_cur(&m);
}
void glRotated(GLdouble a, GLdouble x, GLdouble y, GLdouble z) { glRotatef((float)a, (float)x, (float)y, (float)z); }

void gluOrtho2D(GLdouble l, GLdouble r, GLdouble b, GLdouble t) { glOrtho(l, r, b, t, -1, 1); }

static void update_clip(void)
{
    G.cx0 = G.vx < 0 ? 0 : G.vx;
    G.cy0 = G.vy < 0 ? 0 : G.vy;
    G.cx1 = G.vx + G.vw > G.fbw ? G.fbw : G.vx + G.vw;
    G.cy1 = G.vy + G.vh > G.fbh ? G.fbh : G.vy + G.vh;
    if (G.cx1 < G.cx0) G.cx1 = G.cx0;
    if (G.cy1 < G.cy0) G.cy1 = G.cy0;
}

void glViewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
    if (w < 0 || h < 0) return;
    G.vx = x; G.vy = y; G.vw = w; G.vh = h;
    update_clip();
}

/* ------------------------------------------------------------------ */
/* state                                                               */

void glEnable(GLenum cap)
{
    switch (cap) {
    case GL_TEXTURE_2D: G.tex2d = 1; break;
    case GL_BLEND: G.blend = 1; break;
    case GL_LINE_STIPPLE: G.stipple = 1; break;
    default: break;
    }
}

void glDisable(GLenum cap)
{
    switch (cap) {
    case GL_TEXTURE_2D: G.tex2d = 0; break;
    case GL_BLEND: G.blend = 0; break;
    case GL_LINE_STIPPLE: G.stipple = 0; break;
    default: break;
    }
}

GLboolean glIsEnabled(GLenum cap)
{
    switch (cap) {
    case GL_TEXTURE_2D: return (GLboolean)G.tex2d;
    case GL_BLEND: return (GLboolean)G.blend;
    case GL_LINE_STIPPLE: return (GLboolean)G.stipple;
    case GL_VERTEX_ARRAY: return (GLboolean)G.va;
    case GL_COLOR_ARRAY: return (GLboolean)G.ca;
    case GL_TEXTURE_COORD_ARRAY: return (GLboolean)G.ta;
    default: return GL_FALSE;
    }
}

void glEnableClientState(GLenum a)
{
    if (a == GL_VERTEX_ARRAY) G.va = 1;
    else if (a == GL_COLOR_ARRAY) G.ca = 1;
    else if (a == GL_TEXTURE_COORD_ARRAY) G.ta = 1;
}

void glDisableClientState(GLenum a)
{
    if (a == GL_VERTEX_ARRAY) G.va = 0;
    else if (a == GL_COLOR_ARRAY) G.ca = 0;
    else if (a == GL_TEXTURE_COORD_ARRAY) G.ta = 0;
}

static void set_arr(Arr *a, GLint size, GLenum type, GLsizei stride, const GLvoid *ptr)
{
    a->size = size; a->type = type; a->stride = stride; a->ptr = (const unsigned char *)ptr;
}

void glVertexPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *ptr) { set_arr(&G.vp, size, type, stride, ptr); }
void glColorPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *ptr) { set_arr(&G.cp, size, type, stride, ptr); }
void glTexCoordPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *ptr) { set_arr(&G.tp, size, type, stride, ptr); }
void glNormalPointer(GLenum type, GLsizei stride, const GLvoid *ptr) { (void)type; (void)stride; (void)ptr; }

void glInterleavedArrays(GLenum format, GLsizei stride, const GLvoid *ptr)
{
    const unsigned char *p = (const unsigned char *)ptr;
    int f = (int)sizeof(float);
    G.ca = 0; G.ta = 0; G.va = 1;
    switch (format) {
    case GL_V2F: if (!stride) stride = 2 * f; set_arr(&G.vp, 2, GL_FLOAT, stride, p); break;
    case GL_V3F: if (!stride) stride = 3 * f; set_arr(&G.vp, 3, GL_FLOAT, stride, p); break;
    case GL_C4UB_V2F: if (!stride) stride = 4 + 2 * f;
        G.ca = 1; set_arr(&G.cp, 4, GL_UNSIGNED_BYTE, stride, p); set_arr(&G.vp, 2, GL_FLOAT, stride, p + 4); break;
    case GL_C4UB_V3F: if (!stride) stride = 4 + 3 * f;
        G.ca = 1; set_arr(&G.cp, 4, GL_UNSIGNED_BYTE, stride, p); set_arr(&G.vp, 3, GL_FLOAT, stride, p + 4); break;
    case GL_C3F_V3F: if (!stride) stride = 6 * f;
        G.ca = 1; set_arr(&G.cp, 3, GL_FLOAT, stride, p); set_arr(&G.vp, 3, GL_FLOAT, stride, p + 3 * f); break;
    case GL_T2F_V3F: if (!stride) stride = 5 * f;
        G.ta = 1; set_arr(&G.tp, 2, GL_FLOAT, stride, p); set_arr(&G.vp, 3, GL_FLOAT, stride, p + 2 * f); break;
    case GL_T2F_C4UB_V3F: if (!stride) stride = 2 * f + 4 + 3 * f;
        G.ta = 1; G.ca = 1; set_arr(&G.tp, 2, GL_FLOAT, stride, p);
        set_arr(&G.cp, 4, GL_UNSIGNED_BYTE, stride, p + 2 * f); set_arr(&G.vp, 3, GL_FLOAT, stride, p + 2 * f + 4); break;
    case GL_T2F_C3F_V3F: if (!stride) stride = 8 * f;
        G.ta = 1; G.ca = 1; set_arr(&G.tp, 2, GL_FLOAT, stride, p);
        set_arr(&G.cp, 3, GL_FLOAT, stride, p + 2 * f); set_arr(&G.vp, 3, GL_FLOAT, stride, p + 5 * f); break;
    default: G.va = 0; break;
    }
}

static float clamp01(float v) { return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f; }   /* NaN -> 0 */

void glColor4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
    G.cur[0] = clamp01(r); G.cur[1] = clamp01(g); G.cur[2] = clamp01(b); G.cur[3] = clamp01(a);
}
void glColor3f(GLfloat r, GLfloat g, GLfloat b) { glColor4f(r, g, b, 1.0f); }
void glColor4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a) { glColor4f(r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f); }
void glColor4fv(const GLfloat *v) { glColor4f(v[0], v[1], v[2], v[3]); }
void glTexCoord2f(GLfloat s, GLfloat t) { G.curst[0] = s; G.curst[1] = t; }
void glNormal3f(GLfloat x, GLfloat y, GLfloat z) { (void)x; (void)y; (void)z; }
void glLineWidth(GLfloat w) { if (w > 0.0f) G.linew = w; }
void glPointSize(GLfloat s) { if (s > 0.0f) G.ptsize = s; }
void glLineStipple(GLint factor, GLushort pattern)
{
    G.stipfactor = factor < 1 ? 1 : (factor > 256 ? 256 : factor);
    G.stippat = pattern;
}
void glBlendFunc(GLenum s, GLenum d) { G.bsrc = s; G.bdst = d; }

static int classify_blend(void)
{
    GLenum s = G.bsrc, d = G.bdst;
    if (!G.blend) return B_ONE_ZERO;
    if (s == GL_SRC_ALPHA && d == GL_ONE_MINUS_SRC_ALPHA) return B_SA_ISA;
    if (s == GL_SRC_ALPHA && d == GL_ONE) return B_SA_ONE;
    if (s == GL_SRC_ALPHA && d == GL_ZERO) return B_SA_ZERO;
    if (s == GL_ONE && d == GL_ZERO) return B_ONE_ZERO;
    if (s == GL_ONE && d == GL_ONE) return B_ONE_ONE;
    if (s == GL_ONE_MINUS_DST_COLOR && d == GL_ZERO) return B_IDC_ZERO;
    if (s == GL_ZERO && d == GL_DST_COLOR) return B_ZERO_DC;
    if (s == GL_ZERO && d == GL_ONE_MINUS_DST_COLOR) return B_ZERO_IDC;
    if (s == GL_DST_COLOR && d == GL_ONE) return B_DC_ONE;
    return B_GENERIC;
}

void glClearColor(GLclampf r, GLclampf g, GLclampf b, GLclampf a)
{
    G.clear = pack4((uint32_t)(clamp01(r) * 255.0f + 0.5f), (uint32_t)(clamp01(g) * 255.0f + 0.5f),
                    (uint32_t)(clamp01(b) * 255.0f + 0.5f), (uint32_t)(clamp01(a) * 255.0f + 0.5f));
}

void glClear(GLbitfield mask)
{
    int i, n;
    if (!(mask & GL_COLOR_BUFFER_BIT) || !G.fb) return;
    n = G.fbw * G.fbh;
    for (i = 0; i < n; i++) G.fb[i] = G.clear;
}
void glClearDepth(GLclampd d) { (void)d; }

/* ------------------------------------------------------------------ */
/* textures                                                            */

static Tex *get_tex(GLuint name, int create)
{
    if (name >= (GLuint)G.ntex) {
        int nn; Tex *nt;
        if (!create) return NULL;
        nn = G.ntex ? G.ntex : 16;
        while ((GLuint)nn <= name) nn *= 2;
        nt = (Tex *)realloc(G.texs, sizeof(Tex) * nn);
        if (!nt) return NULL;
        memset(nt + G.ntex, 0, sizeof(Tex) * (nn - G.ntex));
        G.texs = nt; G.ntex = nn;
    }
    if (!G.texs[name].used) {
        if (!create) return NULL;
        memset(&G.texs[name], 0, sizeof(Tex));
        G.texs[name].used = 1;
        G.texs[name].minf = GL_NEAREST_MIPMAP_LINEAR;
        G.texs[name].magf = GL_LINEAR;
        G.texs[name].wraps = G.texs[name].wrapt = GL_REPEAT;
    }
    return &G.texs[name];
}

static void free_tex_data(Tex *t)
{
    if (t->data) {
        G.texbytes -= (unsigned long)t->w * t->h * 4;
        free(t->data);
    }
    t->data = NULL; t->w = t->h = 0;
}

void glGenTextures(GLsizei n, GLuint *out)
{
    GLsizei i; GLuint name = 1;
    for (i = 0; i < n; i++) {
        while (name < (GLuint)G.ntex && G.texs[name].used) name++;
        if (!get_tex(name, 1)) { out[i] = 0; continue; }
        out[i] = name++;
    }
}

void glDeleteTextures(GLsizei n, const GLuint *names)
{
    GLsizei i;
    for (i = 0; i < n; i++) {
        GLuint nm = names[i];
        Tex *t;
        if (nm == 0 || nm >= (GLuint)G.ntex) continue;
        t = &G.texs[nm];
        if (!t->used) continue;
        free_tex_data(t);
        t->used = 0;
        if (G.bound == nm) G.bound = 0;
    }
}

void glBindTexture(GLenum target, GLuint name)
{
    if (target != GL_TEXTURE_2D) return;
    if (get_tex(name, 1)) G.bound = name;
}

GLboolean glIsTexture(GLuint name) { return (GLboolean)(name && get_tex(name, 0) != NULL); }

static int ilog2(int v) { int s = 0; while ((1 << s) < v) s++; return s; }

static int internal_fmt(GLint f)
{
    switch (f) {
    case 1: case GL_LUMINANCE: return FMT_LUM;
    case 2: case GL_LUMINANCE_ALPHA: return FMT_LUMA;
    case GL_ALPHA: return FMT_ALPHA;
    case 3: case GL_RGB: case GL_RGB8: case GL_BGR: return FMT_RGB;
    default: return FMT_RGBA;
    }
}

/* make an RGBA value obey the internal format */
SGL_INLINE uint32_t fmt_fix(uint32_t p, int fmt)
{
    uint32_t l;
    switch (fmt) {
    case FMT_RGB: return p | 0xFFu;
    case FMT_LUM: l = p >> 24; return pack4(l, l, l, 255);
    case FMT_LUMA: l = p >> 24; return pack4(l, l, l, p & 255);
    case FMT_ALPHA: return 0xFFFFFF00u | (p & 255);
    default: return p;
    }
}

static int tex_alloc(Tex *t, int w, int h, int fmt)
{
    free_tex_data(t);
    if (w <= 0 || h <= 0 || w > SGL_MAXDIM || h > SGL_MAXDIM) return 0;
    t->data = (uint32_t *)calloc((size_t)w * h, 4);
    if (!t->data) return 0;
    G.texbytes += (unsigned long)w * h * 4;
    t->w = w; t->h = h; t->fmt = fmt;
    t->pow2 = ((w & (w - 1)) == 0) && ((h & (h - 1)) == 0);
    t->wmask = w - 1; t->hmask = h - 1; t->wshift = ilog2(w);
    if (fmt != FMT_RGBA) {
        int i; uint32_t z = fmt_fix(0, fmt);
        for (i = 0; i < w * h; i++) t->data[i] = z;
    }
    return 1;
}

static int comps_of(GLenum format)
{
    switch (format) {
    case GL_RGBA: case GL_BGRA: return 4;
    case GL_RGB: case GL_BGR: return 3;
    case GL_LUMINANCE_ALPHA: return 2;
    default: return 1;   /* GL_LUMINANCE, GL_ALPHA, GL_RED */
    }
}

static uint32_t fetch_c(const unsigned char *p, GLenum type, int i)
{
    if (type == GL_FLOAT) {
        float f = ((const float *)p)[i];
        return (uint32_t)(clamp01(f) * 255.0f + 0.5f);
    }
    return p[i];
}

/* convert source pixel at p into packed RGBA */
static uint32_t src_pixel(const unsigned char *p, GLenum format, GLenum type)
{
    uint32_t a, b, c, d;
    switch (format) {
    case GL_RGBA: return pack4(fetch_c(p, type, 0), fetch_c(p, type, 1), fetch_c(p, type, 2), fetch_c(p, type, 3));
    case GL_BGRA: return pack4(fetch_c(p, type, 2), fetch_c(p, type, 1), fetch_c(p, type, 0), fetch_c(p, type, 3));
    case GL_RGB:  return pack4(fetch_c(p, type, 0), fetch_c(p, type, 1), fetch_c(p, type, 2), 255);
    case GL_BGR:  return pack4(fetch_c(p, type, 2), fetch_c(p, type, 1), fetch_c(p, type, 0), 255);
    case GL_LUMINANCE_ALPHA: a = fetch_c(p, type, 0); d = fetch_c(p, type, 1); return pack4(a, a, a, d);
    case GL_ALPHA: return 0xFFFFFF00u | fetch_c(p, type, 0);
    default: a = fetch_c(p, type, 0); b = a; c = a; return pack4(a, b, c, 255);
    }
}

static void upload(Tex *t, int xoff, int yoff, int w, int h, GLenum format, GLenum type, const void *pixels)
{
    int comps = comps_of(format);
    int bpc = type == GL_FLOAT ? 4 : 1;
    int rowbytes = w * comps * bpc;
    int i, j;
    if (!pixels || !t->data) return;
    if (type != GL_UNSIGNED_BYTE && type != GL_FLOAT) return;
    if (G.unpack_align > 1) rowbytes = (rowbytes + G.unpack_align - 1) / G.unpack_align * G.unpack_align;
    for (j = 0; j < h; j++) {
        int ty = yoff + j;
        const unsigned char *row = (const unsigned char *)pixels + (size_t)j * rowbytes;
        if (ty < 0 || ty >= t->h) continue;
        for (i = 0; i < w; i++) {
            int tx = xoff + i;
            if (tx < 0 || tx >= t->w) continue;
            t->data[ty * t->w + tx] = fmt_fix(src_pixel(row + (size_t)i * comps * bpc, format, type), t->fmt);
        }
    }
}

void glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei w, GLsizei h,
                  GLint border, GLenum format, GLenum type, const GLvoid *pixels)
{
    Tex *t;
    (void)border;
    if (target != GL_TEXTURE_2D || level != 0) return;
    t = get_tex(G.bound, 1);
    if (!t) return;
    if (!tex_alloc(t, w, h, internal_fmt(internalformat))) return;
    upload(t, 0, 0, w, h, format, type, pixels);
}

void glTexSubImage2D(GLenum target, GLint level, GLint xoff, GLint yoff, GLsizei w, GLsizei h,
                     GLenum format, GLenum type, const GLvoid *pixels)
{
    Tex *t;
    if (target != GL_TEXTURE_2D || level != 0) return;
    t = get_tex(G.bound, 0);
    if (!t) return;
    upload(t, xoff, yoff, w, h, format, type, pixels);
}

void glTexImage1D(GLenum target, GLint level, GLint internalformat, GLsizei w,
                  GLint border, GLenum format, GLenum type, const GLvoid *pixels)
{ (void)target; (void)level; (void)internalformat; (void)w; (void)border; (void)format; (void)type; (void)pixels; }

void glTexImage3D(GLenum target, GLint level, GLint internalformat, GLsizei w, GLsizei h, GLsizei d,
                  GLint border, GLenum format, GLenum type, const GLvoid *pixels)
{ (void)target; (void)level; (void)internalformat; (void)w; (void)h; (void)d; (void)border; (void)format; (void)type; (void)pixels; }

void glCopyTexSubImage2D(GLenum target, GLint level, GLint xoff, GLint yoff,
                         GLint x, GLint y, GLsizei w, GLsizei h)
{
    Tex *t;
    int j, i;
    if (target != GL_TEXTURE_2D || level != 0 || !G.fb) return;
    t = get_tex(G.bound, 0);
    if (!t || !t->data) return;
    for (j = 0; j < h; j++) {
        int sy = y + j, ty = yoff + j;
        const uint32_t *srow;
        uint32_t *drow;
        if (sy < 0 || sy >= G.fbh || ty < 0 || ty >= t->h) continue;
        srow = G.fb + sy * G.fbw;
        drow = t->data + ty * t->w;
        if (t->fmt == FMT_RGBA && x >= 0 && xoff >= 0 && x + w <= G.fbw && xoff + w <= t->w) {
            memcpy(drow + xoff, srow + x, (size_t)w * 4);
            continue;
        }
        for (i = 0; i < w; i++) {
            int sx = x + i, tx = xoff + i;
            if (sx < 0 || sx >= G.fbw || tx < 0 || tx >= t->w) continue;
            drow[tx] = fmt_fix(srow[sx], t->fmt);
        }
    }
}

void glCopyTexImage2D(GLenum target, GLint level, GLenum internalformat,
                      GLint x, GLint y, GLsizei w, GLsizei h, GLint border)
{
    Tex *t;
    (void)border;
    if (target != GL_TEXTURE_2D || level != 0) return;
    t = get_tex(G.bound, 1);
    if (!t) return;
    if (!tex_alloc(t, w, h, internal_fmt((GLint)internalformat))) return;
    glCopyTexSubImage2D(target, 0, 0, 0, x, y, w, h);
}

void glTexParameteri(GLenum target, GLenum pname, GLint param)
{
    Tex *t;
    if (target != GL_TEXTURE_2D) return;
    t = get_tex(G.bound, 1);
    if (!t) return;
    switch (pname) {
    case GL_TEXTURE_MIN_FILTER: t->minf = (GLenum)param; break;
    case GL_TEXTURE_MAG_FILTER: t->magf = (GLenum)param; break;
    case GL_TEXTURE_WRAP_S: t->wraps = (GLenum)param; break;
    case GL_TEXTURE_WRAP_T: t->wrapt = (GLenum)param; break;
    default: break;
    }
}
void glTexParameterf(GLenum target, GLenum pname, GLfloat param) { glTexParameteri(target, pname, (GLint)param); }
void glTexEnvi(GLenum target, GLenum pname, GLint param) { (void)target; (void)pname; (void)param; /* MODULATE only */ }
void glTexEnvf(GLenum target, GLenum pname, GLfloat param) { glTexEnvi(target, pname, (GLint)param); }

void glPixelStorei(GLenum pname, GLint param)
{
    if (param != 1 && param != 2 && param != 4 && param != 8) return;
    if (pname == GL_UNPACK_ALIGNMENT) G.unpack_align = param;
    else if (pname == GL_PACK_ALIGNMENT) G.pack_align = param;
}

void glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, GLvoid *pixels)
{
    int comps = format == GL_RGBA ? 4 : (format == GL_RGB ? 3 : 0);
    int rowbytes, i, j;
    if (!comps || type != GL_UNSIGNED_BYTE || !G.fb || !pixels) return;
    rowbytes = w * comps;
    if (G.pack_align > 1) rowbytes = (rowbytes + G.pack_align - 1) / G.pack_align * G.pack_align;
    for (j = 0; j < h; j++) {
        unsigned char *o = (unsigned char *)pixels + (size_t)j * rowbytes;
        for (i = 0; i < w; i++, o += comps) {
            int sx = x + i, sy = y + j;
            uint32_t p = (sx >= 0 && sy >= 0 && sx < G.fbw && sy < G.fbh) ? G.fb[sy * G.fbw + sx] : 0;
            o[0] = (unsigned char)(p >> 24); o[1] = (unsigned char)(p >> 16); o[2] = (unsigned char)(p >> 8);
            if (comps == 4) o[3] = (unsigned char)p;
        }
    }
}

/* ------------------------------------------------------------------ */
/* rasterisation                                                       */

static void setup_rs(RS *rs)
{
    Tex *t = NULL;
    rs->blend = classify_blend();
    if (G.tex2d) {
        t = get_tex(G.bound, 0);
        if (t && !t->data) t = NULL;
    }
    rs->tex = t;
    rs->stipple = G.stipple;
}

static int filter_linear(GLenum f)
{
    return f == GL_LINEAR || f == GL_LINEAR_MIPMAP_NEAREST || f == GL_LINEAR_MIPMAP_LINEAR;
}

/* fill the texture part of a span template for a triangle */
static int tex_setup(Span *sp, const Tex *t, float rho)
{
    GLenum f = rho > 1.0f ? t->minf : t->magf;
    int rep = t->pow2 && t->wraps == GL_REPEAT && t->wrapt == GL_REPEAT;
    sp->T = t->data; sp->tw = t->w; sp->th = t->h;
    sp->twm = t->wmask; sp->thm = t->hmask; sp->tsh = t->wshift; sp->trep = rep;
    sp->tborder = t->wraps == GL_CLAMP || t->wrapt == GL_CLAMP;
    sp->bordercol = fmt_fix(0, t->fmt);
    if (filter_linear(f)) return rep ? TM_LREP : TM_LCLAMP;
    return TM_NEAR;
}

static float clampf(float v, float lo, float hi) { return v > lo ? (v < hi ? v : hi) : lo; }

/* triangle already known to be inside the guard band */
static void tri_raster(const RS *rs, const SV *v0, const SV *v1, const SV *v2)
{
    const SV *a = v0, *b = v1, *c = v2, *tmp;
    float area2, ia, X1, Y1, X2, Y2;
    float minx, maxx;
    int ys, ye, ym, y, flat, tm = TM_NONE, lin = 0;
    float dudx = 0, dudy = 0, dvdx = 0, dvdy = 0, ua = 0, va = 0;
    float drdx = 0, drdy = 0, dgdx = 0, dgdy = 0, dbdx = 0, dbdy = 0, dadx = 0, dady = 0;
    Span sp;
    SpanFn fn;
    int32_t lx0, ldx, sx0, sdx, sx0b, sdxb;
    int lys, sys, sysb;
    int short_left;

    /* sort by y */
    if (b->y < a->y) { tmp = a; a = b; b = tmp; }
    if (c->y < b->y) { tmp = b; b = c; c = tmp; }
    if (b->y < a->y) { tmp = a; a = b; b = tmp; }

    ys = (int)ceilf(a->y - 0.5f);
    ye = (int)ceilf(c->y - 0.5f);
    if (ys < G.cy0) ys = G.cy0;
    if (ye > G.cy1) ye = G.cy1;
    if (ys >= ye) return;
    minx = a->x < b->x ? a->x : b->x; if (c->x < minx) minx = c->x;
    maxx = a->x > b->x ? a->x : b->x; if (c->x > maxx) maxx = c->x;
    if (maxx < (float)G.cx0 - 1.0f || minx > (float)G.cx1 + 1.0f) return;

    X1 = b->x - a->x; Y1 = b->y - a->y; X2 = c->x - a->x; Y2 = c->y - a->y;
    area2 = X1 * Y2 - X2 * Y1;
    if (!(area2 > 1e-8f || area2 < -1e-8f)) return;
    ia = 1.0f / area2;

#define GRAD(f, ddx, ddy) do { float d1 = b->f - a->f, d2 = c->f - a->f; \
        ddx = (d1 * Y2 - d2 * Y1) * ia; ddy = (d2 * X1 - d1 * X2) * ia; } while (0)

    memset(&sp, 0, sizeof(sp));
    sp.bs = G.bsrc; sp.bd = G.bdst;

    flat = a->r == b->r && a->r == c->r && a->g == b->g && a->g == c->g &&
           a->b == b->b && a->b == c->b && a->a == b->a && a->a == c->a;
    if (flat) {
        sp.fr = (uint32_t)(a->r + 0.5f); sp.fg = (uint32_t)(a->g + 0.5f);
        sp.fb = (uint32_t)(a->b + 0.5f); sp.fa = (uint32_t)(a->a + 0.5f);
        sp.white = sp.fr == 255 && sp.fg == 255 && sp.fb == 255;
    } else {
        GRAD(r, drdx, drdy); GRAD(g, dgdx, dgdy); GRAD(b, dbdx, dbdy); GRAD(a, dadx, dady);
    }

    if (rs->tex) {
        const Tex *t = rs->tex;
        float W = (float)t->w, H = (float)t->h, ub, uc, vb, vc, off, rho;
        float dsdx, dsdy, dtdx, dtdy;
        {   float d1 = b->s - a->s, d2 = c->s - a->s;
            dsdx = (d1 * Y2 - d2 * Y1) * ia; dsdy = (d2 * X1 - d1 * X2) * ia; }
        {   float d1 = b->t - a->t, d2 = c->t - a->t;
            dtdx = (d1 * Y2 - d2 * Y1) * ia; dtdy = (d2 * X1 - d1 * X2) * ia; }
        rho = fabsf(dsdx * W) + fabsf(dsdy * W);
        {   float r2 = fabsf(dtdx * H) + fabsf(dtdy * H); if (r2 > rho) rho = r2; }
        tm = tex_setup(&sp, t, rho);
        lin = tm != TM_NEAR;
        ua = a->s * W - (lin ? 0.5f : 0.0f); ub = b->s * W - (lin ? 0.5f : 0.0f); uc = c->s * W - (lin ? 0.5f : 0.0f);
        va = a->t * H - (lin ? 0.5f : 0.0f); vb = b->t * H - (lin ? 0.5f : 0.0f); vc = c->t * H - (lin ? 0.5f : 0.0f);
        if (sp.trep) {   /* keep numbers small; shifting by whole texture sizes changes nothing */
            off = floorf(ua / W) * W; ua -= off; ub -= off; uc -= off;
            off = floorf(va / H) * H; va -= off; vb -= off; vc -= off;
        }
        {   float d1 = ub - ua, d2 = uc - ua;
            dudx = (d1 * Y2 - d2 * Y1) * ia; dudy = (d2 * X1 - d1 * X2) * ia; }
        {   float d1 = vb - va, d2 = vc - va;
            dvdx = (d1 * Y2 - d2 * Y1) * ia; dvdy = (d2 * X1 - d1 * X2) * ia; }
        dudx = clampf(dudx, -4096.0f, 4096.0f); dvdx = clampf(dvdx, -4096.0f, 4096.0f);
        sp.du = (int32_t)(dudx * 65536.0f);
        sp.dv = (int32_t)(dvdx * 65536.0f);
    }
#undef GRAD

    fn = span_tab[tm][flat ? 0 : 1][rs->blend];

    /* edges: x(y) = x0 + (y - ys_edge) * dx, in 16.16, each edge measured from
     * its own upper vertex so neighbouring triangles agree bit for bit */
#define EDGE(p, q, X0, DX, YS) do { float dxdy_ = ((q)->y - (p)->y) > 0.0f ? ((q)->x - (p)->x) / ((q)->y - (p)->y) : 0.0f; \
        int ys_ = (int)ceilf((p)->y - 0.5f); \
        dxdy_ = clampf(dxdy_, -16384.0f, 16384.0f); \
        X0 = (int32_t)(((p)->x + ((float)ys_ + 0.5f - (p)->y) * dxdy_) * 65536.0f); \
        DX = (int32_t)(dxdy_ * 65536.0f); YS = ys_; } while (0)

    EDGE(a, c, lx0, ldx, lys);
    EDGE(a, b, sx0, sdx, sys);
    EDGE(b, c, sx0b, sdxb, sysb);
    ym = (int)ceilf(b->y - 0.5f);
    {
        float xl_at_b = a->x + (b->y - a->y) * ((c->y - a->y) > 0.0f ? (c->x - a->x) / (c->y - a->y) : 0.0f);
        short_left = b->x < xl_at_b;
    }

    for (y = ys; y < ye; y++) {
        int32_t xl, xr, xs_, xe_;
        int32_t xlong = (int32_t)((uint32_t)lx0 + (uint32_t)(y - lys) * (uint32_t)ldx);
        int32_t xshort = y < ym ? (int32_t)((uint32_t)sx0 + (uint32_t)(y - sys) * (uint32_t)sdx)
                                : (int32_t)((uint32_t)sx0b + (uint32_t)(y - sysb) * (uint32_t)sdxb);
        if (short_left) { xl = xshort; xr = xlong; } else { xl = xlong; xr = xshort; }
        xs_ = (xl + 0x7FFF) >> 16;
        xe_ = (xr + 0x7FFF) >> 16;
        if (xs_ < G.cx0) xs_ = G.cx0;
        if (xe_ > G.cx1) xe_ = G.cx1;
        if (xs_ >= xe_) continue;
        {
            float dxp = (float)xs_ + 0.5f - a->x, dyp = (float)y + 0.5f - a->y;
            int n = xe_ - xs_;
            sp.d = G.fb + y * G.fbw + xs_;
            sp.n = n;
            if (tm != TM_NONE) {
                float u = clampf(ua + dudx * dxp + dudy * dyp, -32000.0f, 32000.0f);
                float v = clampf(va + dvdx * dxp + dvdy * dyp, -32000.0f, 32000.0f);
                sp.u = (uint32_t)(int32_t)(u * 65536.0f);
                sp.v = (uint32_t)(int32_t)(v * 65536.0f);
            }
            if (!flat) {
                float r0 = a->r + drdx * dxp + drdy * dyp, g0 = a->g + dgdx * dxp + dgdy * dyp;
                float b0 = a->b + dbdx * dxp + dbdy * dyp, a0 = a->a + dadx * dxp + dady * dyp;
                float r1 = clampf(r0 + drdx * (n - 1), 0.0f, 255.99f), g1 = clampf(g0 + dgdx * (n - 1), 0.0f, 255.99f);
                float b1 = clampf(b0 + dbdx * (n - 1), 0.0f, 255.99f), a1 = clampf(a0 + dadx * (n - 1), 0.0f, 255.99f);
                float rc = G.recip[n > 1 ? n - 1 : 0];
                r0 = clampf(r0, 0.0f, 255.99f); g0 = clampf(g0, 0.0f, 255.99f);
                b0 = clampf(b0, 0.0f, 255.99f); a0 = clampf(a0, 0.0f, 255.99f);
                sp.r = (int32_t)(r0 * 65536.0f); sp.g = (int32_t)(g0 * 65536.0f);
                sp.b = (int32_t)(b0 * 65536.0f); sp.a = (int32_t)(a0 * 65536.0f);
                sp.dr = (int32_t)((r1 - r0) * rc * 65536.0f); sp.dg = (int32_t)((g1 - g0) * rc * 65536.0f);
                sp.db = (int32_t)((b1 - b0) * rc * 65536.0f); sp.da = (int32_t)((a1 - a0) * rc * 65536.0f);
            }
            fn(&sp);
        }
    }
#undef EDGE
}

static void sv_lerp(SV *o, const SV *p, const SV *q, float t)
{
    o->x = p->x + (q->x - p->x) * t; o->y = p->y + (q->y - p->y) * t;
    o->r = p->r + (q->r - p->r) * t; o->g = p->g + (q->g - p->g) * t;
    o->b = p->b + (q->b - p->b) * t; o->a = p->a + (q->a - p->a) * t;
    o->s = p->s + (q->s - p->s) * t; o->t = p->t + (q->t - p->t) * t;
}

/* clip polygon against one axis-aligned boundary; returns new count */
static int clip_poly(SV *out, const SV *in, int n, int axis, float lim, int keep_greater)
{
    int i, m = 0;
    for (i = 0; i < n; i++) {
        const SV *p = &in[i], *q = &in[(i + 1) % n];
        float pv = axis ? p->y : p->x, qv = axis ? q->y : q->x;
        int pin = keep_greater ? pv >= lim : pv <= lim;
        int qin = keep_greater ? qv >= lim : qv <= lim;
        if (pin) out[m++] = *p;
        if (pin != qin) sv_lerp(&out[m++], p, q, (lim - pv) / (qv - pv));
    }
    return m;
}

static void tri(const RS *rs, const SV *a, const SV *b, const SV *c)
{
    float gx0 = (float)G.cx0 - SGL_GUARD, gx1 = (float)G.cx1 + SGL_GUARD;
    float gy0 = (float)G.cy0 - SGL_GUARD, gy1 = (float)G.cy1 + SGL_GUARD;
    /* the comparisons are false for NaN, which rejects such triangles */
    if (!(a->x == a->x && b->x == b->x && c->x == c->x && a->y == a->y && b->y == b->y && c->y == c->y))
        return;
    if (a->x >= gx0 && a->x <= gx1 && b->x >= gx0 && b->x <= gx1 && c->x >= gx0 && c->x <= gx1 &&
        a->y >= gy0 && a->y <= gy1 && b->y >= gy0 && b->y <= gy1 && c->y >= gy0 && c->y <= gy1) {
        tri_raster(rs, a, b, c);
        return;
    } else {
        SV p0[8], p1[8];
        int n = 3, i;
        float ex0 = (float)G.cx0 - 2.0f, ex1 = (float)G.cx1 + 2.0f, ey0 = (float)G.cy0 - 2.0f, ey1 = (float)G.cy1 + 2.0f;
        /* reject far-out infinities before clipping */
        if (fabsf(a->x) > 1e30f || fabsf(b->x) > 1e30f || fabsf(c->x) > 1e30f ||
            fabsf(a->y) > 1e30f || fabsf(b->y) > 1e30f || fabsf(c->y) > 1e30f) return;
        p0[0] = *a; p0[1] = *b; p0[2] = *c;
        n = clip_poly(p1, p0, n, 0, ex0, 1); if (n < 3) return;
        n = clip_poly(p0, p1, n, 0, ex1, 0); if (n < 3) return;
        n = clip_poly(p1, p0, n, 1, ey0, 1); if (n < 3) return;
        n = clip_poly(p0, p1, n, 1, ey1, 0); if (n < 3) return;
        for (i = 1; i + 1 < n; i++) tri_raster(rs, &p0[0], &p0[i], &p0[i + 1]);
    }
}

static void line_seg(const RS *rs, const SV *p, const SV *q)
{
    float dx = q->x - p->x, dy = q->y - p->y, w, ox = 0.0f, oy = 0.0f;
    SV c[4];
    if (dx == 0.0f && dy == 0.0f) return;
    w = G.linew < 1.5f ? 1.0f : floorf(G.linew + 0.5f);   /* aliased lines: integer widths */
    if (fabsf(dx) >= fabsf(dy)) oy = w * 0.5f; else ox = w * 0.5f;
    c[0] = *p; c[0].x -= ox; c[0].y -= oy;
    c[1] = *p; c[1].x += ox; c[1].y += oy;
    c[2] = *q; c[2].x += ox; c[2].y += oy;
    c[3] = *q; c[3].x -= ox; c[3].y -= oy;
    tri(rs, &c[0], &c[1], &c[2]);
    tri(rs, &c[0], &c[2], &c[3]);
}

static void line(const RS *rs, const SV *p, const SV *q)
{
    float len, t0, f;
    if (!rs->stipple) { line_seg(rs, p, q); return; }
    len = fmaxf(fabsf(q->x - p->x), fabsf(q->y - p->y));
    if (!(len > 0.0f) || len > 65536.0f) { line_seg(rs, p, q); return; }
    f = (float)G.stipfactor;
    t0 = 0.0f;
    while (t0 < len) {
        float pos = G.stippos + t0;
        int bit = ((int)(pos / f)) & 15;
        float next = (floorf(pos / f) + 1.0f) * f - G.stippos;
        if (next > len) next = len;
        if (next <= t0) next = t0 + f;
        if ((G.stippat >> bit) & 1) {
            SV a, b;
            sv_lerp(&a, p, q, t0 / len);
            sv_lerp(&b, p, q, (next < len ? next : len) / len);
            line_seg(rs, &a, &b);
        }
        t0 = next;
    }
    G.stippos += len;
}

static void point(const RS *rs, const SV *p)
{
    int s = G.ptsize < 1.5f ? 1 : (int)(G.ptsize + 0.5f);
    int x0, x1, y0, y1, y;
    Span sp;
    int tm = TM_NONE;
    if (!(p->x == p->x && p->y == p->y) || fabsf(p->x) > 1e6f || fabsf(p->y) > 1e6f) return;
    /* aliased GL points: odd sizes centre on the pixel holding the point,
     * even sizes on the nearest pixel corner */
    if (s & 1) {
        x0 = (int)floorf(p->x) - (s - 1) / 2; y0 = (int)floorf(p->y) - (s - 1) / 2;
    } else {
        x0 = (int)floorf(p->x + 0.5f) - s / 2; y0 = (int)floorf(p->y + 0.5f) - s / 2;
    }
    x1 = x0 + s; y1 = y0 + s;
    if (x0 < G.cx0) x0 = G.cx0;
    if (x1 > G.cx1) x1 = G.cx1;
    if (y0 < G.cy0) y0 = G.cy0;
    if (y1 > G.cy1) y1 = G.cy1;
    if (x0 >= x1 || y0 >= y1) return;
    memset(&sp, 0, sizeof(sp));
    sp.bs = G.bsrc; sp.bd = G.bdst;
    sp.fr = (uint32_t)(p->r + 0.5f); sp.fg = (uint32_t)(p->g + 0.5f);
    sp.fb = (uint32_t)(p->b + 0.5f); sp.fa = (uint32_t)(p->a + 0.5f);
    sp.white = sp.fr == 255 && sp.fg == 255 && sp.fb == 255;
    if (rs->tex) {
        tm = tex_setup(&sp, rs->tex, 0.0f);
        sp.u = (uint32_t)(int32_t)(clampf(p->s * rs->tex->w - (tm != TM_NEAR ? 0.5f : 0.0f), -32000.0f, 32000.0f) * 65536.0f);
        sp.v = (uint32_t)(int32_t)(clampf(p->t * rs->tex->h - (tm != TM_NEAR ? 0.5f : 0.0f), -32000.0f, 32000.0f) * 65536.0f);
    }
    for (y = y0; y < y1; y++) {
        sp.d = G.fb + y * G.fbw + x0;
        sp.n = x1 - x0;
        span_tab[tm][0][rs->blend](&sp);
    }
}

/* ------------------------------------------------------------------ */
/* vertex processing and primitive assembly                            */

static int ensure_vbuf(int n)
{
    if (n > G.vcap) {
        int nc = G.vcap ? G.vcap : 256;
        SV *nb;
        while (nc < n) nc *= 2;
        nb = (SV *)realloc(G.vbuf, sizeof(SV) * nc);
        if (!nb) return 0;
        G.vbuf = nb; G.vcap = nc;
    }
    return 1;
}

static float fetch_f(const Arr *a, int idx, int comp)
{
    int esz = a->type == GL_DOUBLE ? 8 : (a->type == GL_FLOAT || a->type == GL_INT || a->type == GL_UNSIGNED_INT) ? 4 :
              (a->type == GL_SHORT || a->type == GL_UNSIGNED_SHORT) ? 2 : 1;
    int stride = a->stride ? a->stride : a->size * esz;
    const unsigned char *p = a->ptr + (size_t)idx * stride + (size_t)comp * esz;
    switch (a->type) {
    case GL_FLOAT: return *(const float *)p;
    case GL_DOUBLE: return (float)*(const double *)p;
    case GL_INT: return (float)*(const int *)p;
    case GL_UNSIGNED_INT: return (float)*(const unsigned int *)p;
    case GL_SHORT: return (float)*(const short *)p;
    case GL_UNSIGNED_SHORT: return (float)*(const unsigned short *)p;
    case GL_BYTE: return (float)*(const signed char *)p;
    case GL_UNSIGNED_BYTE: return (float)*p;
    default: return 0.0f;
    }
}

/* transform vertex idx of the enabled arrays into window space */
static void xform(SV *o, int idx, const Mat *M, const Tex *tex, const Mat *T, int tident)
{
    float x, y, z = 0.0f, w = 1.0f, cx, cy, cw;
    if (G.vp.type == GL_FLOAT && G.vp.size >= 2) {
        int stride = G.vp.stride ? G.vp.stride : G.vp.size * 4;
        const float *f = (const float *)(G.vp.ptr + (size_t)idx * stride);
        x = f[0]; y = f[1];
        if (G.vp.size >= 3) z = f[2];
        if (G.vp.size >= 4) w = f[3];
    } else {
        x = fetch_f(&G.vp, idx, 0); y = fetch_f(&G.vp, idx, 1);
        if (G.vp.size >= 3) z = fetch_f(&G.vp, idx, 2);
        if (G.vp.size >= 4) w = fetch_f(&G.vp, idx, 3);
    }
    cx = M->m[0] * x + M->m[4] * y + M->m[8] * z + M->m[12] * w;
    cy = M->m[1] * x + M->m[5] * y + M->m[9] * z + M->m[13] * w;
    cw = M->m[3] * x + M->m[7] * y + M->m[11] * z + M->m[15] * w;
    if (cw != 1.0f) {
        if (cw > 1e-6f) { float iw = 1.0f / cw; cx *= iw; cy *= iw; }
        else { cx = cy = NAN; }   /* behind the eye: dropped (no near-plane clipping) */
    }
    o->x = (cx + 1.0f) * 0.5f * (float)G.vw + (float)G.vx;
    o->y = (cy + 1.0f) * 0.5f * (float)G.vh + (float)G.vy;

    if (G.ca) {
        float r, g, b, a = 1.0f;
        if (G.cp.type == GL_UNSIGNED_BYTE) {
            r = fetch_f(&G.cp, idx, 0) / 255.0f; g = fetch_f(&G.cp, idx, 1) / 255.0f; b = fetch_f(&G.cp, idx, 2) / 255.0f;
            if (G.cp.size >= 4) a = fetch_f(&G.cp, idx, 3) / 255.0f;
        } else {
            r = fetch_f(&G.cp, idx, 0); g = fetch_f(&G.cp, idx, 1); b = fetch_f(&G.cp, idx, 2);
            if (G.cp.size >= 4) a = fetch_f(&G.cp, idx, 3);
        }
        o->r = clamp01(r) * 255.0f; o->g = clamp01(g) * 255.0f; o->b = clamp01(b) * 255.0f; o->a = clamp01(a) * 255.0f;
    } else {
        o->r = G.cur[0] * 255.0f; o->g = G.cur[1] * 255.0f; o->b = G.cur[2] * 255.0f; o->a = G.cur[3] * 255.0f;
    }

    if (tex) {
        float s, t;
        if (G.ta) { s = fetch_f(&G.tp, idx, 0); t = G.tp.size >= 2 ? fetch_f(&G.tp, idx, 1) : 0.0f; }
        else { s = G.curst[0]; t = G.curst[1]; }
        if (!tident) {
            float ns = T->m[0] * s + T->m[4] * t + T->m[12];
            float nt = T->m[1] * s + T->m[5] * t + T->m[13];
            float q  = T->m[3] * s + T->m[7] * t + T->m[15];
            if (q != 1.0f && q != 0.0f) { ns /= q; nt /= q; }
            s = ns; t = nt;
        }
        if (!(s == s)) s = 0.0f;
        if (!(t == t)) t = 0.0f;
        o->s = s; o->t = t;
    } else {
        o->s = o->t = 0.0f;
    }
}

static void assemble(const RS *rs, GLenum mode, const SV *v, int n)
{
    int i;
    switch (mode) {
    case GL_POINTS:
        for (i = 0; i < n; i++) point(rs, &v[i]);
        break;
    case GL_LINES:
        for (i = 0; i + 1 < n; i += 2) { G.stippos = 0.0f; line(rs, &v[i], &v[i + 1]); }
        break;
    case GL_LINE_STRIP:
        G.stippos = 0.0f;
        for (i = 0; i + 1 < n; i++) line(rs, &v[i], &v[i + 1]);
        break;
    case GL_LINE_LOOP:
        G.stippos = 0.0f;
        for (i = 0; i + 1 < n; i++) line(rs, &v[i], &v[i + 1]);
        if (n > 2) line(rs, &v[n - 1], &v[0]);
        break;
    case GL_TRIANGLES:
        for (i = 0; i + 2 < n; i += 3) tri(rs, &v[i], &v[i + 1], &v[i + 2]);
        break;
    case GL_TRIANGLE_STRIP:
        for (i = 0; i + 2 < n; i++) {
            if (i & 1) tri(rs, &v[i + 1], &v[i], &v[i + 2]);
            else tri(rs, &v[i], &v[i + 1], &v[i + 2]);
        }
        break;
    case GL_TRIANGLE_FAN:
    case GL_POLYGON:
        for (i = 1; i + 1 < n; i++) tri(rs, &v[0], &v[i], &v[i + 1]);
        break;
    case GL_QUADS:
        for (i = 0; i + 3 < n; i += 4) {
            tri(rs, &v[i], &v[i + 1], &v[i + 2]);
            tri(rs, &v[i], &v[i + 2], &v[i + 3]);
        }
        break;
    case GL_QUAD_STRIP:
        for (i = 0; i + 3 < n; i += 2) {
            tri(rs, &v[i], &v[i + 1], &v[i + 3]);
            tri(rs, &v[i], &v[i + 3], &v[i + 2]);
        }
        break;
    default:
        break;
    }
}

static void draw_common(GLenum mode, int count, const int *idx, int first)
{
    RS rs;
    Mat M;
    const Mat *T = &G.tx[G.txsp];
    int i, tident;
    if (!G.fb || !G.va || count <= 0 || !G.vp.ptr) return;
    if (G.cx0 >= G.cx1 || G.cy0 >= G.cy1) return;
    if (!ensure_vbuf(count)) return;
    setup_rs(&rs);
    mat_mul(&M, &G.pr[G.prsp], &G.mv[G.mvsp]);
    tident = mat_is_ident(T);
    for (i = 0; i < count; i++)
        xform(&G.vbuf[i], idx ? idx[i] : first + i, &M, rs.tex, T, tident);
    assemble(&rs, mode, G.vbuf, count);
}

void glDrawArrays(GLenum mode, GLint first, GLsizei count)
{
    if (first < 0) return;
    draw_common(mode, count, NULL, first);
}

void glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid *indices)
{
    int *idx, i;
    if (count <= 0 || !indices) return;
    idx = (int *)malloc(sizeof(int) * count);
    if (!idx) return;
    for (i = 0; i < count; i++) {
        switch (type) {
        case GL_UNSIGNED_BYTE: idx[i] = ((const unsigned char *)indices)[i]; break;
        case GL_UNSIGNED_SHORT: idx[i] = ((const unsigned short *)indices)[i]; break;
        default: idx[i] = (int)((const unsigned int *)indices)[i]; break;
        }
    }
    draw_common(mode, count, idx, 0);
    free(idx);
}

void glRectf(GLfloat x1, GLfloat y1, GLfloat x2, GLfloat y2)
{
    /* drawn as a fan with the current colour and texture coordinate,
     * using a private vertex array so client state is left alone */
    float pts[8];
    Arr save_vp = G.vp;
    int save_va = G.va, save_ca = G.ca, save_ta = G.ta;
    pts[0] = x1; pts[1] = y1; pts[2] = x2; pts[3] = y1;
    pts[4] = x2; pts[5] = y2; pts[6] = x1; pts[7] = y2;
    set_arr(&G.vp, 2, GL_FLOAT, 0, pts);
    G.va = 1; G.ca = 0; G.ta = 0;
    draw_common(GL_TRIANGLE_FAN, 4, NULL, 0);
    G.vp = save_vp; G.va = save_va; G.ca = save_ca; G.ta = save_ta;
}
void glRectd(GLdouble x1, GLdouble y1, GLdouble x2, GLdouble y2) { glRectf((float)x1, (float)y1, (float)x2, (float)y2); }

/* ------------------------------------------------------------------ */
/* no-ops and queries                                                  */

void glRasterPos2f(GLfloat x, GLfloat y) { (void)x; (void)y; }
void glRasterPos2i(GLint x, GLint y) { (void)x; (void)y; }
void glRasterPos2d(GLdouble x, GLdouble y) { (void)x; (void)y; }
void glRasterPos3f(GLfloat x, GLfloat y, GLfloat z) { (void)x; (void)y; (void)z; }
void glHint(GLenum target, GLenum mode) { (void)target; (void)mode; }
void glShadeModel(GLenum mode) { (void)mode; }
void glCullFace(GLenum mode) { (void)mode; }
void glFrontFace(GLenum mode) { (void)mode; }
void glDrawBuffer(GLenum mode) { (void)mode; }
void glReadBuffer(GLenum mode) { (void)mode; }
void glDepthMask(GLboolean flag) { (void)flag; }
void glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { (void)r; (void)g; (void)b; (void)a; }
void glFlush(void) {}
void glFinish(void) {}
GLenum glGetError(void) { return GL_NO_ERROR; }

void glGetIntegerv(GLenum pname, GLint *p)
{
    switch (pname) {
    case GL_VIEWPORT: p[0] = G.vx; p[1] = G.vy; p[2] = G.vw; p[3] = G.vh; break;
    case GL_MAX_TEXTURE_SIZE: p[0] = SGL_MAXDIM; break;
    case GL_TEXTURE_BINDING_2D: p[0] = (GLint)G.bound; break;
    case GL_MATRIX_MODE: p[0] = (GLint)G.matmode; break;
    default: p[0] = 0; break;
    }
}

void glGetFloatv(GLenum pname, GLfloat *p)
{
    GLint v[4] = {0, 0, 0, 0}; int i;
    glGetIntegerv(pname, v);
    for (i = 0; i < (pname == GL_VIEWPORT ? 4 : 1); i++) p[i] = (float)v[i];
}

const GLubyte *glGetString(GLenum name)
{
    switch (name) {
    case GL_VENDOR: return (const GLubyte *)"softgl";
    case GL_RENDERER: return (const GLubyte *)"softgl CPU rasteriser";
    case GL_VERSION: return (const GLubyte *)"1.1 softgl";
    default: return (const GLubyte *)"";
    }
}

/* ------------------------------------------------------------------ */
/* context API                                                         */

void sglShutdown(void)
{
    int i;
    for (i = 0; i < G.ntex; i++) if (G.texs[i].data) free(G.texs[i].data);
    free(G.texs);
    free(G.fb);
    free(G.vbuf);
    memset(&G, 0, sizeof(G));
}

int sglInit(int w, int h)
{
    int i;
    if (w <= 0 || h <= 0 || w > SGL_MAXDIM || h > SGL_MAXDIM) return -1;
    if (G.init) sglShutdown();
    memset(&G, 0, sizeof(G));
    G.fb = (uint32_t *)calloc((size_t)w * h, 4);
    if (!G.fb) return -1;
    G.fbw = w; G.fbh = h;
    G.init = 1;
    G.matmode = GL_MODELVIEW;
    mat_ident(&G.mv[0]); mat_ident(&G.pr[0]); mat_ident(&G.tx[0]);
    G.cur[0] = G.cur[1] = G.cur[2] = G.cur[3] = 1.0f;
    G.linew = 1.0f; G.ptsize = 1.0f;
    G.stipfactor = 1; G.stippat = 0xFFFF;
    G.bsrc = GL_ONE; G.bdst = GL_ZERO;
    G.clear = 0;
    G.unpack_align = 4; G.pack_align = 4;
    G.recip[0] = 0.0f;
    for (i = 1; i <= SGL_MAXDIM; i++) G.recip[i] = 1.0f / (float)i;
    get_tex(0, 1);   /* default texture object */
    glViewport(0, 0, w, h);
    return 0;
}

const unsigned int *sglFramebuffer(int *w, int *h)
{
    if (w) *w = G.fbw;
    if (h) *h = G.fbh;
    return G.fb;
}

void sglReadRGB(unsigned char *dst, int x, int y, int w, int h, int topFirst)
{
    int i, j;
    if (!G.fb) return;
    for (j = 0; j < h; j++) {
        int sy = topFirst ? y + h - 1 - j : y + j;
        const uint32_t *row;
        if (sy < 0 || sy >= G.fbh) { memset(dst, 0, (size_t)w * 3); dst += w * 3; continue; }
        row = G.fb + sy * G.fbw;
        for (i = 0; i < w; i++) {
            int sx = x + i;
            uint32_t p = (sx >= 0 && sx < G.fbw) ? row[sx] : 0;
            dst[0] = (unsigned char)(p >> 24);
            dst[1] = (unsigned char)(p >> 16);
            dst[2] = (unsigned char)(p >> 8);
            dst += 3;
        }
    }
}

unsigned long sglHeapBytes(void)
{
    return (unsigned long)G.fbw * G.fbh * 4 + G.texbytes + (unsigned long)G.vcap * sizeof(SV) +
           (unsigned long)G.ntex * sizeof(Tex);
}
