/*
 * ffl_bust.c - an FFL head on the Wii's Mii body, posed and skinned by
 * MiiKit's miibody.c, drawn by ffl_soft.c. CC0 1.0; see miiffl.h.
 */
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "fflbust.h"
#include "ffl_internal.h"

/* nn::mii's PantsNormalColor: the Wii U's trousers for one of your own Miis. */
static const float PANTS[3] = { .2509804f, .2745099f, .3058824f };

static void mul34(float out[3][4], const float a[3][4], const float b[3][4]) {
	float r[3][4];
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 4; j++)
			r[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j] + (j == 3 ? a[i][3] : 0);
	memcpy(out, r, sizeof(r));
}

static void rot34(float m[3][4], int axis, float a) {
	float c = cosf(a), s = sinf(a);
	int i = (axis + 1) % 3, j = (axis + 2) % 3;
	memset(m, 0, sizeof(float) * 12);
	m[axis][axis] = 1;
	m[i][i] = c, m[i][j] = -s;
	m[j][i] = s, m[j][j] = c;
}

int ffl_render_bust(const ffl_model *model, const mii_body *body, const mii_pose *pose, int fast, int w, int h,
	uint8_t *rgba) {
	static const mii_pose still;
	float rot[MII_BODY_BONES][3][3], pos[MII_BODY_BONES][3];
	float root[3][4], head[3][4], t[3][4];
	float *bpos = NULL, *bnrm = NULL;
	int r = FFL_OK;

	if (!model || !body || !body->nverts || !rgba)
		return FFL_E_ARG;
	if (!pose)
		pose = &still;
	/* A Wii model holding only the body, for MiiKit's posing and skinning. */
	mii_model *wii = calloc(1, sizeof(mii_model));
	if (!wii)
		return FFL_E_MEM;
	wii->m.sex = model->ci.sex;
	wii->m.height = model->ci.height;
	wii->m.build = model->ci.build;
	if (mii_model_set_body(wii, body) != MII_OK) {
		r = FFL_E_MEM;
		goto done;
	}
	mii_body_skin(wii, pose);
	bpos = malloc(sizeof(float) * 3 * body->nverts);
	bnrm = malloc(sizeof(float) * 3 * body->nverts);
	if (!wii->skin_pos || !bpos || !bnrm) {
		r = FFL_E_MEM;
		goto done;
	}

	/* The whole Mii turned and lifted, as mii_draw places it. */
	rot34(root, 1, pose->yaw);
	root[1][3] = pose->bob;
	for (int i = 0; i < body->nverts; i++)
		for (int k = 0; k < 3; k++) {
			const float *p = wii->skin_pos + 3 * i, *n = wii->skin_nrm + 3 * i;
			bpos[3 * i + k] = root[k][0] * p[0] + root[k][1] * p[1] + root[k][2] * p[2] + root[k][3];
			bnrm[3 * i + k] = root[k][0] * n[0] + root[k][1] * n[1] + root[k][2] * n[2];
		}

	/* The head on the head bone, its bind pose upright, as miidraw.c puts a
	 * Wii head there: FFL's heads have the same size and origin. */
	mii_body_pose(wii, pose, rot, pos);
	const float (*b)[3] = body->bone[body->head].bind_rot;
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++)
			head[i][j] = rot[body->head][i][0] * b[j][0] + rot[body->head][i][1] * b[j][1] +
				rot[body->head][i][2] * b[j][2];
		head[i][3] = pos[body->head][i];
	}
	mul34(head, root, head);
	rot34(t, 1, pose->head_yaw);
	mul34(head, head, t);
	rot34(t, 0, -pose->head_pitch);
	mul34(head, head, t);
	rot34(t, 2, pose->head_roll);
	mul34(head, head, t);

	ffl_mesh mesh[2];
	memset(mesh, 0, sizeof(mesh));
	for (int i = 0; i < 2; i++) {
		mesh[i].nvert = body->nverts;
		mesh[i].ntri = body->ntris[i];
		mesh[i].pos = bpos;
		mesh[i].nrm = bnrm;
		mesh[i].tri = body->tris[i];
		mesh[i].pants = i;
	}
	ffl_favorite_color(model->ci.fav_color, mesh[0].color);
	memcpy(mesh[1].color, PANTS, sizeof(PANTS));

	/* mii_capture_bust's camera: 104 units tall through a 12 degree lens,
	 * the hair's top a little under the top edge. */
	float top, half;
	mii_model_bounds(wii, 0, &top, &half);
	ffl_camera cam = { { 0, top - 104 * 0.38f, 0 }, 52 / tanf(6 * 3.14159265f / 180), 12 * 3.14159265f / 180,
		{ 1, 0, 0, 0, 1, 0, 0, 0, 1 }, 150 };
	r = ffl_draw_scene(model, (const float (*)[4]) head, mesh, 2, &cam, fast, w, h, rgba);
done:
	free(bpos);
	free(bnrm);
	mii_model_free(wii);
	free(wii);
	return r;
}
