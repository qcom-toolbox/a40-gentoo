// SPDX-License-Identifier: GPL-2.0
/*
 * a40-bayer: turn a raw Bayer frame from the A40 CSIS DMA into RGB.
 *
 * Input (stdin): width*height 16-bit little-endian samples (RAW10 stored
 * unpacked), black level 64.
 * Output (stdout): binary PPM.
 *
 *   a40-bayer preview W H PATTERN ROT [SCALE [MIRROR]]
 *       one RGB pixel per SCALE x SCALE Bayer cells (SCALE 1 = half resolution)
 *   a40-bayer photo   W H PATTERN ROT [1 [MIRROR]]
 *       full resolution, bilinear demosaic
 *
 * PATTERN is the Bayer order of the top-left 2x2 cell (GRBG, RGGB, BGGR,
 * GBRG); ROT rotates the output clockwise by 0/90/180/270 degrees; MIRROR=1
 * flips it left-right first (for the front camera).
 * Grey-world white balance and a 2.2 gamma are applied. A line with the mean
 * green level (0..1023 above black) is printed on stderr for auto-exposure.
 * Build: gcc -O2 -fopenmp -o a40-bayer a40-bayer.c -lm
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLACK 64
#define VMAX 1024		/* LUT size: values above black */

static int W, H, rot, mirror;
static int cr_x, cr_y, cb_x, cb_y;	/* positions of R and B in the 2x2 cell */
static uint16_t *raw;
static uint8_t lut[3][VMAX];

static inline int px(int x, int y)
{
	if (x < 0) x = -x;
	if (y < 0) y = -y;
	if (x >= W) x = 2 * W - 2 - x;
	if (y >= H) y = 2 * H - 2 - y;
	int v = raw[(size_t)y * W + x] - BLACK;
	return v < 0 ? 0 : v > VMAX - 1 ? VMAX - 1 : v;
}

static inline int pxi(int x, int y)	/* interior pixel, no edge handling */
{
	int v = raw[(size_t)y * W + x] - BLACK;
	return v < 0 ? 0 : v > VMAX - 1 ? VMAX - 1 : v;
}

static inline int kind(int x, int y)	/* 0 = R, 1 = G, 2 = B */
{
	int cx = x & 1, cy = y & 1;
	if (cx == cr_x && cy == cr_y) return 0;
	if (cx == cb_x && cy == cb_y) return 2;
	return 1;
}

/* output buffer index of source-oriented pixel (x, y) in an ow x oh image */
static inline size_t dst(int ow, int oh, int x, int y)
{
	int tx, ty, tw = (rot == 90 || rot == 270) ? oh : ow;
	if (mirror)
		x = ow - 1 - x;
	switch (rot) {
	case 90:  tx = oh - 1 - y; ty = x; break;
	case 180: tx = ow - 1 - x; ty = oh - 1 - y; break;
	case 270: tx = y; ty = ow - 1 - x; break;
	default:  tx = x; ty = y;
	}
	return ((size_t)ty * tw + tx) * 3;
}

