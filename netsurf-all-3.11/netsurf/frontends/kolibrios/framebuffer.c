/*
 * Copyright 2008 Vincent Sanders <vince@simtec.co.uk>
 *
 * Framebuffer interface
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>
#include <libnsfb_event.h>
#include <libnsfb_cursor.h>

#include <plutovg.h>

#include "utils/utils.h"
#include "utils/log.h"
#include "utils/nsoption.h"
#include "utils/utf8.h"
#include "netsurf/browser_window.h"
#include "netsurf/plotters.h"
#include "netsurf/bitmap.h"
#include "desktop/gui_internal.h"

#include "kolibrios/gui.h"
#include "kolibrios/fbtk.h"
#include "kolibrios/framebuffer.h"
#include "kolibrios/font.h"
#include "kolibrios/bitmap.h"

#include "kolibrios/kolibri_prof.h"
#include "kolibrios/kolibri_split.h"
#include "kolibrios/offscreen.h"

/* netsurf framebuffer library handle */
static nsfb_t *nsfb;

/* The on-screen surface, as opposed to whatever framebuffer_set_surface() has
 * temporarily swapped in for a thumbnail or an off-screen effect. Kept so a
 * surface that is freed while it is still the current one can be replaced by
 * something live instead of leaving the plotters pointed at free()d memory. */
static nsfb_t *fb_screen_nsfb;


/**
 * \brief Sets a clip rectangle for subsequent plot operations.
 *
 * \param ctx The current redraw context.
 * \param clip The rectangle to limit all subsequent plot
 *              operations within.
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_clip(const struct redraw_context *ctx, const struct rect *clip)
{
	nsfb_bbox_t nsfb_clip;
	uint64_t t0 = nsk_prof_begin();
	nsfb_clip.x0 = clip->x0;
	nsfb_clip.y0 = clip->y0;
	nsfb_clip.x1 = clip->x1;
	nsfb_clip.y1 = clip->y1;

	if (!nsfb_plot_set_clip(nsfb, &nsfb_clip)) {
		/* The area lies entirely off the framebuffer. libnsfb reports
		 * that as a failure and KEEPS the previous clip, so the caller
		 * cannot just ignore it -- the plots that follow would be drawn
		 * against the old, larger clip. Clipping to nothing is not an
		 * error though, it only means nothing is visible: install an
		 * empty clip instead and report success.
		 *
		 * Failing here poisoned unrelated content. Plots are queued in
		 * the knockout buffer, and whichever plot triggers the flush
		 * gets handed the first error of the whole replay -- so
		 * bbc.com's off-canvas menu panel (clipped to x<0 while hidden)
		 * made the masthead logo's path plot "fail", and svg_redraw()
		 * abandons an image on a failed plot, leaving the broken-object
		 * placeholder in place of the BBC logo. */
		nsfb_clip.x0 = nsfb_clip.y0 = 0;
		nsfb_clip.x1 = nsfb_clip.y1 = 0;
		nsfb_plot_set_clip(nsfb, &nsfb_clip);
	}
	nsk_prof_end(NSK_PROF_PLOT_CLIP, t0);
	return NSERROR_OK;
}


/**
 * Plots an arc
 *
 * plot an arc segment around (x,y), anticlockwise from angle1
 *  to angle2. Angles are measured anticlockwise from
 *  horizontal, in degrees.
 *
 * \param ctx The current redraw context.
 * \param style Style controlling the arc plot.
 * \param x The x coordinate of the arc.
 * \param y The y coordinate of the arc.
 * \param radius The radius of the arc.
 * \param angle1 The start angle of the arc.
 * \param angle2 The finish angle of the arc.
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_arc(const struct redraw_context *ctx,
	       const plot_style_t *style,
	       int x, int y, int radius, int angle1, int angle2)
{
	if (!nsfb_plot_arc(nsfb, x, y, radius, angle1, angle2, style->fill_colour)) {
		return NSERROR_INVALID;
	}
	return NSERROR_OK;
}


/**
 * Plots a circle
 *
 * Plot a circle centered on (x,y), which is optionally filled.
 *
 * \param ctx The current redraw context.
 * \param style Style controlling the circle plot.
 * \param x x coordinate of circle centre.
 * \param y y coordinate of circle centre.
 * \param radius circle radius.
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_disc(const struct redraw_context *ctx,
		const plot_style_t *style,
		int x, int y, int radius)
{
	nsfb_bbox_t ellipse;
	ellipse.x0 = x - radius;
	ellipse.y0 = y - radius;
	ellipse.x1 = x + radius;
	ellipse.y1 = y + radius;

	if (style->fill_type != PLOT_OP_TYPE_NONE) {
		nsfb_plot_ellipse_fill(nsfb, &ellipse, style->fill_colour);
	}

	if (style->stroke_type != PLOT_OP_TYPE_NONE) {
		nsfb_plot_ellipse(nsfb, &ellipse, style->stroke_colour);
	}
	return NSERROR_OK;
}


/**
 * Plots a line
 *
 * plot a line from (x0,y0) to (x1,y1). Coordinates are at
 *  centre of line width/thickness.
 *
 * \param ctx The current redraw context.
 * \param style Style controlling the line plot.
 * \param line A rectangle defining the line to be drawn
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_line(const struct redraw_context *ctx,
		const plot_style_t *style,
		const struct rect *line)
{
	nsfb_bbox_t rect;
	nsfb_plot_pen_t pen;
	uint64_t t0 = nsk_prof_begin();

	rect.x0 = line->x0;
	rect.y0 = line->y0;
	rect.x1 = line->x1;
	rect.y1 = line->y1;

	if (style->stroke_type != PLOT_OP_TYPE_NONE) {

		if (style->stroke_type == PLOT_OP_TYPE_DOT) {
			pen.stroke_type = NFSB_PLOT_OPTYPE_PATTERN;
			pen.stroke_pattern = 0xAAAAAAAA;
		} else if (style->stroke_type == PLOT_OP_TYPE_DASH) {
			pen.stroke_type = NFSB_PLOT_OPTYPE_PATTERN;
			pen.stroke_pattern = 0xF0F0F0F0;
		} else {
			pen.stroke_type = NFSB_PLOT_OPTYPE_SOLID;
		}

		pen.stroke_colour = style->stroke_colour;
		pen.stroke_width = plot_style_fixed_to_int(style->stroke_width);
		nsfb_plot_line(nsfb, &rect, &pen);
	}

	nsk_prof_end(NSK_PROF_PLOT_LINE, t0);
	return NSERROR_OK;
}


/**
 * Plots a rectangle.
 *
 * The rectangle can be filled an outline or both controlled
 *  by the plot style The line can be solid, dotted or
 *  dashed. Top left corner at (x0,y0) and rectangle has given
 *  width and height.
 *
 * \param ctx The current redraw context.
 * \param style Style controlling the rectangle plot.
 * \param nsrect A rectangle defining the line to be drawn
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_rectangle(const struct redraw_context *ctx,
		     const plot_style_t *style,
		     const struct rect *nsrect)
{
	uint64_t t0 = nsk_prof_begin();
	nsfb_bbox_t rect;
	bool dotted = false;
	bool dashed = false;

	rect.x0 = nsrect->x0;
	rect.y0 = nsrect->y0;
	rect.x1 = nsrect->x1;
	rect.y1 = nsrect->y1;

	if (style->fill_type != PLOT_OP_TYPE_NONE) {
		/* NetSurf colours carry an *inverse* alpha in the top byte
		 * (0 = opaque); libnsfb's fill expects straight alpha
		 * (0xFF = opaque) and blends translucent colours over the
		 * framebuffer. Flip the byte; skip fully transparent fills. */
		colour c = style->fill_colour;
		unsigned inva = (c >> 24) & 0xff;

		/* Fast mode: no semi-transparent fill anywhere. This is the
		 * one place worth doing it -- libnsfb's fill takes a
		 * per-pixel nsfb_plot_ablend() loop for a translucent colour
		 * and a 16-way unrolled store for an opaque one, so rounding
		 * the alpha to an end is the difference between the two.
		 *
		 * Rounded rather than forced opaque: a faint rgba() tint
		 * carries nothing and disappears, while a heavy scrim -- the
		 * thing that makes white text over a photo readable -- is the
		 * half that survives. Forcing everything opaque instead would
		 * turn every 10% wash into a solid slab over the page.
		 *
		 * Box shadows do come through here translucent, but fast mode
		 * drops them before they ever reach a plotter. */
		if (nsoption_bool(fast_mode) && inva != 0) {
			inva = (inva < 128) ? 0 : 255;
		}

		if (inva < 255) {
			nsfb_plot_rectangle_fill(nsfb, &rect,
					(c & 0xffffff) |
					((255u - inva) << 24));
		}
	}

	if (style->stroke_type != PLOT_OP_TYPE_NONE) {
		if (style->stroke_type == PLOT_OP_TYPE_DOT) {
			dotted = true;
		}

		if (style->stroke_type == PLOT_OP_TYPE_DASH) {
			dashed = true;
		}

		nsfb_plot_rectangle(nsfb, &rect,
				plot_style_fixed_to_int(style->stroke_width),
				style->stroke_colour, dotted, dashed);
	}
	nsk_prof_end(NSK_PROF_PLOT_FILL, t0);
	return NSERROR_OK;
}


