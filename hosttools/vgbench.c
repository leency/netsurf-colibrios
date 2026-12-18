/* Host harness: render the SAME libsvgtiny shape list through the current
 * hand-rolled scanline filler and through plutovg, time both, and write a PNG
 * of each so the output can be compared side by side.
 *
 * Exists to settle whether replacing the SVG raster path is worth it. The
 * question is not academic: framebuffer_plot_path() flattens every bezier to
 * 12 segments, fills with an O(height x edges) crossing scan and has no
 * anti-aliasing at all, while plutovg drives FreeType's `ftgrays` cell
 * rasteriser (integer fixed point, analytic coverage AA).
 *
 * BASE is a deliberate transcription of
 * netsurf/frontends/kolibrios/framebuffer.c:framebuffer_plot_path(), with the
 * nsfb calls replaced by writes into a plain 32bpp buffer. Keep the two in
 * step: if that function changes, change this one, or the numbers stop
 * meaning anything.
 *
 *   ./build-vgbench.sh && ./vgbench.exe icon.svg 20 20 2000
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#include <svgtiny.h>
#include <plutovg.h>

/* libsvgtiny's ColibriOS logging hook. */
void nsk_log(const char *s) { fputs(s, stderr); }

/* ------------------------------------------------------------------ utils */

static char *readall(const char *p, size_t *len)
{
	FILE *f = fopen(p, "rb");
	long sz;
	char *b;

	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1);
	if (b == NULL) {
		fclose(f);
		return NULL;
	}
	if (fread(b, 1, sz, f) != (size_t) sz) {
		free(b);
		fclose(f);
		return NULL;
	}
	b[sz] = '\0';
	fclose(f);
	*len = sz;
	return b;
}

/* Wall clock in milliseconds. QueryPerformanceCounter would be finer, but the
 * runs here are thousands of iterations long, so clock() resolution is well
 * below the noise. */
static double now_ms(void)
{
	return (double) clock() * 1000.0 / (double) CLOCKS_PER_SEC;
}

/* ---------------------------------------------------------- target buffer */

/* Premultiplied BGRA32, the layout plutovg_surface_create() hands back, so
 * both renderers write the same format and the PNGs are comparable. */
struct buf {
	unsigned char *data;
	int w, h, stride;
};

static void buf_clear(struct buf *b)
{
	memset(b->data, 0, (size_t) b->stride * b->h);
}

/* The baseline's only two primitives. Both take a straight-alpha colour in
 * 0xAARRGGBB and premultiply on the way in. */
static void buf_span(struct buf *b, int x0, int x1, int y, unsigned int argb)
{
	unsigned int a = (argb >> 24) & 0xff;
	unsigned int r = (argb >> 16) & 0xff;
	unsigned int g = (argb >> 8) & 0xff;
	unsigned int bl = argb & 0xff;
	unsigned char *p;
	int x;

	if (y < 0 || y >= b->h || a == 0)
		return;
	if (x0 < 0)
		x0 = 0;
	if (x1 > b->w)
		x1 = b->w;

	p = b->data + (size_t) y * b->stride + (size_t) x0 * 4;
	for (x = x0; x < x1; x++) {
		unsigned int ia = 255 - a;
		p[0] = (unsigned char) ((bl * a + p[0] * ia) / 255);
		p[1] = (unsigned char) ((g * a + p[1] * ia) / 255);
		p[2] = (unsigned char) ((r * a + p[2] * ia) / 255);
		p[3] = (unsigned char) ((a * 255 + p[3] * ia) / 255);
		p += 4;
	}
}

static void buf_rect(struct buf *b, int x0, int y0, int x1, int y1,
		unsigned int argb)
{
	int y;

	for (y = y0; y < y1; y++)
		buf_span(b, x0, x1, y, argb);
}

