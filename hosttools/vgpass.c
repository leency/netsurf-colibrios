/* Host harness: walk an SVG through the EXACT byte path the ColibriOS
 * frontend now uses, and write out what the screen would hold.
 *
 * Exists because that path involves two independent channel orders and one of
 * them is unusual, so a mistake is invisible until you boot the thing and find
 * every icon is blue:
 *
 *   plutovg scratch      premultiplied ARGB32, memory [B,G,R,A]
 *     -> framebuffer.c   un-premultiply, repack to nsfb_colour_t 0xAABBGGRR
 *     -> nsfb_plot_bitmap  source-over onto the surface
 *     -> colour_to_pixel   0xRRGGBB00, i.e. memory [00,B,G,R]  <-- ColibriOS
 *
 * That last step is this port's own (see the comment on colour_to_pixel() in
 * libnsfb/src/plot/32bpp-xbgr8888.c: fn65 wants 0x00RRGGBB and libnsfb blits
 * from a one-byte offset). The two ends differ by a byte ROTATION, which is
 * why the frontend cannot hand plutovg the framebuffer and let it draw.
 *
 * The output PNG is decoded back out of the emulated screen with
 * pixel_to_colour(), so if the colours come out right here, they come out
 * right on the device.
 *
 *   ./build-vgconv.sh && ./vgconv.exe vgsvg/bell.svg 96 96
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>

#include <svgtiny.h>
#include <plutovg.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "plutovg-stb-image-write.h"

void nsk_log(const char *s) { fputs(s, stderr); }

/* ---- verbatim from libnsfb/src/plot/32bpp-xbgr8888.c (little endian) ---- */

static inline uint32_t colour_to_pixel(uint32_t c)
{
	return ((c & 0x000000FFU) << 24) |	/* R -> byte3 */
	       ((c & 0x0000FF00U) <<  8) |	/* G -> byte2 */
	       ((c & 0x00FF0000U) >>  8);	/* B -> byte1 */
}

static inline uint32_t pixel_to_colour(uint32_t pixel)
{
	return 0xFF000000U |
	       (((pixel >>  8) & 0xFFU) << 16) |	/* B */
	       (((pixel >> 16) & 0xFFU) <<  8) |	/* G */
	       ( (pixel >> 24) & 0xFFU);		/* R */
}

/* ---- verbatim from frontends/kolibrios/framebuffer.c ------------------- */

static const uint32_t fb_vg_unpremul[256] = {
#define R1(a)  (uint32_t)((a) ? (255u * 65536u + (a) / 2) / (a) : 0)
#define R4(a)  R1(a), R1((a) + 1), R1((a) + 2), R1((a) + 3)
#define R16(a) R4(a), R4((a) + 4), R4((a) + 8), R4((a) + 12)
#define R64(a) R16(a), R16((a) + 16), R16((a) + 32), R16((a) + 48)
	R64(0), R64(64), R64(128), R64(192)
#undef R64
#undef R16
#undef R4
#undef R1
};

static void vg_colour(plutovg_canvas_t *cv, uint32_t c)
{
	unsigned int inva = (c >> 24) & 0xff;

	plutovg_canvas_set_rgba(cv,
			(c & 0xff) / 255.0f,
			((c >> 8) & 0xff) / 255.0f,
			((c >> 16) & 0xff) / 255.0f,
			(255u - inva) / 255.0f);
}

/* ---- emulated nsfb surface -------------------------------------------- */

struct screen {
	uint32_t *px;		/* colour_to_pixel() form */
	int w, h;
};

/* nsfb_plot_bitmap() with alpha: source-over of straight-alpha
 * nsfb_colour_t onto the surface. */