/**
 * Plot a polygon
 *
 * Plots a filled polygon with straight lines between
 * points. The lines around the edge of the ploygon are not
 * plotted. The polygon is filled with the non-zero winding
 * rule.
 *
 * \param ctx The current redraw context.
 * \param style Style controlling the polygon plot.
 * \param p verticies of polygon
 * \param n number of verticies.
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_polygon(const struct redraw_context *ctx,
		   const plot_style_t *style,
		   const int *p,
		   unsigned int n)
{
	if (!nsfb_plot_polygon(nsfb, p, n, style->fill_colour)) {
		return NSERROR_INVALID;
	}
	return NSERROR_OK;
}


/* ---------------------------------------------------------------------------
 * Vector path plotting, on plutovg.
 *
 * What was here before was a hand-rolled rasteriser: beziers flattened to 12
 * line segments, an O(height x edges) crossing scan with an insertion sort per
 * scanline, and strokes drawn as one quad per segment with a square dropped on
 * each joint. It had no anti-aliasing and no real joins or caps. The host
 * benchmark (hosttools/build-vgbench.sh, which runs both rasterisers over the
 * same libsvgtiny shape list) puts plutovg between 2.4x and 6x faster on
 * fills, WITH anti-aliasing, from a 24px icon to a 256px illustration.
 *
 * plutovg drives FreeType's `ftgrays` cell rasteriser, which is integer fixed
 * point throughout -- so none of this leans on the port's single-precision
 * libm, which has caught us before (see the fmodf note in libsvgtiny).
 *
 * The one place plutovg is dearer is stroking, because it offsets the contour
 * properly instead of stamping quads: on a 17-shape illustration with
 * `stroke-width:1.25` on most paths it costs about 2.5x what the old code did.
 * That buys output which was previously just wrong, and it only bites on
 * stroke-heavy artwork.
 *
 * Why this renders off-screen and blits rather than drawing straight into the
 * framebuffer: it cannot draw straight into it. plutovg's surfaces are
 * premultiplied ARGB32, laid out in memory as [B,G,R,A]. This port's surface
 * is laid out as [00,B,G,R] -- ColibriOS fn65 wants 0x00RRGGBB and libnsfb
 * blits it from a one-byte offset, see the comment on colour_to_pixel() in
 * libnsfb/src/plot/32bpp-xbgr8888.c. Those differ by a byte ROTATION, and the
 * slot plutovg puts alpha in is the slot the screen keeps red in, so no
 * permutation of the colours handed to plutovg can reconcile them. Rasterise
 * into plutovg's own buffer, convert, and let libnsfb blit -- which also makes
 * this correct for every other surface depth for free.
 */

/**
 * 255 * 65536 / a, for undoing plutovg's premultiplied alpha without a
 * division per channel per pixel. Index 0 is never used.
 */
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


/**
 * Scratch surface the paths are rasterised into.
 *
 * Grow-only and kept between calls: a page redraw plots hundreds of paths, and
 * most are small icons, so this settles almost immediately on a size that fits
 * them all and stops allocating.
 */
static struct {
	plutovg_surface_t *surface;
	plutovg_canvas_t *canvas;
	int width, height;
} fb_vg;


/**
 * Release the scratch surface.
 */
static void framebuffer_vg_fini(void)
{
	if (fb_vg.canvas != NULL) {
		plutovg_canvas_destroy(fb_vg.canvas);
		plutovg_surface_destroy(fb_vg.surface);
	}
	memset(&fb_vg, 0, sizeof fb_vg);
}


/**
 * Get a scratch canvas at least w x h, cleared over that region.
 */
static plutovg_canvas_t *framebuffer_vg_scratch(int w, int h)
{
	if (fb_vg.canvas == NULL || fb_vg.width < w || fb_vg.height < h) {
		int nw = fb_vg.width > w ? fb_vg.width : w;
		int nh = fb_vg.height > h ? fb_vg.height : h;

		framebuffer_vg_fini();

		fb_vg.surface = plutovg_surface_create(nw, nh);
		if (fb_vg.surface == NULL) {
			return NULL;
		}
		fb_vg.canvas = plutovg_canvas_create(fb_vg.surface);
		if (fb_vg.canvas == NULL) {
			plutovg_surface_destroy(fb_vg.surface);
			fb_vg.surface = NULL;
			return NULL;
		}
		fb_vg.width = nw;
		fb_vg.height = nh;
	} else {
		/* Reused: clear only the rows this path will touch.
		 * plutovg_surface_clear() would wipe the whole scratch, which
		 * after a big illustration is far larger than the next icon. */
		unsigned char *data = plutovg_surface_get_data(fb_vg.surface);
		int stride = plutovg_surface_get_stride(fb_vg.surface);
		int y;

		for (y = 0; y < h; y++) {
			memset(data + (size_t) y * stride, 0,
					(size_t) w * 4);
		}
	}

	return fb_vg.canvas;
}


/**
 * Set the plutovg paint colour from a NetSurf colour.
 *
 * NetSurf colours are 0xIIBBGGRR, where the top byte is an INVERSE alpha
 * (0 = opaque).
 */
static void framebuffer_vg_colour(plutovg_canvas_t *cv, colour c)
{
	unsigned int inva = ((unsigned int) c >> 24) & 0xff;

	plutovg_canvas_set_rgba(cv,
			((unsigned int) c & 0xff) / 255.0f,
			(((unsigned int) c >> 8) & 0xff) / 255.0f,
			(((unsigned int) c >> 16) & 0xff) / 255.0f,
			(255u - inva) / 255.0f);
}


/**
 * Set the plutovg paint from a NetSurf gradient.
 *
 * The gradient's geometry is in its own space and `transform` maps that into
 * the path's space, which is exactly the split plutovg's paint matrix wants --
 * the canvas matrix (holding the path transform) composes on top, so nothing
 * has to be resolved here.
 */
static void framebuffer_vg_gradient(plutovg_canvas_t *cv,
		const plot_gradient_t *g)
{
	plutovg_gradient_stop_t stops[16];
	plutovg_spread_method_t spread;
	plutovg_matrix_t m;
	unsigned int n = g->stop_count, i;

	if (n > (sizeof(stops) / sizeof(stops[0])))
		n = sizeof(stops) / sizeof(stops[0]);

	for (i = 0; i < n; i++) {
		colour c = g->stops[i].color;

		stops[i].offset = g->stops[i].offset;
		plutovg_color_init_rgba(&stops[i].color,
				((unsigned int) c & 0xff) / 255.0f,
				(((unsigned int) c >> 8) & 0xff) / 255.0f,
				(((unsigned int) c >> 16) & 0xff) / 255.0f,
				g->stops[i].alpha / 255.0f);
	}

	switch (g->spread) {
	case PLOT_GRADIENT_SPREAD_REFLECT:
		spread = PLUTOVG_SPREAD_METHOD_REFLECT;
		break;
	case PLOT_GRADIENT_SPREAD_REPEAT:
		spread = PLUTOVG_SPREAD_METHOD_REPEAT;
		break;
	default:
		spread = PLUTOVG_SPREAD_METHOD_PAD;
		break;
	}

	plutovg_matrix_init(&m, g->transform[0], g->transform[1],
			g->transform[2], g->transform[3],
			g->transform[4], g->transform[5]);

	if (g->type == PLOT_GRADIENT_RADIAL) {
		/* The focal circle has no radius of its own in SVG 1.1; a
		 * zero focal radius is what makes the ramp start at a point. */
		plutovg_canvas_set_radial_gradient(cv, g->x0, g->y0, g->r,
				g->x1, g->y1, 0.0f, spread, stops, (int) n, &m);
	} else {
		plutovg_canvas_set_linear_gradient(cv, g->x0, g->y0,
				g->x1, g->y1, spread, stops, (int) n, &m);
	}
}


