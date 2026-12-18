/*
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

/**
 * \file
 * Off-screen rasterisation of plotter output into a NetSurf bitmap.
 *
 * Used by the SVG content handler to rasterise a diagram once per size
 * instead of re-flattening its vector paths on every redraw, and by the
 * CSS mask-image compositor, which needs per-pixel coverage rather than a
 * sequence of plot calls.
 */

#ifndef NETSURF_KOLIBRIOS_OFFSCREEN_H
#define NETSURF_KOLIBRIOS_OFFSCREEN_H

#include <stdbool.h>
#include <stdint.h>

struct bitmap;
struct redraw_context;

/** Largest raster we are willing to build, in pixels, counted AFTER
 * supersampling. Three intermediate buffers of this size are held for the
 * duration of a raster. */
#define NSK_OFFSCREEN_MAX_PIXELS (4 * 1024 * 1024)

/** A blended-background raster larger than this is built only over the
 * visible part of its box (plus a margin), not the whole padding box --
 * docs.google.com paints a 10000x338 sprite sheet through `opacity`, and the
 * whole-box raster was 13 MB rebuilt on every re-box. Boxes at or under the
 * budget keep the whole-box raster, whose cache survives any scroll. */
#define NSK_OFFSCREEN_BLEND_PIXELS (1024 * 1024)

/** Edge samples per axis for callers whose content is not antialiased by the
 * plotters themselves: shapes are rasterised this many times oversize and
 * box-filtered down; 3 gives ten coverage levels per pixel, which is enough to
 * take the staircase off an icon-sized diagonal.
 *
 * Costly, and it is worth being clear how costly: the raster is drawn TWICE
 * (see below) at this factor on BOTH axes, so a value of 3 is eighteen times
 * the rasterising work of drawing once at 1:1, and it holds two intermediate
 * buffers of the oversized dimensions while it does so.
 *
 * SVG no longer wants it. It was here because the path plotter had no
 * antialiasing of its own; framebuffer_plot_path() now rasterises through
 * plutovg, which resolves coverage analytically -- 256 levels rather than the
 * ten this gets you -- and SVG text goes through FreeType, which antialiases
 * too. Supersampling that is nine times the work for a slightly softer
 * picture, so svg.c asks for 1. Blend modes and mask-image still use this:
 * their content is arbitrary page rendering. */
#define NSK_OFFSCREEN_SUPERSAMPLE 3

/**
 * Rasterise plotter output into a freshly created bitmap.
 *
 * \a draw is called twice per supersampling pass, over a black and then a
 * white background, and the per-pixel alpha is recovered from the
 * difference. This is done because the ColibriOS surface format carries no
 * alpha channel of its own (see the colour_to_pixel note in libnsfb
 * 32bpp-xbgr8888.c) -- rendering once onto a transparent surface would lose
 * the coverage information.
 *
 * \param width   raster width in pixels
 * \param height  raster height in pixels
 * \param ss      requested edge samples per axis; 1 disables supersampling,
 *                for a caller whose own drawing already antialiases. Only a
 *                request -- it is lowered to fit NSK_OFFSCREEN_MAX_PIXELS,
 *                and on a genuinely slow CPU it drops to 1
 * \param draw    callback issuing the plot operations. It is passed the
 *                dimensions to draw at, which are the requested size scaled
 *                up by the supersampling factor actually used, with the
 *                origin at (0,0)
 * \param pw      private word passed to \a draw
 * \return the bitmap, owned by the caller, or NULL on failure
 */
struct bitmap *nsk_offscreen_raster_ss(int width, int height, int ss,
		void (*draw)(const struct redraw_context *ctx, void *pw,
				int width, int height),
		void *pw);

/** nsk_offscreen_raster_ss() at NSK_OFFSCREEN_SUPERSAMPLE. */
struct bitmap *nsk_offscreen_raster(int width, int height,
		void (*draw)(const struct redraw_context *ctx, void *pw,
				int width, int height),
		void *pw);