/* nsfb_plot_polygon stand-in: the baseline uses it for wide strokes only, and
 * always with a convex quad, so a plain non-zero scan of four edges matches
 * what libnsfb does closely enough for timing. */
static void buf_polygon(struct buf *b, const int *p, unsigned int n,
		unsigned int argb)
{
	int ymin = p[1], ymax = p[1];
	unsigned int i;
	int y;

	for (i = 1; i < n; i++) {
		if (p[i * 2 + 1] < ymin) ymin = p[i * 2 + 1];
		if (p[i * 2 + 1] > ymax) ymax = p[i * 2 + 1];
	}
	if (ymin < 0) ymin = 0;
	if (ymax > b->h) ymax = b->h;

	for (y = ymin; y < ymax; y++) {
		float xs[16];
		unsigned int nx = 0;
		unsigned int j;
		float yc = (float) y + 0.5f;

		for (i = 0; i < n && nx < 16; i++) {
			unsigned int k = (i + 1) % n;
			float y0 = (float) p[i * 2 + 1], y1 = (float) p[k * 2 + 1];
			float lo = y0 < y1 ? y0 : y1;
			float hi = y0 < y1 ? y1 : y0;

			if (lo <= yc && yc < hi) {
				float x0 = (float) p[i * 2], x1 = (float) p[k * 2];
				xs[nx++] = x0 + (yc - y0) * (x1 - x0) / (y1 - y0);
			}
		}
		for (i = 1; i < nx; i++) {
			float key = xs[i];
			int m = (int) i - 1;
			while (m >= 0 && xs[m] > key) {
				xs[m + 1] = xs[m];
				m--;
			}
			xs[m + 1] = key;
		}
		for (j = 0; j + 1 < nx; j += 2)
			buf_span(b, (int) (xs[j] + 0.5f),
					(int) (xs[j + 1] + 0.5f), y, argb);
	}
}

/* ------------------------------------------------- BASE: the current path */

/* Transcribed from framebuffer_plot_path(). Same 12-step bezier flattening,
 * same float edge list, same O(height x edges) crossing scan, same
 * insertion sort per scanline. */
static void base_plot_path(struct buf *buf, const float *p, unsigned int n,
		const float transform[6], unsigned int fill_argb,
		unsigned int stroke_argb, int pen_width, int even_odd)
{
	unsigned int i;
	int *pts = NULL;
	unsigned int npts = 0, cap = 0;
	float cx = 0.0f, cy = 0.0f, sx = 0.0f, sy = 0.0f;
	float *fed = NULL;
	unsigned int fned = 0, fecap = 0;
	float fpx = 0.0f, fpy = 0.0f, fsx = 0.0f, fsy = 0.0f;
	int fhavep = 0;
	int do_fill = ((fill_argb >> 24) & 0xff) != 0;

#define TFX(X, Y) (transform[0] * (X) + transform[2] * (Y) + transform[4])
#define TFY(X, Y) (transform[1] * (X) + transform[3] * (Y) + transform[5])

	if (p == NULL || n == 0)
		return;

#define FEDGE(IX, IY) do {                                              \
		float nx_ = (IX), ny_ = (IY);                           \
		if (fhavep && (fpx != nx_ || fpy != ny_)) {             \
			if (fned + 1 > fecap) {                         \
				unsigned int nc = fecap ? fecap * 2 : 64; \
				float *np = realloc(fed,                \
						nc * 4 * sizeof(float)); \
				if (np == NULL) { free(pts); free(fed); return; } \
				fed = np; fecap = nc;                   \
			}                                               \
			fed[fned * 4] = fpx;                            \
			fed[fned * 4 + 1] = fpy;                        \
			fed[fned * 4 + 2] = nx_;                        \
			fed[fned * 4 + 3] = ny_;                        \
			fned++;                                         \
		}                                                       \
		fpx = nx_; fpy = ny_; fhavep = 1;                       \
	} while (0)