/**
 * Device-space bounding box of a path, conservatively.
 *
 * Bezier control points are included rather than the curve being solved, which
 * can only ever overestimate -- the hull of the control points contains the
 * curve. Costing a few spare pixels of scratch buffer is the right trade
 * against evaluating every curve twice.
 */
static void framebuffer_vg_bbox(const float *p, unsigned int n,
		const float transform[6], float *x0, float *y0,
		float *x1, float *y1)
{
	unsigned int i;
	bool first = true;

#define TFX(X, Y) (transform[0] * (X) + transform[2] * (Y) + transform[4])
#define TFY(X, Y) (transform[1] * (X) + transform[3] * (Y) + transform[5])
#define SEEN(PX, PY) do {                                               \
		float dx_ = TFX((PX), (PY));                            \
		float dy_ = TFY((PX), (PY));                            \
		if (first) {                                            \
			*x0 = *x1 = dx_;                                \
			*y0 = *y1 = dy_;                                \
			first = false;                                  \
		} else {                                                \
			if (dx_ < *x0) *x0 = dx_;                       \
			if (dx_ > *x1) *x1 = dx_;                       \
			if (dy_ < *y0) *y0 = dy_;                       \
			if (dy_ > *y1) *y1 = dy_;                       \
		}                                                       \
	} while (0)

	*x0 = *y0 = *x1 = *y1 = 0.0f;

	for (i = 0; i < n; ) {
		if (p[i] == PLOTTER_PATH_MOVE ||
				p[i] == PLOTTER_PATH_LINE) {
			SEEN(p[i + 1], p[i + 2]);
			i += 3;
		} else if (p[i] == PLOTTER_PATH_BEZIER) {
			SEEN(p[i + 1], p[i + 2]);
			SEEN(p[i + 3], p[i + 4]);
			SEEN(p[i + 5], p[i + 6]);
			i += 7;
		} else if (p[i] == PLOTTER_PATH_CLOSE) {
			i += 1;
		} else {
			break;
		}
	}

#undef TFX
#undef TFY
#undef SEEN
}


/** Feed one NetSurf path element array into a plutovg canvas. */
static void framebuffer_vg_build(plutovg_canvas_t *cv, const float *p,
		unsigned int n)
{
	unsigned int i;

	plutovg_canvas_new_path(cv);
	for (i = 0; i < n; ) {
		if (p[i] == PLOTTER_PATH_MOVE) {
			plutovg_canvas_move_to(cv, p[i + 1], p[i + 2]);
			i += 3;
		} else if (p[i] == PLOTTER_PATH_LINE) {
			plutovg_canvas_line_to(cv, p[i + 1], p[i + 2]);
			i += 3;
		} else if (p[i] == PLOTTER_PATH_BEZIER) {
			plutovg_canvas_cubic_to(cv,
					p[i + 1], p[i + 2],
					p[i + 3], p[i + 4],
					p[i + 5], p[i + 6]);
			i += 7;
		} else if (p[i] == PLOTTER_PATH_CLOSE) {
			plutovg_canvas_close_path(cv);
			i += 1;
		} else {
			/* Unknown element: stop rather than run away. */
			break;
		}
	}
}


/** Bounding box of a path in its OWN units (no transform applied). */
static void framebuffer_vg_path_bbox(const float *p, unsigned int n,
		float *x0, float *y0, float *x1, float *y1)
{
	unsigned int i;

	for (i = 0; i < n; ) {
		unsigned int pts;

		if (p[i] == PLOTTER_PATH_MOVE || p[i] == PLOTTER_PATH_LINE)
			pts = 1;
		else if (p[i] == PLOTTER_PATH_BEZIER)
			pts = 3;
		else if (p[i] == PLOTTER_PATH_CLOSE)
			pts = 0;
		else
			break;
		i++;
		for (; pts > 0; pts--, i += 2) {
			if (p[i] < *x0) *x0 = p[i];
			if (p[i] > *x1) *x1 = p[i];
			if (p[i + 1] < *y0) *y0 = p[i + 1];
			if (p[i + 1] > *y1) *y1 = p[i + 1];
		}
	}
}


/**
 * Confine the canvas to the style's clip regions.
 *
 * plutovg intersects each clip with the one already in force, which is what
 * a chain of nested `clip-path`s means, so the additive regions just stack.
 * A subtractive one -- a hole punched by a `<mask>` -- has no direct
 * equivalent, so it is expressed as its own complement: an enclosing
 * rectangle with the hole as a second subpath, filled even-odd. The
 * rectangle only has to contain everything that could be painted, which the
 * plotted path's own bounding box gives.
 */
static void framebuffer_vg_clip(plutovg_canvas_t *cv,
		const plot_style_t *pstyle, const float *p, unsigned int n)
{
	unsigned int c;

	for (c = 0; c < pstyle->clip_path_count; c++) {
		const plot_clip_path_t *cp = &pstyle->clip_paths[c];

		if (cp->path == NULL || cp->path_length == 0)
			continue;

		plutovg_canvas_set_fill_rule(cv, cp->even_odd ?
				PLUTOVG_FILL_RULE_EVEN_ODD :
				PLUTOVG_FILL_RULE_NON_ZERO);
		if (cp->subtract) {
			float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
			float pad;

			framebuffer_vg_path_bbox(p, n, &x0, &y0, &x1, &y1);
			framebuffer_vg_path_bbox(cp->path, cp->path_length,
					&x0, &y0, &x1, &y1);
			if (x0 > x1 || y0 > y1)
				continue;
			pad = (x1 - x0) + (y1 - y0) + 1.0f;

			plutovg_canvas_new_path(cv);
			plutovg_canvas_move_to(cv, x0 - pad, y0 - pad);
			plutovg_canvas_line_to(cv, x1 + pad, y0 - pad);
			plutovg_canvas_line_to(cv, x1 + pad, y1 + pad);
			plutovg_canvas_line_to(cv, x0 - pad, y1 + pad);
			plutovg_canvas_close_path(cv);
			/* Append the hole as a further subpath, and read the
			 * pair even-odd so the hole comes out of the rect. */
			plutovg_canvas_set_fill_rule(cv,
					PLUTOVG_FILL_RULE_EVEN_ODD);
			{
				unsigned int i;

				for (i = 0; i < cp->path_length; ) {
					const float *q = cp->path;

					if (q[i] == PLOTTER_PATH_MOVE) {
						plutovg_canvas_move_to(cv,
							q[i + 1], q[i + 2]);
						i += 3;
					} else if (q[i] == PLOTTER_PATH_LINE) {
						plutovg_canvas_line_to(cv,
							q[i + 1], q[i + 2]);
						i += 3;
					} else if (q[i] ==
							PLOTTER_PATH_BEZIER) {
						plutovg_canvas_cubic_to(cv,
							q[i + 1], q[i + 2],
							q[i + 3], q[i + 4],
							q[i + 5], q[i + 6]);
						i += 7;
					} else if (q[i] ==
							PLOTTER_PATH_CLOSE) {
						plutovg_canvas_close_path(cv);
						i += 1;
					} else {
						break;
					}
				}
			}
		} else {
			framebuffer_vg_build(cv, cp->path, cp->path_length);
		}
		plutovg_canvas_clip(cv);
	}
}


/**
 * A plutovg surface holding a NetSurf bitmap, for a raster fill.
 *
 * The port's bitmaps are straight-alpha 0xAABBGGRR words; plutovg wants
 * premultiplied 0xAARRGGBB. Built per plot -- an SVG <image> is one shape,
 * and the bitmap behind it is cached upstream (svg_raster), so this is a
 * copy of one icon-sized raster per paint, not per pixel of the page.
 *
 * \return a surface the caller destroys, or NULL
 */
