/*
 * ffl_soft.c - drawing on the CPU: texture sampling, FFL's modulate modes,
 * the 2D compositing of the face and skin textures, and the 3D renderer.
 * CC0 1.0; see miiffl.h.
 */
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "miiffl.h"
#include "ffl_internal.h"

#define PI_F 3.14159265358979f

static float clamp01(float f) {
	return f < 0 ? 0 : f > 1 ? 1 : f;
}

/* ---- Sampling ----------------------------------------------------------------
 * Bilinear, texel centers at half steps, as the GPU samples. */

static int wrap_coord(int i, int n, int wrap) {
	if (wrap == FFL_WRAP_MIRROR) {
		int p = 2 * n;
		i %= p;
		if (i < 0)
			i += p;
		return i < n ? i : p - 1 - i;
	}
	return i < 0 ? 0 : i >= n ? n - 1 : i;
}

void ffl_sample(const ffl_tex *t, float u, float v, int wrap, float out[4]) {
	if (!t || !t->rgba || t->width <= 0 || t->height <= 0) {
		out[0] = out[1] = out[2] = out[3] = 1;
		return;
	}
	float fx = u * t->width - 0.5f, fy = v * t->height - 0.5f;
	int x0 = (int) floorf(fx), y0 = (int) floorf(fy);
	float ax = fx - x0, ay = fy - y0;
	int xs[2] = { wrap_coord(x0, t->width, wrap), wrap_coord(x0 + 1, t->width, wrap) };
	int ys[2] = { wrap_coord(y0, t->height, wrap), wrap_coord(y0 + 1, t->height, wrap) };
	float w[4] = { (1 - ax) * (1 - ay), ax * (1 - ay), (1 - ax) * ay, ax * ay };
	for (int c = 0; c < 4; c++)
		out[c] = 0;
	for (int k = 0; k < 4; k++) {
		const uint8_t *p = t->rgba + ((size_t) ys[k >> 1] * t->width + xs[k & 1]) * 4;
		for (int c = 0; c < 4; c++)
			out[c] += w[k] * p[c] * (1.0f / 255);
	}
}

/* FFL's modulate modes. col holds the R, G and B color slots. */
void ffl_modulate(int mode, const float col[3][3], const float t[4], float out[4]) {
	switch (mode) {
	case 0:     /* a color */
		out[0] = col[0][0], out[1] = col[0][1], out[2] = col[0][2], out[3] = 1;
		break;
	case 1:     /* the texture as is */
		out[0] = t[0], out[1] = t[1], out[2] = t[2], out[3] = t[3];
		break;
	case 2:     /* three colors mixed by the texture's channels */
		for (int c = 0; c < 3; c++)
			out[c] = col[0][c] * t[0] + col[1][c] * t[1] + col[2][c] * t[2];
		out[3] = t[3];
		break;
	case 3:     /* one color, red as its alpha */
		out[0] = col[0][0], out[1] = col[0][1], out[2] = col[0][2];
		out[3] = t[0];
		break;
	case 4:     /* one color shaded by green, red as its alpha */
		out[0] = col[0][0] * t[1], out[1] = col[0][1] * t[1], out[2] = col[0][2] * t[1];
		out[3] = t[0];
		break;
	default:    /* 5: one color shaded by red, opaque */
		out[0] = col[0][0] * t[0], out[1] = col[0][1] * t[0], out[2] = col[0][2] * t[0];
		out[3] = 1;
		break;
	}
	for (int c = 0; c < 4; c++)
		out[c] = clamp01(out[c]);
}

/* ---- 2D compositing ------------------------------------------------------------ */

static void blend_px(float *d, const float s[4], int blend) {
	switch (blend) {
	case FFL_BLEND_OVER:
		for (int c = 0; c < 3; c++)
			d[c] = s[c] * s[3] + d[c] * (1 - s[3]);
		if (s[3] > d[3])
			d[3] = s[3];
		break;
	case FFL_BLEND_MASK_RGB:
		/* What's already drawn keeps its place: the mustache over the
		 * mouth, the eyebrows over the eyes. */
		if (s[3] <= 0)
			return;
		for (int c = 0; c < 3; c++)
			d[c] = s[c] * (1 - d[3]) + d[c] * d[3];
		if (s[3] > d[3])
			d[3] = s[3];
		break;
	default:    /* FFL_BLEND_MASK_ALPHA */
		if (s[3] <= 0)
			return;
		d[3] = clamp01(d[3] + s[3] * s[3]);
		break;
	}
}

