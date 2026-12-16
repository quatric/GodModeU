/*
 * ffl_model.c - one Mii, built as FFL builds it: shapes placed, the skin
 * texture and the face (mask) texture composited, each part given its
 * colors. CC0 1.0; see miiffl.h.
 */
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "miiffl.h"
#include "ffl_internal.h"

#define PI_F 3.14159265358979f

/* ---- Colors (FFL's normal ones, not the sRGB set) --------------------------- */

static const float FACELINE[6][3] = {
	{ 1, .827f, .678f }, { 1, .714f, .420f }, { .870f, .475f, .259f },
	{ 1, .667f, .549f }, { .678f, .318f, .161f }, { .388f, .173f, .094f },
};
static const float HAIR[8][3] = {
	{ .118f, .102f, .094f }, { .251f, .125f, .063f }, { .361f, .094f, .039f },
	{ .486f, .227f, .078f }, { .471f, .471f, .502f }, { .306f, .243f, .063f },
	{ .533f, .345f, .094f }, { .816f, .627f, .290f },
};
static const float EYE_R[3] = { 0, 1, 1 };
static const float WHITE[3] = { 1, 1, 1 };
static const float BLACK[3] = { 0, 0, 0 };
static const float EYE_B[6][3] = {
	{ 0, 0, 0 }, { .424f, .439f, .439f }, { .400f, .235f, .173f },
	{ .376f, .369f, .188f }, { .275f, .329f, .659f }, { .220f, .439f, .345f },
};
static const float GLASS[6][3] = {
	{ .094f, .094f, .094f }, { .376f, .219f, .062f }, { .658f, .062f, .031f },
	{ .125f, .188f, .407f }, { .658f, .376f, 0 }, { .470f, .439f, .407f },
};
static const float MOUTH_R[5][3] = {
	{ .847f, .322f, .031f }, { .941f, .047f, .031f }, { .961f, .282f, .282f },
	{ .941f, .604f, .455f }, { .549f, .314f, .251f },
};
static const float MOUTH_G[5][3] = {
	{ .510f, .188f, .094f }, { .471f, .047f, .047f }, { .533f, .125f, .157f },
	{ .863f, .471f, .314f }, { .275f, .118f, .039f },
};
static const float MOLE[3] = { .071f, .059f, .059f };
static const float FAVORITE[12][3] = {
	{ .824f, .118f, .078f }, { 1, .431f, .098f }, { 1, .847f, .125f },
	{ .471f, .824f, .125f }, { 0, .471f, .188f }, { .039f, .282f, .706f },
	{ .235f, .667f, .871f }, { .961f, .353f, .490f }, { .451f, .157f, .678f },
	{ .282f, .220f, .094f }, { .878f, .878f, .878f }, { .094f, .094f, .078f },
};

void ffl_favorite_color(int index, float out[3]) {
	memcpy(out, FAVORITE[index < 0 ? 0 : index > 11 ? 11 : index], sizeof(float) * 3);
}

static void set_cols(float out[3][3], const float *r, const float *g, const float *b) {
	memcpy(out[0], r, sizeof(float) * 3);
	memcpy(out[1], g ? g : r, sizeof(float) * 3);
	memcpy(out[2], b ? b : r, sizeof(float) * 3);
}

/* ---- Expressions ----------------------------------------------------------------
 * Per expression: the texture kind for each eye and for the mouth, and
 * FFL's corrections {eye type, mouth type, eye rotate, brow rotate, brow Y}. */

