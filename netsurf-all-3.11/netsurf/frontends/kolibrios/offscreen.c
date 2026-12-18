/*
 * Off-screen rasterisation of plotter output into a NetSurf bitmap.
 *
 * See kolibrios/offscreen.h for why the raster is done in two passes.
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

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>

#include "utils/errors.h"
#include "netsurf/types.h"
#include "netsurf/bitmap.h"
#include "netsurf/misc.h"
#include "netsurf/plotters.h"
#include "desktop/gui_internal.h"

#include "kolibrios/framebuffer.h"

#include "kolibrios/kolibri_cpu.h"
#include "kolibrios/offscreen.h"

/* Below this clock the antialiasing is not worth its cost: supersampling
 * multiplies the rasterisation work by ss*ss and adds a filter pass over the
 * oversized buffer. A raster is cached, so this is paid once per icon per
 * size -- but on a sub-GHz machine a page full of icons turns that into a
 * visible stall at load. A reported clock of 0 means the kernel would not
 * say, which is not evidence of a slow CPU, so it keeps the better quality. */
#define NSK_OFFSCREEN_MIN_HZ 1000000000u

/* Below this the reading is not a slow CPU, it is a broken measurement:
 * nothing ColibriOS runs on is a 50MHz machine. */
#define NSK_OFFSCREEN_SANE_HZ 50000000u

/* Surface pixels are laid out in memory as [X, B, G, R] (see the
 * colour_to_pixel note in libnsfb 32bpp-xbgr8888.c). Bitmap pixels, which is
 * what the bitmap plotter consumes, are nsfb_colour_t: 0xAABBGGRR. The two
 * layouts differ, so the combine pass below rewrites every pixel. */
#define SURF_R(p) ((uint8_t)((p) >> 24))
#define SURF_G(p) ((uint8_t)((p) >> 16))
#define SURF_B(p) ((uint8_t)((p) >> 8))

/* Rec. 601 luma, the usual choice for reducing a rendered colour to a single
 * coverage figure. The exact weights matter little here: the two passes differ
 * only where the raster did not fully cover the pixel. */
static inline unsigned lum(uint32_t p)
{
	return (77u * SURF_R(p) + 151u * SURF_G(p) + 28u * SURF_B(p)) >> 8;
}


/**
 * Render both passes into \a surface and reduce them to premultiplied BGRA.
 *
 * The dark pass already holds the colour multiplied by coverage, which is
 * exactly what the box filter wants to average, so the result is left
 * premultiplied and unmultiplied only after downsampling.
 */
static void nsk_offscreen_passes(nsfb_t *surface, uint8_t *buffer,
		int stride_words, int width, int height,
		void (*draw)(const struct redraw_context *ctx, void *pw,
				int width, int height),
		void *pw, uint32_t *dark, uint32_t *out)
{
	struct redraw_context ctx = {
		.interactive = false,
		.background_images = true,
		.plot = &fb_plotters
	};
	int x, y;

	/* The clip is reset before EACH pass: clg() fills only the current
	 * clip, and a draw callback may leave it narrowed (the mask layer sets
	 * it to the mask-clip box and never restores it). Cleared through that
	 * narrowed clip, the light pass kept the dark pass's black outside it
	 * and the combine read alpha 255 -- fully covered -- where nothing
	 * had been drawn. */
	nsfb_plot_set_clip(surface, NULL);
	nsfb_plot_clg(surface, 0xFF000000);
	draw(&ctx, pw, width, height);
	for (y = 0; y < height; y++) {
		memcpy(dark + (size_t) y * width,
		       buffer + (size_t) y * stride_words * 4,
		       (size_t) width * sizeof(*dark));
	}

	nsfb_plot_set_clip(surface, NULL);
	nsfb_plot_clg(surface, 0xFFFFFFFF);
	draw(&ctx, pw, width, height);

	/* Where the raster covered the pixel completely the two passes agree
	 * and alpha is 255; where it did not touch the pixel at all they
	 * differ by the full range and alpha is 0. In between, the difference
	 * is how much background is still showing. */
	for (y = 0; y < height; y++) {
		const uint32_t *light = (const uint32_t *) (const void *)
				(buffer + (size_t) y * stride_words * 4);
		const uint32_t *over = dark + (size_t) y * width;
		uint32_t *dst = out + (size_t) y * width;

		for (x = 0; x < width; x++) {
			uint32_t d = over[x];
			unsigned diff = lum(light[x]) - lum(d);
			unsigned a = diff >= 255 ? 0 : 255 - diff;

			dst[x] = a == 0 ? 0 :
					((uint32_t) a << 24) |
					((uint32_t) SURF_B(d) << 16) |
					((uint32_t) SURF_G(d) << 8) |
					SURF_R(d);
		}
	}
}


