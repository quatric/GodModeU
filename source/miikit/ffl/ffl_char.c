/*
 * ffl_char.c - a Mii as FFL takes it: from a Wii Mii or a Wii U / 3DS Mii.
 * CC0 1.0; see miiffl.h.
 */
#include <string.h>
#include "miiffl.h"

const char *ffl_strerror(int result) {
	switch (result) {
	case FFL_OK: return "done";
	case FFL_E_IO: return "the file couldn't be read";
	case FFL_E_FORMAT: return "not an FFL resource as the Wii U makes it";
	case FFL_E_MEM: return "out of memory";
	case FFL_E_ARG: return "bad argument";
	case FFL_E_ZLIB: return "a part of the resource didn't unpack";
	case FFL_E_RANGE: return "a part of the Mii is outside what FFL accepts";
	}
	return result >= 0 ? "done" : "unknown error";
}

/* ---- Range check ------------------------------------------------------------ */

typedef struct {
	const char *name;
	uint8_t at, lo, hi;
} range;

#define R(member, lo, hi) { #member, (uint8_t) offsetof(ffl_charinfo, member), lo, hi }

static const range ranges[] = {
	R(sex, 0, 1), R(fav_color, 0, 11), R(height, 0, 127), R(build, 0, 127),
	R(face_type, 0, 11), R(face_color, 0, 5), R(face_line, 0, 11), R(face_makeup, 0, 11),
	R(hair_type, 0, 131), R(hair_color, 0, 7), R(hair_flip, 0, 1),
	R(eye_type, 0, 59), R(eye_color, 0, 5), R(eye_scale, 0, 7), R(eye_scale_y, 0, 6),
	R(eye_rotate, 0, 7), R(eye_x, 0, 12), R(eye_y, 0, 18),
	R(brow_type, 0, 23), R(brow_color, 0, 7), R(brow_scale, 0, 8), R(brow_scale_y, 0, 6),
	R(brow_rotate, 0, 11), R(brow_x, 0, 12), R(brow_y, 3, 18),
	R(nose_type, 0, 17), R(nose_scale, 0, 8), R(nose_y, 0, 18),
	R(mouth_type, 0, 35), R(mouth_color, 0, 4), R(mouth_scale, 0, 8), R(mouth_scale_y, 0, 6),
	R(mouth_y, 0, 18),
	R(mustache_type, 0, 5), R(beard_type, 0, 5), R(beard_color, 0, 7), R(mustache_scale, 0, 8),
	R(mustache_y, 0, 16),
	R(glass_type, 0, 8), R(glass_color, 0, 5), R(glass_scale, 0, 7), R(glass_y, 0, 20),
	R(mole_type, 0, 1), R(mole_scale, 0, 8), R(mole_x, 0, 16), R(mole_y, 0, 30),
};

int ffl_charinfo_check(const ffl_charinfo *ci, const char **field) {
	if (!ci)
		return FFL_E_ARG;
	for (size_t i = 0; i < sizeof(ranges) / sizeof(ranges[0]); i++) {
		uint8_t v = ((const uint8_t *) ci)[ranges[i].at];
		if (v < ranges[i].lo || v > ranges[i].hi) {
			if (field)
				*field = ranges[i].name;
			return FFL_E_RANGE;
		}
	}
	return FFL_OK;
}

/* ---- A Wii Mii --------------------------------------------------------------
 * RFLCharData: big-endian u16 words, fields from the top bit down (the same
 * layout mii.c reads). */

static unsigned bits(const uint8_t *raw, int word, int shift, int n) {
	unsigned w = (unsigned) raw[word] << 8 | raw[word + 1];
	return w >> shift & ((1u << n) - 1);
}

/* The Wii's one face feature, as FFL splits it: {wrinkles, makeup}. */
static const uint8_t rfl_feature[12][2] = {
	{ 0, 0 }, { 0, 1 }, { 0, 6 }, { 0, 9 }, { 5, 0 }, { 2, 0 },
	{ 3, 0 }, { 7, 0 }, { 8, 0 }, { 0, 10 }, { 9, 0 }, { 11, 0 },
};

