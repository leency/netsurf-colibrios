/*
 * Copyright 2011 John-Mark Bell <jmb@netsurf-browser.org>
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
#include <stdlib.h>
#include <string.h>

#include "utils/utils.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "netsurf/plotters.h"
#include "netsurf/bitmap.h"
#include "netsurf/content.h"
#include "netsurf/layout.h"
#include "desktop/gui_internal.h"
#include "desktop/bitmap.h"

#include "image/avif.h"
#include "image/tgs.h"
#include "image/bmp.h"
#include "image/gif.h"
#include "image/ico.h"
#include "image/jpeg.h"
#include "image/jpegxl.h"
#include "image/nssprite.h"
#include "image/png.h"
#include "image/rsvg.h"
#include "image/svg.h"
#include "image/webp.h"
#include "image/video.h"
#include "image/image.h"

/**
 * Initialise image content handlers
 *
 * \return NSERROR_OK on success, appropriate error otherwise.
 */
nserror image_init(void)
{
	nserror error = NSERROR_OK;

#ifdef WITH_BMP
	error = nsbmp_init();
	if (error != NSERROR_OK)
		return error;
#endif

#ifdef WITH_GIF
	error = nsgif_init();
	if (error != NSERROR_OK)
		return error;
#endif

#ifdef WITH_BMP
	error = nsico_init();
	if (error != NSERROR_OK)
		return error;
#endif

#ifdef WITH_JPEG
	error = nsjpeg_init();
	if (error != NSERROR_OK)
		return error;
#endif

#ifdef WITH_JPEGXL
	error = nsjpegxl_init();
	if (error != NSERROR_OK)
		return error;
#endif

#ifdef WITH_PNG
	error = nspng_init();
	if (error != NSERROR_OK)
		return error;
#endif

#ifdef WITH_NSSPRITE
	error = nssprite_init();
	if (error != NSERROR_OK)
		return error;
#endif

	/* Prefer rsvg over libsvgtiny for svgs */
#ifdef WITH_NS_SVG
	error = svg_init();
	if (error != NSERROR_OK)
		return error;
#endif
#ifdef WITH_RSVG
	error = nsrsvg_init();
	if (error != NSERROR_OK)
		return error;
#endif

#ifdef WITH_WEBP
	error = nswebp_init();
	if (error != NSERROR_OK)
		return error;
#endif

#ifdef WITH_AVIF
	error = nsavif_init();
	if (error != NSERROR_OK)
		return error;
#endif

#ifdef WITH_TGS
	error = nstgs_init();
	if (error != NSERROR_OK)
		return error;
#endif

#ifdef WITH_VIDEO
	/* video/* decodes to a moving bitmap and is registered here with the
	 * still images for that reason -- see image/video.c. */
	error = nsvideo_init();
	if (error != NSERROR_OK)
		return error;
#endif

	return error;
}


bool image_bitmap_plot(struct bitmap *bitmap,
		       struct content_redraw_data *data,
		       const struct rect *clip,
		       const struct redraw_context *ctx)
{
	bitmap_flags_t flags = BITMAPF_NONE;

	int width;
	int height;
	unsigned char *pixel;
	plot_style_t fill_style;
	struct rect area;

	width = guit->bitmap->get_width(bitmap);
	if (width == 1) {
		height = guit->bitmap->get_height(bitmap);
		if (height == 1) {
			/* optimise 1x1 bitmap plot */
			pixel = guit->bitmap->get_buffer(bitmap);
			fill_style.fill_colour = bitmap_pixel_to_colour(pixel);

			if (guit->bitmap->get_opaque(bitmap) ||
			    ((fill_style.fill_colour & 0xff000000) == 0xff000000)) {

				area = *clip;

				if (data->repeat_x != true) {
					area.x0 = data->x;
					area.x1 = data->x + data->width;
				}

				if (data->repeat_y != true) {
					area.y0 = data->y;
					area.y1 = data->y + data->height;
				}

				/* bitmap_pixel_to_colour() gives straight alpha
				 * (0xff = opaque) but the plotters take NetSurf's
				 * inverse alpha (0 = opaque): passed through as it
				 * was, every opaque 1x1 image -- the classic scaled
				 * spacer/swatch GIF or PNG -- was dropped as a fully
				 * transparent fill and painted nothing. */
				fill_style.fill_colour &= 0x00ffffff;
				fill_style.stroke_type = PLOT_OP_TYPE_NONE;
				fill_style.fill_type = PLOT_OP_TYPE_SOLID;

				return (ctx->plot->rectangle(ctx,
							     &fill_style,
							     &area) == NSERROR_OK);

			} else if ((fill_style.fill_colour & 0xff000000) == 0) {
				/* transparent pixel used as spacer, skip it */
				return true;
			}
		}
	}

	/* do the plot */
	if (data->repeat_x)
		flags |= BITMAPF_REPEAT_X;
	if (data->repeat_y)
		flags |= BITMAPF_REPEAT_Y;

	return (ctx->plot->bitmap(ctx,
				  bitmap,
				  data->x, data->y,
				  data->width, data->height,
				  data->background_colour,
				  flags) == NSERROR_OK);
}