void ffl_canvas_quad(ffl_canvas *c, const float m[6], float x0, float ua, float ub,
	const ffl_tex *tex, int mode, const float col[3][3], int blend) {
	/* Corners on the canvas, for the pixels to visit. */
	float lx[4] = { x0, x0 + 1, x0 + 1, x0 }, ly[4] = { -0.5f, -0.5f, 0.5f, 0.5f };
	float minx = 1e30f, miny = 1e30f, maxx = -1e30f, maxy = -1e30f;
	for (int k = 0; k < 4; k++) {
		float px = m[0] * lx[k] + m[1] * ly[k] + m[2];
		float py = m[3] * lx[k] + m[4] * ly[k] + m[5];
		minx = fminf(minx, px), maxx = fmaxf(maxx, px);
		miny = fminf(miny, py), maxy = fmaxf(maxy, py);
	}
	float det = m[0] * m[4] - m[1] * m[3];
	if (fabsf(det) < 1e-9f)
		return;
	/* The inverse map: canvas pixel to the quad's own coordinates. */
	float i0 = m[4] / det, i1 = -m[1] / det, i3 = -m[3] / det, i4 = m[0] / det;
	int xa = (int) floorf(minx), xb = (int) ceilf(maxx);
	int ya = (int) floorf(miny), yb = (int) ceilf(maxy);
	if (xa < 0) xa = 0;
	if (ya < 0) ya = 0;
	if (xb > c->w) xb = c->w;
	if (yb > c->h) yb = c->h;
	for (int y = ya; y < yb; y++)
		for (int x = xa; x < xb; x++) {
			float dx = x + 0.5f - m[2], dy = y + 0.5f - m[5];
			float qx = i0 * dx + i1 * dy, qy = i3 * dx + i4 * dy;
			if (qx < x0 || qx >= x0 + 1 || qy < -0.5f || qy >= 0.5f)
				continue;
			float t[4], s[4];
			ffl_sample(tex, ua * qx + ub, qy + 0.5f, FFL_WRAP_CLAMP, t);
			ffl_modulate(mode, col, t, s);
			blend_px(c->px + ((size_t) y * c->w + x) * 4, s, blend);
		}
}

void ffl_canvas_full(ffl_canvas *c, const ffl_tex *tex, int mode, const float col[3][3], int blend) {
	for (int y = 0; y < c->h; y++)
		for (int x = 0; x < c->w; x++) {
			float t[4], s[4];
			ffl_sample(tex, (x + 0.5f) / c->w, (y + 0.5f) / c->h, FFL_WRAP_CLAMP, t);
			ffl_modulate(mode, col, t, s);
			blend_px(c->px + ((size_t) y * c->w + x) * 4, s, blend);
		}
}

/* ---- 3D --------------------------------------------------------------------------
 * A plain perspective rasterizer: z-buffer, perspective-correct texture
 * coordinates, back or front faces culled as FFL culls them, opaque parts
 * first and the see-through ones blended over them, all lit by FFL's
 * sample shader, as Mii Maker lights Miis. */

typedef struct {
	float x, y, z, w;   /* screen x, y; depth; 1/w */
	float u, v;         /* these and the rest: divided by w */
	float n[3], t[3];   /* normal and tangent, in view space */
	float e[3];         /* position in view space */
	float prm[4];       /* the vertex color: FFL's lighting parameters */
} svert;

typedef struct {
	int w, h;
	float *rgba;        /* premultiplied */
	float *depth;
} target;

/* The light and each part's material, from Nintendo's sample shader
 * (aboood40091/FFL-Testing's port). Parts are in FFL's modulate type order. */
static const float LIGHT_DIR[3] = { -0.4531539f, 0.4226179f, 0.7848859f };
#define LIGHT_AMBIENT  0.73f
#define LIGHT_DIFFUSE  0.6f
#define LIGHT_SPECULAR 0.7f

typedef struct {
	float ambient[3], diffuse, specular, power;
	int aniso;          /* hair's sheen along its tangents, else Blinn */
	float rim;          /* the rim light's color */
} material;