static const uint8_t EXPR_TEX[FFL_EXPR_COUNT][3] = {
	{ 0, 0, 0 }, { 1, 1, 0 }, { 0, 0, 1 }, { 2, 2, 2 }, { 3, 3, 0 }, { 4, 4, 0 },
	{ 0, 0, 3 }, { 1, 1, 3 }, { 0, 0, 3 }, { 2, 2, 3 }, { 3, 3, 3 }, { 4, 4, 3 },
	{ 5, 0, 0 }, { 0, 5, 0 }, { 5, 0, 3 }, { 0, 5, 3 }, { 5, 0, 4 }, { 0, 5, 4 },
	{ 5, 5, 2 },
};
static const int8_t EXPR_FIX[FFL_EXPR_COUNT][5] = {
	{ -1, -1, 0, 0, 0 }, { 60, -1, 0, 0, 0 }, { -1, 10, 2, 2, 0 }, { -1, 12, -2, -2, 0 },
	{ 61, -1, 0, 0, -2 }, { 26, -1, 0, 0, 0 }, { -1, 36, 0, 0, 0 }, { 60, 36, 0, 0, 0 },
	{ -1, 36, 2, 2, 0 }, { -1, 36, -2, -2, 0 }, { 61, 36, 0, 0, -2 }, { 26, 36, 0, 0, 0 },
	{ 47, -1, 0, 0, 0 }, { 47, -1, 0, 0, 0 }, { 47, 36, 0, 0, 0 }, { 47, 36, 0, 0, 0 },
	{ 47, -1, 0, 0, 0 }, { 47, -1, 0, 0, 0 }, { 47, 12, 0, 0, 0 },
};

static int eye_tex_index(int kind, int eye_type) {
	static const int k[6] = { -1, 60, -1, 61, 26, 47 };
	return k[kind] < 0 ? eye_type : k[kind];
}

static int mouth_tex_index(int kind, int mouth_type) {
	static const int k[5] = { -1, 10, 12, 36, 19 };
	return k[kind] < 0 ? mouth_type : k[kind];
}

static const uint8_t EYE_ROT[62] = {
	3, 4, 4, 4, 3, 4, 4, 4, 3, 4, 4, 4, 4, 3, 3, 4, 4, 4, 3, 3, 4, 3, 4, 3,
	3, 4, 3, 4, 4, 3, 4, 4, 4, 3, 3, 3, 4, 4, 3, 3, 3, 4, 4, 3, 3, 3, 3, 3,
	3, 3, 3, 3, 4, 4, 4, 4, 3, 4, 4, 3, 4, 4,
};
static const uint8_t BROW_ROT[24] = {
	6, 6, 5, 7, 6, 7, 6, 7, 4, 7, 6, 8, 5, 5, 6, 6, 7, 7, 6, 6, 5, 6, 7, 5,
};

static int eye_rot_off(int t) { return 32 - EYE_ROT[t < 0 ? 0 : t > 61 ? 61 : t]; }
static int brow_rot_off(int t) { return 32 - BROW_ROT[t < 0 ? 0 : t > 23 ? 23 : t]; }

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* The fields the face texture needs, as ints, after the expression's
 * corrections. */
typedef struct {
	int eye_type, eye_rotate, brow_rotate, brow_y, mouth_type;
	int eye_tex[2], mouth_tex;
} expr_info;

static void setup_expression(const ffl_charinfo *ci, int e, expr_info *x) {
	const int8_t *fx = EXPR_FIX[e];
	x->eye_type = ci->eye_type;
	x->eye_rotate = ci->eye_rotate;
	x->brow_rotate = ci->brow_rotate;
	x->brow_y = ci->brow_y + fx[4];
	x->mouth_type = fx[1] >= 0 ? fx[1] : ci->mouth_type;
	int eye_off = fx[2];
	if (fx[0] >= 0 && fx[0] != ci->eye_type)
		eye_off += eye_rot_off(ci->eye_type) - eye_rot_off(fx[0]);
	if (eye_off)
		x->eye_rotate = clampi(x->eye_rotate + eye_off, 0, 7);
	if (fx[3])
		x->brow_rotate = clampi(x->brow_rotate + fx[3], 0, 11);
	x->eye_tex[0] = eye_tex_index(EXPR_TEX[e][0], ci->eye_type);
	x->eye_tex[1] = eye_tex_index(EXPR_TEX[e][1], ci->eye_type);
	x->mouth_tex = mouth_tex_index(EXPR_TEX[e][2], x->mouth_type);
}

/* ---- The face texture (FFL's mask) ------------------------------------------- */

#define POS_X_ADD   3.5323312f
#define POS_Y_ADD   4.629278f
#define SPACING_MUL 0.88961464f
#define POS_X_MUL   1.7792293f
#define POS_Y_MUL   1.0760943f