/**
 * Rotate a bitmap in place by a whole number of quarter turns.
 *
 * The rotation is about the bitmap's centre and the bitmap keeps its
 * dimensions, so a quarter turn of a non-square bitmap loses whatever falls
 * outside; pixels with no source become transparent. Only quarter turns are
 * handled, which needs no resampling at all -- the destination is a
 * permutation of the source -- and so costs no sharpness.
 *
 * \param bitmap        bitmap to rotate, modified in place
 * \param quarter_turns turns clockwise; any integer, taken modulo 4
 * \return true if the bitmap was changed
 */
bool nsk_offscreen_rotate(struct bitmap *bitmap, int quarter_turns);

/**
 * Mirror a bitmap in place.
 *
 * Like nsk_offscreen_rotate(), this is a permutation of the pixels, so it is
 * exact and costs no sharpness. It is what `transform: scaleX(-1)` (Tailwind's
 * `-scale-x-100`) does to an icon: the same chevron glyph serving as both the
 * previous and the next arrow.
 *
 * \param bitmap  bitmap to mirror, modified in place
 * \param flip_x  mirror horizontally
 * \param flip_y  mirror vertically
 * eturn true if the bitmap was changed
 */
bool nsk_offscreen_flip(struct bitmap *bitmap, bool flip_x, bool flip_y);

/**
 * Destroy a bitmap once the current redraw is over.
 *
 * The knockout plotter queues plot->bitmap() calls and replays them at the
 * end of the redraw, holding the bitmap pointer -- not a copy -- until then.
 * A cached raster that is discarded mid-redraw because the same content is
 * wanted at another size (one shared SVG icon painted at two sizes on one
 * page) may therefore still be queued; destroying it at once leaves a freed
 * pointer in the queue and the replay plots reissued heap memory. Retiring
 * hands the bitmap to the scheduler instead, which runs from the event loop,
 * never inside a redraw.
 *
 * \param bitmap  bitmap to destroy, or NULL
 */
void nsk_bitmap_retire(struct bitmap *bitmap);

/** One step of a `backdrop-filter` function list. */
enum nsk_bdf_kind {
	NSK_BDF_BRIGHTNESS,	/* amount: factor, 1 = unchanged */
	NSK_BDF_CONTRAST,	/* amount: factor, 1 = unchanged */
	NSK_BDF_GRAYSCALE,	/* amount: 0..1 */
	NSK_BDF_SATURATE,	/* amount: factor, 1 = unchanged */
	NSK_BDF_SEPIA,		/* amount: 0..1 */
	NSK_BDF_INVERT,		/* amount: 0..1 */
	NSK_BDF_HUE_ROTATE	/* amount: degrees */
};

struct nsk_bdf_op {
	enum nsk_bdf_kind kind;
	float amount;
};

/**
 * Apply a backdrop-filter to what is already painted in a rectangle of the
 * CURRENT plot surface (the screen, or whatever off-screen surface a redraw
 * has swapped in), in place, in list order. Colour functions only: blur() is
 * deliberately not done (see framebuffer.c).
 *
 * The caller must have flushed any queued plotting first
 * (knockout_plot_sync()), and passes the rectangle already clipped.
 *
 * \param x0,y0,x1,y1  the area, in surface pixels, exclusive at x1/y1
 * \return false if the surface format is not one this reads
 */
bool nsk_fb_backdrop_filter(int x0, int y0, int x1, int y1,
		const struct nsk_bdf_op *ops, int nops);

/**
 * The CURRENT plot surface's pixels, for reading back a backdrop.
 *
 * XBGR8888 (the screen) holds R<<24 | G<<16 | B<<8; ABGR8888 (an off-screen
 * raster) holds A<<24 | B<<16 | G<<8 | R. Flush queued plotting first
 * (knockout_plot_sync()).
 *
 * \return false if the surface is in neither format
 */
bool nsk_fb_surface(uint32_t **base, int *stride_words, int *width,
		int *height, bool *abgr);

#endif