/* A bitmap discarded mid-redraw may still sit in the knockout plotter's
 * replay queue (see the note on nsk_bitmap_retire in offscreen.h), so the
 * destroy is deferred to the scheduler, which runs between redraws. */
struct nsk_retired_bitmap {
	struct bitmap *bitmap;
	struct nsk_retired_bitmap *next;
};

static struct nsk_retired_bitmap *nsk_retired_bitmaps;

static void nsk_bitmap_retire_cb(void *p)
{
	struct nsk_retired_bitmap *r = nsk_retired_bitmaps;

	(void) p;

	nsk_retired_bitmaps = NULL;

	while (r != NULL) {
		struct nsk_retired_bitmap *next = r->next;

		guit->bitmap->destroy(r->bitmap);
		free(r);
		r = next;
	}
}


/* exported interface documented in kolibrios/offscreen.h */
void nsk_bitmap_retire(struct bitmap *bitmap)
{
	struct nsk_retired_bitmap *r;

	if (bitmap == NULL)
		return;

	r = malloc(sizeof(*r));
	if (r == NULL) {
		/* No memory to defer with: destroying now risks the knockout
		 * queue, leaking never crashes. */
		return;
	}

	r->bitmap = bitmap;
	r->next = nsk_retired_bitmaps;
	nsk_retired_bitmaps = r;

	guit->misc->schedule(0, nsk_bitmap_retire_cb, NULL);
}


/* exported interface documented in kolibrios/offscreen.h */
struct bitmap *nsk_offscreen_raster(int width, int height,
		void (*draw)(const struct redraw_context *ctx, void *pw,
				int width, int height),
		void *pw)
{
	return nsk_offscreen_raster_ss(width, height,
			NSK_OFFSCREEN_SUPERSAMPLE, draw, pw);
}