int ffl_charinfo_from_rfl(const uint8_t raw[74], ffl_charinfo *ci) {
	if (!raw || !ci)
		return FFL_E_ARG;
	memset(ci, 0, sizeof(*ci));
	ci->sex = bits(raw, 0x00, 14, 1);
	ci->fav_color = bits(raw, 0x00, 1, 4);
	ci->height = raw[0x16] > 127 ? 127 : raw[0x16];
	ci->build = raw[0x17] > 127 ? 127 : raw[0x17];

	ci->face_type = bits(raw, 0x20, 13, 3);
	ci->face_color = bits(raw, 0x20, 10, 3);
	unsigned feat = bits(raw, 0x20, 6, 4);
	if (feat > 11)
		return FFL_E_RANGE;
	ci->face_line = rfl_feature[feat][0];
	ci->face_makeup = rfl_feature[feat][1];

	ci->hair_type = bits(raw, 0x22, 9, 7);
	ci->hair_color = bits(raw, 0x22, 6, 3);
	ci->hair_flip = bits(raw, 0x22, 5, 1);

	ci->brow_type = bits(raw, 0x24, 11, 5);
	ci->brow_rotate = bits(raw, 0x24, 6, 5);
	ci->brow_color = bits(raw, 0x26, 13, 3);
	ci->brow_scale = bits(raw, 0x26, 9, 4);
	ci->brow_scale_y = 3;
	ci->brow_y = bits(raw, 0x26, 4, 5);
	ci->brow_x = bits(raw, 0x26, 0, 4);

	ci->eye_type = bits(raw, 0x28, 10, 6);
	ci->eye_rotate = bits(raw, 0x28, 5, 5);
	ci->eye_y = bits(raw, 0x28, 0, 5);
	ci->eye_color = bits(raw, 0x2A, 13, 3);
	ci->eye_scale = bits(raw, 0x2A, 9, 4);
	ci->eye_scale_y = 3;
	ci->eye_x = bits(raw, 0x2A, 5, 4);

	ci->nose_type = bits(raw, 0x2C, 12, 4);
	ci->nose_scale = bits(raw, 0x2C, 8, 4);
	ci->nose_y = bits(raw, 0x2C, 3, 5);

	ci->mouth_type = bits(raw, 0x2E, 11, 5);
	ci->mouth_color = bits(raw, 0x2E, 9, 2);
	ci->mouth_scale = bits(raw, 0x2E, 5, 4);
	ci->mouth_scale_y = 3;
	ci->mouth_y = bits(raw, 0x2E, 0, 5);

	ci->glass_type = bits(raw, 0x30, 12, 4);
	ci->glass_color = bits(raw, 0x30, 9, 3);
	ci->glass_scale = bits(raw, 0x30, 5, 4);
	ci->glass_y = bits(raw, 0x30, 0, 5);

	ci->mustache_type = bits(raw, 0x32, 14, 2);
	ci->beard_type = bits(raw, 0x32, 12, 2);
	ci->beard_color = bits(raw, 0x32, 9, 3);
	ci->mustache_scale = bits(raw, 0x32, 5, 4);
	ci->mustache_y = bits(raw, 0x32, 0, 5);

	ci->mole_type = bits(raw, 0x34, 15, 1);
	ci->mole_scale = bits(raw, 0x34, 11, 4);
	ci->mole_y = bits(raw, 0x34, 6, 5);
	ci->mole_x = bits(raw, 0x34, 1, 5);
	return ffl_charinfo_check(ci, NULL);
}

/* ---- A Wii U or 3DS Mii -------------------------------------------------------
 * Ver3StoreData, little-endian as .ffsd and the 3DS keep it. FFL's own
 * database keeps the same record big-endian: the CreateID's first word and
 * the u16 words from 0x18 to 0x2D and 0x30 to 0x47 swapped. */