#define ADDP(PX, PY) do {                                               \
		if (npts + 1 > cap) {                                   \
			unsigned int nc = cap ? cap * 2 : 64;           \
			int *np = realloc(pts, nc * 2 * sizeof(int));   \
			if (np == NULL) { free(pts); free(fed); return; } \
			pts = np; cap = nc;                             \
		}                                                       \
		pts[npts * 2] = (int) ((PX) + 0.5f);                    \
		pts[npts * 2 + 1] = (int) ((PY) + 0.5f);                \
		npts++;                                                 \
		if (do_fill) FEDGE((PX), (PY));                         \
	} while (0)

#define FLUSH() do {                                                    \
		if (npts >= 2 && ((stroke_argb >> 24) & 0xff) &&        \
				pen_width > 0) {                        \
			unsigned int k;                                 \
			for (k = 0; k + 1 < npts; k++) {                \
				int x0 = pts[k * 2], y0 = pts[k * 2 + 1]; \
				int x1 = pts[(k + 1) * 2];              \
				int y1 = pts[(k + 1) * 2 + 1];          \
				if (pen_width > 1) {                    \
					float dx = (float) (x1 - x0);   \
					float dy = (float) (y1 - y0);   \
					float len = sqrtf(dx * dx + dy * dy); \
					float half = pen_width / 2.0f;  \
					int quad[8];                    \
					if (len < 0.001f) {             \
						buf_rect(buf,           \
							x0 - pen_width / 2, \
							y0 - pen_width / 2, \
							x0 - pen_width / 2 + pen_width, \
							y0 - pen_width / 2 + pen_width, \
							stroke_argb);   \
						continue;               \
					}                               \
					{                               \
					float nx = -dy / len * half;    \
					float ny = dx / len * half;     \
					quad[0] = (int) (x0 + nx + 0.5f); \
					quad[1] = (int) (y0 + ny + 0.5f); \
					quad[2] = (int) (x1 + nx + 0.5f); \
					quad[3] = (int) (y1 + ny + 0.5f); \
					quad[4] = (int) (x1 - nx + 0.5f); \
					quad[5] = (int) (y1 - ny + 0.5f); \
					quad[6] = (int) (x0 - nx + 0.5f); \
					quad[7] = (int) (y0 - ny + 0.5f); \
					buf_polygon(buf, quad, 4, stroke_argb); \
					}                               \
					if (k + 2 < npts)               \
						buf_rect(buf,           \
							x1 - pen_width / 2, \
							y1 - pen_width / 2, \
							x1 - pen_width / 2 + pen_width, \
							y1 - pen_width / 2 + pen_width, \
							stroke_argb);   \
					continue;                       \
				}                                       \
				/* 1px: a Bresenham line, approximated  \
				 * here by the same quad at width 1 --  \
				 * cost is dominated by the fill. */    \
				{                                       \
					int quad[8];                    \
					quad[0] = x0; quad[1] = y0;     \
					quad[2] = x1; quad[3] = y1;     \
					quad[4] = x1 + 1; quad[5] = y1 + 1; \
					quad[6] = x0 + 1; quad[7] = y0 + 1; \
					buf_polygon(buf, quad, 4, stroke_argb); \
				}                                       \
			}                                               \
		}                                                       \
		npts = 0;                                               \
	} while (0)

	for (i = 0; i < n; ) {
		if (p[i] == svgtiny_PATH_MOVE) {
			FLUSH();
			if (do_fill && fhavep)
				FEDGE(fsx, fsy);
			cx = TFX(p[i + 1], p[i + 2]);
			cy = TFY(p[i + 1], p[i + 2]);
			sx = cx; sy = cy;
			fhavep = 0;
			ADDP(cx, cy);
			fsx = cx; fsy = cy;
			i += 3;
		} else if (p[i] == svgtiny_PATH_LINE) {
			cx = TFX(p[i + 1], p[i + 2]);
			cy = TFY(p[i + 1], p[i + 2]);
			ADDP(cx, cy);
			i += 3;
		} else if (p[i] == svgtiny_PATH_BEZIER) {
			float x0 = cx, y0 = cy;
			float x1 = TFX(p[i + 1], p[i + 2]);
			float y1 = TFY(p[i + 1], p[i + 2]);
			float x2 = TFX(p[i + 3], p[i + 4]);
			float y2 = TFY(p[i + 3], p[i + 4]);
			float x3 = TFX(p[i + 5], p[i + 6]);
			float y3 = TFY(p[i + 5], p[i + 6]);
			int step;
			const int STEPS = 12;

			for (step = 1; step <= STEPS; step++) {
				float u = (float) step / STEPS;
				float v = 1.0f - u;
				float bx = v * v * v * x0 + 3 * v * v * u * x1 +
					3 * v * u * u * x2 + u * u * u * x3;
				float by = v * v * v * y0 + 3 * v * v * u * y1 +
					3 * v * u * u * y2 + u * u * u * y3;
				ADDP(bx, by);
			}
			cx = x3; cy = y3;
			i += 7;
		} else if (p[i] == svgtiny_PATH_CLOSE) {
			ADDP(sx, sy);
			FLUSH();
			cx = sx; cy = sy;
			i += 1;
		} else {
			break;
		}
	}
	FLUSH();
	if (do_fill && fhavep)
		FEDGE(fsx, fsy);

	if (do_fill && fned > 1) {
		int ymin, ymax;
		float fymin, fymax;
		float *xs;
		unsigned int k;

		fymin = fymax = fed[1];
		for (k = 0; k < fned; k++) {
			float a = fed[k * 4 + 1], b = fed[k * 4 + 3];
			if (a < fymin) fymin = a;
			if (b < fymin) fymin = b;
			if (a > fymax) fymax = a;
			if (b > fymax) fymax = b;
		}
		ymin = (int) floorf(fymin);
		ymax = (int) ceilf(fymax);
		if (ymax - ymin > 8192)
			ymax = ymin + 8192;

		xs = malloc(fned * (sizeof(float) + sizeof(int)));
		if (xs != NULL) {
			int *dir = (int *) (xs + fned);
			int y;

			for (y = ymin; y < ymax; y++) {
				unsigned int nx = 0;
				int m, wind;
				float yc = (float) y + 0.5f;

				for (k = 0; k < fned; k++) {
					float ex0 = fed[k * 4], ey0 = fed[k * 4 + 1];
					float ex1 = fed[k * 4 + 2], ey1 = fed[k * 4 + 3];
					float lo = (ey0 < ey1) ? ey0 : ey1;
					float hi = (ey0 < ey1) ? ey1 : ey0;

					if (lo <= yc && yc < hi) {
						xs[nx] = ex0 + (yc - ey0) *
							(ex1 - ex0) / (ey1 - ey0);
						dir[nx] = (ey1 > ey0) ? 1 : -1;
						nx++;
					}
				}
				for (k = 1; k < nx; k++) {
					float key = xs[k];
					int kd = dir[k];
					m = (int) k - 1;
					while (m >= 0 && xs[m] > key) {
						xs[m + 1] = xs[m];
						dir[m + 1] = dir[m];
						m--;
					}
					xs[m + 1] = key;
					dir[m + 1] = kd;
				}
				wind = 0;
				for (k = 0; k < nx; k++) {
					int in = even_odd ? ((k & 1) != 0)
							  : (wind != 0);
					if (k > 0 && in) {
						int px0 = (int) (xs[k - 1] + 0.5f);
						int px1 = (int) (xs[k] + 0.5f);
						if (px1 <= px0)
							px1 = px0 + 1;
						buf_span(buf, px0, px1, y, fill_argb);
					}
					wind += dir[k];
				}
			}
			free(xs);
		}
	}
	free(pts);
	free(fed);