/* exported interface documented in kolibrios/offscreen.h */
struct bitmap *nsk_offscreen_raster_ss(int width, int height, int ss_want,
		void (*draw)(const struct redraw_context *ctx, void *pw,
				int width, int height),
		void *pw)
{
	struct bitmap *bm;
	nsfb_t *sample = NULL;
	nsfb_t *previous;
	uint32_t *dark = NULL;
	uint32_t *premul = NULL;
	uint8_t *sbuffer;
	uint8_t *buffer;
	int sstride_words, stride_words;
	int ss = ss_want < 1 ? 1 : ss_want;
	int sw, sh;
	int x, y;

	if (width <= 0 || height <= 0)
		return NULL;

	/* The reported clock is only believed inside a sane range: ColibriOS
	 * measures it at boot against the PIT, and under emulation that comes
	 * back as nonsense (23MHz on the QEMU test image). Treating an absurd
	 * reading as "slow CPU" would silently drop antialiasing everywhere. */
	if (nsk_cpu_hz > NSK_OFFSCREEN_SANE_HZ &&
			nsk_cpu_hz < NSK_OFFSCREEN_MIN_HZ)
		ss = 1;

	/* Sizes come from the page's boxes (an int each, unbounded). The
	 * products below are formed by division so they cannot wrap: `long`
	 * is 32-bit here, and 65536 x 65536 used to pass both guards as 0 and
	 * size every buffer from the same wrapped product. */
	if (width <= 0 || height <= 0 ||
	    width > NSK_OFFSCREEN_MAX_PIXELS / height)
		return NULL;

	/* Drop the supersampling factor rather than the raster: a diagram too
	 * big to oversample is still worth caching at 1:1. */
	while (ss > 1 && (long) width * height >
			NSK_OFFSCREEN_MAX_PIXELS / (ss * ss))
		ss--;

	sw = width * ss;
	sh = height * ss;

	/* BITMAP_NONE (rather than BITMAP_OPAQUE) gives an ABGR8888 surface,
	 * which is what the bitmap plotter alpha-blends from. */
	bm = guit->bitmap->create(width, height, BITMAP_NONE);
	if (bm == NULL)
		return NULL;

	buffer = guit->bitmap->get_buffer(bm);
	stride_words = guit->bitmap->get_rowstride(bm) / 4;
	if (buffer == NULL || stride_words < width) {
		guit->bitmap->destroy(bm);
		return NULL;
	}

	/* The passes are rendered into a surface of their own rather than into
	 * the bitmap, because at ss > 1 they are larger than it. */
	sample = nsfb_new(NSFB_SURFACE_RAM);
	if (sample != NULL) {
		nsfb_set_geometry(sample, sw, sh, NSFB_FMT_XBGR8888);
		if (nsfb_init(sample) == -1) {
			framebuffer_surface_freeing(sample);
			nsfb_free(sample);
			sample = NULL;
		}
	}

	dark = malloc((size_t) sw * sh * sizeof(*dark));
	premul = malloc((size_t) sw * sh * sizeof(*premul));

	if (sample == NULL || dark == NULL || premul == NULL) {
		if (sample != NULL) {
			framebuffer_surface_freeing(sample);
			nsfb_free(sample);
		}
		free(dark);
		free(premul);
		guit->bitmap->destroy(bm);
		return NULL;
	}

	nsfb_get_buffer(sample, &sbuffer, &sstride_words);
	sstride_words /= 4;

	previous = framebuffer_set_surface(sample);
	nsk_offscreen_passes(sample, sbuffer, sstride_words, sw, sh,
			draw, pw, dark, premul);
	framebuffer_set_surface(previous);

	free(dark);
	framebuffer_surface_freeing(sample);
	nsfb_free(sample);

	/* Box-filter the supersampled premultiplied result down, then undo the
	 * premultiplication once, which is what the bitmap plotter expects. */
	for (y = 0; y < height; y++) {
		uint32_t *dst = (uint32_t *) (void *)
				(buffer + (size_t) y * stride_words * 4);

		for (x = 0; x < width; x++) {
			unsigned a = 0, r = 0, g = 0, b = 0;
			int sx, sy;

			for (sy = 0; sy < ss; sy++) {
				const uint32_t *src = premul +
						(size_t) (y * ss + sy) * sw +
						x * ss;

				for (sx = 0; sx < ss; sx++) {
					uint32_t p = src[sx];
					a += p >> 24;
					b += (p >> 16) & 0xff;
					g += (p >> 8) & 0xff;
					r += p & 0xff;
				}
			}

			a /= (unsigned) ss * ss;
			if (a == 0) {
				dst[x] = 0;
				continue;
			}

			b /= (unsigned) ss * ss;
			g /= (unsigned) ss * ss;
			r /= (unsigned) ss * ss;

			b = b * 255 / a;
			g = g * 255 / a;
			r = r * 255 / a;
			if (b > 255) b = 255;
			if (g > 255) g = 255;
			if (r > 255) r = 255;

			dst[x] = (a << 24) | (b << 16) | (g << 8) | r;
		}
	}

	free(premul);

	guit->bitmap->modified(bm);

	return bm;
}