static void screen_blit(struct screen *sc, int bx, int by, int bw, int bh,
		const uint32_t *bmp, int bstride)
{
	int x, y;

	for (y = 0; y < bh; y++) {
		for (x = 0; x < bw; x++) {
			uint32_t s = bmp[(size_t) y * bstride + x];
			unsigned int a = s >> 24;
			unsigned int sr, sg, sb, dr, dg, db;
			uint32_t d;
			int px = bx + x, py = by + y;

			if (a == 0 || px < 0 || py < 0 ||
					px >= sc->w || py >= sc->h) {
				continue;
			}
			sr = s & 0xff;
			sg = (s >> 8) & 0xff;
			sb = (s >> 16) & 0xff;
			if (a == 255) {
				sc->px[(size_t) py * sc->w + px] =
					colour_to_pixel((sb << 16) |
							(sg << 8) | sr);
				continue;
			}
			d = pixel_to_colour(sc->px[(size_t) py * sc->w + px]);
			dr = d & 0xff;
			dg = (d >> 8) & 0xff;
			db = (d >> 16) & 0xff;
			sr = (sr * a + dr * (255 - a)) / 255;
			sg = (sg * a + dg * (255 - a)) / 255;
			sb = (sb * a + db * (255 - a)) / 255;
			sc->px[(size_t) py * sc->w + px] =
				colour_to_pixel((sb << 16) | (sg << 8) | sr);
		}
	}
}

/* ---- the frontend's plot_path, minus libnsfb --------------------------- */

/* The gradient paint, as framebuffer_vg_gradient() sets it. */
static void vg_gradient(plutovg_canvas_t *cv,
		const struct svgtiny_gradient *g)
{
	plutovg_gradient_stop_t stops[SVGTINY_MAX_STOPS];
	plutovg_spread_method_t spread;
	plutovg_matrix_t m;
	unsigned int i;

	for (i = 0; i < g->stop_count; i++) {
		stops[i].offset = g->stop[i].offset;
		plutovg_color_init_rgba(&stops[i].color,
				svgtiny_RED(g->stop[i].color) / 255.0f,
				svgtiny_GREEN(g->stop[i].color) / 255.0f,
				svgtiny_BLUE(g->stop[i].color) / 255.0f,
				g->stop[i].alpha / 255.0f);
	}

	if (g->spread == SVGTINY_SPREAD_REFLECT)
		spread = PLUTOVG_SPREAD_METHOD_REFLECT;
	else if (g->spread == SVGTINY_SPREAD_REPEAT)
		spread = PLUTOVG_SPREAD_METHOD_REPEAT;
	else
		spread = PLUTOVG_SPREAD_METHOD_PAD;

	plutovg_matrix_init(&m, g->transform[0], g->transform[1],
			g->transform[2], g->transform[3],
			g->transform[4], g->transform[5]);

	if (g->type == SVGTINY_GRADIENT_RADIAL)
		plutovg_canvas_set_radial_gradient(cv, g->x0, g->y0, g->r,
				g->x1, g->y1, 0.0f, spread, stops,
				(int) g->stop_count, &m);
	else
		plutovg_canvas_set_linear_gradient(cv, g->x0, g->y0,
				g->x1, g->y1, spread, stops,
				(int) g->stop_count, &m);
}


static plutovg_surface_t *scratch;
static plutovg_canvas_t *scratch_cv;
static int scratch_w, scratch_h;

static plutovg_canvas_t *vg_scratch(int w, int h)
{
	if (scratch_cv == NULL || scratch_w < w || scratch_h < h) {
		int nw = scratch_w > w ? scratch_w : w;
		int nh = scratch_h > h ? scratch_h : h;

		if (scratch_cv != NULL) {
			plutovg_canvas_destroy(scratch_cv);
			plutovg_surface_destroy(scratch);
		}
		scratch = plutovg_surface_create(nw, nh);
		scratch_cv = plutovg_canvas_create(scratch);
		scratch_w = nw;
		scratch_h = nh;
	} else {
		unsigned char *data = plutovg_surface_get_data(scratch);
		int stride = plutovg_surface_get_stride(scratch);
		int y;

		for (y = 0; y < h; y++)
			memset(data + (size_t) y * stride, 0, (size_t) w * 4);
	}
	return scratch_cv;
}