static plutovg_surface_t *framebuffer_vg_texture(const struct bitmap *bitmap)
{
	void *bm = (void *) bitmap;
	int w = guit->bitmap->get_width(bm);
	int h = guit->bitmap->get_height(bm);
	const unsigned char *src = guit->bitmap->get_buffer(bm);
	size_t sstride = guit->bitmap->get_rowstride(bm);
	bool opaque = guit->bitmap->get_opaque(bm);
	plutovg_surface_t *s;
	unsigned char *dst;
	int dstride, x, y;

	if (w <= 0 || h <= 0 || src == NULL)
		return NULL;

	s = plutovg_surface_create(w, h);
	if (s == NULL)
		return NULL;

	dst = plutovg_surface_get_data(s);
	dstride = plutovg_surface_get_stride(s);

	for (y = 0; y < h; y++) {
		const uint32_t *in = (const uint32_t *) (src +
				(size_t) y * sstride);
		uint32_t *out = (uint32_t *) (dst + (size_t) y * dstride);

		for (x = 0; x < w; x++) {
			uint32_t px = in[x];
			unsigned int a = opaque ? 255 : (px >> 24);
			unsigned int r = px & 0xff;
			unsigned int g = (px >> 8) & 0xff;
			unsigned int b = (px >> 16) & 0xff;

			if (a == 0) {
				out[x] = 0;
				continue;
			}
			if (a != 255) {
				r = (r * a + 127) / 255;
				g = (g * a + 127) / 255;
				b = (b * a + 127) / 255;
			}
			out[x] = (a << 24) | (r << 16) | (g << 8) | b;
		}
	}

	return s;
}


