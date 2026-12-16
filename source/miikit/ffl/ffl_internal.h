/*
 * ffl_internal.h - shared between the ffl/ files; not part of the API.
 * CC0 1.0; see miiffl.h.
 */
#ifndef FFL_INTERNAL_H
#define FFL_INTERNAL_H

#include <stdint.h>
#include "miiffl.h"

uint32_t ffl_be32(const uint8_t *p);
uint16_t ffl_be16(const uint8_t *p);
float ffl_bef(const uint8_t *p);

/* A GX2 surface's level 0, as FFL's textures are laid out. */
typedef struct {
	int tile_mode;      /* 4: 2D thin1, 2: 1D thin1 */
	int bpp;            /* 8, 16 or 32 */
	unsigned pitch, height;
	uint32_t size;      /* bytes level 0 takes */
} ffl_gx2_surface;
void ffl_gx2_layout(int width, int height, int bpp, ffl_gx2_surface *s);
uint32_t ffl_gx2_addr(const ffl_gx2_surface *s, unsigned x, unsigned y);

/* Sampling and FFL's modulate modes (ffl_soft.c). */
enum { FFL_WRAP_CLAMP, FFL_WRAP_MIRROR };
void ffl_sample(const ffl_tex *t, float u, float v, int wrap, float out[4]);
void ffl_modulate(int mode, const float col[3][3], const float texel[4], float out[4]);

/* A float RGBA canvas for compositing the face and skin textures. */
typedef struct {
	int w, h;
	float *px;          /* 4 a pixel, top row first */
} ffl_canvas;

/* Draws tex over the canvas through an affine map: pixel = m * (lx, ly, 1),
 * the quad covering lx in [x0, x0 + 1), ly in [-0.5, 0.5). u = ua * lx + ub,
 * v = ly + 0.5. blend is one of the FFL_BLEND_ below. */
enum { FFL_BLEND_OVER, FFL_BLEND_MASK_RGB, FFL_BLEND_MASK_ALPHA };
void ffl_canvas_quad(ffl_canvas *c, const float m[6], float x0, float ua, float ub,
	const ffl_tex *tex, int mode, const float col[3][3], int blend);
/* The same, the texture stretched over the whole canvas. */
void ffl_canvas_full(ffl_canvas *c, const ffl_tex *tex, int mode, const float col[3][3], int blend);

/* A scene for the CPU renderer (ffl_soft.c): the model's head, placed by
 * `head` (NULL: as built), with solid meshes around it, such as a body. */
typedef struct {
	int nvert, ntri;
	const float *pos, *nrm;     /* 3 a vertex */
	const uint16_t *tri;        /* 3 a triangle */
	float color[3];
	int pants;                  /* the trousers' material, else the body's */
} ffl_mesh;

typedef struct {
	float target[3];            /* what the camera looks at */
	float dist;                 /* the camera's distance from it, along +Z */
	float fovy;                 /* radians */
	float rot[9];               /* turns the scene about the target */
	float radius;               /* how far the scene reaches from the target */
} ffl_camera;

int ffl_draw_scene(const ffl_model *model, const float head[3][4], const ffl_mesh *mesh, int nmesh,
	const ffl_camera *cam, int fast, int w, int h, uint8_t *rgba);
void ffl_favorite_color(int index, float out[3]);

#endif
