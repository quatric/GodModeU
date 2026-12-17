/*
 * rflsoft.c - a MiiKit Mii drawn on the CPU; see miikit/miisoft.h. Public domain.
 *
 * What miidraw.c asks of GX, done by hand: the bust camera (mii_capture_bust), the parts in
 * draw_head's and mii_draw's order and places, GX's per-vertex lighting (one light, a grey
 * ambient, the diffuse clamped), texture times colour, alpha compared with 0 and blended over
 * what is there, and depth tested (LEQUAL) and written only by the opaque parts.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "miikit/miisoft.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SS 2 /* drawn at twice the size, then box-filtered down */

typedef float m34[3][4];
typedef float m33[3][3];

/* ---- Matrices (row-major, a column vector on the right, as libogc's Mtx) ---------------- */

static void m_ident(m34 m)
{
    memset(m, 0, sizeof(m34));
    m[0][0] = m[1][1] = m[2][2] = 1;
}

static void m_mul(m34 out, const m34 a, const m34 b)
{
    m34 t;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 4; j++)
            t[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j] + (j == 3 ? a[i][3] : 0);
    }
    memcpy(out, t, sizeof(m34));
}

static void m_trans(m34 m, float x, float y, float z)
{
    m_ident(m);
    m[0][3] = x;
    m[1][3] = y;
    m[2][3] = z;
}

static void m_scale(m34 m, float x, float y, float z)
{
    m_ident(m);
    m[0][0] = x;
    m[1][1] = y;
    m[2][2] = z;
}

/* guMtxRotRad */
static void m_rot(m34 m, char axis, float rad)
{
    float s = sinf(rad), c = cosf(rad);
    m_ident(m);
    if (axis == 'x') {
        m[1][1] = c;
        m[1][2] = -s;
        m[2][1] = s;
        m[2][2] = c;
    } else if (axis == 'y') {
        m[0][0] = c;
        m[0][2] = s;
        m[2][0] = -s;
        m[2][2] = c;
    } else {
        m[0][0] = c;
        m[0][1] = -s;
        m[1][0] = s;
        m[1][1] = c;
    }
}

/* m then a rotation about one axis, as mii_draw's mtx_mul(m, m, rot) */
static void m_then_rot(m34 m, char axis, float rad)
{
    m34 r;
    if (rad == 0) return;
    m_rot(r, axis, rad);
    m_mul(m, m, r);
}

/* The normals' matrix: the inverse transpose of the 3 x 3 part (the matrix itself if singular). */
static void m_normal(const m34 m, m33 n)
{
    float a = m[0][0], b = m[0][1], c = m[0][2];
    float d = m[1][0], e = m[1][1], f = m[1][2];
    float g = m[2][0], h = m[2][1], i = m[2][2];
    float A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
    float det = a * A + b * B + c * C;
    if (fabsf(det) < 1e-12f) {
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 3; k++)
                n[r][k] = m[r][k];
        return;
    }
    float k = 1 / det;
    /* inverse = adj / det; its transpose is the cofactor matrix / det */
    n[0][0] = A * k;
    n[0][1] = B * k;
    n[0][2] = C * k;
    n[1][0] = -(b * i - c * h) * k;
    n[1][1] = (a * i - c * g) * k;
    n[1][2] = -(a * h - b * g) * k;
    n[2][0] = (b * f - c * e) * k;
    n[2][1] = -(a * f - c * d) * k;
    n[2][2] = (a * e - b * d) * k;
}

/* ---- The target ---------------------------------------------------------------------------- */

typedef struct {
    int w, h;
    float *rgb;              /* w * h * 3, 0 to 1 */
    float *z;                /* 1 / distance: larger is nearer, 0 the clear */
    float eye_y, eye_z, f;   /* the camera: at (0, eye_y, eye_z) looking down -Z, f = 1 / tan(fovy / 2) */
    float light[3];          /* in the world (the view only moves the world: no turn) */
    const mii_body_tex *env; /* a Wii body's env texture, or NULL: lit */
} target_t;