/**
 * Plots a path.
 *
 * Path plot consisting of cubic Bezier curves. Line and fill colour is
 *  controlled by the plot style.
 *
 * \param ctx The current redraw context.
 * \param pstyle Style controlling the path plot.
 * \param p elements of path
 * \param n nunber of elements on path
 * \param transform A transform to apply to the path.
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_path(const struct redraw_context *ctx,
		const plot_style_t *pstyle,
		const float *p,
		unsigned int n,
		const float transform[6])
{
	uint64_t t0 = nsk_prof_begin();
	plutovg_canvas_t *cv;
	plutovg_matrix_t m;
	nsfb_bbox_t clip, box;
	unsigned char *data;
	int stride, w, h, x, y;
	float bx0, by0, bx1, by1, pen, scale;
	bool ok;
	bool clipped = false;
	/* svgtiny leaves pstyle->fill_type/stroke_type unset, so gate on the
	 * colours: NS_TRANSPARENT means "no paint", and a 255 inverse-alpha
	 * means "fully transparent". */
	bool do_fill = pstyle->fill_bitmap != NULL ||
			((pstyle->fill_colour != NS_TRANSPARENT) &&
			((((unsigned) pstyle->fill_colour) >> 24) & 0xff) != 255);
	bool do_stroke = (pstyle->stroke_colour != NS_TRANSPARENT) &&
			((((unsigned) pstyle->stroke_colour) >> 24) & 0xff) != 255;

	if (p == NULL || n == 0 || (!do_fill && !do_stroke)) {
		return NSERROR_OK;
	}
	if (!nsfb_plot_get_clip(nsfb, &clip) ||
			clip.x1 <= clip.x0 || clip.y1 <= clip.y0) {
		return NSERROR_OK;
	}

	/* Device pixels per path unit, from the matrix's area factor. The pen
	 * width arrives in the path's own units. */
	{
		float det = transform[0] * transform[3] -
				transform[1] * transform[2];

		scale = sqrtf(fabsf(det));
	}
	pen = do_stroke ? plot_style_fixed_to_float(pstyle->stroke_width) : 0.0f;
	/* Below one device pixel anti-aliasing spreads the ink so thin the
	 * line all but vanishes -- brave.com's chevrons are the standing
	 * example -- so widen it back to a hairline. */
	if (do_stroke && scale > 0.0f && pen * scale < 1.0f) {
		pen = 1.0f / scale;
	}

	framebuffer_vg_bbox(p, n, transform, &bx0, &by0, &bx1, &by1);
	/* Half the pen falls outside the path, plus a pixel for the AA edge.
	 * A mitre can reach further than that; plutovg clips it to the scratch
	 * surface, which costs a clipped spike on a very sharp corner and is a
	 * better trade than sizing every buffer for the worst case. */
	{
		float pad = pen * scale / 2.0f + 1.0f;
		float fx0 = floorf(bx0 - pad), fy0 = floorf(by0 - pad);
		float fx1 = ceilf(bx1 + pad), fy1 = ceilf(by1 + pad);

		/* Clamp to the clip BEFORE converting: a bound outside the
		 * int range (a rect "to 1e10" meant to cover the plane, or a
		 * NaN from a degenerate matrix) converts to INT_MIN on x86,
		 * and the clamp below then found w <= 0 and dropped the path
		 * instead of clipping it. Comparisons with a NaN are false,
		 * so it lands on the clip edge too. */
		box.x0 = (fx0 > (float) clip.x0) ?
			 ((fx0 < (float) clip.x1) ? (int) fx0 : clip.x1) : clip.x0;
		box.y0 = (fy0 > (float) clip.y0) ?
			 ((fy0 < (float) clip.y1) ? (int) fy0 : clip.y1) : clip.y0;
		box.x1 = (fx1 < (float) clip.x1) ?
			 ((fx1 > (float) clip.x0) ? (int) fx1 : clip.x0) : clip.x1;
		box.y1 = (fy1 < (float) clip.y1) ?
			 ((fy1 > (float) clip.y0) ? (int) fy1 : clip.y0) : clip.y1;
	}

	/* Only rasterise what is actually visible. */
	w = box.x1 - box.x0;
	h = box.y1 - box.y0;
	if (w <= 0 || h <= 0) {
		return NSERROR_OK;
	}

	cv = framebuffer_vg_scratch(w, h);
	if (cv == NULL) {
		return NSERROR_NOMEM;
	}

	/* Shift so the box's top left is the scratch origin, then apply the
	 * path's own transform on top of that. */
	plutovg_matrix_init_translate(&m, (float) -box.x0, (float) -box.y0);
	plutovg_canvas_set_matrix(cv, &m);
	plutovg_matrix_init(&m, transform[0], transform[1], transform[2],
			transform[3], transform[4], transform[5]);
	plutovg_canvas_transform(cv, &m);

	/* Clipping is canvas state, and the scratch canvas is reused across
	 * paths, so it has to be wound back afterwards. */
	if (pstyle->clip_path_count > 0 && pstyle->clip_paths != NULL) {
		plutovg_canvas_save(cv);
		framebuffer_vg_clip(cv, pstyle, p, n);
		clipped = true;
	}

	framebuffer_vg_build(cv, p, n);

	if (do_fill) {
		plutovg_surface_t *tex = NULL;

		plutovg_canvas_set_fill_rule(cv, pstyle->fill_even_odd ?
				PLUTOVG_FILL_RULE_EVEN_ODD :
				PLUTOVG_FILL_RULE_NON_ZERO);
		if (pstyle->fill_bitmap != NULL &&
				(tex = framebuffer_vg_texture(
					pstyle->fill_bitmap)) != NULL) {
			/* The paint matrix is in the canvas's user space,
			 * which after the transform above IS the path's
			 * space -- exactly what fill_bitmap_transform maps
			 * the pixels into. */
			plutovg_matrix_t tm;

			plutovg_matrix_init(&tm,
					pstyle->fill_bitmap_transform[0],
					pstyle->fill_bitmap_transform[1],
					pstyle->fill_bitmap_transform[2],
					pstyle->fill_bitmap_transform[3],
					pstyle->fill_bitmap_transform[4],
					pstyle->fill_bitmap_transform[5]);
			plutovg_canvas_set_texture(cv, tex,
					PLUTOVG_TEXTURE_TYPE_PLAIN, 1.0f,
					&tm);
		} else if (pstyle->fill_bitmap != NULL) {
			/* No surface for it: paint nothing rather than a
			 * flat slab where a picture belonged. */
			plutovg_canvas_set_rgba(cv, 0.0f, 0.0f, 0.0f, 0.0f);
		} else if (pstyle->fill_gradient != NULL) {
			framebuffer_vg_gradient(cv, pstyle->fill_gradient);
		} else {
			framebuffer_vg_colour(cv, pstyle->fill_colour);
		}
		plutovg_canvas_fill_preserve(cv);
		if (tex != NULL)
			plutovg_surface_destroy(tex);
	}
	if (do_stroke && pen > 0.0f) {
		static const plutovg_line_cap_t caps[] = {
			PLUTOVG_LINE_CAP_BUTT,
			PLUTOVG_LINE_CAP_ROUND,
			PLUTOVG_LINE_CAP_SQUARE
		};
		static const plutovg_line_join_t joins[] = {
			PLUTOVG_LINE_JOIN_MITER,
			PLUTOVG_LINE_JOIN_ROUND,
			PLUTOVG_LINE_JOIN_BEVEL
		};

		plutovg_canvas_set_line_width(cv, pen);
		plutovg_canvas_set_line_cap(cv,
				caps[pstyle->stroke_line_cap % 3]);
		plutovg_canvas_set_line_join(cv,
				joins[pstyle->stroke_line_join % 3]);
		/* The scratch canvas is reused across paths, and its dash
		 * state persists, so this has to be set either way -- a dashed
		 * icon would otherwise leave every later stroke dashed. A
		 * pattern finer than a device pixel is drawn solid: dashing it
		 * turns the line into a row of sub-pixel smudges, which reads
		 * as a broken stroke rather than a dashed one. */
		if (pstyle->stroke_dash_count > 0 &&
				pstyle->stroke_dashes != NULL &&
				pstyle->stroke_dashes[0] * scale >= 0.75f) {
			plutovg_canvas_set_dash(cv,
					pstyle->stroke_dash_offset,
					pstyle->stroke_dashes,
					(int) pstyle->stroke_dash_count);
		} else {
			plutovg_canvas_set_dash(cv, 0.0f, NULL, 0);
		}
		if (pstyle->stroke_gradient != NULL)
			framebuffer_vg_gradient(cv, pstyle->stroke_gradient);
		else
			framebuffer_vg_colour(cv, pstyle->stroke_colour);
		plutovg_canvas_stroke_preserve(cv);
	}
	if (clipped) {
		plutovg_canvas_restore(cv);
	}

	/* plutovg leaves premultiplied ARGB32, i.e. 0xAARRGGBB words;
	 * nsfb_plot_bitmap() wants straight-alpha nsfb_colour_t, which is
	 * 0xAABBGGRR. Undo the premultiply with a reciprocal table rather than
	 * three divisions a pixel -- a full-page illustration is a third of a
	 * million pixels. */
	data = plutovg_surface_get_data(fb_vg.surface);
	stride = plutovg_surface_get_stride(fb_vg.surface);
	for (y = 0; y < h; y++) {
		uint32_t *row = (uint32_t *) (data + (size_t) y * stride);

		for (x = 0; x < w; x++) {
			uint32_t px = row[x];
			unsigned int a = px >> 24;
			unsigned int r, g, b;

			if (a == 0) {
				row[x] = 0;
				continue;
			}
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

	ok = nsfb_plot_bitmap(nsfb, &box, (const nsfb_colour_t *) data,
			w, h, stride / 4, true);

	nsk_prof_end(NSK_PROF_PLOT_PATH, t0);
	return ok ? NSERROR_OK : NSERROR_INVALID;
}


/**
 * Plot a bitmap
 *
 * Tiled plot of a bitmap image. (x,y) gives the top left
 * coordinate of an explicitly placed tile. From this tile the
 * image can repeat in all four directions -- up, down, left
 * and right -- to the extents given by the current clip
 * rectangle.
 *
 * The bitmap_flags say whether to tile in the x and y
 * directions. If not tiling in x or y directions, the single
 * image is plotted. The width and height give the dimensions
 * the image is to be scaled to.
 *
 * \param ctx The current redraw context.
 * \param bitmap The bitmap to plot
 * \param x The x coordinate to plot the bitmap
 * \param y The y coordiante to plot the bitmap
 * \param width The width of area to plot the bitmap into
 * \param height The height of area to plot the bitmap into
 * \param bg the background colour to alpha blend into
 * \param flags the flags controlling the type of plot operation
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_bitmap(const struct redraw_context *ctx,
		  struct bitmap *bitmap,
		  int x, int y,
		  int width,
		  int height,
		  colour bg,
		  bitmap_flags_t flags)
{
	nsfb_bbox_t loc;
	nsfb_bbox_t clipbox;
	bool repeat_x = (flags & BITMAPF_REPEAT_X);
	bool repeat_y = (flags & BITMAPF_REPEAT_Y);
	int bmwidth;
	int bmheight;
	int bmstride;
	enum nsfb_format_e bmformat;
	unsigned char *bmptr;
	nsfb_t *bm = (nsfb_t *)bitmap;

	/* x and y define coordinate of top left of of the initial explicitly
	 * placed tile. The width and height are the image scaling and the
	 * bounding box defines the extent of the repeat (which may go in all
	 * four directions from the initial tile).
	 */

	nsfb_get_geometry(bm, &bmwidth, &bmheight, &bmformat);

	/* No scaled-copy cache here, deliberately. One was tried: it resampled
	 * the WHOLE image into a cached surface on first sight, where libnsfb's
	 * bitmap_scaled() resamples only the clip-visible rows -- so an image
	 * scrolling into view cost its full height in one frame instead of a
	 * few rows per frame, which read as scroll jank. The profiler puts the
	 * clipped resample at a fraction of a percent, so there is nothing for
	 * a cache to win back. */

	if (!(repeat_x || repeat_y)) {
		/* Not repeating at all, so just plot it */
		bool _ok;
		bool was_smooth = nsfb_plot_smooth_scale;
		uint64_t t0 = nsk_prof_begin();

		loc.x0 = x;
		loc.y0 = y;
		loc.x1 = loc.x0 + width;
		loc.y1 = loc.y0 + height;

		/* libnsfb picks the resampler off a global rather than from
		 * the call, so the caller's request is made by setting it for
		 * the duration of this plot. Nothing else runs in between --
		 * one thread, and nsfb_plot_copy() does not re-enter here. */
		if (flags & BITMAPF_SMOOTH) {
			nsfb_plot_smooth_scale = true;
		}
		_ok = nsfb_plot_copy(bm, NULL, nsfb, &loc);
		nsfb_plot_smooth_scale = was_smooth;
		nsk_prof_end(NSK_PROF_PLOT_BITMAP, t0);
		if (!_ok) {
			return NSERROR_INVALID;
		}
		return NSERROR_OK;
	}

	nsfb_plot_get_clip(nsfb, &clipbox);
	nsfb_get_buffer(bm, &bmptr, &bmstride);

	/* Optimise tiled plots of 1x1 bitmaps by replacing with a flat fill
	 * of the area.  Can only be done when image is fully opaque. */
	if ((bmwidth == 1) && (bmheight == 1)) {
		if ((*(nsfb_colour_t *)bmptr & 0xff000000) != 0) {
			if (!nsfb_plot_rectangle_fill(nsfb, &clipbox,
						      *(nsfb_colour_t *)bmptr)) {
				return NSERROR_INVALID;
			}
			return NSERROR_OK;
		}
	}

	/* Optimise tiled plots of bitmaps scaled to 1x1 by replacing with
	 * a flat fill of the area.  Can only be done when image is fully
	 * opaque. */
	if ((width == 1) && (height == 1)) {
		if (framebuffer_bitmap_get_opaque(bm)) {
			/** TODO: Currently using top left pixel. Maybe centre
			 *        pixel or average value would be better. */
			if (!nsfb_plot_rectangle_fill(nsfb, &clipbox,
						      *(nsfb_colour_t *)bmptr)) {
				return NSERROR_INVALID;
			}
			return NSERROR_OK;
		}
	}

	/* get left most tile position */
	if (repeat_x) {
		for (; x > clipbox.x0; x -= width);
	}

	/* get top most tile position */
	if (repeat_y) {
		for (; y > clipbox.y0; y -= height);
	}

	/* set up top left tile location */
	loc.x0 = x;
	loc.y0 = y;
	loc.x1 = loc.x0 + width;
	loc.y1 = loc.y0 + height;

	/* plot tiling across and down to extents */
	{
	uint64_t t0 = nsk_prof_begin();
	nsfb_plot_bitmap_tiles(nsfb, &loc,
			repeat_x ? ((clipbox.x1 - x) + width  - 1) / width  : 1,
			repeat_y ? ((clipbox.y1 - y) + height - 1) / height : 1,
			(nsfb_colour_t *)bmptr, bmwidth, bmheight,
			bmstride * 8 / 32, bmformat == NSFB_FMT_ABGR8888);
	nsk_prof_end(NSK_PROF_PLOT_BITMAP, t0);
	}

	return NSERROR_OK;
}


/**
 * Scratch copy of a glyph bitmap with its coverage scaled down.
 *
 * Grown on demand and kept between calls: translucent text is common enough
 * (a page of rgba() greys draws every run through here) that a malloc per
 * glyph would show, and it is freed with the rest of the frontend at exit.
 */