/* The head's parts, then a body's shirt and trousers. */
enum { MAT_BODY = FFL_PART_COUNT, MAT_PANTS, MAT_COUNT };
static const material MATERIAL[MAT_COUNT] = {
	{ { .85f, .75f, .75f }, .75f, .30f, 1.2f, 0, .3f },  /* faceline */
	{ { 1, 1, 1 }, .7f, 0, 40, 1, .3f },                 /* beard */
	{ { .90f, .85f, .85f }, .75f, .22f, 1.5f, 0, .3f },  /* nose */
	{ { .85f, .75f, .75f }, .75f, .30f, 1.2f, 0, .3f },  /* forehead */
	{ { 1, 1, 1 }, .7f, .35f, 10, 1, .3f },              /* hair */
	{ { .75f, .75f, .75f }, .72f, .30f, 1.5f, 0, .3f },  /* cap */
	{ { 1, 1, 1 }, .7f, 0, 40, 1, .3f },                 /* mask */
	{ { 1, 1, 1 }, .7f, 0, 40, 1, .3f },                 /* noseline */
	{ { 1, 1, 1 }, .7f, 0, 40, 1, .3f },                 /* glass */
	{ { .95622f, .95622f, .95622f }, .496733f, .2409f, 3, 0, .4f },   /* body */
	{ { .95622f, .95622f, .95622f }, 1.084967f, .2409f, 3, 0, .4f },  /* trousers */
};

static float dot3(const float *a, const float *b) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/* prm is the vertex color: r mixes the sheen with Blinn, g is the sheen's
 * strength, a the rim's width. */
static void light(const material *m, const float n[3], const float tan[3], const float eye[3],
	const float prm[4], float rgb[3]) {
	const float *l = LIGHT_DIR;
	float ln = dot3(l, n);
	float r[3] = { 2 * ln * n[0] - l[0], 2 * ln * n[1] - l[1], 2 * ln * n[2] - l[2] };
	float reflection = 0, strength = 1;
	if (m->specular > 0) {
		reflection = powf(fmaxf(dot3(r, eye), 0), m->power);
		if (m->aniso) {
			float lt = dot3(l, tan), vt = dot3(eye, tan);
			float vr = sqrtf(fmaxf(1 - lt * lt, 0)) * sqrtf(fmaxf(1 - vt * vt, 0)) - lt * vt;
			float aniso = powf(fmaxf(vr, 0), m->power);
			reflection = aniso + (reflection - aniso) * prm[0];
			strength = prm[1];
		}
	}
	float spec = LIGHT_SPECULAR * m->specular * reflection * strength;
	/* FFL's rim power is 2: a square, without powf. */
	float rim_w = prm[3] * (1 - fabsf(n[2]));
	float rim = m->rim * rim_w * rim_w;
	float diffuse = LIGHT_DIFFUSE * m->diffuse * fmaxf(ln, 0.1f);
	for (int k = 0; k < 3; k++)
		rgb[k] = (LIGHT_AMBIENT * m->ambient[k] + diffuse) * rgb[k] + spec + rim;
}

static void shade(const ffl_part *p, const material *mt, const svert *a, const svert *b, const svert *c,
	float l0, float l1, float l2, int see_through, target *t, int x, int y, float z) {
	float iw = l0 * a->w + l1 * b->w + l2 * c->w;
	float u = (l0 * a->u + l1 * b->u + l2 * c->u) / iw;
	float v = (l0 * a->v + l1 * b->v + l2 * c->v) / iw;
	float tx[4] = { 1, 1, 1, 1 }, s[4];
	/* Mirrored, as FFL samples: the skin and glass textures are half of
	 * the face, mapped from 0 to 2 across it. */
	if (p->tex)
		ffl_sample(p->tex, u, v, FFL_WRAP_MIRROR, tx);
	ffl_modulate(p->mode, (const float (*)[3]) p->color, tx, s);
	/* Most of the face's see-through layer is empty: skip it before lighting. */
	if (see_through && s[3] <= 0)
		return;

	float n[3], tan[3], eye[3], prm[4];
	for (int k = 0; k < 3; k++) {
		n[k] = (l0 * a->n[k] + l1 * b->n[k] + l2 * c->n[k]) / iw;
		tan[k] = (l0 * a->t[k] + l1 * b->t[k] + l2 * c->t[k]) / iw;
		eye[k] = -(l0 * a->e[k] + l1 * b->e[k] + l2 * c->e[k]) / iw;
	}
	for (int k = 0; k < 4; k++)
		prm[k] = (l0 * a->prm[k] + l1 * b->prm[k] + l2 * c->prm[k]) / iw;
	float nl = sqrtf(dot3(n, n)), el = sqrtf(dot3(eye, eye));
	for (int k = 0; k < 3; k++) {
		n[k] = nl > 1e-6f ? n[k] / nl : k == 2;
		eye[k] = el > 1e-6f ? eye[k] / el : k == 2;
	}

	light(mt, n, tan, eye, prm, s);
	size_t i = (size_t) y * t->w + x;
	float *o = t->rgba + 4 * i;
	if (!see_through) {
		for (int k = 0; k < 3; k++)
			o[k] = clamp01(s[k]);
		o[3] = 1;
		t->depth[i] = z;
		return;
	}
	for (int k = 0; k < 3; k++)
		o[k] = clamp01(s[k]) * s[3] + o[k] * (1 - s[3]);
	o[3] = s[3] + o[3] * (1 - s[3]);
}

