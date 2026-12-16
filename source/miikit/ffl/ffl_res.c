/*
 * ffl_res.c - reading FFLResHigh.dat / FFLResMiddle.dat: the parts table,
 * unpacking a part, GX2 detiling for textures, decoding shapes.
 * CC0 1.0; see miiffl.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <zlib.h>
#include "miiffl.h"
#include "ffl_internal.h"

/* ---- Layout ------------------------------------------------------------------
 * Header (0x4A00 bytes, big-endian):
 *   0x00 'FFRA', u32 version 0x00070000, u32 uncompressBufferSize, u32 pad,
 *        u32 isExpand
 *   0x14 texture header: u32 partsMaxSize[11], then a PartsInfo per part
 *   0x1410 shape header: u32 partsMaxSize[12], then a PartsInfo per part
 *   48 bytes of padding
 * PartsInfo (16 bytes): u32 dataPos (from the file's start), u32 dataSize,
 * u32 compressedSize, u8 compressLevel, windowBits, memoryLevel, strategy
 * (5: stored as is). */

#define HEADER_SIZE   0x4A00
#define TEX_HEADER    0x14
#define SHAPE_HEADER  0x1410
#define INFO_SIZE     16

static const int tex_counts[FFL_TEX_COUNT] = { 3, 132, 62, 24, 12, 12, 9, 2, 37, 6, 18 };
static const int shape_counts[FFL_SHAPE_COUNT] = { 4, 132, 132, 12, 1, 12, 18, 18, 132, 132, 132, 132 };

int ffl_res_tex_count(int type) {
	return type >= 0 && type < FFL_TEX_COUNT ? tex_counts[type] : 0;
}

int ffl_res_shape_count(int type) {
	return type >= 0 && type < FFL_SHAPE_COUNT ? shape_counts[type] : 0;
}

typedef struct {
	uint32_t pos, size, csize;
	uint8_t level, window, memlevel, strategy;
} parts_info;

struct ffl_res {
	ffl_read_fn read;
	void *user;
	FILE *file;                     /* ffl_res_open_file's */
	const uint8_t *mem;             /* ffl_res_open_mem's */
	size_t mem_size;
	parts_info tex[FFL_TEX_COUNT][132];
	parts_info shape[FFL_SHAPE_COUNT][132];
};

uint32_t ffl_be32(const uint8_t *p) {
	return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
}

uint16_t ffl_be16(const uint8_t *p) {
	return (uint16_t) (p[0] << 8 | p[1]);
}

float ffl_bef(const uint8_t *p) {
	uint32_t u = ffl_be32(p);
	float f;
	memcpy(&f, &u, 4);
	return f;
}

static void read_info(const uint8_t *p, parts_info *pi) {
	pi->pos = ffl_be32(p);
	pi->size = ffl_be32(p + 4);
	pi->csize = ffl_be32(p + 8);
	pi->level = p[12];
	pi->window = p[13];
	pi->memlevel = p[14];
	pi->strategy = p[15];
}

int ffl_res_open(ffl_res **out, ffl_read_fn read, void *user) {
	uint8_t *h;
	ffl_res *res;

	if (!out || !read)
		return FFL_E_ARG;
	*out = NULL;
	h = malloc(HEADER_SIZE);
	if (!h)
		return FFL_E_MEM;
	if (read(user, 0, h, HEADER_SIZE)) {
		free(h);
		return FFL_E_IO;
	}
	if (memcmp(h, "FFRA", 4) || ffl_be32(h + 4) != 0x00070000) {
		free(h);
		return FFL_E_FORMAT;
	}
	res = calloc(1, sizeof(*res));
	if (!res) {
		free(h);
		return FFL_E_MEM;
	}
	res->read = read;
	res->user = user;

	const uint8_t *p = h + TEX_HEADER + 4 * FFL_TEX_COUNT;
	for (int t = 0; t < FFL_TEX_COUNT; t++)
		for (int i = 0; i < tex_counts[t]; i++, p += INFO_SIZE)
			read_info(p, &res->tex[t][i]);
	if (p != h + SHAPE_HEADER) {
		free(h);
		free(res);
		return FFL_E_FORMAT;   /* the tables don't add up: never true */
	}
	p = h + SHAPE_HEADER + 4 * FFL_SHAPE_COUNT;
	for (int t = 0; t < FFL_SHAPE_COUNT; t++)
		for (int i = 0; i < shape_counts[t]; i++, p += INFO_SIZE)
			read_info(p, &res->shape[t][i]);
	free(h);
	*out = res;
	return FFL_OK;
}

static int mem_read(void *user, uint32_t offset, void *buf, uint32_t size) {
	ffl_res *res = user;
	if ((size_t) offset > res->mem_size || res->mem_size - offset < size)
		return -1;
	memcpy(buf, res->mem + offset, size);
	return 0;
}