static uint8_t *fb_glyph_fade;
static size_t fb_glyph_fade_len;

/**
 * Multiply every coverage byte of \a bitmap by \a opacity / 255.
 *
 * Returns the scaled buffer, or the original one if it could not be made --
 * a glyph drawn at full strength is a better failure than no glyph at all.
 */
static const uint8_t *
fb_glyph_scale_coverage(const FT_Bitmap *bitmap, unsigned int opacity)
{
	size_t nbytes;
	size_t i;

	/* Negative pitch means the rows run bottom-up; the plotters below
	 * assume they do not, so such a bitmap is not ours to copy. */
	if (bitmap->pitch <= 0 || bitmap->buffer == NULL)
		return bitmap->buffer;

	nbytes = (size_t)bitmap->pitch * bitmap->rows;
	if (nbytes == 0)
		return bitmap->buffer;

	if (nbytes > fb_glyph_fade_len) {
		uint8_t *grown = realloc(fb_glyph_fade, nbytes);

		if (grown == NULL)
			return bitmap->buffer;

		fb_glyph_fade = grown;
		fb_glyph_fade_len = nbytes;
	}

	/* +127 rather than a bare truncation: at 0.8 opacity a full-coverage
	 * pixel has to stay 204 and not fall to 203, or a run of solid stems
	 * ends up a shade lighter than the fill of a box in the same colour. */
	for (i = 0; i < nbytes; i++) {
		fb_glyph_fade[i] =
			(uint8_t)((bitmap->buffer[i] * opacity + 127) / 255);
	}

	return fb_glyph_fade;
}

/**
 * Draw one rasterised FreeType glyph at (x, y) in \a colour.
 *
 * Shared by the plain path (one glyph, text foreground) and the colour-emoji
 * path (one call per COLR layer, palette colour): the pixel-mode dispatch is
 * identical, only the colour differs.
 *
 * \a colour carries its alpha the way the core does, as (1 - A) in the top
 * byte -- see nscss_color_to_ns() -- so 0 is opaque. The glyph plotters take
 * the top byte of what they are handed as the pixel's own coverage, so any
 * transparency in the text colour has to be folded into the bitmap before it
 * gets there; without that, `color: rgba(0,0,0,.56)` body copy paints as
 * solid black, which is most of why apple.com reads heavier than it should.
 * fbtk normalises its own widget colours to this convention in
 * fb_text_font_style().
 */
static void
fb_plot_ft_glyph(FT_Glyph glyph, int x, int y, nsfb_colour_t colour)
{
	FT_BitmapGlyph bglyph;
	nsfb_bbox_t loc;
	const uint8_t *coverage;
	unsigned int opacity;

	if (glyph->format != FT_GLYPH_FORMAT_BITMAP)
		return;

	bglyph = (FT_BitmapGlyph)glyph;

	opacity = 255 - ((colour >> 24) & 0xFF);
	if (opacity == 0)
		return;		/* fully transparent text: keep the space */

	loc.x0 = x + bglyph->left;
	loc.y0 = y - bglyph->top;
	loc.x1 = loc.x0 + bglyph->bitmap.width;
	loc.y1 = loc.y0 + bglyph->bitmap.rows;

	/* A 1-bit glyph has no coverage to scale -- fb_font_monochrome asked
	 * for hard edges, and dropping pixels to fake the alpha would eat
	 * stems rather than lighten them. It draws at full strength. */
	coverage = bglyph->bitmap.buffer;
	if (opacity != 255 &&
	    bglyph->bitmap.pixel_mode != FT_PIXEL_MODE_MONO) {
		coverage = fb_glyph_scale_coverage(&bglyph->bitmap, opacity);
	}

	/* now, draw to our target surface */
	if (bglyph->bitmap.pixel_mode == FT_PIXEL_MODE_LCD) {
	    /* Subpixel render: three coverage bytes per pixel,
	     * so bitmap.width counts subpixels and the box is a
	     * third of it. bglyph->left is already in whole
	     * pixels, and FreeType has folded the one-pixel
	     * bleed either side into it. */
	    loc.x1 = loc.x0 + bglyph->bitmap.width / 3;

	    if (nsfb_plot_glyph_lcd(nsfb,
				    &loc,
				    coverage,
				    bglyph->bitmap.pitch,
				    colour) == false) {
		    /* plotter for this depth has no subpixel
		     * path -- better plain than nothing */
		    nsfb_plot_glyph8(nsfb,
				     &loc,
				     coverage,
				     bglyph->bitmap.pitch,
				     colour);
	    }
	} else if (bglyph->bitmap.pixel_mode ==
			FT_PIXEL_MODE_MONO) {
	    /* nsfb_plot_glyph1() takes the row stride in BITS
	     * -- the internal-font caller below passes
	     * FB_FONT_PITCH (8, for an 8-pixel-wide glyph) and
	     * libnsfb's glyph1() opens with "pitch >>= 3".
	     * FreeType's FT_Bitmap.pitch is in bytes, so it has
	     * to be scaled or every row but the first reads the
	     * wrong offset: a body-text glyph has a pitch of
	     * 1-3 bytes, which >>3 flattens to a stride of 0 and
	     * smears row 0 down the whole glyph. Only reachable
	     * with fb_font_monochrome set, which is why it went
	     * unnoticed. */
	    nsfb_plot_glyph1(nsfb,
			     &loc,
			     coverage,
			     bglyph->bitmap.pitch * 8,
			     colour);
	} else {
	    nsfb_plot_glyph8(nsfb,
			     &loc,
			     coverage,
			     bglyph->bitmap.pitch,
			     colour);
	}
}

/**
 * Text plotting.
 *
 * \param ctx The current redraw context.
 * \param fstyle plot style for this text
 * \param x x coordinate
 * \param y y coordinate
 * \param text UTF-8 string to plot
 * \param length length of string, in bytes
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_text(const struct redraw_context *ctx,
		const struct plot_font_style *fstyle,
		int x,
		int y,
		const char *text,
		size_t length)
{
	uint64_t t0 = nsk_prof_begin();
	uint32_t ucs4;
	uint32_t prev = 0;
	size_t nxtchr = 0;
	FT_Glyph glyph;
	struct fb_colr_state colr;
	int advance;
	/* Pen, in the units the run was MEASURED in, and the style to measure
	 * with. The two differ only when the page is drawn at a scale other
	 * than 1 (see plot_font_style_t::unscaled_size): glyph advances are
	 * grid-fitted whole pixels, so stepping the pen at the drawn size and
	 * scaling the sum are not the same number. bbc.com's footer at 180%
	 * put 104 characters of copyright line 41px past the box layout gave
	 * them, straight under the link that follows. Stepping in measured
	 * units and scaling each position keeps every run inside its box, at
	 * the cost of spacing that is a pixel uneven here and there. */
	plot_font_style_t mstyle = *fstyle;
	const int drawn_size = fstyle->size;
	/* Sanity-gated, not just tested for zero: plot_font_style_t is a stack
	 * local filled field by field at most call sites, so a caller that
	 * predates this field leaves garbage in it, and garbage here would
	 * scale every glyph position in the run. Same tripwire reasoning as
	 * the size clamp in fb_fill_scalar(). */
	const int meas_size = (fstyle->unscaled_size > 0 &&
			fstyle->unscaled_size <= 1000 * PLOT_STYLE_SCALE) ?
			fstyle->unscaled_size : fstyle->size;
	const bool rescale = (meas_size != drawn_size);
	const int x0 = x;
	int pen = 0;

	mstyle.size = meas_size;

	/* `font-size: 0` hides text (font.c deliberately leaves it unclamped
	 * for exactly that idiom); FreeType has no zero size, so asking it
	 * anyway produced 1px glyph smears -- bing.com's responsive
	 * `.resp_hide_text` labels (Videos/Maps/News at <=1024px) each drew
	 * as a stray dash. Nothing is exactly what a zero size looks like. */
	if (fstyle->size <= 0) {
		nsk_prof_end(NSK_PROF_PLOT_TEXT, t0);
		return NSERROR_OK;
	}

	/* A whole-string icon ligature (Material Symbols "cloud_off") draws
	 * as its one glyph -- the same substitution layout measured with. */
	char ligbuf[8];
	ucs4 = fb_liga_match(fstyle, text, length);
	if (ucs4 != 0) {
		length = utf8_from_ucs4(ucs4, ligbuf);
		text = ligbuf;
	}

	while (nxtchr < length) {
		ucs4 = fb_next_ucs4(text, length, &nxtchr);

		/* Asked for at the measured size, and BEFORE the drawn glyph
		 * is fetched: on a miss this goes through the FreeType image
		 * cache itself, which can evict whatever it is asked for next
		 * -- the other way round the glyph would be freed under us. */
		advance = fb_glyph_advance(&mstyle, ucs4);
		if (advance < 0)
			continue;	/* no glyph: fb_font_width() skips it too */

		/* The base glyph is fetched even for colour emoji: its bitmap
		 * is empty there, but the layers below are placed at the same
		 * pen position. */
		glyph = fb_getglyph(fstyle, ucs4);
		if (glyph == NULL)
			continue;

		/* Same kerning the layout code measured with -- see
		 * fb_glyph_kern(). Applied before the glyph is placed so the
		 * pair closes up, and only between glyphs that both made it
		 * into the run. */
		pen += fb_glyph_kern(&mstyle, prev, ucs4);
		prev = ucs4;

		x = rescale ?
			x0 + (int) (((int64_t) pen * drawn_size +
					meas_size / 2) / meas_size) :
			x0 + pen;

		if (fb_colr_begin(fstyle, ucs4, &colr)) {
			/* Colour emoji: paint the layer stack bottom-up, each
			 * an ordinary glyph in its palette colour. */
			FT_Glyph lglyph;
			uint32_t lcolour;

			while (fb_colr_next(&colr, &lglyph, &lcolour))
				fb_plot_ft_glyph(lglyph, x, y, lcolour);
		} else {
			fb_plot_ft_glyph(glyph, x, y, fstyle->foreground);
		}

		pen += advance + plot_font_spacing(&mstyle, ucs4);

	}
	nsk_prof_end(NSK_PROF_PLOT_TEXT, t0);
	return NSERROR_OK;

}