static unsigned le16(const uint8_t *p) { return p[0] | (unsigned) p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | (uint32_t) le16(p + 2) << 16; }
static unsigned fld(uint32_t w, int shift, int n) { return w >> shift & ((1u << n) - 1); }

int ffl_charinfo_from_ver3(const uint8_t *rec, size_t size, int little_endian, ffl_charinfo *ci) {
	uint8_t r[FFL_VER3_SIZE];

	if (!rec || !ci || size < FFL_VER3_SIZE)
		return FFL_E_ARG;
	memcpy(r, rec, FFL_VER3_SIZE);
	if (!little_endian) {
		static const struct { int at, words; } runs[] = { { 0x18, 11 }, { 0x30, 12 } };
		for (int k = 0; k < 2; k++)
			for (int i = 0; i < runs[k].words; i++) {
				uint8_t *p = r + runs[k].at + 2 * i, t = p[0];
				p[0] = p[1];
				p[1] = t;
			}
	}
	memset(ci, 0, sizeof(*ci));
	unsigned w = le16(r + 0x18);
	ci->sex = fld(w, 0, 1);
	ci->fav_color = fld(w, 10, 4);
	ci->height = r[0x2E] > 127 ? 127 : r[0x2E];
	ci->build = r[0x2F] > 127 ? 127 : r[0x2F];

	ci->face_type = fld(r[0x30], 1, 4);
	ci->face_color = fld(r[0x30], 5, 3);
	ci->face_line = fld(r[0x31], 0, 4);
	ci->face_makeup = fld(r[0x31], 4, 4);

	ci->hair_type = r[0x32];
	ci->hair_color = fld(r[0x33], 0, 3);
	ci->hair_flip = fld(r[0x33], 3, 1);

	uint32_t e = le32(r + 0x34);
	ci->eye_type = fld(e, 0, 6);
	ci->eye_color = fld(e, 6, 3);
	ci->eye_scale = fld(e, 9, 4);
	ci->eye_scale_y = fld(e, 13, 3);
	ci->eye_rotate = fld(e, 16, 5);
	ci->eye_x = fld(e, 21, 4);
	ci->eye_y = fld(e, 25, 5);

	uint32_t b = le32(r + 0x38);
	ci->brow_type = fld(b, 0, 5);
	ci->brow_color = fld(b, 5, 3);
	ci->brow_scale = fld(b, 8, 4);
	ci->brow_scale_y = fld(b, 12, 3);
	ci->brow_rotate = fld(b, 16, 5);
	ci->brow_x = fld(b, 21, 4);
	ci->brow_y = fld(b, 25, 5);

	w = le16(r + 0x3C);
	ci->nose_type = fld(w, 0, 5);
	ci->nose_scale = fld(w, 5, 4);
	ci->nose_y = fld(w, 9, 5);

	w = le16(r + 0x3E);
	ci->mouth_type = fld(w, 0, 6);
	ci->mouth_color = fld(w, 6, 3);
	ci->mouth_scale = fld(w, 9, 4);
	ci->mouth_scale_y = fld(w, 13, 3);
	w = le16(r + 0x40);
	ci->mouth_y = fld(w, 0, 5);
	ci->mustache_type = fld(w, 5, 3);

	w = le16(r + 0x42);
	ci->beard_type = fld(w, 0, 3);
	ci->beard_color = fld(w, 3, 3);
	ci->mustache_scale = fld(w, 6, 4);
	ci->mustache_y = fld(w, 10, 5);

	w = le16(r + 0x44);
	ci->glass_type = fld(w, 0, 4);
	ci->glass_color = fld(w, 4, 3);
	ci->glass_scale = fld(w, 7, 4);
	ci->glass_y = fld(w, 11, 5);

	w = le16(r + 0x46);
	ci->mole_type = fld(w, 0, 1);
	ci->mole_scale = fld(w, 1, 4);
	ci->mole_x = fld(w, 5, 5);
	ci->mole_y = fld(w, 10, 5);
	return ffl_charinfo_check(ci, NULL);
}