enum { ORIGIN_CENTER, ORIGIN_LEFT, ORIGIN_RIGHT };

typedef struct {
	float px, py, sx, sy, rot;
	int origin;
	const ffl_tex *tex;
	int mode;
	float col[3][3];
} mask_part;

/* The canvas map: T(pos) * S(0.8896, 0.9277) * Rz(rot) * S(scale). */
static void part_matrix(const mask_part *p, float m[6]) {
	float r = p->rot * PI_F / 180, c = cosf(r), s = sinf(r);
	float a = SPACING_MUL, b = 0.9276675f;
	m[0] = a * c * p->sx, m[1] = -a * s * p->sy, m[2] = p->px;
	m[3] = b * s * p->sx, m[4] = b * c * p->sy, m[5] = p->py;
}

static void draw_mask_part(ffl_canvas *c, const mask_part *p, int blend) {
	float m[6];
	if (!p->tex || !p->tex->rgba)
		return;
	part_matrix(p, m);
	switch (p->origin) {
	case ORIGIN_LEFT:   /* x from -1 to 0, u from 0 to 1 */
		ffl_canvas_quad(c, m, -1, 1, 1, p->tex, p->mode, (const float (*)[3]) p->col, blend);
		break;
	case ORIGIN_RIGHT:  /* x from 0 to 1, u from 1 to 0 */
		ffl_canvas_quad(c, m, 0, -1, 1, p->tex, p->mode, (const float (*)[3]) p->col, blend);
		break;
	default:            /* x from -0.5 to 0.5 */
		ffl_canvas_quad(c, m, -0.5f, 1, 0.5f, p->tex, p->mode, (const float (*)[3]) p->col, blend);
		break;
	}
}

/* FFL keeps some eyes and mouths at least 12 texels tall, whatever the
 * texture's size. */
static float min_height(float h, int is_mouth, int type) {
	static const int mouths[] = { 3, 15, 19, 20, 21, 23, 25 };
	int hit = 0;
	if (is_mouth) {
		for (size_t i = 0; i < sizeof(mouths) / sizeof(mouths[0]); i++)
			hit |= type == mouths[i];
	} else {
		hit = type == 14 || type == 26;
	}
	return hit && h < 12 ? 12 : h;
}

typedef struct {
	ffl_tex eye[2], brow, mouth, mustache, mole;
} mask_tex;