/** framebuffer plot operation table */
const struct plotter_table fb_plotters = {
	.clip = framebuffer_plot_clip,
	.arc = framebuffer_plot_arc,
	.disc = framebuffer_plot_disc,
	.line = framebuffer_plot_line,
	.rectangle = framebuffer_plot_rectangle,
	.polygon = framebuffer_plot_polygon,
	.path = framebuffer_plot_path,
	.bitmap = framebuffer_plot_bitmap,
	.text = framebuffer_plot_text,
	.option_knockout = true,
};


static bool framebuffer_format_from_bpp(int bpp, enum nsfb_format_e *fmt)
{
	switch (bpp) {
	case 32:
		/* ColibriOS: the window surface (libnsfb kolibri.c) and decoded
		 * image bitmaps are *BGR8888; XRGB would swap red/blue on the
		 * main window only. */
		*fmt = NSFB_FMT_XBGR8888;
		break;

	case 24:
		*fmt = NSFB_FMT_RGB888;
		break;

	case 16:
		*fmt = NSFB_FMT_RGB565;
		break;

	case 8:
		*fmt = NSFB_FMT_I8;
		break;

	case 4:
		*fmt = NSFB_FMT_I4;
		break;

	case 1:
		*fmt = NSFB_FMT_I1;
		break;

	default:
		NSLOG(netsurf, INFO, "Bad bits per pixel (%d)\n", bpp);
		return false;
	}

	return true;
}



nsfb_t *
framebuffer_initialise(const char *fename, int width, int height, int bpp)
{
    enum nsfb_type_e fbtype;
    enum nsfb_format_e fbfmt;


    /* bpp is a proxy for the framebuffer format */
    if (framebuffer_format_from_bpp(bpp, &fbfmt) == false) {
	return NULL;
    }


    fbtype = nsfb_type_from_name(fename);
    if (fbtype == NSFB_SURFACE_NONE) {
	NSLOG(netsurf, INFO,
              "The %s surface is not available from libnsfb\n", fename);
	return NULL;
    }


    nsfb = nsfb_new(fbtype);
    if (nsfb == NULL) {
	NSLOG(netsurf, INFO, "Unable to create %s fb surface\n", fename);
	return NULL;
    }


    if (nsfb_set_geometry(nsfb, width, height, fbfmt) == -1) {
	NSLOG(netsurf, INFO, "Unable to set surface geometry\n");
	nsfb_free(nsfb);
	return NULL;
    }


    nsfb_cursor_init(nsfb);


    if (nsfb_init(nsfb) == -1) {
	NSLOG(netsurf, INFO, "Unable to initialise nsfb surface\n");
	nsfb_free(nsfb);
	return NULL;
    }


    fb_screen_nsfb = nsfb;

    return nsfb;

}

/* Repaint the OS window (fn 0 + blit) straight from the screen surface,
 * without going through the fbtk event loop.  Used when something else has
 * taken over event handling -- e.g. proc_lib's OpenDialog_start, which runs
 * its own loop and calls our draw_window callback on every redraw event. */
void
framebuffer_repaint_screen(void)
{
    extern void kolibri_fb_redraw(nsfb_t *nsfb);

    /* The page process of the split has no window to repaint; fn 0 from
     * here would create one. */
    if (nsk_split_role == NSK_SPLIT_WORKER)
	return;
    if (fb_screen_nsfb != NULL)
	kolibri_fb_redraw(fb_screen_nsfb);
}

bool
framebuffer_resize(nsfb_t *nsfb, int width, int height, int bpp)
{
    enum nsfb_format_e fbfmt;

    /* bpp is a proxy for the framebuffer format */
    if (framebuffer_format_from_bpp(bpp, &fbfmt) == false) {
	return false;
    }

    if (nsfb_set_geometry(nsfb, width, height, fbfmt) == -1) {
	NSLOG(netsurf, INFO, "Unable to change surface geometry\n");
	return false;
    }

    return true;

}

void
framebuffer_finalise(void)
{
    framebuffer_vg_fini();
    nsfb_free(nsfb);
}

bool
framebuffer_set_cursor(struct fbtk_bitmap *bm)
{
    return nsfb_cursor_set(nsfb, (nsfb_colour_t *)bm->pixdata, bm->width, bm->height, bm->width, bm->hot_x, bm->hot_y);
}

/* exported interface documented in framebuffer.h */
nsfb_t *framebuffer_screen_surface(void)
{
	return fb_screen_nsfb;
}

nsfb_t *framebuffer_set_surface(nsfb_t *new_nsfb)
{
	nsfb_t *old_nsfb;
	old_nsfb = nsfb;
	nsfb = new_nsfb;
	return old_nsfb;
}

/* exported interface documented in framebuffer.h */
void framebuffer_surface_freeing(nsfb_t *dying)
{
	if (dying == NULL || nsfb != dying) {
		return;
	}

	/* The caller is about to free the surface the plotters are still
	 * aimed at: a swap was not unwound (an early return, or a redraw that
	 * ran nested inside the off-screen render). Every later plot would
	 * read its function table out of a free chunk and call whatever the
	 * allocator wrote there -- korrespondent.net died exactly that way,
	 * jumping into the heap from libnsfb's ellipse plotter. Put the
	 * screen back and leave a marker in the log. */
	{ extern void nsk_log(const char *); char b[80];
	  sprintf(b, "FBSURF leak: freeing live surface %p\n", (void *) dying);
	  nsk_log(b); }

	nsfb = fb_screen_nsfb;
}


/* ---- backdrop-filter ---------------------------------------------------- */

/* A colour matrix over 0..255 channels: out = m[.][0..2] . (r,g,b) + m[.][3].
 * The whole function list folds into one of these, so the pixels are walked
 * once however many functions there are. That is what keeps this cheap, and
 * why blur() is not done: it is the one function that is not a matrix, and
 * six passes over the area plus its surroundings on every repaint is what a
 * full-screen `backdrop-blur` overlay cannot afford here. */
struct nsk_cmat {
	float m[3][4];
};

static void nsk_cmat_identity(struct nsk_cmat *c)
{
	memset(c, 0, sizeof(*c));
	c->m[0][0] = c->m[1][1] = c->m[2][2] = 1.0f;
}

/* acc = op after acc */
static void nsk_cmat_then(struct nsk_cmat *acc, const struct nsk_cmat *op)
{
	struct nsk_cmat r;
	int i, j;

	for (i = 0; i < 3; i++) {
		for (j = 0; j < 4; j++) {
			r.m[i][j] = op->m[i][0] * acc->m[0][j] +
				    op->m[i][1] * acc->m[1][j] +
				    op->m[i][2] * acc->m[2][j];
		}
		r.m[i][3] += op->m[i][3];
	}
	*acc = r;
}