static void plot_path(struct screen *sc, const float *p, unsigned int n,
		const float tr[6], uint32_t fill, uint32_t stroke,
		float penw, int even_odd, int cap, int join,
		const float *dashes, unsigned int ndashes, float dashoff,
		const struct svgtiny_diagram *diagram,
		const struct svgtiny_shape *shape)
{
	plutovg_canvas_t *cv;
	plutovg_matrix_t m;
	unsigned char *data;
	int stride, w, h, x, y, i;
	float bx0 = 0, by0 = 0, bx1 = 0, by1 = 0, scale, pen;
	int first = 1;
	int ix0, iy0, ix1, iy1;
	bool do_fill = fill != 0x01000000u && ((fill >> 24) & 0xff) != 255;
	bool do_stroke = stroke != 0x01000000u && ((stroke >> 24) & 0xff) != 255;

	if (!do_fill && !do_stroke)
		return;

	scale = sqrtf(fabsf(tr[0] * tr[3] - tr[1] * tr[2]));
	pen = do_stroke ? penw : 0.0f;
	if (do_stroke && scale > 0.0f && pen * scale < 1.0f)
		pen = 1.0f / scale;

#define TFX(X, Y) (tr[0] * (X) + tr[2] * (Y) + tr[4])
#define TFY(X, Y) (tr[1] * (X) + tr[3] * (Y) + tr[5])
#define SEEN(PX, PY) do {                                       \
	float dx_ = TFX((PX), (PY)), dy_ = TFY((PX), (PY));     \
	if (first) { bx0 = bx1 = dx_; by0 = by1 = dy_; first = 0; } \
	else { if (dx_ < bx0) bx0 = dx_; if (dx_ > bx1) bx1 = dx_; \
	       if (dy_ < by0) by0 = dy_; if (dy_ > by1) by1 = dy_; } \
	} while (0)
	for (i = 0; i < (int) n; ) {
		if (p[i] == svgtiny_PATH_MOVE || p[i] == svgtiny_PATH_LINE) {
			SEEN(p[i + 1], p[i + 2]); i += 3;
		} else if (p[i] == svgtiny_PATH_BEZIER) {
			SEEN(p[i + 1], p[i + 2]); SEEN(p[i + 3], p[i + 4]);
			SEEN(p[i + 5], p[i + 6]); i += 7;
		} else if (p[i] == svgtiny_PATH_CLOSE) {
			i += 1;
		} else break;
	}