static int file_read(void *user, uint32_t offset, void *buf, uint32_t size) {
	ffl_res *res = user;
	if (fseek(res->file, (long) offset, SEEK_SET))
		return -1;
	return fread(buf, 1, size, res->file) == size ? 0 : -1;
}

/* Both openers need the read callback's user to be the ffl_res itself,
 * which doesn't exist until ffl_res_open makes it: open through a stand-in
 * that holds the source, then point the callback at the real one. */
int ffl_res_open_mem(ffl_res **out, const void *data, size_t size) {
	ffl_res tmp = { 0 };
	int r;

	if (!out || !data)
		return FFL_E_ARG;
	tmp.mem = data;
	tmp.mem_size = size;
	r = ffl_res_open(out, mem_read, &tmp);
	if (r)
		return r;
	(*out)->mem = data;
	(*out)->mem_size = size;
	(*out)->user = *out;
	return FFL_OK;
}

int ffl_res_open_file(ffl_res **out, const char *path) {
	ffl_res tmp = { 0 };
	int r;

	if (!out || !path)
		return FFL_E_ARG;
	tmp.file = fopen(path, "rb");
	if (!tmp.file)
		return FFL_E_IO;
	r = ffl_res_open(out, file_read, &tmp);
	if (r) {
		fclose(tmp.file);
		return r;
	}
	(*out)->file = tmp.file;
	(*out)->user = *out;
	return FFL_OK;
}

void ffl_res_close(ffl_res *res) {
	if (!res)
		return;
	if (res->file)
		fclose(res->file);
	free(res);
}

/* ---- One part, unpacked -------------------------------------------------------
 * Returns the part's bytes (malloc'd, *size long), or NULL with *err set.
 * An empty part (dataSize 0) is FFL_OK with NULL. */
static uint8_t *load_part(ffl_res *res, const parts_info *pi, uint32_t *size, int *err) {
	uint8_t *out, *in;
	z_stream z;

	*size = 0;
	*err = FFL_OK;
	if (pi->size == 0)
		return NULL;
	if (pi->size > (64u << 20)) {
		*err = FFL_E_FORMAT;
		return NULL;
	}
	out = malloc(pi->size);
	if (!out) {
		*err = FFL_E_MEM;
		return NULL;
	}
	if (pi->strategy == 5) {
		if (res->read(res->user, pi->pos, out, pi->size)) {
			free(out);
			*err = FFL_E_IO;
			return NULL;
		}
		*size = pi->size;
		return out;
	}
	if (pi->csize == 0 || pi->csize > (64u << 20)) {
		free(out);
		*err = FFL_E_FORMAT;
		return NULL;
	}
	in = malloc(pi->csize);
	if (!in) {
		free(out);
		*err = FFL_E_MEM;
		return NULL;
	}
	if (res->read(res->user, pi->pos, in, pi->csize)) {
		free(in);
		free(out);
		*err = FFL_E_IO;
		return NULL;
	}
	/* FFL packs with zlib's deflateInit2 and the part's window bits: a zlib
	 * header for most parts, gzip for some. 15 + 32 reads either. */
	memset(&z, 0, sizeof(z));
	z.next_in = in;
	z.avail_in = pi->csize;
	z.next_out = out;
	z.avail_out = pi->size;
	int r = inflateInit2(&z, 15 + 32);
	if (r == Z_OK) {
		r = inflate(&z, Z_FINISH);
		inflateEnd(&z);
	}
	free(in);
	if (r != Z_STREAM_END || z.total_out != pi->size) {
		free(out);
		*err = FFL_E_ZLIB;
		return NULL;
	}
	*size = pi->size;
	return out;
}

/* ---- GX2 detiling --------------------------------------------------------------
 * FFL's textures are GX2 surfaces in the default tile mode, 2D thin1 (4),
 * or 1D thin1 (2) when the surface is smaller than a macro tile both ways.
 * Level 0 only, slice 0, swizzle 0, one sample: the parts FFL draws. The
 * steps are AMD addrlib's for the R600 family, as ninTexUtils ports them. */

static unsigned pixel_index(unsigned x, unsigned y, int bpp) {
	unsigned b[6];
	b[0] = x & 1;
	b[1] = x >> 1 & 1;
	if (bpp == 8) {
		b[2] = x >> 2 & 1;
		b[3] = y >> 1 & 1;
		b[4] = y & 1;
	} else if (bpp == 16) {
		b[2] = x >> 2 & 1;
		b[3] = y & 1;
		b[4] = y >> 1 & 1;
	} else {
		b[2] = y & 1;
		b[3] = x >> 2 & 1;
		b[4] = y >> 1 & 1;
	}
	b[5] = y >> 2 & 1;
	return b[0] | b[1] << 1 | b[2] << 2 | b[3] << 3 | b[4] << 4 | b[5] << 5;
}