int main(int argc, char **argv)
{
	if (argc < 6) {
		fprintf(stderr, "usage: %s preview|photo W H PATTERN ROT [SCALE [MIRROR]]\n", argv[0]);
		return 2;
	}
	int photo = !strcmp(argv[1], "photo");
	W = atoi(argv[2]); H = atoi(argv[3]); rot = atoi(argv[5]);
	int sc = argc > 6 ? atoi(argv[6]) : 1;
	mirror = argc > 7 && atoi(argv[7]);
	if (sc < 1 || photo) sc = 1;
	const char *pat = argv[4];
	for (int i = 0; i < 4; i++) {
		if (pat[i] == 'R') { cr_x = i & 1; cr_y = i >> 1; }
		if (pat[i] == 'B') { cb_x = i & 1; cb_y = i >> 1; }
	}
	size_t n = (size_t)W * H;
	raw = malloc(n * 2);
	if (!raw || fread(raw, 2, n, stdin) != n) {
		fprintf(stderr, "short input\n");
		return 1;
	}

	/* white balance from a sample of the 2x2 cells */
	double sum[3] = { 0 }, cnt[3] = { 0 };
	for (int y = 0; y + 1 < H; y += 8)
		for (int x = 0; x + 1 < W; x += 8)
			for (int d = 0; d < 4; d++) {
				int k = kind(x + (d & 1), y + (d >> 1));
				sum[k] += pxi(x + (d & 1), y + (d >> 1)); cnt[k]++;
			}
	double m[3], gain[3];
	for (int k = 0; k < 3; k++) m[k] = sum[k] / (cnt[k] ? cnt[k] : 1) + 1e-3;
	gain[0] = m[1] / m[0]; gain[1] = 1; gain[2] = m[1] / m[2];
	fprintf(stderr, "mean_g %.1f\n", m[1]);

	/* per-channel tone curve: ~4x the mean green maps to white, then gamma */
	double white = m[1] * 4 > 64 ? m[1] * 4 : 64;
	if (white > 959) white = 959;
	for (int k = 0; k < 3; k++)
		for (int v = 0; v < VMAX; v++) {
			double t = v * gain[k] / white;
			lut[k][v] = (uint8_t)(255 * pow(t > 1 ? 1 : t, 1 / 2.2) + 0.5);
		}

	int ow = photo ? W : W / 2 / sc, oh = photo ? H : H / 2 / sc;
	uint8_t *out = malloc((size_t)ow * oh * 3);
	if (!out) return 1;
	int cells = sc * sc;

	#pragma omp parallel for schedule(static)
	for (int y = 0; y < oh; y++)
		for (int x = 0; x < ow; x++) {
			int c[3] = { 0, 0, 0 };
			if (!photo) {
				for (int cy = 0; cy < sc; cy++)
					for (int cx = 0; cx < sc; cx++) {
						int sx = 2 * (x * sc + cx), sy = 2 * (y * sc + cy);
						c[kind(sx, sy)] += pxi(sx, sy);
						c[kind(sx + 1, sy)] += pxi(sx + 1, sy);
						c[kind(sx, sy + 1)] += pxi(sx, sy + 1);
						c[kind(sx + 1, sy + 1)] += pxi(sx + 1, sy + 1);
					}
				c[0] /= cells; c[1] /= 2 * cells; c[2] /= cells;
			} else {
				int k = kind(x, y), h, v, d;
				if (x > 0 && y > 0 && x < W - 1 && y < H - 1) {
					h = (pxi(x - 1, y) + pxi(x + 1, y)) >> 1;
					v = (pxi(x, y - 1) + pxi(x, y + 1)) >> 1;
					d = (pxi(x - 1, y - 1) + pxi(x + 1, y - 1) + pxi(x - 1, y + 1) + pxi(x + 1, y + 1)) >> 2;
					c[k] = pxi(x, y);
				} else {
					h = (px(x - 1, y) + px(x + 1, y)) >> 1;
					v = (px(x, y - 1) + px(x, y + 1)) >> 1;
					d = (px(x - 1, y - 1) + px(x + 1, y - 1) + px(x - 1, y + 1) + px(x + 1, y + 1)) >> 2;
					c[k] = px(x, y);
				}
				if (k == 1) {
					/* green site: R and B are left/right or up/down */
					int kh = kind(x + 1, y);
					c[kh] = h; c[2 - kh] = v;
				} else {
					c[1] = (h + v) >> 1; c[2 - k] = d;
				}
			}
			uint8_t *o = out + dst(ow, oh, x, y);
			o[0] = lut[0][c[0]]; o[1] = lut[1][c[1]]; o[2] = lut[2][c[2]];
		}
	int tw = (rot == 90 || rot == 270) ? oh : ow, th = (rot == 90 || rot == 270) ? ow : oh;
	printf("P6\n%d %d\n255\n", tw, th);
	fwrite(out, 3, (size_t)ow * oh, stdout);
	return 0;
}