#undef TFX
#undef TFY
#undef ADDP
#undef FEDGE
#undef FLUSH
}

/* --------------------------------------------------------- PVG: plutovg */

static void pvg_plot_path(plutovg_canvas_t *cv, const float *p, unsigned int n,
		unsigned int fill_argb, unsigned int stroke_argb,
		float pen_width, int even_odd)
{
	unsigned int i;

	if (p == NULL || n == 0)
		return;

	plutovg_canvas_new_path(cv);
	for (i = 0; i < n; ) {
		if (p[i] == svgtiny_PATH_MOVE) {
			plutovg_canvas_move_to(cv, p[i + 1], p[i + 2]);
			i += 3;
		} else if (p[i] == svgtiny_PATH_LINE) {
			plutovg_canvas_line_to(cv, p[i + 1], p[i + 2]);
			i += 3;
		} else if (p[i] == svgtiny_PATH_BEZIER) {
			plutovg_canvas_cubic_to(cv, p[i + 1], p[i + 2],
					p[i + 3], p[i + 4],
					p[i + 5], p[i + 6]);
			i += 7;
		} else if (p[i] == svgtiny_PATH_CLOSE) {
			plutovg_canvas_close_path(cv);
			i += 1;
		} else {
			break;
		}
	}

	if (((fill_argb >> 24) & 0xff) != 0) {
		plutovg_canvas_set_fill_rule(cv, even_odd ?
				PLUTOVG_FILL_RULE_EVEN_ODD :
				PLUTOVG_FILL_RULE_NON_ZERO);
		plutovg_canvas_set_rgba(cv,
				((fill_argb >> 16) & 0xff) / 255.0f,
				((fill_argb >> 8) & 0xff) / 255.0f,
				(fill_argb & 0xff) / 255.0f,
				((fill_argb >> 24) & 0xff) / 255.0f);
		plutovg_canvas_fill_preserve(cv);
	}
	if (((stroke_argb >> 24) & 0xff) != 0 && pen_width > 0.0f) {
		plutovg_canvas_set_line_width(cv, pen_width);
		plutovg_canvas_set_rgba(cv,
				((stroke_argb >> 16) & 0xff) / 255.0f,
				((stroke_argb >> 8) & 0xff) / 255.0f,
				(stroke_argb & 0xff) / 255.0f,
				((stroke_argb >> 24) & 0xff) / 255.0f);
		plutovg_canvas_stroke_preserve(cv);
	}
}