static void draw_tri(const ffl_part *p, const material *mt, svert *a, svert *b, svert *c, int see_through,
	target *t) {
	float area = (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x);
	if (fabsf(area) < 1e-12f)
		return;
	/* Screen y runs down, so a triangle counter-clockwise on screen as
	 * GL sees it (y up) has a negative area here. */
	int front = area < 0;
	if ((p->cull == 1 && !front) || (p->cull == 2 && front))
		return;
	int xa = (int) floorf(fminf(a->x, fminf(b->x, c->x)));
	int xb = (int) ceilf(fmaxf(a->x, fmaxf(b->x, c->x)));
	int ya = (int) floorf(fminf(a->y, fminf(b->y, c->y)));
	int yb = (int) ceilf(fmaxf(a->y, fmaxf(b->y, c->y)));
	if (xa < 0) xa = 0;
	if (ya < 0) ya = 0;
	if (xb > t->w) xb = t->w;
	if (yb > t->h) yb = t->h;
	float inv = 1 / area;
	for (int y = ya; y < yb; y++)
		for (int x = xa; x < xb; x++) {
			float px = x + 0.5f, py = y + 0.5f;
			float w0 = ((b->x - px) * (c->y - py) - (b->y - py) * (c->x - px)) * inv;
			float w1 = ((c->x - px) * (a->y - py) - (c->y - py) * (a->x - px)) * inv;
			float w2 = 1 - w0 - w1;
			if (w0 < 0 || w1 < 0 || w2 < 0)
				continue;
			float z = w0 * a->z + w1 * b->z + w2 * c->z;
			size_t i = (size_t) y * t->w + x;
			if (z < 0 || z > 1)
				continue;
			/* See-through parts lie on the face: let them win ties. */
			if (see_through ? z > t->depth[i] + 1e-4f : z >= t->depth[i])
				continue;
			shade(p, mt, a, b, c, w0, w1, w2, see_through, t, x, y, z);
		}
}

static void mat_rot(float m[9], float yaw, float pitch) {
	float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch);
	/* pitch about x after yaw about y */
	m[0] = cy, m[1] = 0, m[2] = sy;
	m[3] = sp * sy, m[4] = cp, m[5] = -sp * cy;
	m[6] = -cp * sy, m[7] = sp, m[8] = cp * cy;
}

typedef struct {
	const ffl_camera *cam;
	float f, aspect, znear, zfar;
	int w, h;               /* the target's size */
} projection;