/* A corner, screen space, its attributes divided by its distance (perspective correct). */
typedef struct {
    float x, y, iw; /* pixels; 1 / distance */
    float a[7];     /* r g b, s t, env s t: each times iw */
} sv_t;

/* How a part is drawn. */
typedef struct {
    const mii_tex *tex; /* or NULL */
    int env_kind;       /* 0 none, 1 the head's coordinates, 2 the body's */
    int zwrite;
} state_t;

static float wrap(float c, int n, int mode)
{
    float x = c * n - 0.5f;
    if (mode == 1) { /* repeat */
        x = fmodf(x, (float)n);
        if (x < 0) x += n;
    } else if (mode == 2) { /* mirror */
        float p = fmodf(x, 2.0f * n);
        if (p < 0) p += 2.0f * n;
        x = p < n ? p : 2.0f * n - 1 - p;
    }
    return x;
}

static int wrap_i(int i, int n, int mode)
{
    if (mode == 1) return ((i % n) + n) % n;
    if (mode == 2) {
        int p = ((i % (2 * n)) + 2 * n) % (2 * n);
        return p < n ? p : 2 * n - 1 - p;
    }
    return i < 0 ? 0 : i >= n ? n - 1 : i;
}

/* Bilinear, out 0 to 1. */
static void tex_sample(const mii_tex *t, float s, float u, float out[4])
{
    float x = wrap(s, t->w, t->wrap_s), y = wrap(u, t->h, t->wrap_t);
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0;
    int xa = wrap_i(x0, t->w, t->wrap_s), xb = wrap_i(x0 + 1, t->w, t->wrap_s);
    int ya = wrap_i(y0, t->h, t->wrap_t), yb = wrap_i(y0 + 1, t->h, t->wrap_t);
    const uint8_t *p00 = t->rgba + 4 * (ya * t->w + xa), *p01 = t->rgba + 4 * (ya * t->w + xb);
    const uint8_t *p10 = t->rgba + 4 * (yb * t->w + xa), *p11 = t->rgba + 4 * (yb * t->w + xb);
    for (int c = 0; c < 4; c++) {
        float top = p00[c] + (p01[c] - p00[c]) * fx, bot = p10[c] + (p11[c] - p10[c]) * fx;
        out[c] = (top + (bot - top) * fy) * (1.0f / 255);
    }
}

/* An I8 texture as GX keeps it (8 x 4 tiles), clamped, bilinear, 0 to 1. */
static float i8_texel(const mii_body_tex *t, int x, int y)
{
    x = x < 0 ? 0 : x >= t->w ? t->w - 1 : x;
    y = y < 0 ? 0 : y >= t->h ? t->h - 1 : y;
    return t->gx[((y >> 2) * (t->w >> 3) + (x >> 3)) * 32 + (y & 3) * 8 + (x & 7)];
}

static float i8_sample(const mii_body_tex *t, float s, float u)
{
    float x = s * t->w - 0.5f, y = u * t->h - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0;
    float top = i8_texel(t, x0, y0) + (i8_texel(t, x0 + 1, y0) - i8_texel(t, x0, y0)) * fx;
    float bot = i8_texel(t, x0, y0 + 1) + (i8_texel(t, x0 + 1, y0 + 1) - i8_texel(t, x0, y0 + 1)) * fx;
    return (top + (bot - top) * fy) * (1.0f / 255);
}

static float edge(const sv_t *a, const sv_t *b, float x, float y)
{
    return (b->x - a->x) * (y - a->y) - (b->y - a->y) * (x - a->x);
}

