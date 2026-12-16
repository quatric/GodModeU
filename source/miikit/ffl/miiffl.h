/*
 * miiffl.h - Miis drawn as the Wii U and 3DS draw them (FFL), in plain C,
 * for the Wii, the Wii U and the PC. sdk/mii, experimental: MIIFFL_VERSION.
 *
 *   ffl_res_open_file(&res, path)    the Wii U's face library resource,
 *                                    FFLResHigh.dat or FFLResMiddle.dat,
 *                                    which the user copies from their own
 *                                    Wii U (never ship it)
 *   ffl_charinfo_from_rfl(raw, &ci)  a Wii Mii (74 bytes, mii_pack's), as
 *                                    FFL reads one
 *   ffl_charinfo_from_ver3(...)      a Wii U or 3DS Mii (FFL_ODB.dat
 *                                    record, .ffsd, .3dsmii, QR data)
 *   ffl_model_build(res, &ci, ...)   one Mii: its shapes placed as FFL
 *                                    places them, its face texture and its
 *                                    skin texture composited as FFL does
 *   ffl_render(&model, ...)          draws it on the CPU into RGBA pixels
 *                                    with alpha (no GPU needed)
 *
 * Status (docs/ffl.md has the details): written from the FFL decompilation,
 * checked by its own tests, then compared with Mii Maker using a real
 * FFLResHigh.dat (December 2026). Hats aren't drawn yet, and winks and
 * glasses on a turned head are still unchecked.
 *
 * Building: C99, with zlib (-lz). No libogc or wut: it reads bytes and
 * writes pixels, so the same files build for the Wii, the Wii U and a PC.
 *
 * License: CC0 1.0, like the rest of MiiKit. All of it was written here:
 * the GX2 detiling is AMD addrlib's method (ninTexUtils' port was read as
 * a reference, none of its code copied), the resource layout was learned
 * from AboodXD's FFLResource.py, and the numbers and steps of FFL itself
 * come from reading the FFL decompilation (aboood40091/ffl). No code from
 * any of them is copied here.
 */
#ifndef MIIFFL_H
#define MIIFFL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MIIFFL_VERSION "0.1.0-experimental"

enum {
	FFL_OK = 0,
	FFL_E_IO = -1,       /* the read callback failed, or a file is missing */
	FFL_E_FORMAT = -2,   /* not an FFL resource as the Wii U makes it */
	FFL_E_MEM = -3,      /* out of memory */
	FFL_E_ARG = -4,      /* a NULL, a size out of range */
	FFL_E_ZLIB = -5,     /* a part didn't inflate to its stated size */
	FFL_E_RANGE = -6     /* a Mii field outside what FFL accepts */
};
const char *ffl_strerror(int result);

/* ---- A Mii, as FFL takes it ------------------------------------------------ */

/* FFL's character info: every field that changes how a Mii looks. The
 * names follow mii.h; the ranges are FFL's (Wii Miis use the start of
 * each range). */
typedef struct {
	uint8_t sex;            /* 0 male, 1 female */
	uint8_t fav_color;      /* 0-11 */
	uint8_t height, build;  /* 0-127 */

	uint8_t face_type;      /* 0-11 */
	uint8_t face_color;     /* 0-5 */
	uint8_t face_line;      /* 0-11: wrinkles */
	uint8_t face_makeup;    /* 0-11 */

	uint8_t hair_type;      /* 0-131 */
	uint8_t hair_color;     /* 0-7 */
	uint8_t hair_flip;      /* 0-1 */

	uint8_t eye_type;       /* 0-59 */
	uint8_t eye_color;      /* 0-5 */
	uint8_t eye_scale;      /* 0-7 */
	uint8_t eye_scale_y;    /* 0-6 (Wii Miis: 3) */
	uint8_t eye_rotate;     /* 0-7 */
	uint8_t eye_x;          /* 0-12 */
	uint8_t eye_y;          /* 0-18 */

	uint8_t brow_type;      /* 0-23 */
	uint8_t brow_color;     /* 0-7 */
	uint8_t brow_scale;     /* 0-8 */
	uint8_t brow_scale_y;   /* 0-6 (Wii Miis: 3) */
	uint8_t brow_rotate;    /* 0-11 */
	uint8_t brow_x;         /* 0-12 */
	uint8_t brow_y;         /* 3-18 */

	uint8_t nose_type;      /* 0-17 */
	uint8_t nose_scale;     /* 0-8 */
	uint8_t nose_y;         /* 0-18 */

	uint8_t mouth_type;     /* 0-35 */
	uint8_t mouth_color;    /* 0-4 */
	uint8_t mouth_scale;    /* 0-8 */
	uint8_t mouth_scale_y;  /* 0-6 (Wii Miis: 3) */
	uint8_t mouth_y;        /* 0-18 */

	uint8_t mustache_type;  /* 0-5 */
	uint8_t beard_type;     /* 0-5: 1-3 are shapes, 4-5 drawn on the skin */
	uint8_t beard_color;    /* 0-7 */
	uint8_t mustache_scale; /* 0-8 */
	uint8_t mustache_y;     /* 0-16 */

	uint8_t glass_type;     /* 0-8 */
	uint8_t glass_color;    /* 0-5 */
	uint8_t glass_scale;    /* 0-7 */
	uint8_t glass_y;        /* 0-20 */

	uint8_t mole_type;      /* 0-1 */
	uint8_t mole_scale;     /* 0-8 */
	uint8_t mole_x;         /* 0-16 */
	uint8_t mole_y;         /* 0-30 */
} ffl_charinfo;