#undef SEEN
#undef TFX
#undef TFY

	{
		float pad = pen * scale / 2.0f + 1.0f;

		ix0 = (int) floorf(bx0 - pad);
		iy0 = (int) floorf(by0 - pad);
		ix1 = (int) ceilf(bx1 + pad);
		iy1 = (int) ceilf(by1 + pad);
	}
	if (ix0 < 0) ix0 = 0;
	if (iy0 < 0) iy0 = 0;
	if (ix1 > sc->w) ix1 = sc->w;
	if (iy1 > sc->h) iy1 = sc->h;
	w = ix1 - ix0;
	h = iy1 - iy0;
	if (w <= 0 || h <= 0)
		return;

	cv = vg_scratch(w, h);
	plutovg_matrix_init_translate(&m, (float) -ix0, (float) -iy0);
	plutovg_canvas_set_matrix(cv, &m);
	plutovg_matrix_init(&m, tr[0], tr[1], tr[2], tr[3], tr[4], tr[5]);
	plutovg_canvas_transform(cv, &m);

	/* clip-path / mask, as framebuffer_vg_clip() does it. */
	if (shape->clip_count > 0) {
		unsigned int c;

		plutovg_canvas_save(cv);
		for (c = 0; c < shape->clip_count; c++) {
			const struct svgtiny_clip *cl =
				&diagram->clip[shape->clip_idx[c]];
			const float *q = cl->path;
			unsigned int k;

			plutovg_canvas_set_fill_rule(cv, cl->even_odd ?
					PLUTOVG_FILL_RULE_EVEN_ODD :
					PLUTOVG_FILL_RULE_NON_ZERO);
			plutovg_canvas_new_path(cv);
			if (cl->subtract) {
				float cx0 = 1e30f, cy0 = 1e30f;
				float cx1 = -1e30f, cy1 = -1e30f;
				float pad;

				for (k = 0; k < cl->path_length; ) {
					unsigned int np;

					if (q[k] == svgtiny_PATH_MOVE ||
							q[k] == svgtiny_PATH_LINE)
						np = 1;
					else if (q[k] == svgtiny_PATH_BEZIER)
						np = 3;
					else { k += 1; continue; }
					k++;
					for (; np > 0; np--, k += 2) {
						if (q[k] < cx0) cx0 = q[k];
						if (q[k] > cx1) cx1 = q[k];
						if (q[k+1] < cy0) cy0 = q[k+1];
						if (q[k+1] > cy1) cy1 = q[k+1];
					}
				}
				pad = 100000.0f;
				plutovg_canvas_move_to(cv, cx0 - pad, cy0 - pad);
				plutovg_canvas_line_to(cv, cx1 + pad, cy0 - pad);
				plutovg_canvas_line_to(cv, cx1 + pad, cy1 + pad);
				plutovg_canvas_line_to(cv, cx0 - pad, cy1 + pad);
				plutovg_canvas_close_path(cv);
				plutovg_canvas_set_fill_rule(cv,
						PLUTOVG_FILL_RULE_EVEN_ODD);
			}
			for (k = 0; k < cl->path_length; ) {
				if (q[k] == svgtiny_PATH_MOVE) {
					plutovg_canvas_move_to(cv, q[k+1], q[k+2]);
					k += 3;
				} else if (q[k] == svgtiny_PATH_LINE) {
					plutovg_canvas_line_to(cv, q[k+1], q[k+2]);
					k += 3;
				} else if (q[k] == svgtiny_PATH_BEZIER) {
					plutovg_canvas_cubic_to(cv, q[k+1], q[k+2],
							q[k+3], q[k+4], q[k+5], q[k+6]);
					k += 7;
				} else if (q[k] == svgtiny_PATH_CLOSE) {
					plutovg_canvas_close_path(cv);
					k += 1;
				} else break;
			}
			plutovg_canvas_clip(cv);
		}
	}

	plutovg_canvas_new_path(cv);
	for (i = 0; i < (int) n; ) {
		if (p[i] == svgtiny_PATH_MOVE) {
			plutovg_canvas_move_to(cv, p[i + 1], p[i + 2]); i += 3;
		} else if (p[i] == svgtiny_PATH_LINE) {
			plutovg_canvas_line_to(cv, p[i + 1], p[i + 2]); i += 3;
		} else if (p[i] == svgtiny_PATH_BEZIER) {
			plutovg_canvas_cubic_to(cv, p[i + 1], p[i + 2],
					p[i + 3], p[i + 4], p[i + 5], p[i + 6]);
			i += 7;
		} else if (p[i] == svgtiny_PATH_CLOSE) {
			plutovg_canvas_close_path(cv); i += 1;
		} else break;
	}

	if (do_fill) {
		plutovg_canvas_set_fill_rule(cv, even_odd ?
				PLUTOVG_FILL_RULE_EVEN_ODD :
				PLUTOVG_FILL_RULE_NON_ZERO);
		if (shape->fill_gradient >= 0)
			vg_gradient(cv,
				&diagram->gradient[shape->fill_gradient]);
		else
			vg_colour(cv, fill);
		plutovg_canvas_fill_preserve(cv);
	}
	if (do_stroke && pen > 0.0f) {
		static const plutovg_line_cap_t caps[] = {
			PLUTOVG_LINE_CAP_BUTT, PLUTOVG_LINE_CAP_ROUND,
			PLUTOVG_LINE_CAP_SQUARE };
		static const plutovg_line_join_t joins[] = {
			PLUTOVG_LINE_JOIN_MITER, PLUTOVG_LINE_JOIN_ROUND,
			PLUTOVG_LINE_JOIN_BEVEL };

		plutovg_canvas_set_line_width(cv, pen);
		plutovg_canvas_set_line_cap(cv, caps[cap % 3]);
		plutovg_canvas_set_line_join(cv, joins[join % 3]);
		if (ndashes > 0 && dashes != NULL &&
				dashes[0] * scale >= 0.75f)
			plutovg_canvas_set_dash(cv, dashoff, dashes,
					(int) ndashes);
		else
			plutovg_canvas_set_dash(cv, 0.0f, NULL, 0);
		if (shape->stroke_gradient >= 0)
			vg_gradient(cv,
				&diagram->gradient[shape->stroke_gradient]);
		else
			vg_colour(cv, stroke);
		plutovg_canvas_stroke_preserve(cv);
	}
	if (shape->clip_count > 0)
		plutovg_canvas_restore(cv);

	data = plutovg_surface_get_data(scratch);
	stride = plutovg_surface_get_stride(scratch);
	for (y = 0; y < h; y++) {
		uint32_t *row = (uint32_t *) (data + (size_t) y * stride);

		for (x = 0; x < w; x++) {
			uint32_t px = row[x];
			unsigned int a = px >> 24, r, g, b;

			if (a == 0) { row[x] = 0; continue; }
			r = (px >> 16) & 0xff;
			g = (px >> 8) & 0xff;
			b = px & 0xff;
			if (a != 255) {
				unsigned int rcp = fb_vg_unpremul[a];

				r = (r * rcp) >> 16;
				g = (g * rcp) >> 16;
				b = (b * rcp) >> 16;
				if (r > 255) r = 255;
				if (g > 255) g = 255;
				if (b > 255) b = 255;
			}
			row[x] = (a << 24) | (b << 16) | (g << 8) | r;
		}
	}

	screen_blit(sc, ix0, iy0, w, h, (const uint32_t *) data, stride / 4);
}