/* One triangle: both windings drawn (the depth test hides what faces away). */
static void raster(target_t *t, const sv_t *v0, const sv_t *v1, const sv_t *v2, const state_t *st)
{
    float area = edge(v0, v1, v2->x, v2->y);
    if (fabsf(area) < 1e-6f) return;
    float minx = fminf(v0->x, fminf(v1->x, v2->x)), maxx = fmaxf(v0->x, fmaxf(v1->x, v2->x));
    float miny = fminf(v0->y, fminf(v1->y, v2->y)), maxy = fmaxf(v0->y, fmaxf(v1->y, v2->y));
    int x0 = (int)floorf(minx), x1 = (int)ceilf(maxx), y0 = (int)floorf(miny), y1 = (int)ceilf(maxy);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > t->w - 1) x1 = t->w - 1;
    if (y1 > t->h - 1) y1 = t->h - 1;
    float inv = 1 / area;

    for (int y = y0; y <= y1; y++) {
        float py = y + 0.5f;
        for (int x = x0; x <= x1; x++) {
            float px = x + 0.5f;
            float b0 = edge(v1, v2, px, py) * inv, b1 = edge(v2, v0, px, py) * inv, b2 = edge(v0, v1, px, py) * inv;
            if (b0 < 0 || b1 < 0 || b2 < 0) continue;
            float iw = b0 * v0->iw + b1 * v1->iw + b2 * v2->iw;
            int at = y * t->w + x;
            /* LEQUAL in depth; a hair of slack so the face's layers lie on the faceline */
            if (iw < t->z[at] * (1 - 2e-5f)) continue;
            float wv = 1 / iw, a[7];
            for (int k = 0; k < 7; k++)
                a[k] = (b0 * v0->a[k] + b1 * v1->a[k] + b2 * v2->a[k]) * wv;

            float r = a[0], g = a[1], b = a[2], alpha = 1;
            if (st->tex) {
                float tx[4];
                tex_sample(st->tex, a[3], a[4], tx);
                r *= tx[0];
                g *= tx[1];
                b *= tx[2];
                alpha = tx[3];
            }
            if (st->env_kind && t->env) {
                float e = i8_sample(t->env, a[5], a[6]);
                r += e * e;
                g += e * e;
                b += e * e;
            }
            if (alpha * 255 < 0.5f) continue; /* GX_GREATER 0: clear texels draw nothing, write no depth */
            if (r > 1) r = 1;
            if (g > 1) g = 1;
            if (b > 1) b = 1;
            float *o = t->rgb + at * 3;
            o[0] = r * alpha + o[0] * (1 - alpha);
            o[1] = g * alpha + o[1] * (1 - alpha);
            o[2] = b * alpha + o[2] * (1 - alpha);
            if (st->zwrite) t->z[at] = iw;
        }
    }
}