/* 0, or FFL_E_RANGE with *field set to the first field out of range. */
int ffl_charinfo_check(const ffl_charinfo *ci, const char **field);

/* A Wii Mii (RFLCharData, 74 bytes, as mii.h's mii_pack makes it), the way
 * FFL converts one: the same part numbers, the Wii's face feature split
 * into wrinkles and makeup, and the newer vertical scales at 3. */
int ffl_charinfo_from_rfl(const uint8_t raw[74], ffl_charinfo *ci);

/* A Wii U or 3DS Mii: at least 0x5C bytes of Ver3StoreData. little_endian
 * is 1 for .ffsd, .3dsmii and QR data, 0 for a record straight from the Wii
 * U's FFL_ODB.dat (FFL keeps it big-endian). */
#define FFL_VER3_SIZE 0x5C
int ffl_charinfo_from_ver3(const uint8_t *rec, size_t size, int little_endian, ffl_charinfo *ci);

/* ---- The resource ---------------------------------------------------------- */

typedef struct ffl_res ffl_res;

/* Read `size` bytes at `offset` into `buf`; return 0, or nonzero on error.
 * Parts are read on demand, so the 20-odd MB file never has to be in memory. */
typedef int (*ffl_read_fn)(void *user, uint32_t offset, void *buf, uint32_t size);

int ffl_res_open(ffl_res **out, ffl_read_fn read, void *user);
int ffl_res_open_mem(ffl_res **out, const void *data, size_t size);   /* borrowed */
int ffl_res_open_file(ffl_res **out, const char *path);               /* stdio */
void ffl_res_close(ffl_res *res);

/* Texture parts, in the resource's order. */
enum {
	FFL_TEX_BEARD, FFL_TEX_CAP, FFL_TEX_EYE, FFL_TEX_EYEBROW, FFL_TEX_FACELINE,
	FFL_TEX_MAKEUP, FFL_TEX_GLASS, FFL_TEX_MOLE, FFL_TEX_MOUTH, FFL_TEX_MUSTACHE,
	FFL_TEX_NOSELINE, FFL_TEX_COUNT
};
/* Shape parts, in the resource's order. */
enum {
	FFL_SHAPE_BEARD, FFL_SHAPE_CAP1, FFL_SHAPE_CAP2, FFL_SHAPE_FACELINE,
	FFL_SHAPE_GLASS, FFL_SHAPE_MASK, FFL_SHAPE_NOSELINE, FFL_SHAPE_NOSE,
	FFL_SHAPE_HAIR1, FFL_SHAPE_HAIR2, FFL_SHAPE_FOREHEAD1, FFL_SHAPE_FOREHEAD2,
	FFL_SHAPE_COUNT
};
int ffl_res_tex_count(int type);
int ffl_res_shape_count(int type);

/* A texture, detiled to plain rows, top row first, 4 bytes a pixel. R8
 * parts come out as (r, 0, 0, 255) and RG8 as (r, g, 0, 255), as the GPU
 * reads them. width or height 0: an empty part. */
typedef struct {
	int width, height;
	int format;         /* 0 R8, 1 RG8, 2 RGBA8, as stored */
	uint8_t *rgba;
} ffl_tex;
int ffl_res_tex(ffl_res *res, int type, int index, ffl_tex *out);
void ffl_tex_free(ffl_tex *tex);