static int build_mask(ffl_res *res, const ffl_charinfo *ci, const expr_info *x, int tres, ffl_tex *out) {
	mask_tex t;
	mask_part parts[8];
	int np = 0, r = FFL_OK;
	float bs = tres / 64.0f;
	ffl_canvas c = { tres, tres, NULL };

	memset(&t, 0, sizeof(t));
	memset(parts, 0, sizeof(parts));
	if ((r = ffl_res_tex(res, FFL_TEX_EYE, x->eye_tex[0], &t.eye[0])))
		goto done;
	if (x->eye_tex[1] != x->eye_tex[0] && (r = ffl_res_tex(res, FFL_TEX_EYE, x->eye_tex[1], &t.eye[1])))
		goto done;
	if ((r = ffl_res_tex(res, FFL_TEX_EYEBROW, ci->brow_type, &t.brow)))
		goto done;
	if ((r = ffl_res_tex(res, FFL_TEX_MOUTH, x->mouth_tex, &t.mouth)))
		goto done;
	if (ci->mustache_type && (r = ffl_res_tex(res, FFL_TEX_MUSTACHE, ci->mustache_type, &t.mustache)))
		goto done;
	if (ci->mole_type && (r = ffl_res_tex(res, FFL_TEX_MOLE, ci->mole_type, &t.mole)))
		goto done;
	const ffl_tex *eye1 = t.eye[1].rgba ? &t.eye[1] : &t.eye[0];

	/* In FFL's draw order: mustache, mouth, eyebrows, eyes, mole. */
	if (t.mustache.rgba) {
		float base = 0.4f * ci->mustache_scale + 1;
		for (int i = 0; i < 2; i++) {
			mask_part *p = &parts[np++];
			p->px = 32 * bs;
			p->py = (ci->mustache_y * POS_Y_MUL + POS_Y_ADD + 27.134275f) * bs;
			p->sx = 4.5f * base * bs;
			p->sy = 9 * base * bs;
			p->origin = i ? ORIGIN_RIGHT : ORIGIN_LEFT;
			p->tex = &t.mustache;
			p->mode = 3;
			set_cols(p->col, HAIR[ci->beard_color], NULL, NULL);
		}
	}
	{
		float base = 0.4f * ci->mouth_scale + 1, base_y = 0.12f * ci->mouth_scale_y + 0.64f;
		mask_part *p = &parts[np++];
		p->px = 32 * bs;
		p->py = (ci->mouth_y * POS_Y_MUL + POS_Y_ADD + 24.629572f) * bs;
		p->sx = 6.1875f * base * bs;
		p->sy = min_height(4.5f * base * base_y * bs, 1, x->mouth_type);
		p->origin = ORIGIN_CENTER;
		p->tex = &t.mouth;
		p->mode = 2;
		set_cols(p->col, MOUTH_R[ci->mouth_color], MOUTH_G[ci->mouth_color], WHITE);
	}
	{
		float base = 0.4f * ci->brow_scale + 1, base_y = 0.12f * ci->brow_scale_y + 0.64f;
		float spacing = ci->brow_x * SPACING_MUL;
		float rot = (float) ((x->brow_rotate + brow_rot_off(ci->brow_type)) % 32) * 360 / 32;
		for (int i = 0; i < 2; i++) {
			mask_part *p = &parts[np++];
			p->px = (i ? spacing + 32 : 32 - spacing) * bs;
			p->py = (x->brow_y * POS_Y_MUL + POS_Y_ADD + 11.920528f) * bs;
			p->sx = 5.0625f * base * bs;
			p->sy = 4.5f * base * base_y * bs;
			p->rot = i ? 360 - rot : rot;
			p->origin = i ? ORIGIN_RIGHT : ORIGIN_LEFT;
			p->tex = &t.brow;
			p->mode = 3;
			set_cols(p->col, HAIR[ci->brow_color], NULL, NULL);
		}
	}
	{
		float base = 0.4f * ci->eye_scale + 1, base_y = 0.12f * ci->eye_scale_y + 0.64f;
		float spacing = ci->eye_x * SPACING_MUL;
		/* Both eyes turn by the Mii's own eye type, even when an expression
		 * swaps one eye's texture, as FFL does. */
		float rot = (float) ((x->eye_rotate + eye_rot_off(ci->eye_type)) % 32) * 360 / 32;
		for (int i = 0; i < 2; i++) {
			mask_part *p = &parts[np++];
			p->px = (i ? spacing + 32 : 32 - spacing) * bs;
			p->py = (ci->eye_y * POS_Y_MUL + POS_Y_ADD + 13.822246f) * bs;
			p->sx = 5.34375f * base * bs;
			p->sy = min_height(4.5f * base * base_y * bs, 0, x->eye_tex[i]);
			p->rot = i ? 360 - rot : rot;
			p->origin = i ? ORIGIN_RIGHT : ORIGIN_LEFT;
			p->tex = i ? eye1 : &t.eye[0];
			p->mode = 2;
			set_cols(p->col, EYE_R, WHITE, EYE_B[ci->eye_color]);
		}
	}
	if (t.mole.rgba) {
		float s = 0.4f * ci->mole_scale + 1;
		mask_part *p = &parts[np++];
		p->px = (ci->mole_x * POS_X_MUL + POS_X_ADD + 14.233834f) * bs;
		p->py = (ci->mole_y * POS_Y_MUL + POS_Y_ADD + 11.178394f + 2 * POS_Y_MUL) * bs;
		p->sx = p->sy = s * bs;
		p->origin = ORIGIN_CENTER;
		p->tex = &t.mole;
		p->mode = 3;
		set_cols(p->col, MOLE, NULL, NULL);
	}

	c.px = calloc((size_t) tres * tres, 4 * sizeof(float));
	out->rgba = malloc((size_t) tres * tres * 4);
	if (!c.px || !out->rgba) {
		r = FFL_E_MEM;
		goto done;
	}
	/* Color first, earlier parts keeping their place; then the alpha
	 * redrawn on its own from nothing. */
	for (int i = 0; i < np; i++)
		draw_mask_part(&c, &parts[i], FFL_BLEND_MASK_RGB);
	for (int i = 0; i < tres * tres; i++)
		c.px[4 * i + 3] = 0;
	for (int i = 0; i < np; i++)
		draw_mask_part(&c, &parts[i], FFL_BLEND_MASK_ALPHA);
	out->width = out->height = tres;
	out->format = 2;
	for (int i = 0; i < tres * tres * 4; i++)
		out->rgba[i] = (uint8_t) lrintf(fminf(fmaxf(c.px[i], 0), 1) * 255);
done:
	if (r)
		ffl_tex_free(out);
	free(c.px);
	ffl_tex_free(&t.eye[0]);
	ffl_tex_free(&t.eye[1]);
	ffl_tex_free(&t.brow);
	ffl_tex_free(&t.mouth);
	ffl_tex_free(&t.mustache);
	ffl_tex_free(&t.mole);
	return r;
}

