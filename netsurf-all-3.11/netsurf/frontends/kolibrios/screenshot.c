/*
 * ColibriOS autotest support: render the current browser page into an
 * off-screen RAM surface and save it as a full-page PNG screenshot.
 *
 * Used by the external web-stability test harness (see Work/webtest): the
 * harness launches "netsurf S <shot.png> <url>", NetSurf loads the page and,
 * once it settles, calls nsk_screenshot_save() and exits. The presence of the
 * PNG after the process ends is the harness's pass/crash signal.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdbool.h>

#include <png.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>

#include "utils/errors.h"
#include "netsurf/types.h"
#include "netsurf/plotters.h"
#include "netsurf/browser_window.h"

#include "kolibrios/framebuffer.h"
#include "kolibrios/kolibri_debug.h"

#include "kolibrios/screenshot.h"

extern void nsk_log(const char *str);

/* Whatever we render into must fit in one RAM allocation of w*h*4 bytes, so a
 * multi-thousand-pixel page is captured from the top down to this height; the
 * width is likewise bounded. Both are generous relative to a viewport. */
#ifndef NSK_SHOT_MAX_H
#define NSK_SHOT_MAX_H 4096
#endif
#ifndef NSK_SHOT_MAX_W
#define NSK_SHOT_MAX_W 2048
#endif

