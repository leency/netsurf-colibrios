/*
 * Copyright 2008 Vincent Sanders <vince@simtec.co.uk>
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

/**
 * \file
 * Framebuffer implementation of generic bitmap interface.
 */

#include <inttypes.h>
#include <sys/types.h>
#include <stdbool.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <libnsfb.h>
#include <libnsfb_plot.h>

#include "utils/log.h"
#include "utils/utils.h"
#include "netsurf/bitmap.h"
#include "netsurf/plotters.h"
#include "netsurf/content.h"

#include "kolibrios/gui.h"
#include "kolibrios/fbtk.h"
#include "kolibrios/framebuffer.h"
#include "kolibrios/bitmap.h"


/**
 * Create a bitmap.
 *
 * \param  width   width of image in pixels
 * \param  height  width of image in pixels
 * \param  state   a flag word indicating the initial state
 * \return an opaque struct bitmap, or NULL on memory exhaustion
 */
extern void nsk_log(const char *);

/* Bitmap creation is not a rare event: a page is hundreds of images, an
 * animated GIF is one per frame, and every one used to cost two nsk_log()
 * lines -- each an fflush()ed write to a FAT16 file whose cost grows with its
 * length (see the note in kolibri_debug.c). Only the failure paths log now;
 * those are rare and worth knowing about. */
static void *bitmap_create(int width, int height, enum gui_bitmap_flags flags)
{
	nsfb_t *bm;
	unsigned char *buf = NULL;

	bm = nsfb_new(NSFB_SURFACE_RAM);
	if (bm == NULL) {
		nsk_log("BMP nsfb_new(RAM)=NULL\n");
		return NULL;
	}

	if ((flags & BITMAP_OPAQUE) == 0) {
		nsfb_set_geometry(bm, width, height, NSFB_FMT_ABGR8888);
	} else {
		nsfb_set_geometry(bm, width, height, NSFB_FMT_XBGR8888);
	}

	if (nsfb_init(bm) == -1) {
		char b[96];
		sprintf(b, "BMPALLOCFAIL %dx%d\n", width, height);
		nsk_log(b);
		framebuffer_surface_freeing(bm);
		nsfb_free(bm);
		return NULL;
	}

	nsfb_get_buffer(bm, &buf, NULL);
	if (buf == NULL) {
		nsk_log("BMP init ok but no buffer\n");
		framebuffer_surface_freeing(bm);
		nsfb_free(bm);
		return NULL;
	}

	return bm;
}


/**
 * Return a pointer to the pixel data in a bitmap.
 *
 * \param  bitmap  a bitmap, as returned by bitmap_create()
 * \return pointer to the pixel buffer
 *
 * The pixel data is packed as BITMAP_FORMAT, possibly with padding at the end
 * of rows. The width of a row in bytes is given by bitmap_get_rowstride().
 */
static unsigned char *bitmap_get_buffer(void *bitmap)
{
	nsfb_t *bm = bitmap;
	unsigned char *bmpptr;

	assert(bm != NULL);

	nsfb_get_buffer(bm, &bmpptr, NULL);

	return bmpptr;
}


/**
 * Find the width of a pixel row in bytes.
 *
 * \param  bitmap  a bitmap, as returned by bitmap_create()
 * \return width of a pixel row in the bitmap
 */
static size_t bitmap_get_rowstride(void *bitmap)
{
	nsfb_t *bm = bitmap;
	int bmpstride;

	assert(bm != NULL);

	nsfb_get_buffer(bm, NULL, &bmpstride);

	return bmpstride;
}


/**
 * Free a bitmap.
 *
 * \param  bitmap  a bitmap, as returned by bitmap_create()
 */
static void bitmap_destroy(void *bitmap)
{
	nsfb_t *bm = bitmap;

	assert(bm != NULL);

	framebuffer_surface_freeing(bm);
	nsfb_free(bm);
}


/**
 * The bitmap image has changed, so flush any persistant cache.
 *
 * \param  bitmap  a bitmap, as returned by bitmap_create()
 */
static void bitmap_modified(void *bitmap)
{
	(void) bitmap;
}

/**
 * Sets wether a bitmap should be plotted opaque
 *
 * \param  bitmap  a bitmap, as returned by bitmap_create()
 * \param  opaque  whether the bitmap should be plotted opaque
 */
static void bitmap_set_opaque(void *bitmap, bool opaque)
{
	nsfb_t *bm = bitmap;

	assert(bm != NULL);

	if (opaque) {
		nsfb_set_geometry(bm, 0, 0, NSFB_FMT_XBGR8888);
	} else {
		nsfb_set_geometry(bm, 0, 0, NSFB_FMT_ABGR8888);
	}
}


/**
 * Gets weather a bitmap should be plotted opaque
 *
 * \param  bitmap  a bitmap, as returned by bitmap_create()
 */
bool framebuffer_bitmap_get_opaque(void *bitmap)
{
	nsfb_t *bm = bitmap;
	enum nsfb_format_e format;

	assert(bm != NULL);

	nsfb_get_geometry(bm, NULL, NULL, &format);

	if (format == NSFB_FMT_ABGR8888)
		return false;

	return true;
}

static int bitmap_get_width(void *bitmap)
{
	nsfb_t *bm = bitmap;
	int width;

	assert(bm != NULL);

	nsfb_get_geometry(bm, &width, NULL, NULL);

	return(width);
}

static int bitmap_get_height(void *bitmap)
{
	nsfb_t *bm = bitmap;
	int height;

	assert(bm != NULL);

	nsfb_get_geometry(bm, NULL, &height, NULL);

	return(height);
}