/* ----------------------------------------------------------------------- */

static uint32_t shape_colour(svgtiny_colour c, unsigned char opacity)
{
	if (c == svgtiny_TRANSPARENT)
		return 0x01000000u;		/* NS_TRANSPARENT */
	/* NetSurf colour: 0xIIBBGGRR, II = INVERSE alpha */
	return ((uint32_t) (255u - opacity) << 24) |
		((uint32_t) svgtiny_BLUE(c) << 16) |
		((uint32_t) svgtiny_GREEN(c) << 8) |
		(uint32_t) svgtiny_RED(c);
}


/* ---- the two-pass offscreen raster, as offscreen.c does it ---------------
 *
 * Draw the diagram once on black and once on white; the luminance difference
 * is how much background still shows, i.e. the inverse of coverage. The dark
 * pass doubles as the premultiplied colour.
 */
#define SURF_R(p) ((unsigned)(((p) >> 24) & 0xff))
#define SURF_G(p) ((unsigned)(((p) >> 16) & 0xff))
#define SURF_B(p) ((unsigned)(((p) >> 8) & 0xff))

static unsigned lum(uint32_t p)
{
	return (77u * SURF_R(p) + 151u * SURF_G(p) + 28u * SURF_B(p)) >> 8;
}

static void draw_all(struct screen *sc, struct svgtiny_diagram *diagram,
		float *tr)
{
	unsigned int i;

	for (i = 0; i != diagram->shape_count; i++) {
		struct svgtiny_shape *s = &diagram->shape[i];

		if (s->path == NULL)
			continue;
		plot_path(sc, s->path, s->path_length, tr,
				shape_colour(s->fill, s->fill_opacity),
				shape_colour(s->stroke, s->stroke_opacity),
				(float) s->stroke_width,
				s->fill_even_odd,
				s->stroke_linecap, s->stroke_linejoin,
				s->stroke_dash, s->stroke_dash_count,
				s->stroke_dash_offset, diagram, s);
	}
}