/* Serialize the RAM surface as an RGB PNG. */
static nserror nsk_png_write_surface(nsfb_t *bm, const char *path)
{
	int w = 0, h = 0, stride = 0;
	enum nsfb_format_e fmt;
	uint8_t *buf = NULL;
	FILE *fp;
	png_structp png;
	png_infop info;
	uint8_t *row;
	int y, x;

	nsfb_get_geometry(bm, &w, &h, &fmt);
	nsfb_get_buffer(bm, &buf, &stride);
	if (buf == NULL || w <= 0 || h <= 0)
		return NSERROR_SAVE_FAILED;

	fp = fopen(path, "wb");
	if (fp == NULL) {
		nsk_log("AUTOSHOT fopen failed\n");
		return NSERROR_SAVE_FAILED;
	}

	png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	if (png == NULL) {
		fclose(fp);
		return NSERROR_SAVE_FAILED;
	}
	info = png_create_info_struct(png);
	if (info == NULL) {
		png_destroy_write_struct(&png, NULL);
		fclose(fp);
		return NSERROR_SAVE_FAILED;
	}

	row = malloc((size_t)w * 3);
	if (row == NULL) {
		png_destroy_write_struct(&png, &info);
		fclose(fp);
		return NSERROR_NOMEM;
	}

	if (setjmp(png_jmpbuf(png))) {
		free(row);
		png_destroy_write_struct(&png, &info);
		fclose(fp);
		return NSERROR_SAVE_FAILED;
	}

	png_init_io(png, fp);
	/* Low compression: the target CPU is slow and this still shrinks the
	 * image several-fold versus raw. */
	png_set_compression_level(png, 2);
	png_set_IHDR(png, info, (png_uint_32)w, (png_uint_32)h, 8,
		     PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
		     PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
	png_write_info(png, info);

	for (y = 0; y < h; y++) {
		uint8_t *src = buf + (size_t)y * stride;
		/* Surface pixels are laid out in memory as [X, B, G, R]
		 * (see libnsfb 32bpp-xbgr8888.c ColibriOS note). */
		for (x = 0; x < w; x++) {
			row[x * 3 + 0] = src[x * 4 + 3]; /* R */
			row[x * 3 + 1] = src[x * 4 + 2]; /* G */
			row[x * 3 + 2] = src[x * 4 + 1]; /* B */
		}
		png_write_row(png, row);
	}

	png_write_end(png, info);
	png_destroy_write_struct(&png, &info);
	free(row);
	fclose(fp);
	return NSERROR_OK;
}

/* exported interface documented in kolibrios/screenshot.h */
nserror nsk_window_dump(const char *path)
{
	nsfb_t *screen = framebuffer_screen_surface();

	if (screen == NULL || path == NULL)
		return NSERROR_BAD_PARAMETER;

	/* No render: the canvas is taken as it stands, which is the point --
	 * anything drawn over the page after browser_window_redraw (the
	 * caret, the chrome widgets) and anything left behind by a paint that
	 * did not cover its own tracks is only visible here. */
	return nsk_png_write_surface(screen, path);
}

/* exported interface documented in kolibrios/screenshot.h */
nserror nsk_screenshot_save(struct browser_window *bw, const char *path)
{
	int cw = 0, ch = 0;
	nsfb_t *bm = NULL;
	nsfb_t *current;
	struct rect clip;
	nserror res;
	struct redraw_context ctx = {
		.interactive = false,
		.background_images = true,
		.plot = &fb_plotters
	};

	if (bw == NULL || path == NULL)
		return NSERROR_BAD_PARAMETER;

	/* Full laid-out document size (scaled). The page was laid out at the
	 * window width, so these dimensions render the page 1:1. */
	if (browser_window_get_extents(bw, true, &cw, &ch) != NSERROR_OK ||
	    cw <= 0 || ch <= 0) {
		cw = 800;
		ch = 600;
	}

	/* Never smaller than the window. The document's extents leave out
	 * everything that is not in its flow, and a page whose whole content
	 * is an overlay measures almost nothing: youtube.com behind its
	 * cookie dialog is a 99px document under 605px of modal. Shooting
	 * those 99 pixels would miss the very thing on screen -- and, since
	 * the loop below refused to allocate anything under 256 tall, it
	 * failed outright with "screenshot failed (err=2)". */
	{
		int vw = 0, vh = 0;

		if (browser_window_get_dimensions(bw, &vw, &vh) ==
				NSERROR_OK) {
			if (vw > cw)
				cw = vw;
			if (vh > ch)
				ch = vh;
		}
	}

	if (cw > NSK_SHOT_MAX_W)
		cw = NSK_SHOT_MAX_W;
	if (ch > NSK_SHOT_MAX_H)
		ch = NSK_SHOT_MAX_H;

	/* Size the surface against the RAM that is actually there, BEFORE
	 * asking for it.
	 *
	 * The halving loop below reacts to a failed allocation, and on
	 * ColibriOS that never happens: the kernel hands back address space
	 * and finds the pages when they are first touched. So realloc() in
	 * ram_initialise() succeeds, nsfb_plot_clg() writes the first pixel
	 * and the process takes a page fault instead -- browserscore.dev,
	 * 2026-09-08: `CRASH exc=14 eip=... free=4K`, _fill+0x21f under
	 * _clg+0x1f under _nsk_screenshot_save+0x1c7. A fully expanded page
	 * asks for the maximum 2048x4096x4 = 32 MB on top of a heap that has
	 * already taken the machine, and F10 kills the browser at exactly the
	 * moment there is something worth photographing.
	 *
	 * Half of free RAM, and never the last 16 MB: the render that follows
	 * allocates too (glyph caches, decoded images), and a shot that
	 * survives long enough to fault in the PNG writer is no better. */
	{
		unsigned int free_kb = nsk_free_ram_kb();
		unsigned int budget_kb = (free_kb > 16u * 1024u) ?
					 (free_kb - 16u * 1024u) / 2u : 0u;
		int max_h = (int) ((budget_kb * 1024u) /
				   ((unsigned int) cw * 4u));

		if (max_h < ch) {
			char b[96];

			sprintf(b, "AUTOSHOT ram free=%uK cap h=%d (want %d)\n",
				free_kb, max_h, ch);
			nsk_log(b);
			ch = max_h;
		}
		/* Nothing worth rendering, and no allocation to fault on:
		 * say so instead of taking the process with us. */
		if (ch < 64)
			return NSERROR_NOMEM;
	}

	/* Allocate the off-screen surface, halving the height on failure so a
	 * huge page still yields a (shorter) screenshot rather than nothing.
	 * The first attempt is always made at the full height, however small
	 * that is -- the floor is on how far the halving goes, not on what
	 * may be asked for. */
	for (;;) {
		bm = nsfb_new(NSFB_SURFACE_RAM);
		if (bm != NULL) {
			nsfb_set_geometry(bm, cw, ch, NSFB_FMT_XBGR8888);
			if (nsfb_init(bm) != -1)
				break;
			framebuffer_surface_freeing(bm);
			nsfb_free(bm);
			bm = NULL;
		}
		if (ch < 512)
			break;		/* not worth halving any further */
		ch /= 2;
	}
	if (bm == NULL)
		return NSERROR_NOMEM;

	{ char b[96]; sprintf(b, "AUTOSHOT render %dx%d\n", cw, ch);
	  nsk_log(b); }

	current = framebuffer_set_surface(bm);

	/* White background: pages without an opaque body background would
	 * otherwise show the uninitialised buffer. */
	nsfb_plot_clg(bm, 0xFFFFFFFF);

	clip.x0 = 0; clip.y0 = 0; clip.x1 = cw; clip.y1 = ch;
	{
	extern int nsk_in_paint;	/* gui.c */

	/* Bracketed like the screen paint in gui.c: bitmap_render() refuses to
	 * render a history thumbnail inside a paint (it would swap the surface
	 * and open a second knockout session over this one, and the
	 * screenshot's queued rectangles went into the thumbnail). */
	nsk_in_paint++;
	browser_window_redraw(bw, 0, 0, &clip, &ctx);
	nsk_in_paint--;
	}

	framebuffer_set_surface(current);

	res = nsk_png_write_surface(bm, path);
	framebuffer_surface_freeing(bm);
	nsfb_free(bm);
	return res;
}