/* A shape: triangles, with its vertices as stored (FFL's model space). */
typedef struct {
	int nvert, nidx;
	float *pos;         /* 3 a vertex */
	float *nrm;         /* 3 a vertex, unit length */
	float *uv;          /* 2 a vertex, or NULL */
	float *tan;         /* 3 a vertex, or NULL: the hair's direction, for
	                       its sheen */
	uint8_t *color;     /* 4 a vertex, or NULL (a single stored color is
	                       spread to every vertex) */
	uint16_t *idx;
	float bbox[6];      /* min xyz, max xyz */
	float xform[18];    /* hair 1: six points; faceline: hair, face
	                       center, beard positions (9 floats) */
} ffl_shape;
int ffl_res_shape(ffl_res *res, int type, int index, ffl_shape *out);
void ffl_shape_free(ffl_shape *shape);

/* ---- A model --------------------------------------------------------------- */

/* Expressions, numbered as FFL numbers them. */
enum {
	FFL_EXPR_NORMAL, FFL_EXPR_SMILE, FFL_EXPR_ANGER, FFL_EXPR_SORROW,
	FFL_EXPR_SURPRISE, FFL_EXPR_BLINK, FFL_EXPR_OPEN_MOUTH,
	FFL_EXPR_SMILE_OPEN_MOUTH, FFL_EXPR_ANGER_OPEN_MOUTH,
	FFL_EXPR_SORROW_OPEN_MOUTH, FFL_EXPR_SURPRISE_OPEN_MOUTH,
	FFL_EXPR_BLINK_OPEN_MOUTH, FFL_EXPR_WINK_LEFT, FFL_EXPR_WINK_RIGHT,
	FFL_EXPR_WINK_LEFT_OPEN_MOUTH, FFL_EXPR_WINK_RIGHT_OPEN_MOUTH,
	FFL_EXPR_LIKE_WINK_LEFT, FFL_EXPR_LIKE_WINK_RIGHT, FFL_EXPR_FRUSTRATED,
	FFL_EXPR_COUNT
};

/* The model's drawable parts, in FFL's order: opaque first, then the
 * see-through ones. */
enum {
	FFL_PART_FACELINE, FFL_PART_BEARD, FFL_PART_NOSE, FFL_PART_FOREHEAD,
	FFL_PART_HAIR, FFL_PART_CAP, FFL_PART_MASK, FFL_PART_NOSELINE,
	FFL_PART_GLASS, FFL_PART_COUNT
};

typedef struct {
	ffl_shape shape;    /* placed: scaled, flipped and moved as FFL does */
	int present;
	int mode;           /* FFL's modulate mode, 0-5 */
	float color[3][3];  /* its colors (R, G, B slots), 0-1 */
	const ffl_tex *tex; /* points into the model, or NULL */
	int cull;           /* 0 none, 1 back, 2 front */
} ffl_part;

typedef struct {
	ffl_charinfo ci;
	int expression;
	ffl_part part[FFL_PART_COUNT];
	ffl_tex faceline;   /* the skin: res/2 x res, composited */
	ffl_tex mask;       /* the face: res x res, composited, with alpha */
	ffl_tex cap, noseline, glass;
	float bbox[6];      /* the head with its hair, as FFL's bounding box 0 */
	float face_center[3];
} ffl_model;

/* tex_res: the face texture's size, 64-1024, a power of two (FFL uses
 * 256 or 512). Hair is FFL's model type 0 (the normal hair). */
int ffl_model_build(ffl_res *res, const ffl_charinfo *ci, int expression, int tex_res, ffl_model *out);
void ffl_model_free(ffl_model *model);

/* ---- Drawing on the CPU ---------------------------------------------------- */

typedef struct {
	float yaw, pitch;   /* degrees, turning the head (0, 0: facing you) */
	float fovy;         /* degrees; 0 for 15 */
	float zoom;         /* 1: the head and hair fill the picture; 0 is 1 */
	int bust;           /* 1: frame the face (forehead to chin), not the hair */
	int fast;           /* 1: one sample a pixel instead of 2x2, for a quick
	                       draft with rougher edges */
} ffl_view;

/* Draws into rgba (w x h x 4, top row first, straight alpha; pixels the Mii
 * doesn't cover are left as they are, so clear it first). Supersampled
 * 2x2 unless view->fast. Needs about w*h*80 bytes of scratch, or w*h*20
 * with view->fast. */
int ffl_render(const ffl_model *model, const ffl_view *view, int w, int h, uint8_t *rgba);

#ifdef __cplusplus
}
#endif

#endif