/* ---- The skin texture ------------------------------------------------------------
 * The skin color, with makeup, then wrinkles, then a beard drawn on the
 * skin, each stretched over all of it. */

static int build_faceline(ffl_res *res, const ffl_charinfo *ci, int tres, ffl_tex *out) {
	int w = tres / 2, h = tres, r = FFL_OK;
	ffl_canvas c = { w, h, NULL };
	ffl_tex t;
	float col[3][3];

	c.px = malloc((size_t) w * h * 4 * sizeof(float));
	out->rgba = malloc((size_t) w * h * 4);
	if (!c.px || !out->rgba) {
		free(c.px);
		ffl_tex_free(out);
		return FFL_E_MEM;
	}
	for (int i = 0; i < w * h; i++) {
		memcpy(c.px + 4 * i, FACELINE[ci->face_color], sizeof(float) * 3);
		c.px[4 * i + 3] = 1;
	}
	if (ci->face_makeup) {
		if ((r = ffl_res_tex(res, FFL_TEX_MAKEUP, ci->face_makeup, &t)))
			goto done;
		set_cols(col, WHITE, NULL, NULL);
		if (t.rgba)
			ffl_canvas_full(&c, &t, 1, (const float (*)[3]) col, FFL_BLEND_OVER);
		ffl_tex_free(&t);
	}
	if (ci->face_line) {
		if ((r = ffl_res_tex(res, FFL_TEX_FACELINE, ci->face_line, &t)))
			goto done;
		set_cols(col, BLACK, NULL, NULL);
		if (t.rgba)
			ffl_canvas_full(&c, &t, 3, (const float (*)[3]) col, FFL_BLEND_OVER);
		ffl_tex_free(&t);
	}
	if (ci->beard_type >= 4) {
		if ((r = ffl_res_tex(res, FFL_TEX_BEARD, ci->beard_type - 3, &t)))
			goto done;
		set_cols(col, HAIR[ci->beard_color], NULL, NULL);
		if (t.rgba)
			ffl_canvas_full(&c, &t, 3, (const float (*)[3]) col, FFL_BLEND_OVER);
		ffl_tex_free(&t);
	}
	out->width = w;
	out->height = h;
	out->format = 2;
	for (int i = 0; i < w * h * 4; i++)
		out->rgba[i] = (uint8_t) lrintf(fminf(fmaxf(c.px[i], 0), 1) * 255);
done:
	free(c.px);
	if (r)
		ffl_tex_free(out);
	return r;
}

/* ---- Shapes ----------------------------------------------------------------------
 * FFL's AdjustShape: mirror x if asked, scale (z by the mean of x and y),
 * then move. */