/* A corner from a world position and normal, its texture coordinates and material colour. */
static int corner(const target_t *t, const float p[3], const float n[3], float s, float u, const float mat[3],
                  const state_t *st, sv_t *out)
{
    float vx = p[0], vy = p[1] - t->eye_y, vz = p[2] - t->eye_z;
    float dist = -vz;
    if (dist < 10) return 0; /* the near plane: nothing of a framed Mii is that close */
    float iw = 1 / dist;
    out->x = (vx * t->f * iw * 0.5f + 0.5f) * t->w;
    out->y = (0.5f - vy * t->f * iw * 0.5f) * t->h;
    out->iw = iw;

    float c[3];
    if (st->env_kind && t->env) {
        /* the Mii Channel's look: no lamp, the colour as it is (plus the env texel, per pixel) */
        memcpy(c, mat, sizeof(c));
    } else {
        float l[3] = {t->light[0] - p[0], t->light[1] - p[1], t->light[2] - p[2]};
        float ll = sqrtf(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
        float d = ll > 0 ? (n[0] * l[0] + n[1] * l[1] + n[2] * l[2]) / ll : 0;
        float k = (112 + 170 * (d > 0 ? d : 0)) / 255; /* ambient 112, the light 170, clamped */
        if (k > 1) k = 1;
        for (int i = 0; i < 3; i++)
            c[i] = mat[i] * k;
    }
    /* env coordinates from the normal as the camera sees it (the view does not turn the world) */
    float es = 0, et = 0;
    if (st->env_kind == 1) { /* head_env_begin: s = (1 + z) / 2, t = (1 - x) / 2 */
        es = (1 + n[2]) * 0.5f;
        et = (1 - n[0]) * 0.5f;
    } else if (st->env_kind == 2) { /* draw_body: s = (1 + x) / 2, t = (1 - y) / 2 */
        es = (1 + n[0]) * 0.5f;
        et = (1 - n[1]) * 0.5f;
    }
    float a[7] = {c[0], c[1], c[2], s, u, es, et};
    for (int k = 0; k < 7; k++)
        out->a[k] = a[k] * iw;
    return 1;
}

static void unpack_rgb(uint32_t rgba, float out[3])
{
    out[0] = (rgba >> 24 & 255) / 255.0f;
    out[1] = (rgba >> 16 & 255) / 255.0f;
    out[2] = (rgba >> 8 & 255) / 255.0f;
}

/* One part of the head or the built body, placed by m. */
static void draw_mesh(target_t *t, const mii_mesh *mesh, const m34 m, const mii_tex *tex, int env_kind, int zwrite)
{
    if (!mesh->count || (!mesh->v && (!mesh->pack || !mesh->idx))) return;
    if (tex && !tex->rgba) tex = NULL;
    state_t st = {tex, env_kind, zwrite};
    m33 nm;
    m_normal(m, nm);
    float mat[3] = {1, 1, 1};
    if (!tex) unpack_rgb(mesh->color, mat);
    float ps = 1.0f / (float)(1 << mesh->pos_frac), ss = 1.0f / (float)(1 << mesh->st_frac);

    for (int i = 0; i + 2 < mesh->count; i += 3) {
        sv_t sv[3];
        int ok = 1;
        for (int k = 0; k < 3 && ok; k++) {
            float v[8];
            if (mesh->v) {
                memcpy(v, mesh->v + 8 * (i + k), sizeof(v));
            } else {
                unsigned j = mesh->idx[i + k];
                const int16_t *pp = (const int16_t *)mesh->pack + 3 * j;
                const int8_t *np = (const int8_t *)(mesh->pack + mesh->pack_nrm) + 3 * j;
                const int16_t *tp = (const int16_t *)(mesh->pack + mesh->pack_st) + 2 * j;
                for (int c = 0; c < 3; c++) {
                    v[c] = pp[c] * ps;
                    v[3 + c] = np[c] / 64.0f;
                }
                v[6] = tp[0] * ss;
                v[7] = tp[1] * ss;
            }
            float p[3], n[3], l = 0;
            for (int r = 0; r < 3; r++) {
                p[r] = m[r][0] * v[0] + m[r][1] * v[1] + m[r][2] * v[2] + m[r][3];
                n[r] = nm[r][0] * v[3] + nm[r][1] * v[4] + nm[r][2] * v[5];
                l += n[r] * n[r];
            }
            l = l > 0 ? 1 / sqrtf(l) : 0;
            for (int r = 0; r < 3; r++)
                n[r] *= l;
            ok = corner(t, p, n, v[6], v[7], mat, &st, &sv[k]);
        }
        if (ok) raster(t, &sv[0], &sv[1], &sv[2], &st);
    }
}

/* draw_head: the opaque parts, then the face, nose line and glasses over them without writing depth. */
static void draw_head(target_t *t, const mii_model *model, int expression, const m34 head)
{
    static const int opaque[] = {MII_PART_BEARD, MII_PART_NOSE, MII_PART_FOREHEAD,
                                 MII_PART_HAIR,  MII_PART_CAP,  MII_PART_FACELINE};
    int env = t->env ? 1 : 0;

    if (expression < 0 || expression >= MII_EXPR_COUNT || !model->mask[expression].rgba)
        expression = MII_EXPR_NORMAL; /* not built */
    for (unsigned i = 0; i < sizeof(opaque) / sizeof(opaque[0]); i++) {
        const mii_mesh *p = &model->part[opaque[i]];
        const mii_tex *tx = p->tex >= 0 && p->tex < MII_TEX_COUNT ? &model->tex[p->tex] : NULL;
        draw_mesh(t, p, head, tx, env, 1);
    }
    const mii_mesh *mask = &model->part[MII_PART_MASK];
    if (model->mask[expression].rgba) draw_mesh(t, mask, head, &model->mask[expression], env, 0);
    const int over[] = {MII_PART_NOSELINE, MII_PART_GLASS};
    for (int i = 0; i < 2; i++) {
        const mii_mesh *p = &model->part[over[i]];
        if (p->tex >= 0 && p->tex < MII_TEX_COUNT) draw_mesh(t, p, head, &model->tex[p->tex], env, 0);
    }
}

static void head_turn(m34 head, const mii_pose *pose)
{
    m_then_rot(head, 'y', pose->head_yaw);
    m_then_rot(head, 'x', -pose->head_pitch);
    m_then_rot(head, 'z', pose->head_roll);
}

/* The Mii Channel's body, skinned on the CPU (mii_body_skin), then the head on its head bone. */
static void draw_wii_body(target_t *t, mii_model *model, const mii_pose *pose)
{
    const mii_body *body = model->body;
    mii_body_skin(model, pose);
    if (model->skin_pos && model->skin_nrm) {
        for (int mesh = 0; mesh < 2; mesh++) {
            float col[3];
            unpack_rgb(mesh ? model->pants : model->shirt, col);
            state_t st = {NULL, 2, 1};
            const uint16_t *tri = body->tris[mesh];
            for (int i = 0; i < body->ntris[mesh]; i++) {
                sv_t sv[3];
                int ok = 1;
                for (int k = 0; k < 3 && ok; k++) {
                    int v = tri[3 * i + k];
                    if (v >= body->nverts) {
                        ok = 0;
                        break;
                    }
                    ok = corner(t, model->skin_pos + 3 * v, model->skin_nrm + 3 * v, 0, 0, col, &st, &sv[k]);
                }
                if (ok) raster(t, &sv[0], &sv[1], &sv[2], &st);
            }
        }
    }

    /* the head: R_head times the bind's transpose, at the head bone (draw_body) */
    float rot[MII_BODY_BONES][3][3], pos[MII_BODY_BONES][3];
    mii_body_pose(model, pose, rot, pos);
    const float (*b)[3] = body->bone[body->head].bind_rot;
    const float (*r)[3] = rot[body->head];
    m34 head;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++)
            head[i][j] = r[i][0] * b[j][0] + r[i][1] * b[j][1] + r[i][2] * b[j][2];
        head[i][3] = pos[body->head][i];
    }
    head_turn(head, pose);
    draw_head(t, model, pose->expression, head);
}