void ffl_gx2_layout(int width, int height, int bpp, ffl_gx2_surface *s) {
	unsigned pa = 32 * (256 / bpp / 8);
	unsigned ha = 16;
	if (pa < 32)
		pa = 32;
	s->tile_mode = 4;
	if ((unsigned) width < pa && (unsigned) height < ha) {
		s->tile_mode = 2;
		pa = 256 / bpp;
		if (pa < 8)
			pa = 8;
		ha = 8;
	}
	s->bpp = bpp;
	s->pitch = (width + pa - 1) / pa * pa;
	s->height = (height + ha - 1) / ha * ha;
	s->size = (uint32_t) s->pitch * s->height * bpp / 8;
}

uint32_t ffl_gx2_addr(const ffl_gx2_surface *s, unsigned x, unsigned y) {
	int bpp = s->bpp;
	unsigned pix = pixel_index(x, y, bpp);

	if (s->tile_mode == 2) {
		uint32_t micro_bytes = 64 * bpp / 8;
		return micro_bytes * ((x >> 3) + (y >> 3) * (s->pitch >> 3)) + (bpp * pix >> 3);
	}
	uint32_t elem = (bpp * pix + 7) / 8;
	unsigned pipe = ((y >> 3) ^ (x >> 3)) & 1;
	unsigned bank = (((y >> 5) ^ (x >> 3)) & 1) | ((((y >> 4) ^ (x >> 4)) & 1) << 1);
	uint32_t macro_bytes = (uint32_t) bpp * 16 * 32 / 8;
	uint32_t macro_off = ((x / 32) + (s->pitch / 32) * (y / 16)) * macro_bytes;
	uint32_t total = elem + (macro_off >> 3);
	return bank << 9 | pipe << 8 | (total & 255) | (total & ~255u) << 3;
}

/* ---- Textures ---------------------------------------------------------------
 * A texture part is its GX2 image data, then a 12-byte footer: u32
 * mipOffset, u16 width, u16 height, u8 numMips, u8 format, 2 bytes pad. */

int ffl_res_tex(ffl_res *res, int type, int index, ffl_tex *out) {
	uint32_t size;
	int err, bpp, bytes;
	uint8_t *d;

	if (!res || !out || type < 0 || type >= FFL_TEX_COUNT || index < 0 || index >= tex_counts[type])
		return FFL_E_ARG;
	memset(out, 0, sizeof(*out));
	d = load_part(res, &res->tex[type][index], &size, &err);
	if (!d)
		return err;
	if (size < 12) {
		free(d);
		return FFL_E_FORMAT;
	}
	const uint8_t *f = d + size - 12;
	int w = ffl_be16(f + 4), h = ffl_be16(f + 6), fmt = f[9];
	if (w == 0 || h == 0 || w > 2048 || h > 2048 || fmt > 2) {
		free(d);
		return FFL_E_FORMAT;
	}
	bytes = fmt == 0 ? 1 : fmt == 1 ? 2 : 4;
	bpp = bytes * 8;
	ffl_gx2_surface s;
	ffl_gx2_layout(w, h, bpp, &s);
	if (s.size > size - 12) {
		free(d);
		return FFL_E_FORMAT;
	}
	out->rgba = malloc((size_t) w * h * 4);
	if (!out->rgba) {
		free(d);
		return FFL_E_MEM;
	}
	out->width = w;
	out->height = h;
	out->format = fmt;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			const uint8_t *src = d + ffl_gx2_addr(&s, x, y);
			uint8_t *px = out->rgba + ((size_t) y * w + x) * 4;
			px[0] = src[0];
			px[1] = bytes > 1 ? src[1] : 0;
			px[2] = bytes > 2 ? src[2] : 0;
			px[3] = bytes > 2 ? src[3] : 255;
		}
	free(d);
	return FFL_OK;
}

void ffl_tex_free(ffl_tex *tex) {
	if (!tex)
		return;
	free(tex->rgba);
	memset(tex, 0, sizeof(*tex));
}

/* ---- Shapes -------------------------------------------------------------------
 * A shape part starts with u32 elementPos[6], u32 elementSize[6] (position,
 * normal, texcoord, tangent, color, index), a bounding box (two float3) and
 * a transform (18 floats). Positions are float3 with 4 bytes of padding;
 * normals 10-10-10-2 signed; texcoords float2; tangents 8-8-8-8 signed;
 * colors 4 bytes; indices u16, elementSize counting indices. */