static void adjust(ffl_shape *s, int flip, float sx, float sy, const float t[3]) {
	float sz = (sx + sy) / 2;
	for (int v = 0; v < s->nvert; v++) {
		float *p = s->pos + 3 * v;
		if (flip) {
			p[0] = -p[0];
			s->nrm[3 * v] = -s->nrm[3 * v];
			if (s->tan)
				s->tan[3 * v] = -s->tan[3 * v];
		}
		p[0] = p[0] * sx + t[0];
		p[1] = p[1] * sy + t[1];
		p[2] = p[2] * sz + t[2];
	}
	/* Mirroring turns every triangle over: FFL culls front faces for a
	 * mirrored hair instead of back ones, and so does the caller. */
	float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
	for (int v = 0; v < s->nvert; v++)
		for (int k = 0; k < 3; k++) {
			lo[k] = fminf(lo[k], s->pos[3 * v + k]);
			hi[k] = fmaxf(hi[k], s->pos[3 * v + k]);
		}
	if (s->nvert)
		for (int k = 0; k < 3; k++)
			s->bbox[k] = lo[k], s->bbox[3 + k] = hi[k];
}

static void bbox_add(float bb[6], const ffl_shape *s, int *any) {
	if (!s->nvert)
		return;
	if (!*any) {
		memcpy(bb, s->bbox, sizeof(float) * 6);
		*any = 1;
		return;
	}
	for (int k = 0; k < 3; k++) {
		bb[k] = fminf(bb[k], s->bbox[k]);
		bb[3 + k] = fmaxf(bb[3 + k], s->bbox[3 + k]);
	}
}

static int load_shape(ffl_res *res, int type, int index, ffl_part *p) {
	int r = ffl_res_shape(res, type, index, &p->shape);
	if (r)
		return r;
	p->present = p->shape.nvert > 0;
	p->cull = 1;
	return FFL_OK;
}