/* mii_draw's own body: legs and shoes, hips and torso, arms and hands, the neck, then the head. */
static void draw_built_body(target_t *t, const mii_model *model, const mii_pose *pose)
{
    float sx = model->body_scale[0], sy = model->body_scale[1];
    m34 m, tr, s, part;

    for (int side = 0; side < 2; side++) {
        float x = side ? -model->hip[0] : model->hip[0];
        m_trans(m, x, model->hip[1], 0);
        m_then_rot(m, 'x', pose->leg_swing[side]);
        m_scale(s, sx, sy, sx);
        m_mul(part, m, s);
        draw_mesh(t, &model->part[MII_BODY_LEG], part, NULL, 0, 1);
        m_trans(tr, 0, -model->hip[1] + model->shoe[0] * sy, model->shoe[1]);
        m_mul(part, m, tr);
        m_mul(part, part, s);
        draw_mesh(t, &model->part[MII_BODY_SHOE], part, NULL, 0, 1);
    }
    m_scale(part, sx, sy, sx);
    draw_mesh(t, &model->part[MII_BODY_HIPS], part, NULL, 0, 1);
    m_scale(part, sx * (1 + 0.025f * pose->breathe), sy * (1 + 0.012f * pose->breathe),
            sx * (1 + 0.04f * pose->breathe));
    draw_mesh(t, &model->part[MII_BODY_TORSO], part, NULL, 0, 1);
    for (int side = 0; side < 2; side++) {
        float x = side ? -model->shoulder[0] : model->shoulder[0];
        float raise = side ? -pose->arm_raise[side] : pose->arm_raise[side];
        m_trans(m, x, model->shoulder[1], model->shoulder[2]);
        m_then_rot(m, 'z', raise + (side ? -0.12f : 0.12f));
        m_then_rot(m, 'x', -pose->arm_swing[side]);
        m_scale(s, sx, sy, sx);
        m_mul(part, m, s);
        draw_mesh(t, &model->part[MII_BODY_ARM], part, NULL, 0, 1);
        float k = (sx + sy) / 2;
        m_trans(tr, 0, -model->arm_len * sy, 0);
        m_mul(part, m, tr);
        m_scale(s, k, k, k);
        m_mul(part, part, s);
        draw_mesh(t, &model->part[MII_BODY_HAND], part, NULL, 0, 1);
    }
    m_trans(part, 0, model->head_y - 2, 0);
    draw_mesh(t, &model->part[MII_BODY_NECK], part, NULL, 0, 1);
    m34 head;
    m_trans(head, 0, model->head_y, 0);
    head_turn(head, pose);
    draw_head(t, model, pose->expression, head);
}