/* One vertex onto the target: p, n and tn (NULL: none) in the scene's space. */
static void project(const projection *pj, const float p[3], const float n[3], const float *tn,
	const float *uv, const uint8_t prm[4], svert *o) {
	const ffl_camera *cam = pj->cam;
	float q[3] = { p[0] - cam->target[0], p[1] - cam->target[1], p[2] - cam->target[2] };
	float r[3], rn[3], rt[3] = { 0, 0, 0 };
	for (int k = 0; k < 3; k++) {
		const float *rk = cam->rot + 3 * k;
		r[k] = rk[0] * q[0] + rk[1] * q[1] + rk[2] * q[2];
		rn[k] = rk[0] * n[0] + rk[1] * n[1] + rk[2] * n[2];
		if (tn)
			rt[k] = rk[0] * tn[0] + rk[1] * tn[1] + rk[2] * tn[2];
	}
	float ze = cam->dist - r[2];              /* distance in front of the eye */
	if (ze < 1e-3f)
		ze = 1e-3f;
	float iw = 1 / ze;
	o->x = (r[0] * pj->f / pj->aspect * iw + 1) * 0.5f * pj->w;
	o->y = (1 - r[1] * pj->f * iw) * 0.5f * pj->h;
	o->z = (pj->zfar * (ze - pj->znear)) / (ze * (pj->zfar - pj->znear));
	o->w = iw;
	o->u = (uv ? uv[0] : 0) * iw;
	o->v = (uv ? uv[1] : 0) * iw;
	float e[3] = { r[0], r[1], r[2] - cam->dist };
	for (int k = 0; k < 3; k++) {
		o->n[k] = rn[k] * iw;
		o->t[k] = rt[k] * iw;
		o->e[k] = e[k] * iw;
	}
	for (int k = 0; k < 4; k++)
		o->prm[k] = prm[k] / 255.0f * iw;
}

static void place(const float m[3][4], const float *v, int point, float out[3]) {
	for (int k = 0; k < 3; k++)
		out[k] = m[k][0] * v[0] + m[k][1] * v[1] + m[k][2] * v[2] + (point ? m[k][3] : 0);
}

/* Shapes without a vertex color light as FFL's (1, 1, 0, 1). */
static const uint8_t NO_PRM[4] = { 255, 255, 0, 255 };

static int draw_part(const projection *pj, const ffl_part *p, int pi, const float head[3][4], int see_through,
	target *t) {
	const ffl_shape *s = &p->shape;
	svert *sv = malloc(sizeof(svert) * s->nvert);
	if (!sv)
		return FFL_E_MEM;
	for (int v = 0; v < s->nvert; v++) {
		const float *sp = s->pos + 3 * v, *sn = s->nrm + 3 * v, *st = s->tan ? s->tan + 3 * v : NULL;
		float pp[3], pn[3], pt[3];
		if (head) {
			place(head, sp, 1, pp);
			place(head, sn, 0, pn);
			if (st)
				place(head, st, 0, pt);
			sp = pp, sn = pn, st = st ? pt : NULL;
		}
		project(pj, sp, sn, st, s->uv ? s->uv + 2 * v : NULL, s->color ? s->color + 4 * v : NO_PRM, &sv[v]);
	}
	for (int i = 0; i + 2 < s->nidx; i += 3)
		draw_tri(p, &MATERIAL[pi], &sv[s->idx[i]], &sv[s->idx[i + 1]], &sv[s->idx[i + 2]], see_through, t);
	free(sv);
	return FFL_OK;
}

static int draw_mesh(const projection *pj, const ffl_mesh *m, target *t) {
	ffl_part p;
	memset(&p, 0, sizeof(p));
	for (int k = 0; k < 3; k++)
		memcpy(p.color[k], m->color, sizeof(m->color));
	svert *sv = malloc(sizeof(svert) * (m->nvert ? m->nvert : 1));
	if (!sv)
		return FFL_E_MEM;
	for (int v = 0; v < m->nvert; v++)
		project(pj, m->pos + 3 * v, m->nrm + 3 * v, NULL, NULL, NO_PRM, &sv[v]);
	const material *mt = &MATERIAL[m->pants ? MAT_PANTS : MAT_BODY];
	for (int i = 0; i < m->ntri; i++) {
		const uint16_t *tr = m->tri + 3 * i;
		if (tr[0] < m->nvert && tr[1] < m->nvert && tr[2] < m->nvert)
			draw_tri(&p, mt, &sv[tr[0]], &sv[tr[1]], &sv[tr[2]], 0, t);
	}
	free(sv);
	return FFL_OK;
}