/* --------------------------------------------------------------- driver */

/* svgtiny colours are 0x00BBGGRR on this build (see the non-__riscos__ macros
 * in svgtiny.h); fold in the shape's straight alpha and hand back 0xAARRGGBB. */
static unsigned int shape_argb(svgtiny_colour c, unsigned char opacity)
{
	if (c == svgtiny_TRANSPARENT)
		return 0;
	return ((unsigned int) opacity << 24) |
		((unsigned int) svgtiny_RED(c) << 16) |
		((unsigned int) svgtiny_GREEN(c) << 8) |
		(unsigned int) svgtiny_BLUE(c);
}

int main(int argc, char **argv)
{
	struct svgtiny_diagram *diagram;
	char *src;
	size_t len;
	svgtiny_code code;
	unsigned int i;
	int w = 64, h = 64, iters = 2000;
	int rep;
	float transform[6];
	struct buf base;
	plutovg_surface_t *surf;
	plutovg_canvas_t *cv;
	double t0, t_base, t_pvg;
	char out[512];
	const char *stem;

	if (argc < 2) {
		printf("usage: vgbench <file.svg> [w h iters]\n");
		return 1;
	}
	if (argc >= 4) {
		w = atoi(argv[2]);
		h = atoi(argv[3]);
	}
	if (argc >= 5)
		iters = atoi(argv[4]);

	src = readall(argv[1], &len);
	if (src == NULL) {
		printf("cannot read %s\n", argv[1]);
		return 1;
	}

	diagram = svgtiny_create();
	if (diagram == NULL)
		return 1;

	t0 = now_ms();
	code = svgtiny_parse(diagram, src, len, argv[1], w, h);
	{
		double t_parse = now_ms() - t0;

		if (code != svgtiny_OK) {
			printf("%s: parse failed code=%d\n", argv[1], (int) code);
			return 1;
		}
		printf("%-28s %3dx%-3d shapes=%-4u parse=%.2fms  ",
				argv[1], w, h, diagram->shape_count, t_parse);
	}

	/* Scale the diagram's intrinsic box onto the requested raster, the way
	 * svg.c builds `transform` from the layout box. */
	transform[0] = diagram->width ? (float) w / diagram->width : 1.0f;
	transform[1] = 0.0f;
	transform[2] = 0.0f;
	transform[3] = diagram->height ? (float) h / diagram->height : 1.0f;
	transform[4] = 0.0f;
	transform[5] = 0.0f;

	base.w = w;
	base.h = h;
	base.stride = w * 4;
	base.data = calloc(1, (size_t) base.stride * h);

	surf = plutovg_surface_create(w, h);
	cv = plutovg_canvas_create(surf);

	/* --- current pipeline ------------------------------------------- */
	t0 = now_ms();
	for (rep = 0; rep < iters; rep++) {
		buf_clear(&base);
		for (i = 0; i != diagram->shape_count; i++) {
			struct svgtiny_shape *s = &diagram->shape[i];

			if (s->path == NULL)
				continue;
			base_plot_path(&base, s->path, s->path_length,
					transform,
					shape_argb(s->fill, s->fill_opacity),
					shape_argb(s->stroke, s->stroke_opacity),
					s->stroke_width,
					s->fill_even_odd);
		}
	}
	t_base = now_ms() - t0;

	/* --- plutovg ----------------------------------------------------- */
	t0 = now_ms();
	for (rep = 0; rep < iters; rep++) {
		plutovg_matrix_t m;

		memset(plutovg_surface_get_data(surf), 0, (size_t) w * 4 * h);
		plutovg_canvas_set_matrix(cv, NULL);
		plutovg_matrix_init(&m, transform[0], transform[1],
				transform[2], transform[3],
				transform[4], transform[5]);
		plutovg_canvas_set_matrix(cv, &m);
		for (i = 0; i != diagram->shape_count; i++) {
			struct svgtiny_shape *s = &diagram->shape[i];

			if (s->path == NULL)
				continue;
			pvg_plot_path(cv, s->path, s->path_length,
					shape_argb(s->fill, s->fill_opacity),
					shape_argb(s->stroke, s->stroke_opacity),
					(float) s->stroke_width,
					s->fill_even_odd);
		}
	}
	t_pvg = now_ms() - t0;

	printf("base=%.3fms/frame  pvg=%.3fms/frame  ratio=%.2fx %s\n",
			t_base / iters, t_pvg / iters,
			t_pvg > 0 ? t_base / t_pvg : 0.0,
			t_pvg < t_base ? "(pvg faster)" : "(base faster)");

	/* PNGs for the eyeball test */
	stem = strrchr(argv[1], '/');
	stem = stem ? stem + 1 : argv[1];
	snprintf(out, sizeof out, "vgout/%s.base.png", stem);
	{
		plutovg_surface_t *bs = plutovg_surface_create_for_data(
				base.data, w, h, base.stride);
		plutovg_surface_write_to_png(bs, out);
		plutovg_surface_destroy(bs);
	}
	snprintf(out, sizeof out, "vgout/%s.pvg.png", stem);
	plutovg_surface_write_to_png(surf, out);

	plutovg_canvas_destroy(cv);
	plutovg_surface_destroy(surf);
	svgtiny_free(diagram);
	free(src);
	free(base.data);
	return 0;
}