int ffl_model_build(ffl_res *res, const ffl_charinfo *ci, int expression, int tres, ffl_model *m) {
	expr_info x;
	int r;
	static const float zero[3] = { 0, 0, 0 };

	if (!res || !ci || !m || expression < 0 || expression >= FFL_EXPR_COUNT ||
	    tres < 64 || tres > 1024 || (tres & (tres - 1)))
		return FFL_E_ARG;
	memset(m, 0, sizeof(*m));
	if ((r = ffl_charinfo_check(ci, NULL)))
		return r;
	m->ci = *ci;
	m->expression = expression;
	setup_expression(ci, expression, &x);

	/* The face shape first: it says where the hair, nose and beard go. */
	ffl_part *face = &m->part[FFL_PART_FACELINE];
	if ((r = load_shape(res, FFL_SHAPE_FACELINE, ci->face_type, face)))
		goto fail;
	const float *hair_pos = face->shape.xform;
	float center[3], beard_pos[3];
	memcpy(center, face->shape.xform + 3, sizeof(center));
	memcpy(beard_pos, face->shape.xform + 6, sizeof(beard_pos));
	memcpy(m->face_center, center, sizeof(center));
	float hp[3];
	memcpy(hp, hair_pos, sizeof(hp));
	adjust(&face->shape, 0, 1, 1, zero);

	if ((r = build_faceline(res, ci, tres, &m->faceline)))
		goto fail;
	face->mode = 1;
	face->tex = &m->faceline;

	ffl_part *p;
	if (ci->beard_type > 0 && ci->beard_type < 4) {
		p = &m->part[FFL_PART_BEARD];
		if ((r = load_shape(res, FFL_SHAPE_BEARD, ci->beard_type, p)))
			goto fail;
		adjust(&p->shape, 0, 1, 1, beard_pos);
		p->mode = 0;
		set_cols(p->color, HAIR[ci->beard_color], NULL, NULL);
	}

	float ns = ci->nose_scale * 0.175f + 0.4f;
	float npos[3] = { center[0], center[1] + (ci->nose_y - 8) * -1.5f, center[2] };
	p = &m->part[FFL_PART_NOSE];
	if ((r = load_shape(res, FFL_SHAPE_NOSE, ci->nose_type, p)))
		goto fail;
	adjust(&p->shape, 0, ns, ns, npos);
	p->mode = 0;
	set_cols(p->color, FACELINE[ci->face_color], NULL, NULL);

	p = &m->part[FFL_PART_NOSELINE];
	if ((r = load_shape(res, FFL_SHAPE_NOSELINE, ci->nose_type, p)))
		goto fail;
	adjust(&p->shape, 0, ns, ns, npos);
	if ((r = ffl_res_tex(res, FFL_TEX_NOSELINE, ci->nose_type, &m->noseline)))
		goto fail;
	p->mode = 3;
	p->tex = &m->noseline;
	set_cols(p->color, BLACK, NULL, NULL);

	int hair_cull = ci->hair_flip ? 2 : 1;
	p = &m->part[FFL_PART_FOREHEAD];
	if ((r = load_shape(res, FFL_SHAPE_FOREHEAD1, ci->hair_type, p)))
		goto fail;
	adjust(&p->shape, ci->hair_flip, 1, 1, hp);
	p->mode = 0;
	p->cull = hair_cull;
	set_cols(p->color, FACELINE[ci->face_color], NULL, NULL);

	p = &m->part[FFL_PART_HAIR];
	if ((r = load_shape(res, FFL_SHAPE_HAIR1, ci->hair_type, p)))
		goto fail;
	adjust(&p->shape, ci->hair_flip, 1, 1, hp);
	p->mode = 0;
	p->cull = hair_cull;
	set_cols(p->color, HAIR[ci->hair_color], NULL, NULL);

	p = &m->part[FFL_PART_CAP];
	if ((r = load_shape(res, FFL_SHAPE_CAP1, ci->hair_type, p)))
		goto fail;
	if (p->present) {
		adjust(&p->shape, ci->hair_flip, 1, 1, hp);
		if ((r = ffl_res_tex(res, FFL_TEX_CAP, ci->hair_type, &m->cap)))
			goto fail;
		p->tex = m->cap.rgba ? &m->cap : NULL;
	}
	p->mode = 5;
	p->cull = hair_cull;
	set_cols(p->color, FAVORITE[ci->fav_color], NULL, NULL);

	p = &m->part[FFL_PART_MASK];
	if ((r = load_shape(res, FFL_SHAPE_MASK, ci->face_type, p)))
		goto fail;
	adjust(&p->shape, 0, 1, 1, zero);
	if ((r = build_mask(res, ci, &x, tres, &m->mask)))
		goto fail;
	p->mode = 1;
	p->tex = &m->mask;

	if (ci->glass_type > 0) {
		float gs = ci->glass_scale * 0.15f + 0.4f;
		float gpos[3] = { center[0], center[1] + (ci->glass_y - 11) * -1.5f + 5, center[2] + 2 };
		p = &m->part[FFL_PART_GLASS];
		if ((r = load_shape(res, FFL_SHAPE_GLASS, 0, p)))
			goto fail;
		adjust(&p->shape, 0, gs, gs, gpos);
		if ((r = ffl_res_tex(res, FFL_TEX_GLASS, ci->glass_type, &m->glass)))
			goto fail;
		p->mode = 4;
		p->tex = &m->glass;
		p->cull = 0;
		set_cols(p->color, GLASS[ci->glass_color], NULL, NULL);
	}

	/* FFL's bounding box 0: everything but the glasses and the face. */
	int any = 0;
	static const int in_bbox[FFL_PART_COUNT] = { 1, 1, 1, 1, 1, 1, 0, 1, 0 };
	for (int i = 0; i < FFL_PART_COUNT; i++)
		if (in_bbox[i] && m->part[i].present)
			bbox_add(m->bbox, &m->part[i].shape, &any);
	if (!any) {
		r = FFL_E_FORMAT;
		goto fail;
	}
	return FFL_OK;
fail:
	ffl_model_free(m);
	return r;
}

void ffl_model_free(ffl_model *m) {
	if (!m)
		return;
	for (int i = 0; i < FFL_PART_COUNT; i++)
		ffl_shape_free(&m->part[i].shape);
	ffl_tex_free(&m->faceline);
	ffl_tex_free(&m->mask);
	ffl_tex_free(&m->cap);
	ffl_tex_free(&m->noseline);
	ffl_tex_free(&m->glass);
	memset(m, 0, sizeof(*m));
}