int ffl_draw_scene(const ffl_model *model, const float head[3][4], const ffl_mesh *mesh, int nmesh,
	const ffl_camera *cam, int fast, int w, int h, uint8_t *rgba) {
	target t;
	int r = FFL_OK;

	if (!model || !cam || !rgba || w <= 0 || h <= 0 || w > 4096 || h > 4096 || nmesh < 0 || (nmesh && !mesh) ||
	    cam->dist <= 0 || cam->radius <= 0)
		return FFL_E_ARG;
	int ss = fast ? 1 : 2;                   /* samples across a pixel */
	t.w = w * ss;
	t.h = h * ss;
	projection pj = { cam, 1 / tanf(cam->fovy / 2), (float) w / h, 0, 0, t.w, t.h };
	pj.znear = fmaxf(cam->dist - cam->radius * 1.5f, cam->dist * 0.05f);
	pj.zfar = cam->dist + cam->radius * 1.5f;
	t.rgba = calloc((size_t) t.w * t.h, 4 * sizeof(float));
	t.depth = malloc((size_t) t.w * t.h * sizeof(float));
	if (!t.rgba || !t.depth) {
		free(t.rgba);
		free(t.depth);
		return FFL_E_MEM;
	}
	for (size_t i = 0; i < (size_t) t.w * t.h; i++)
		t.depth[i] = 1;

	for (int pass = 0; pass < 2 && !r; pass++) {
		for (int pi = 0; pi < FFL_PART_COUNT && !r; pi++) {
			const ffl_part *p = &model->part[pi];
			int see_through = pi >= FFL_PART_MASK;
			if (p->present && see_through == pass && p->shape.nvert)
				r = draw_part(&pj, p, pi, head, see_through, &t);
		}
		for (int i = 0; i < nmesh && pass == 0 && !r; i++)
			r = draw_mesh(&pj, &mesh[i], &t);
	}

	/* The samples down to the picture, over what's already there. */
	int ns = ss * ss;
	for (int y = 0; y < h && !r; y++)
		for (int x = 0; x < w; x++) {
			float acc[4] = { 0, 0, 0, 0 };
			for (int k = 0; k < ns; k++) {
				const float *s = t.rgba + (((size_t) (ss * y + k / ss) * t.w) + ss * x + k % ss) * 4;
				/* Stored premultiplied (opaque pixels have alpha 1). */
				for (int c = 0; c < 3; c++)
					acc[c] += s[c];
				acc[3] += s[3];
			}
			uint8_t *o = rgba + ((size_t) y * w + x) * 4;
			float a = acc[3] / ns;
			if (a <= 0)
				continue;
			float da = o[3] / 255.0f;
			float oa = a + da * (1 - a);
			for (int c = 0; c < 3; c++) {
				float col = acc[c] / ns + (o[c] / 255.0f) * da * (1 - a);
				o[c] = (uint8_t) lrintf(clamp01(col / oa) * 255);
			}
			o[3] = (uint8_t) lrintf(clamp01(oa) * 255);
		}
	free(t.rgba);
	free(t.depth);
	return r;
}

int ffl_render(const ffl_model *model, const ffl_view *view, int w, int h, uint8_t *rgba) {
	ffl_view def = { 0, 0, 15, 1, 0, 0 };
	ffl_camera cam;
	float bust[6];

	if (!model || !rgba || w <= 0 || h <= 0 || w > 4096 || h > 4096)
		return FFL_E_ARG;
	if (!view)
		view = &def;
	cam.fovy = (view->fovy > 0 ? view->fovy : 15) * PI_F / 180;
	float zoom = view->zoom > 0 ? view->zoom : 1;

	/* What to frame: the head with its hair, or the face alone. */
	const float *bb = model->bbox;
	if (view->bust && model->part[FFL_PART_FACELINE].present) {
		memcpy(bust, model->part[FFL_PART_FACELINE].shape.bbox, sizeof(bust));
		bb = bust;
	}
	float ext[3] = { bb[3] - bb[0], bb[4] - bb[1], bb[5] - bb[2] };
	for (int k = 0; k < 3; k++)
		cam.target[k] = (bb[k] + bb[3 + k]) / 2;
	float half = fmaxf(ext[1] / 2, ext[0] / 2 / ((float) w / h)) * 1.08f / zoom;
	cam.radius = sqrtf(ext[0] * ext[0] + ext[1] * ext[1] + ext[2] * ext[2]) / 2;
	if (half <= 0 || cam.radius <= 0)
		return FFL_E_ARG;
	cam.dist = half / tanf(cam.fovy / 2) + ext[2] / 2;
	mat_rot(cam.rot, view->yaw * PI_F / 180, view->pitch * PI_F / 180);
	return ffl_draw_scene(model, NULL, NULL, 0, &cam, view->fast, w, h, rgba);
}