static float nsk_clamp01(float a)
{
	return a < 0.0f ? 0.0f : (a > 1.0f ? 1.0f : a);
}

/* The matrices of the Filter Effects spec (the shorthand filter functions),
 * applied to the sRGB values as the spec's filter primitives are. */
static void nsk_cmat_for(struct nsk_cmat *c, const struct nsk_bdf_op *op)
{
	float a = op->amount, t, cs, sn;

	nsk_cmat_identity(c);
	switch (op->kind) {
	case NSK_BDF_BRIGHTNESS:
		if (a < 0.0f) a = 0.0f;
		c->m[0][0] = c->m[1][1] = c->m[2][2] = a;
		break;
	case NSK_BDF_CONTRAST:
		if (a < 0.0f) a = 0.0f;
		c->m[0][0] = c->m[1][1] = c->m[2][2] = a;
		c->m[0][3] = c->m[1][3] = c->m[2][3] = (0.5f - 0.5f * a) * 255.0f;
		break;
	case NSK_BDF_INVERT:
		a = nsk_clamp01(a);
		c->m[0][0] = c->m[1][1] = c->m[2][2] = 1.0f - 2.0f * a;
		c->m[0][3] = c->m[1][3] = c->m[2][3] = a * 255.0f;
		break;
	case NSK_BDF_GRAYSCALE:
		t = 1.0f - nsk_clamp01(a);
		c->m[0][0] = 0.2126f + 0.7874f * t;
		c->m[0][1] = 0.7152f - 0.7152f * t;
		c->m[0][2] = 0.0722f - 0.0722f * t;
		c->m[1][0] = 0.2126f - 0.2126f * t;
		c->m[1][1] = 0.7152f + 0.2848f * t;
		c->m[1][2] = 0.0722f - 0.0722f * t;
		c->m[2][0] = 0.2126f - 0.2126f * t;
		c->m[2][1] = 0.7152f - 0.7152f * t;
		c->m[2][2] = 0.0722f + 0.9278f * t;
		break;
	case NSK_BDF_SEPIA:
		t = 1.0f - nsk_clamp01(a);
		c->m[0][0] = 0.393f + 0.607f * t;
		c->m[0][1] = 0.769f - 0.769f * t;
		c->m[0][2] = 0.189f - 0.189f * t;
		c->m[1][0] = 0.349f - 0.349f * t;
		c->m[1][1] = 0.686f + 0.314f * t;
		c->m[1][2] = 0.168f - 0.168f * t;
		c->m[2][0] = 0.272f - 0.272f * t;
		c->m[2][1] = 0.534f - 0.534f * t;
		c->m[2][2] = 0.131f + 0.869f * t;
		break;
	case NSK_BDF_SATURATE:
		if (a < 0.0f) a = 0.0f;
		c->m[0][0] = 0.213f + 0.787f * a;
		c->m[0][1] = 0.715f - 0.715f * a;
		c->m[0][2] = 0.072f - 0.072f * a;
		c->m[1][0] = 0.213f - 0.213f * a;
		c->m[1][1] = 0.715f + 0.285f * a;
		c->m[1][2] = 0.072f - 0.072f * a;
		c->m[2][0] = 0.213f - 0.213f * a;
		c->m[2][1] = 0.715f - 0.715f * a;
		c->m[2][2] = 0.072f + 0.928f * a;
		break;
	case NSK_BDF_HUE_ROTATE:
		cs = cosf(a * 3.14159265f / 180.0f);
		sn = sinf(a * 3.14159265f / 180.0f);
		c->m[0][0] = 0.213f + cs * 0.787f - sn * 0.213f;
		c->m[0][1] = 0.715f - cs * 0.715f - sn * 0.715f;
		c->m[0][2] = 0.072f - cs * 0.072f + sn * 0.928f;
		c->m[1][0] = 0.213f - cs * 0.213f + sn * 0.143f;
		c->m[1][1] = 0.715f + cs * 0.285f + sn * 0.140f;
		c->m[1][2] = 0.072f - cs * 0.072f - sn * 0.283f;
		c->m[2][0] = 0.213f - cs * 0.213f - sn * 0.787f;
		c->m[2][1] = 0.715f - cs * 0.715f + sn * 0.715f;
		c->m[2][2] = 0.072f + cs * 0.928f + sn * 0.072f;
		break;
	default:
		break;
	}
}

static void nsk_cmat_apply(uint8_t *px, size_t n, const struct nsk_cmat *c)
{
	size_t i;

	for (i = 0; i < n; i++, px += 3) {
		float r = px[0], g = px[1], b = px[2];
		int k;

		for (k = 0; k < 3; k++) {
			float v = c->m[k][0] * r + c->m[k][1] * g +
				  c->m[k][2] * b + c->m[k][3];

			px[k] = v <= 0.0f ? 0 :
				(v >= 255.0f ? 255 : (uint8_t) (v + 0.5f));
		}
	}
}

/* exported interface documented in kolibrios/offscreen.h */
bool nsk_fb_backdrop_filter(int x0, int y0, int x1, int y1,
		const struct nsk_bdf_op *ops, int nops)
{
	enum nsfb_format_e fmt;
	uint8_t *base = NULL, *px;
	int linelen = 0, fw = 0, fh = 0;
	int w, h, x, y, i;
	struct nsk_cmat acc;

	if (nops <= 0 || nsfb == NULL)
		return true;
	if (nsfb_get_geometry(nsfb, &fw, &fh, &fmt) != 0 ||
	    fmt != NSFB_FMT_XBGR8888 ||
	    nsfb_get_buffer(nsfb, &base, &linelen) != 0 || base == NULL)
		return false;

	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > fw) x1 = fw;
	if (y1 > fh) y1 = fh;
	if (x0 >= x1 || y0 >= y1)
		return true;

	w = x1 - x0;
	h = y1 - y0;
	if ((size_t) w * h > NSK_OFFSCREEN_MAX_PIXELS)
		return false;

	px = malloc((size_t) w * h * 3);
	if (px == NULL)
		return false;

	/* Surface pixels are R<<24 | G<<16 | B<<8 (32bpp-xbgr8888.c). */
	for (y = 0; y < h; y++) {
		const uint32_t *row = (const uint32_t *) (void *)
				(base + (size_t) (y0 + y) * linelen) + x0;
		uint8_t *d = px + (size_t) y * w * 3;

		for (x = 0; x < w; x++, d += 3) {
			uint32_t p = row[x];

			d[0] = (uint8_t) (p >> 24);
			d[1] = (uint8_t) (p >> 16);
			d[2] = (uint8_t) (p >> 8);
		}
	}

	nsk_cmat_identity(&acc);
	for (i = 0; i < nops; i++) {
		struct nsk_cmat op;

		nsk_cmat_for(&op, &ops[i]);
		nsk_cmat_then(&acc, &op);
	}
	nsk_cmat_apply(px, (size_t) w * h, &acc);

	for (y = y0; y < y1; y++) {
		uint32_t *row = (uint32_t *) (void *)
				(base + (size_t) y * linelen);
		const uint8_t *s = px + (size_t) (y - y0) * w * 3;

		for (x = x0; x < x1; x++, s += 3) {
			row[x] = ((uint32_t) s[0] << 24) |
				 ((uint32_t) s[1] << 16) |
				 ((uint32_t) s[2] << 8) | (row[x] & 0xffu);
		}
	}

	free(px);
	return true;
}

/* exported interface documented in kolibrios/offscreen.h */
bool nsk_fb_surface(uint32_t **base, int *stride_words, int *width,
		int *height, bool *abgr)
{
	enum nsfb_format_e fmt;
	uint8_t *buf = NULL;
	int linelen = 0;

	if (nsfb == NULL ||
	    nsfb_get_geometry(nsfb, width, height, &fmt) != 0 ||
	    (fmt != NSFB_FMT_XBGR8888 && fmt != NSFB_FMT_ABGR8888) ||
	    nsfb_get_buffer(nsfb, &buf, &linelen) != 0 || buf == NULL)
		return false;

	*base = (uint32_t *) (void *) buf;
	*stride_words = linelen / 4;
	*abgr = (fmt == NSFB_FMT_ABGR8888);
	return true;
}