static float snorm10(uint32_t v) {
	int s = (int) (v & 0x3ff);
	if (s & 0x200)
		s -= 0x400;
	float f = s / 511.0f;
	return f < -1 ? -1 : f;
}

int ffl_res_shape(ffl_res *res, int type, int index, ffl_shape *out) {
	uint32_t size, pos[6], len[6];
	int err;
	uint8_t *d;

	if (!res || !out || type < 0 || type >= FFL_SHAPE_COUNT || index < 0 || index >= shape_counts[type])
		return FFL_E_ARG;
	memset(out, 0, sizeof(*out));
	d = load_part(res, &res->shape[type][index], &size, &err);
	if (!d)
		return err;
	if (size < 0x90)
		goto bad;
	for (int i = 0; i < 6; i++) {
		pos[i] = ffl_be32(d + 4 * i);
		len[i] = ffl_be32(d + 0x18 + 4 * i);
	}
	for (int i = 0; i < 6; i++)
		out->bbox[i] = ffl_bef(d + 0x30 + 4 * i);
	for (int i = 0; i < 18; i++)
		out->xform[i] = ffl_bef(d + 0x48 + 4 * i);

	/* Bytes each element takes, checked against the part. */
	int nv = (int) (len[0] / 16);
	uint32_t need[6] = { (uint32_t) nv * 16, (uint32_t) nv * 4, (uint32_t) nv * 8, (uint32_t) nv * 4, 0, len[5] * 2 };
	need[4] = len[4] == 4 ? 4 : (uint32_t) nv * 4;
	for (int i = 0; i < 6; i++) {
		if (i != 0 && i != 5 && len[i] == 0)
			continue;
		if (pos[i] > size || size - pos[i] < need[i])
			goto bad;
	}
	if (nv == 0 || len[5] == 0 || len[1] == 0)
		goto bad;
	out->nvert = nv;
	out->nidx = (int) len[5];
	out->pos = malloc(sizeof(float) * 3 * nv);
	out->nrm = malloc(sizeof(float) * 3 * nv);
	out->idx = malloc(sizeof(uint16_t) * out->nidx);
	if (len[2])
		out->uv = malloc(sizeof(float) * 2 * nv);
	if (len[4])
		out->color = malloc(4 * nv);
	if (len[3])
		out->tan = malloc(sizeof(float) * 3 * nv);
	if (!out->pos || !out->nrm || !out->idx || (len[2] && !out->uv) || (len[3] && !out->tan) ||
	    (len[4] && !out->color)) {
		ffl_shape_free(out);
		free(d);
		return FFL_E_MEM;
	}
	for (int v = 0; v < nv; v++) {
		const uint8_t *p = d + pos[0] + 16 * v;
		out->pos[3 * v] = ffl_bef(p);
		out->pos[3 * v + 1] = ffl_bef(p + 4);
		out->pos[3 * v + 2] = ffl_bef(p + 8);

		uint32_t n = ffl_be32(d + pos[1] + 4 * v);
		float nx = snorm10(n), ny = snorm10(n >> 10), nz = snorm10(n >> 20);
		float l = sqrtf(nx * nx + ny * ny + nz * nz);
		if (l > 1e-6f) {
			nx /= l;
			ny /= l;
			nz /= l;
		} else {
			nz = 1;
		}
		out->nrm[3 * v] = nx;
		out->nrm[3 * v + 1] = ny;
		out->nrm[3 * v + 2] = nz;

		if (out->uv) {
			out->uv[2 * v] = ffl_bef(d + pos[2] + 8 * v);
			out->uv[2 * v + 1] = ffl_bef(d + pos[2] + 8 * v + 4);
		}
		if (out->tan)
			for (int k = 0; k < 3; k++) {
				float t = (int8_t) d[pos[3] + 4 * v + k] / 127.0f;
				out->tan[3 * v + k] = t < -1 ? -1 : t;
			}
		if (out->color)
			memcpy(out->color + 4 * v, d + pos[4] + (len[4] == 4 ? 0 : 4 * v), 4);
	}
	for (int i = 0; i < out->nidx; i++) {
		uint16_t ix = ffl_be16(d + pos[5] + 2 * i);
		if (ix >= nv) {
			ffl_shape_free(out);
			goto bad;
		}
		out->idx[i] = ix;
	}
	out->nidx -= out->nidx % 3;
	free(d);
	return FFL_OK;
bad:
	free(d);
	memset(out, 0, sizeof(*out));
	return FFL_E_FORMAT;
}

void ffl_shape_free(ffl_shape *shape) {
	if (!shape)
		return;
	free(shape->pos);
	free(shape->nrm);
	free(shape->uv);
	free(shape->tan);
	free(shape->color);
	free(shape->idx);
	memset(shape, 0, sizeof(*shape));
}