int mii_soft_bust(mii_model *model, const mii_pose *pose, int w, int h, uint8_t *rgb)
{
    static const mii_pose still = {0};
    if (!model || !rgb || w <= 0 || h <= 0 || !model->part[MII_PART_FACELINE].count) return MII_E_ARG;
    if (!pose) pose = &still;

    target_t t = {0};
    t.w = w * SS;
    t.h = h * SS;
    t.rgb = calloc((size_t)t.w * t.h * 3, sizeof(float));
    t.z = calloc((size_t)t.w * t.h, sizeof(float));
    if (!t.rgb || !t.z) {
        free(t.rgb);
        free(t.z);
        return MII_E_MEM;
    }

    /* mii_capture_bust: 104 units tall through a 12 degree lens, aimed 0.38 of that under the top */
    const float fovy = 12, tall = 104;
    float top, half;
    mii_model_bounds(model, 0, &top, &half);
    t.f = 1 / tanf(fovy * (float)M_PI / 360);
    t.eye_y = top - tall * 0.38f;
    t.eye_z = tall / 2 * t.f;
    /* setup(): the light at (-900, 1100, 1400) in the world */
    t.light[0] = -900;
    t.light[1] = 1100;
    t.light[2] = 1400;
    t.env = model->body && model->body->env.gx ? &model->body->env : NULL;
    (void)half;

    if (pose->head_only) {
        m34 head;
        m_ident(head);
        draw_head(&t, model, pose->expression, head);
    } else if (model->body) {
        draw_wii_body(&t, model, pose);
    } else {
        draw_built_body(&t, model, pose);
    }

    /* box filter down */
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            for (int c = 0; c < 3; c++) {
                float sum = 0;
                for (int dy = 0; dy < SS; dy++)
                    for (int dx = 0; dx < SS; dx++)
                        sum += t.rgb[((y * SS + dy) * t.w + x * SS + dx) * 3 + c];
                int v = (int)(sum / (SS * SS) * 255 + 0.5f);
                rgb[(y * w + x) * 3 + c] = (uint8_t)(v > 255 ? 255 : v < 0 ? 0 : v);
            }
        }
    }
    free(t.rgb);
    free(t.z);
    return MII_OK;
}