/* exported interface documented in kolibrios/offscreen.h */
bool nsk_offscreen_rotate(struct bitmap *bitmap, int quarter_turns)
{
	uint8_t *buffer;
	uint32_t *copy;
	int stride_words;
	int width, height;
	int cx2, cy2;
	int x, y;
	int turns = ((quarter_turns % 4) + 4) % 4;

	if (bitmap == NULL || turns == 0)
		return false;

	width = guit->bitmap->get_width(bitmap);
	height = guit->bitmap->get_height(bitmap);
	buffer = guit->bitmap->get_buffer(bitmap);
	stride_words = guit->bitmap->get_rowstride(bitmap) / 4;

	if (buffer == NULL || width <= 0 || height <= 0)
		return false;

	copy = malloc((size_t) width * height * sizeof(*copy));
	if (copy == NULL)
		return false;

	for (y = 0; y < height; y++) {
		memcpy(copy + (size_t) y * width,
		       buffer + (size_t) y * stride_words * 4,
		       (size_t) width * sizeof(*copy));
	}

	/* Centres are held doubled so an even extent, whose centre falls
	 * between two pixels, still maps pixel-to-pixel. */
	cx2 = width - 1;
	cy2 = height - 1;

	for (y = 0; y < height; y++) {
		uint32_t *dst = (uint32_t *) (void *)
				(buffer + (size_t) y * stride_words * 4);

		for (x = 0; x < width; x++) {
			int dx2 = 2 * x - cx2;
			int dy2 = 2 * y - cy2;
			int sx2, sy2, sx, sy;

			switch (turns) {
			case 1:		/* 90 degrees clockwise */
				sx2 = dy2;
				sy2 = -dx2;
				break;
			case 2:
				sx2 = -dx2;
				sy2 = -dy2;
				break;
			default:	/* 270 degrees clockwise */
				sx2 = -dy2;
				sy2 = dx2;
				break;
			}

			sx = (sx2 + cx2) / 2;
			sy = (sy2 + cy2) / 2;

			if ((sx2 + cx2) % 2 != 0 || (sy2 + cy2) % 2 != 0 ||
			    sx < 0 || sx >= width || sy < 0 || sy >= height) {
				dst[x] = 0;
				continue;
			}

			dst[x] = copy[(size_t) sy * width + sx];
		}
	}

	free(copy);

	guit->bitmap->modified(bitmap);

	return true;
}


/* exported interface documented in kolibrios/offscreen.h */
bool nsk_offscreen_flip(struct bitmap *bitmap, bool flip_x, bool flip_y)
{
	uint8_t *buffer;
	int stride_words;
	int width, height;
	int x, y;

	if (bitmap == NULL || (!flip_x && !flip_y))
		return false;

	width = guit->bitmap->get_width(bitmap);
	height = guit->bitmap->get_height(bitmap);
	buffer = guit->bitmap->get_buffer(bitmap);
	stride_words = guit->bitmap->get_rowstride(bitmap) / 4;

	if (buffer == NULL || width <= 0 || height <= 0)
		return false;

	if (flip_x) {
		for (y = 0; y < height; y++) {
			uint32_t *row = (uint32_t *) (void *)
					(buffer + (size_t) y * stride_words * 4);

			for (x = 0; x < width / 2; x++) {
				uint32_t t = row[x];

				row[x] = row[width - 1 - x];
				row[width - 1 - x] = t;
			}
		}
	}

	if (flip_y) {
		for (y = 0; y < height / 2; y++) {
			uint32_t *a = (uint32_t *) (void *)
					(buffer + (size_t) y * stride_words * 4);
			uint32_t *b = (uint32_t *) (void *)
					(buffer + (size_t) (height - 1 - y) *
					 stride_words * 4);

			for (x = 0; x < width; x++) {
				uint32_t t = a[x];

				a[x] = b[x];
				b[x] = t;
			}
		}
	}

	guit->bitmap->modified(bitmap);

	return true;
}