int main(int argc, char **argv)
{
	struct svgtiny_diagram *diagram;
	struct screen sc;
	FILE *f;
	char *src;
	long sz;
	size_t rd;
	unsigned int i;
	int w = 96, h = 96;
	float tr[6];
	uint32_t *dark, *out;
	unsigned char *rgba;
	unsigned amin = 255, amax = 0, ink = 0;
	int minpix = 255;

	if (argc < 2) {
		printf("usage: vgpass <file.svg> [w h]\n");
		return 1;
	}
	if (argc >= 4) { w = atoi(argv[2]); h = atoi(argv[3]); }

	f = fopen(argv[1], "rb");
	if (f == NULL) { printf("cannot read %s\n", argv[1]); return 1; }
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	src = malloc(sz + 1);
	rd = fread(src, 1, sz, f);
	fclose(f);
	src[rd] = '\0';

	diagram = svgtiny_create();
	/* Parse twice into the same diagram, as NetSurf's SVG handler does
	 * (once for the intrinsic size, once per reformat). */
	svgtiny_parse(diagram, src, rd, argv[1], 800, 600);
	if (svgtiny_parse(diagram, src, rd, argv[1], w, h) != svgtiny_OK) {
		printf("%s: parse failed\n", argv[1]);
		return 1;
	}
	printf("shape0 fill=%06x fill_opacity=%u\n",
			(unsigned) diagram->shape[0].fill,
			(unsigned) diagram->shape[0].fill_opacity);

	tr[0] = diagram->width ? (float) w / diagram->width : 1.0f;
	tr[1] = 0.0f; tr[2] = 0.0f;
	tr[3] = diagram->height ? (float) h / diagram->height : 1.0f;
	tr[4] = 0.0f; tr[5] = 0.0f;

	sc.w = w; sc.h = h;
	sc.px = malloc((size_t) w * h * 4);
	dark = malloc((size_t) w * h * 4);
	out = malloc((size_t) w * h * 4);

	/* pass 1: black */
	for (i = 0; i < (unsigned) (w * h); i++)
		sc.px[i] = colour_to_pixel(0x00000000u);
	draw_all(&sc, diagram, tr);
	for (i = 0; i < (unsigned) (w * h); i++)
		dark[i] = sc.px[i];

	/* pass 2: white */
	for (i = 0; i < (unsigned) (w * h); i++)
		sc.px[i] = colour_to_pixel(0x00ffffffu);
	draw_all(&sc, diagram, tr);

	/* recover alpha */
	for (i = 0; i < (unsigned) (w * h); i++) {
		uint32_t d = dark[i];
		unsigned diff = lum(sc.px[i]) - lum(d);
		unsigned a = diff >= 255 ? 0 : 255 - diff;

		out[i] = a == 0 ? 0 :
			((uint32_t) a << 24) |
			((uint32_t) SURF_B(d) << 16) |
			((uint32_t) SURF_G(d) << 8) | SURF_R(d);
		if (a != 0) {
			ink++;
			if (a > amax) amax = a;
			if (a < amin) amin = a;
		}
	}
	printf("raster ink=%u amin=%u amax=%u\n", ink, amin, amax);

	/* un-premultiply, then composite over white as the page blit would */
	rgba = malloc((size_t) w * h * 4);
	for (i = 0; i < (unsigned) (w * h); i++) {
		unsigned a = out[i] >> 24;
		unsigned b = (out[i] >> 16) & 0xff;
		unsigned g = (out[i] >> 8) & 0xff;
		unsigned r = out[i] & 0xff;
		unsigned rr, gg, bb;

		if (a != 0) {
			b = b * 255 / a; if (b > 255) b = 255;
			g = g * 255 / a; if (g > 255) g = 255;
			r = r * 255 / a; if (r > 255) r = 255;
		}
		rr = (r * a + 255 * (255 - a)) / 255;
		gg = (g * a + 255 * (255 - a)) / 255;
		bb = (b * a + 255 * (255 - a)) / 255;
		if ((int) rr < minpix) minpix = (int) rr;
		rgba[i * 4 + 0] = (unsigned char) rr;
		rgba[i * 4 + 1] = (unsigned char) gg;
		rgba[i * 4 + 2] = (unsigned char) bb;
		rgba[i * 4 + 3] = 255;
	}
	printf("composited over white: min=%d\n", minpix);
	stbi_write_png("vgout/vgpass.png", w, h, 4, rgba, w * 4);
	return 0;
}