/**
 * Render content into a bitmap.
 *
 * \param bitmap the bitmap to draw to
 * \param content content structure to render
 * \return true on success and bitmap updated else false
 */
/* Set for the duration of a page paint; see fb_redraw() in gui.c. */
extern int nsk_in_paint;

static nserror
bitmap_render(struct bitmap *bitmap,
	      struct hlcache_handle *content)
{
	nsfb_t *tbm = (nsfb_t *)bitmap; /* target bitmap */
	nsfb_t *bm; /* temporary bitmap */
	nsfb_t *current; /* current main fb */
	int width, height; /* target bitmap width height */
	int cwidth, cheight;/* content width /height */
	nsfb_bbox_t loc;

	struct redraw_context ctx = {
		.interactive = false,
		.background_images = true,
		.plot = &fb_plotters
	};

	nsfb_get_geometry(tbm, &width, &height, NULL);

	/* Never render a thumbnail from inside a page paint. This swaps the
	 * global framebuffer surface out from under the paint in progress,
	 * and it opens a second top-level knockout session on top of the
	 * one the paint owns -- whose queued rectangles then flush into the
	 * thumbnail instead of onto the screen. acid3 gets here through a
	 * synchronous re-box inside the paint: an object completes, the
	 * browser window broadcasts DONE, and history asks for a thumbnail.
	 * Hand back a blank one; local history re-renders on the next
	 * navigation anyway. */
	if (nsk_in_paint) {
		unsigned char *buf = NULL;
		int stride = 0;
		{ extern void nsk_log(const char *);
		  nsk_log("THUMB skip (re-entrant paint)\n"); }
		nsfb_get_buffer(tbm, &buf, &stride);
		if (buf != NULL) {
			memset(buf, 0xFF, (size_t)stride * (size_t)height);
		}
		return NSERROR_OK;
	}

	NSLOG(netsurf, INFO, "width %d, height %d", width, height);

	/* Calculate size of buffer to render the content into */
	/* We get the width from the largest of the bitmap width and the content
	 * width, unless it exceeds 1024, in which case we use 1024. This means
	 * we never create excessively large render buffers for huge contents,
	 * which would eat memory and cripple performance. */
	cwidth = max(width, min(content_get_width(content), 1024));
	/* The height is set in proportion with the width, according to the
	 * aspect ratio of the required thumbnail. */
	cheight = ((cwidth * height) + (width / 2)) / width;

	/* create temporary surface */
	bm = nsfb_new(NSFB_SURFACE_RAM);
	if (bm == NULL) {
		return NSERROR_NOMEM;
	}

	nsfb_set_geometry(bm, cwidth, cheight, NSFB_FMT_XBGR8888);

	if (nsfb_init(bm) == -1) {
		framebuffer_surface_freeing(bm);
		nsfb_free(bm);
		return NSERROR_NOMEM;
	}

	current = framebuffer_set_surface(bm);

	/* render the content into temporary surface */
	content_scaled_redraw(content, cwidth, cheight, &ctx);

	framebuffer_set_surface(current);

	/* Scale (nearest) into the thumbnail, converting the layout as it
	 * goes. `bm` was PAINTED, so its words are in the surface layout
	 * [X,B,G,R]; the thumbnail is later fed to the bitmap PLOTTER as
	 * nsfb_colour_t (0xAABBGGRR). nsfb_plot_copy() read the surface words
	 * as colours and ran them through colour_to_pixel() a second time,
	 * and a white page came out cyan in the history window. screenshot.c
	 * and offscreen.c convert the same way by hand. */
	{
		unsigned char *sbuf = NULL, *dbuf = NULL;
		int sstride = 0, dstride = 0, x, y;

		nsfb_get_buffer(bm, &sbuf, &sstride);
		nsfb_get_buffer(tbm, &dbuf, &dstride);
		if (sbuf != NULL && dbuf != NULL && cwidth > 0 && cheight > 0) {
			for (y = 0; y < height; y++) {
				int sy = (int) ((long long) y * cheight / height);
				const uint32_t *srow = (const uint32_t *)
					(const void *) (sbuf + (size_t) sy * sstride);
				uint32_t *drow = (uint32_t *) (void *)
					(dbuf + (size_t) y * dstride);

				for (x = 0; x < width; x++) {
					int sx = (int) ((long long) x * cwidth / width);
					uint32_t p = srow[sx];

					/* surface [X,B,G,R] = R<<24|G<<16|B<<8
					 * -> colour 0xAABBGGRR. B is the
					 * surface word's bits 15:8, so it
					 * shifts UP; `>> 8` took bits 31:24
					 * (red) and every thumbnail had B := R
					 * -- greys survived, which is why the
					 * white-page test looked right. */
					drow[x] = 0xFF000000u |
						((p << 8) & 0x00FF0000u) |	/* B */
						((p >> 8) & 0x0000FF00u) |	/* G */
						(p >> 24);			/* R */
				}
			}
		}
	}
	(void) loc;

	framebuffer_surface_freeing(bm);
	nsfb_free(bm);

	return NSERROR_OK;
}

static struct gui_bitmap_table bitmap_table = {
	.create = bitmap_create,
	.destroy = bitmap_destroy,
	.set_opaque = bitmap_set_opaque,
	.get_opaque = framebuffer_bitmap_get_opaque,
	.get_buffer = bitmap_get_buffer,
	.get_rowstride = bitmap_get_rowstride,
	.get_width = bitmap_get_width,
	.get_height = bitmap_get_height,
	.modified = bitmap_modified,
	.render = bitmap_render,
};

struct gui_bitmap_table *framebuffer_bitmap_table = &bitmap_table;


/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