/* Colours are 0xBBGGRR: quiet warm greys, nothing that shouts. */
static const plot_style_t plot_style_holder = {
	.fill_type = PLOT_OP_TYPE_SOLID,
	.fill_colour = 0xf5f3f1,
};

static const plot_style_t plot_style_holder_badge = {
	.fill_type = PLOT_OP_TYPE_SOLID,
	.fill_colour = 0xffffff,
};

static const plot_style_t plot_style_holder_glyph = {
	.fill_type = PLOT_OP_TYPE_SOLID,
	.fill_colour = 0xc4b8ac,
};

static const plot_font_style_t plot_fstyle_holder = {
	.family = PLOT_FONT_FAMILY_SANS_SERIF,
	.size = 13 * PLOT_STYLE_SCALE,
	.weight = 400,
	.flags = FONTF_NONE,
	.background = 0xf5f3f1,
	.foreground = 0x8a8078,
};


/* Exported: see image.h */
bool image_plot_holder(const char *label, bool play_badge,
		       int x, int y, int width, int height,
		       const struct redraw_context *ctx)
{
	struct rect r = {
		.x0 = x, .y0 = y,
		.x1 = x + width, .y1 = y + height,
	};
	size_t llen = (label != NULL) ? strlen(label) : 0;
	int cx = x + width / 2;
	int cy = y + height / 2;
	int radius = (width < height ? width : height) / 6;
	bool badge = play_badge && (width >= 72 && height >= 56);
	int lwidth = 0;
	bool text;

	if (ctx->plot->rectangle(ctx, &plot_style_holder, &r) != NSERROR_OK)
		return false;

	if (radius > 24)
		radius = 24;
	else if (radius < 12)
		radius = 12;

	/* The caption is dropped when it will not fit rather than at a fixed
	 * box size: "SVG" fits in a icon-sized box that "Video is not
	 * supported" does not. */
	if (llen == 0 ||
	    guit->layout->width(&plot_fstyle_holder, label, llen,
				&lwidth) != NSERROR_OK) {
		text = false;
	} else {
		text = (lwidth + 8 <= width) &&
			(height >= (badge ? 110 : 22));
	}

	if (badge) {
		/* With a caption below, the badge sits a little above centre
		 * so the pair reads as one centred unit. */
		int by = text ? cy - 12 : cy;
		int tri[6];

		if (ctx->plot->disc(ctx, &plot_style_holder_badge,
				cx, by, radius) != NSERROR_OK)
			return false;

		/* Right-pointing play triangle, nudged right of centre to
		 * LOOK centred -- optical, not arithmetic. */
		tri[0] = cx - radius * 4 / 12 + 1;
		tri[1] = by - radius * 6 / 12;
		tri[2] = tri[0];
		tri[3] = by + radius * 6 / 12;
		tri[4] = cx + radius * 7 / 12 + 1;
		tri[5] = by;

		if (ctx->plot->polygon(ctx, &plot_style_holder_glyph,
				tri, 3) != NSERROR_OK)
			return false;
	}

	if (text) {
		/* Top of the line; the plotter wants a baseline. Under a
		 * badge the caption hangs below it, otherwise it is centred
		 * in the panel on its own. */
		int ty = badge ? (cy - 12) + radius + 8 : cy - 8;

		if (ctx->plot->text(ctx, &plot_fstyle_holder,
				cx - lwidth / 2, ty + 13,
				label, llen) != NSERROR_OK)
			return false;
	}

	return true;
}
