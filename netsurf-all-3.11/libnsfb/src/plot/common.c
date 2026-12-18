/*
 * Copyright 2009 Vincent Sanders <vince@simtec.co.uk>
 * Copyright 2010 Michael Drake <tlsa@netsurf-browser.org>
 *
 * Plot code common to all bpp just with differing types
 *
 * This file is part of libnsfb, http://www.netsurf-browser.org/
 * Licenced under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 */

#ifndef PLOT_TYPE
#error PLOT_TYPE must be set to uint8_t, uint16_t, or uint32_t
#endif
#ifndef PLOT_LINELEN
#error PLOT_LINELEN must be a macro to increment a line length
#endif

#include <stdio.h>

#include "palette.h"

#define SIGN(x)  ((x<0) ?  -1  :  ((x>0) ? 1 : 0))

static bool
line(nsfb_t *nsfb, int linec, nsfb_bbox_t *line, nsfb_plot_pen_t *pen)
{
        int w;
        PLOT_TYPE ent;
        PLOT_TYPE *pvideo;
        int x, y, i;
        int dx, dy, sdy;
        int dxabs, dyabs;

        ent = colour_to_pixel(nsfb, pen->stroke_colour);

        for (;linec > 0; linec--) {

                if (line->y0 == line->y1) {
                        /* horizontal line special cased */

                        if (!nsfb_plot_clip_ctx(nsfb, line)) {
                                /* line outside clipping */
                                line++;
                                continue;
                        }

                        pvideo = get_xy_loc(nsfb, line->x0, line->y0);

                        w = line->x1 - line->x0;
                        while (w-- > 0)
                                *(pvideo + w) = ent;

                } else {
                        /* standard bresenham line */

                        if (!nsfb_plot_clip_line_ctx(nsfb, line)) {
                                /* line outside clipping */
                                line++;
                                continue;
                        }

                        /* the horizontal distance of the line */
                        dx = line->x1 - line->x0;
                        dxabs = abs (dx);

                        /* the vertical distance of the line */
                        dy = line->y1 - line->y0;
                        dyabs = abs (dy);

                        sdy = dx ? SIGN(dy) * SIGN(dx) : SIGN(dy);

                        if (dx >= 0)
                                pvideo = get_xy_loc(nsfb, line->x0, line->y0);
                        else
                                pvideo = get_xy_loc(nsfb, line->x1, line->y1);

                        x = dyabs >> 1;
                        y = dxabs >> 1;

                        if (dxabs >= dyabs) {
                                /* the line is more horizontal than vertical */
                                for (i = 0; i < dxabs; i++) {
                                        *pvideo = ent;

                                        pvideo++;
                                        y += dyabs;
                                        if (y >= dxabs) {
                                                y -= dxabs;
                                                pvideo += sdy * PLOT_LINELEN(nsfb->linelen);
                                        }
                                }
                        } else {
                                /* the line is more vertical than horizontal */
                                for (i = 0; i < dyabs; i++) {
                                        *pvideo = ent;
                                        pvideo += sdy * PLOT_LINELEN(nsfb->linelen);

                                        x += dxabs;
                                        if (x >= dyabs) {
                                                x -= dyabs;
                                                pvideo++;
                                        }
                                }
                        }

                }
                line++;
        }
        return true;
}


static bool point(nsfb_t *nsfb, int x, int y, nsfb_colour_t c)
{
        PLOT_TYPE *pvideo;

        /* check point lies within clipping region */
        if ((x < nsfb->clip.x0) ||
            (x >= nsfb->clip.x1) ||
            (y < nsfb->clip.y0) ||
            (y >= nsfb->clip.y1))
                return true;

        pvideo = get_xy_loc(nsfb, x, y);

        if ((c & 0xFF000000) != 0) {
                if ((c & 0xFF000000) != 0xFF000000) {
                        c = nsfb_plot_ablend(c, pixel_to_colour(nsfb, *pvideo));
                }

                *pvideo = colour_to_pixel(nsfb, c);
        }
        return true;
}

static bool
glyph1(nsfb_t *nsfb,
       nsfb_bbox_t *loc,
       const uint8_t *pixel,
       int pitch,
       nsfb_colour_t c)
{
        PLOT_TYPE *pvideo;
        PLOT_TYPE const *pvideo_limit;
        PLOT_TYPE fgcol;
        int xloop;
        int xoff, yoff; /* x and y offset into image */
        int x = loc->x0;
        int y = loc->y0;
        int width;
        int height;
        const size_t line_len = PLOT_LINELEN(nsfb->linelen);
        const uint8_t *row;

        if (!nsfb_plot_clip_ctx(nsfb, loc))
                return true;

        height = loc->y1 - y;
        width = loc->x1 - x;

        xoff = loc->x0 - x;
        yoff = loc->y0 - y;

        fgcol = colour_to_pixel(nsfb, c);

        pitch >>= 3; /* bits to bytes */

        pvideo = get_xy_loc(nsfb, x, loc->y0);
        pvideo_limit = pvideo + line_len * (height - yoff);
        row = pixel + yoff * pitch;

        for (; pvideo < pvideo_limit; pvideo += line_len) {
                for (xloop = xoff; xloop < width; xloop++) {

                        if (row[xloop / 8] & ((1<<7) >> (xloop % 8))) {
                                *(pvideo + xloop) = fgcol;
                        }
                }
                row += pitch;
        }

        return true;
}

static bool
glyph8(nsfb_t *nsfb,
       nsfb_bbox_t *loc,
       const uint8_t *pixel,
       int pitch,
       nsfb_colour_t c)
{
        PLOT_TYPE *pvideo;
        nsfb_colour_t fgcol;
        nsfb_colour_t abpixel; /* alphablended pixel */
        int xloop, yloop;
        int xoff, yoff; /* x and y offset into image */
        int x = loc->x0;
        int y = loc->y0;
        int width;
        int height;

        if (!nsfb_plot_clip_ctx(nsfb, loc))
                return true;

        height = (loc->y1 - loc->y0);
        width = (loc->x1 - loc->x0);

        xoff = loc->x0 - x;
        yoff = loc->y0 - y;

        pvideo = get_xy_loc(nsfb, loc->x0, loc->y0);

        fgcol = c & 0xFFFFFF;

        for (yloop = 0; yloop < height; yloop++) {
                for (xloop = 0; xloop < width; xloop++) {
                        abpixel = ((unsigned)pixel[((yoff + yloop) * pitch) + xloop + xoff] << 24) | fgcol;
                        if ((abpixel & 0xFF000000) != 0) {
                                /* pixel is not transparent */
                                if ((abpixel & 0xFF000000) != 0xFF000000) {
                                        abpixel = nsfb_plot_ablend(abpixel,
                                                                   pixel_to_colour(nsfb, *(pvideo + xloop)));
                                }

                                *(pvideo + xloop) = colour_to_pixel(nsfb, abpixel);
                        }
                }
                pvideo += PLOT_LINELEN(nsfb->linelen);
        }

        return true;
}

/**
 * Plot a subpixel (LCD) glyph -- see nsfb_plotfn_glyph_lcd_t.
 *
 * Unlike glyph8, which has one coverage value per pixel and can therefore build
 * a single ARGB value and hand it to nsfb_plot_ablend(), each channel here has
 * its own coverage and has to be blended against its own background channel.
 * nsfb_colour_t keeps red in bits 0-7, green in 8-15 and blue in 16-23.
 *
 * The source byte order is red, green, blue. Which physical subpixel each of
 * those lands on is the font rasteriser's business, not ours: FreeType renders
 * the outline three times at the offsets in its lcd_geometry, so a BGR panel is
 * handled by reversing that geometry rather than by swapping bytes here.
 *
 * The blend matches nsfb_plot_ablend()'s arithmetic (opacity against 0x100,
 * shifted by 8) so subpixel text sits alongside greyscale text consistently.
 */
static bool
glyph_lcd(nsfb_t *nsfb,
	  nsfb_bbox_t *loc,
	  const uint8_t *pixel,
	  int pitch,
	  nsfb_colour_t c)
{
        PLOT_TYPE *pvideo;
        int xloop, yloop;
        int xoff, yoff; /* x and y offset into image */
        int x = loc->x0;        /* kept because clipping rewrites loc */
        int y = loc->y0;
        int width;
        int height;
        const unsigned int fg_r = c & 0xFF;
        const unsigned int fg_g = (c >> 8) & 0xFF;
        const unsigned int fg_b = (c >> 16) & 0xFF;

        if (!nsfb_plot_clip_ctx(nsfb, loc))
                return true;

        height = loc->y1 - loc->y0;
        width = loc->x1 - loc->x0;

        xoff = loc->x0 - x;
        yoff = loc->y0 - y;

        pvideo = get_xy_loc(nsfb, loc->x0, loc->y0);

        for (yloop = 0; yloop < height; yloop++) {
                const uint8_t *row = pixel + (yoff + yloop) * pitch + xoff * 3;

                for (xloop = 0; xloop < width; xloop++) {
                        unsigned int ar = row[xloop * 3 + 0];
                        unsigned int ag = row[xloop * 3 + 1];
                        unsigned int ab = row[xloop * 3 + 2];
                        nsfb_colour_t bg;
                        unsigned int r, g, b;

                        if ((ar | ag | ab) == 0)
                                continue;       /* fully transparent pixel */

                        bg = pixel_to_colour(nsfb, *(pvideo + xloop));

                        r = ((fg_r * ar) + ((bg & 0xFF) * (0x100 - ar))) >> 8;
                        g = ((fg_g * ag) +
                             (((bg >> 8) & 0xFF) * (0x100 - ag))) >> 8;
                        b = ((fg_b * ab) +
                             (((bg >> 16) & 0xFF) * (0x100 - ab))) >> 8;

                        if (r > 0xFF)
                                r = 0xFF;
                        if (g > 0xFF)
                                g = 0xFF;
                        if (b > 0xFF)
                                b = 0xFF;

                        *(pvideo + xloop) = colour_to_pixel(nsfb,
                                        (b << 16) | (g << 8) | r);
                }
                pvideo += PLOT_LINELEN(nsfb->linelen);
        }

        return true;
}

/**
 * Bilinear sample of a source bitmap, in 16.16 fixed point.
 *
 * \a fx / \a fy address the *centre* of the wanted source pixel, so the caller
 * has already subtracted the half-texel; coordinates outside the bitmap are
 * clamped to the edge rather than wrapped, which stops the right and bottom
 * rows fading into whatever the first row happens to contain.
 *
 * Interpolation is done on premultiplied values. Interpolating straight ABGR
 * would let the colour of a fully transparent neighbour bleed into an opaque
 * pixel, which shows up as a dark or coloured halo around anything with a cut
 * out alpha channel -- the exact case (icons, logos) where smoothing is most
 * visible.
 */
static inline nsfb_colour_t bitmap_sample_bilinear(
		const nsfb_colour_t *pixel, int bmp_width, int bmp_height,
		int bmp_stride, bool alpha, int32_t fx, int32_t fy)
{
	int x0, y0, x1, y1;
	int wx, wy;		/* interpolation weights, 0..256 */
	nsfb_colour_t c00, c01, c10, c11;
	int a00, a01, a10, a11;
	int top, bot, a, i;
	nsfb_colour_t out = 0;

	if (fx < 0) {
		x0 = 0;
		wx = 0;
	} else {
		x0 = fx >> 16;
		wx = (fx >> 8) & 0xFF;
		if (x0 >= bmp_width - 1) {
			x0 = bmp_width - 1;
			wx = 0;
		}
	}
	if (fy < 0) {
		y0 = 0;
		wy = 0;
	} else {
		y0 = fy >> 16;
		wy = (fy >> 8) & 0xFF;
		if (y0 >= bmp_height - 1) {
			y0 = bmp_height - 1;
			wy = 0;
		}
	}
	x1 = (x0 + 1 < bmp_width) ? x0 + 1 : x0;
	y1 = (y0 + 1 < bmp_height) ? y0 + 1 : y0;

	c00 = pixel[y0 * bmp_stride + x0];
	c01 = pixel[y0 * bmp_stride + x1];
	c10 = pixel[y1 * bmp_stride + x0];
	c11 = pixel[y1 * bmp_stride + x1];

	if (alpha) {
		a00 = (c00 >> 24) & 0xFF;
		a01 = (c01 >> 24) & 0xFF;
		a10 = (c10 >> 24) & 0xFF;
		a11 = (c11 >> 24) & 0xFF;

		/* alpha itself, carried at 255x so it shares a scale with the
		 * premultiplied colour lanes below */
		top = (a00 * 255) * (256 - wx) + (a01 * 255) * wx;
		bot = (a10 * 255) * (256 - wx) + (a11 * 255) * wx;
		a = ((top >> 8) * (256 - wy) + (bot >> 8) * wy) >> 8;
		a = (a + 127) / 255;
		if (a <= 0)
			return 0;	/* fully transparent; colour is moot */
		if (a > 0xFF)
			a = 0xFF;
		out = ((nsfb_colour_t) a) << 24;
	} else {
		a00 = a01 = a10 = a11 = 255;
		a = 255;
		out = 0xFF000000;
	}

	/* R, G and B occupy bits 0-7, 8-15 and 16-23; the loop treats them
	 * identically, so which lane is which does not matter here. */
	for (i = 0; i < 24; i += 8) {
		int v;

		top = (((c00 >> i) & 0xFF) * a00) * (256 - wx) +
		      (((c01 >> i) & 0xFF) * a01) * wx;
		bot = (((c10 >> i) & 0xFF) * a10) * (256 - wx) +
		      (((c11 >> i) & 0xFF) * a11) * wx;
		v = ((top >> 8) * (256 - wy) + (bot >> 8) * wy) >> 8;

		/* undo the premultiply */
		v = (v + a / 2) / a;
		if (v > 0xFF)
			v = 0xFF;
		out |= ((nsfb_colour_t) v) << i;
	}

	return out;
}

/**
 * Scaled bitmap plot with bilinear filtering; see nsfb_plot_smooth_scale.
 *
 * Same contract as bitmap_scaled() below, which dispatches here. Kept separate
 * rather than branching inside that function's inner loop: the nearest
 * neighbour path is on the hot path for every tiled background and wants its
 * incremental integer stepping left alone.
 */
static bool bitmap_scaled_smooth(nsfb_t *nsfb, const nsfb_bbox_t *loc,
		const nsfb_colour_t *pixel, int bmp_width, int bmp_height,
		int bmp_stride, bool alpha)
{
	PLOT_TYPE *pvideo;
	PLOT_TYPE *pvideo_limit;
	int xloop;
	int x = loc->x0;
	int y = loc->y0;
	int width = loc->x1 - loc->x0;
	int height = loc->y1 - loc->y0;
	int rheight, rwidth;
	int32_t stepx, stepy;	/* source pixels per destination pixel, 16.16 */
	int32_t fx_start, fy;
	nsfb_bbox_t clipped;
	bool set_dither = false;

	clipped.x0 = x;
	clipped.y0 = y;
	clipped.x1 = x + width;
	clipped.y1 = y + height;

	if (!nsfb_plot_clip_ctx(nsfb, &clipped))
		return true;

	rheight = (height > (clipped.y1 - clipped.y0)) ?
			(clipped.y1 - clipped.y0) : height;
	rwidth = (width > (clipped.x1 - clipped.x0)) ?
			(clipped.x1 - clipped.x0) : width;

	if (nsfb->palette != NULL &&
			nsfb_palette_dithering_on(nsfb->palette) == false) {
		nsfb_palette_dither_init(nsfb->palette, rwidth);
		set_dither = true;
	}

	stepx = (int32_t) (((int64_t) bmp_width << 16) / width);
	stepy = (int32_t) (((int64_t) bmp_height << 16) / height);

	/* Sample at destination pixel centres: half a destination step in,
	 * less half a source texel. Without the offset the image drifts by
	 * half a pixel and, worse, the first and last rows are sampled from
	 * outside the bitmap. */
	fx_start = (int32_t) ((int64_t) (clipped.x0 - x) * stepx) +
			(stepx >> 1) - 0x8000;
	fy = (int32_t) ((int64_t) (clipped.y0 - y) * stepy) +
			(stepy >> 1) - 0x8000;

	pvideo = get_xy_loc(nsfb, clipped.x0, clipped.y0);
	pvideo_limit = pvideo + PLOT_LINELEN(nsfb->linelen) * rheight;

	for (; pvideo < pvideo_limit;
			pvideo += PLOT_LINELEN(nsfb->linelen), fy += stepy) {
		int32_t fx = fx_start;

		for (xloop = 0; xloop < rwidth; xloop++, fx += stepx) {
			nsfb_colour_t abpixel = bitmap_sample_bilinear(pixel,
					bmp_width, bmp_height, bmp_stride,
					alpha, fx, fy);

			if (alpha) {
				if ((abpixel & 0xFF000000) == 0)
					continue;	/* transparent */
				if ((abpixel & 0xFF000000) != 0xFF000000) {
					abpixel = nsfb_plot_ablend(abpixel,
						pixel_to_colour(nsfb,
							*(pvideo + xloop)));
				}
			}

			*(pvideo + xloop) = colour_to_pixel(nsfb, abpixel);
		}
	}

	if (set_dither) {
		nsfb_palette_dither_fini(nsfb->palette);
	}

	return true;
}

static bool bitmap_scaled(nsfb_t *nsfb, const nsfb_bbox_t *loc,
		const nsfb_colour_t *pixel, int bmp_width, int bmp_height,
		int bmp_stride, bool alpha)
{
	PLOT_TYPE *pvideo;
	PLOT_TYPE *pvideo_limit;
	nsfb_colour_t abpixel; /* alphablended pixel */
	int xloop;
	int xoff, yoff, xoffs; /* x and y offsets into image */
	int x = loc->x0;
	int y = loc->y0;
	int width = loc->x1 - loc->x0; /* size to scale to */
	int height = loc->y1 - loc->y0; /* size to scale to */
	int rheight, rwidth; /* post-clipping render area dimensions */
	int dx, dy; /* scale factor (integer part) */
	int dxr, dyr; /* scale factor (remainder) */
	int rx, ry, rxs; /* remainder trackers */
	nsfb_bbox_t clipped; /* clipped display */
	bool set_dither = false; /* true iff we enabled dithering here */

	/* A single source pixel has nothing to interpolate against, and the
	 * bilinear path would divide by a zero step. */
	if (nsfb_plot_smooth_scale && bmp_width > 1 && bmp_height > 1 &&
			width > 0 && height > 0) {
		return bitmap_scaled_smooth(nsfb, loc, pixel, bmp_width,
				bmp_height, bmp_stride, alpha);
	}

	/* The part of the scaled image actually displayed is cropped to the
	 * current context. */
	clipped.x0 = x;
	clipped.y0 = y;
	clipped.x1 = x + width;
	clipped.y1 = y + height;

	if (!nsfb_plot_clip_ctx(nsfb, &clipped))
		return true;

	/* get height of rendering region, after clipping */
	if (height > (clipped.y1 - clipped.y0))
		rheight = (clipped.y1 - clipped.y0);
	else
		rheight = height;

	/* get width of rendering region, after clipping */
	if (width > (clipped.x1 - clipped.x0))
		rwidth = (clipped.x1 - clipped.x0);
	else
		rwidth = width;

	/* Enable error diffusion for paletted screens, if not already on */
	if (nsfb->palette != NULL &&
			nsfb_palette_dithering_on(nsfb->palette) == false) {
		nsfb_palette_dither_init(nsfb->palette, rwidth);
		set_dither = true;
	}

	/* get veritcal (y) and horizontal (x) scale factors; both integer
	 * part and remainder */
	dx = bmp_width / width;
	dy = (bmp_height / height) * bmp_stride;
	dxr = bmp_width % width;
	dyr = bmp_height % height;

	/* get start offsets to part of image being scaled, after clipping and
	 * set remainder trackers to correct starting value */
	if (clipped.x0 - x != 0) {
		xoffs = ((clipped.x0 - x) * bmp_width) / width;
		rxs = ((clipped.x0 - x) * bmp_width) % width;
	} else {
		xoffs = 0;
		rxs = 0;
	}
	if (clipped.y0 - y != 0) {
		yoff = (((clipped.y0 - y) * bmp_height) / height) * bmp_stride;
		ry = ((clipped.y0 - y) * bmp_height) % height;
	} else {
		yoff = 0;
		ry = 0;
	}

	/* Refuse a run that would read outside the source bitmap.
	 *
	 * The loops below index `pixel` with offsets built from the scale
	 * factors and the remainder trackers, and nothing downstream checks
	 * them: a caller whose bmp_width/bmp_height/bmp_stride do not describe
	 * the buffer it handed over walks straight off the end -- a page fault
	 * in a paint, i.e. the whole browser, in exchange for pixels nobody
	 * can see (investing.com's 14x2904 flag sprite was the crash).
	 *
	 * The bound is EXACT, not an estimate: the incremental
	 * dx/dxr/rx stepping is Bresenham, so after k steps the source
	 * column is floor(k * bmp_width / width) -- compute both axes' final
	 * offsets the same way and a legitimate plot is never refused. (A
	 * padded estimate here once rejected ordinary downscales, and the
	 * silently-skipped paints left stale framebuffer content behind:
	 * hellomagazine's page came up as strips of the previous page.) */
	{
		long span = (long) bmp_stride * (long) bmp_height;
		long gx = (long) (clipped.x0 - x) + rwidth - 1;
		long gy = (long) (clipped.y0 - y) + rheight - 1;
		long xmax = (gx > 0) ? gx * (long) bmp_width / width : 0;
		long ymax = (gy > 0) ? gy * (long) bmp_height / height : 0;
		long last = ymax * (long) bmp_stride + xmax;

		if (bmp_stride <= 0 || bmp_height <= 0 || last >= span) {
			/* Capped: a scrolling page would repeat it. */
			{ extern void nsk_log(const char *);
			  static int warned;
			  if (warned < 8) {
				char b[220];
				warned++;
				snprintf(b, sizeof(b),
					"BMPRANGE src=%dx%d stride=%d "
					"dest=%dx%d clipped=%dx%d "
					"last=%ld span=%ld -- not plotted\n",
					bmp_width, bmp_height, bmp_stride,
					width, height, rwidth, rheight,
					last, span);
				nsk_log(b);
			  }
			}
			if (set_dither)
				nsfb_palette_dither_fini(nsfb->palette);
			return true;
		}
	}

	/* plot the image */
	pvideo = get_xy_loc(nsfb, clipped.x0, clipped.y0);
	pvideo_limit = pvideo + PLOT_LINELEN(nsfb->linelen) * rheight;
	if (alpha) {
		for (; pvideo < pvideo_limit;
				pvideo += PLOT_LINELEN(nsfb->linelen)) {
			/* looping through render area vertically */
			xoff = xoffs;
			rx = rxs;
			for (xloop = 0; xloop < rwidth; xloop++) {
				/* looping through render area horizontally */
				/* get value of source pixel in question */
				abpixel = pixel[yoff + xoff];
				if ((abpixel & 0xFF000000) != 0) {
					/* pixel is not transparent; have to
					 * plot something */
					if ((abpixel & 0xFF000000) !=
							0xFF000000) {
						/* pixel is not opaque; need to
						 * blend */
						abpixel = nsfb_plot_ablend(
								abpixel,
								pixel_to_colour(
								nsfb, 
								*(pvideo +
								xloop)));
					}
					/* plot pixel */
					*(pvideo + xloop) = colour_to_pixel(
							nsfb, abpixel);
				}
				/* handle horizontal interpolation */
				xoff += dx;
				rx += dxr;
				if (rx >= width) {
					xoff++;
					rx -= width;
				}
			}
			/* handle vertical interpolation */
			yoff += dy;
			ry += dyr;
			if (ry >= height) {
				yoff += bmp_stride;
				ry -= height;
			}
		}
	} else {
		for (; pvideo < pvideo_limit;
				pvideo += PLOT_LINELEN(nsfb->linelen)) {
			/* looping through render area vertically */
			xoff = xoffs;
			rx = rxs;
			for (xloop = 0; xloop < rwidth; xloop++) {
				/* looping through render area horizontally */
				/* get value of source pixel in question */
				abpixel = pixel[yoff + xoff];
				/* plot pixel */
				*(pvideo + xloop) = colour_to_pixel(
						nsfb, abpixel);

				/* handle horizontal interpolation */
				xoff += dx;
				rx += dxr;
				if (rx >= width) {
					xoff++;
					rx -= width;
				}
			}
			/* handle vertical interpolation */
			yoff += dy;
			ry += dyr;
			if (ry >= height) {
				yoff += bmp_stride;
				ry -= height;
			}
		}
	}

	if (set_dither) {
		nsfb_palette_dither_fini(nsfb->palette);
	}

	return true;
}

static bool
bitmap(nsfb_t *nsfb,
       const nsfb_bbox_t *loc,
       const nsfb_colour_t *pixel,
       int bmp_width,
       int bmp_height,
       int bmp_stride,
       bool alpha)
{
        PLOT_TYPE *pvideo;
        nsfb_colour_t abpixel; /* alphablended pixel */
        int xloop, yloop;
        int xoff, yoff; /* x and y offset into image */
        int x = loc->x0;
        int y = loc->y0;
        int width = loc->x1 - loc->x0;
        int height = loc->y1 - loc->y0;
        nsfb_bbox_t clipped; /* clipped display */
        bool set_dither = false; /* true iff we enabled dithering here */

        if (width == 0 || height == 0)
                return true;

        /* Scaled bitmaps are handled by a separate function */
        if (width != bmp_width || height != bmp_height)
                return bitmap_scaled(nsfb, loc, pixel, bmp_width, bmp_height,
                                bmp_stride, alpha);

        /* The part of the image actually displayed is cropped to the
         * current context. */
        clipped.x0 = x;
        clipped.y0 = y;
        clipped.x1 = x + width;
        clipped.y1 = y + height;

        if (!nsfb_plot_clip_ctx(nsfb, &clipped))
                return true;

        if (height > (clipped.y1 - clipped.y0))
                height = (clipped.y1 - clipped.y0);

        if (width > (clipped.x1 - clipped.x0))
                width = (clipped.x1 - clipped.x0);

	/* Enable error diffusion for paletted screens, if not already on */
	if (nsfb->palette != NULL &&
			nsfb_palette_dithering_on(nsfb->palette) == false) {
		nsfb_palette_dither_init(nsfb->palette, width);
		set_dither = true;
	}

        xoff = clipped.x0 - x;
        yoff = (clipped.y0 - y) * bmp_stride;
        height = height * bmp_stride + yoff;

        /* plot the image */
        pvideo = get_xy_loc(nsfb, clipped.x0, clipped.y0);

        if (alpha) {
                for (yloop = yoff; yloop < height; yloop += bmp_stride) {
                        for (xloop = 0; xloop < width; xloop++) {
                                abpixel = pixel[yloop + xloop + xoff];
                                if ((abpixel & 0xFF000000) != 0) {
                                        /* pixel is not transparent; have to
                                         * plot something */
                                        if ((abpixel & 0xFF000000) !=
                                                       0xFF000000) {
                                                /* pixel is not opaque; need to
                                                 * blend */
                                                abpixel = nsfb_plot_ablend(
                                                                abpixel,
                                                                pixel_to_colour(
                                                                nsfb,
                                                                *(pvideo +
                                                                xloop)));
                                        }

                                        *(pvideo + xloop) = colour_to_pixel(
                                                        nsfb, abpixel);
                                }
                        }
                        pvideo += PLOT_LINELEN(nsfb->linelen);
                }
        } else {
                for (yloop = yoff; yloop < height; yloop += bmp_stride) {
                        for (xloop = 0; xloop < width; xloop++) {
                                abpixel = pixel[yloop + xloop + xoff];
                                *(pvideo + xloop) = colour_to_pixel(
                                                nsfb, abpixel);
                        }
                        pvideo += PLOT_LINELEN(nsfb->linelen);
                }
        }

        if (set_dither) {
                nsfb_palette_dither_fini(nsfb->palette);
        }

        return true;
}

static inline bool
bitmap_tiles_x(nsfb_t *nsfb,
		const nsfb_bbox_t *loc,
		int tiles_x,
		const nsfb_colour_t *pixel,
		int bmp_stride,
		bool alpha)
{
	PLOT_TYPE *pvideo;
	PLOT_TYPE *pvideo_pos;
	PLOT_TYPE *pvideo_limit;
	nsfb_colour_t abpixel; /* alphablended pixel */
	int xloop;
	int xoff, yoff; /* x and y offset into image */
	int xlim;
	int t;
	int x = loc->x0;
	int y = loc->y0;
	int width = loc->x1 - loc->x0;
	int height = loc->y1 - loc->y0;
	nsfb_bbox_t clipped; /* clipped display */

	if (width == 0 || height == 0)
		return true;

	/* The part of the image actually displayed is cropped to the
	 * current context. */
	clipped.x0 = x;
	clipped.y0 = y;
	clipped.x1 = x + width * tiles_x;
	clipped.y1 = y + height;

	if (!nsfb_plot_clip_ctx(nsfb, &clipped))
		return true;

	if (height > (clipped.y1 - clipped.y0))
		height = (clipped.y1 - clipped.y0);

	pvideo = get_xy_loc(nsfb, clipped.x0, clipped.y0);
	pvideo_limit = pvideo + PLOT_LINELEN(nsfb->linelen) * height;

	xoff = clipped.x0 - x;
	xlim = width - (x + width * tiles_x - clipped.x1);
	yoff = (clipped.y0 - y) * bmp_stride;

	/* plot the image */
	if (alpha) {
		for (; pvideo < pvideo_limit;
				pvideo += PLOT_LINELEN(nsfb->linelen)) {
			pvideo_pos = pvideo;
			for (t = 0; t < 1; t++) {
				for (xloop = xoff; xloop < width; xloop++) {
					abpixel = pixel[yoff + xloop];
					if ((abpixel & 0xFF000000) != 0) {
						/* pixel is not transparent;
						 * have to plot something */
						if ((abpixel & 0xFF000000) !=
								0xFF000000) {
							/* pixel is not opaque;
							 * need to blend */
							abpixel =
							nsfb_plot_ablend(
								abpixel,
								pixel_to_colour(
								nsfb,
								*(pvideo +
								xloop - xoff)));
						}
						*(pvideo + xloop - xoff) =
								colour_to_pixel(
								nsfb, abpixel);
					}
				}
			}
			pvideo_pos += width - xoff;
			for (; t < tiles_x - 1; t++) {
				for (xloop = 0; xloop < width; xloop++) {
					abpixel = pixel[yoff + xloop];
					if ((abpixel & 0xFF000000) != 0) {
						/* pixel is not transparent;
						 * have to plot something */
						if ((abpixel & 0xFF000000) !=
								0xFF000000) {
							/* pixel is not opaque;
							 * need to blend */
							abpixel =
							nsfb_plot_ablend(
								abpixel,
								pixel_to_colour(
								nsfb,
								*(pvideo_pos +
								xloop)));
						}
						*(pvideo_pos + xloop) =
								colour_to_pixel(
								nsfb, abpixel);
					}
				}
				pvideo_pos += width;
			}
			for (; t < tiles_x; t++) {
				for (xloop = 0; xloop < xlim; xloop++) {
					abpixel = pixel[yoff + xloop];
					if ((abpixel & 0xFF000000) != 0) {
						/* pixel is not transparent;
						 * have to plot something */
						if ((abpixel & 0xFF000000) !=
								0xFF000000) {
							/* pixel is not opaque;
							 * need to blend */
							abpixel =
							nsfb_plot_ablend(
								abpixel,
								pixel_to_colour(
								nsfb,
								*(pvideo_pos +
								xloop)));
						}
						*(pvideo_pos + xloop) =
								colour_to_pixel(
								nsfb, abpixel);
					}
				}
			}
			yoff += bmp_stride;
		}
	} else {
		for (; pvideo < pvideo_limit;
				pvideo += PLOT_LINELEN(nsfb->linelen)) {
			pvideo_pos = pvideo;
			for (t = 0; t < 1; t++) {
				for (xloop = xoff; xloop < width; xloop++) {
					abpixel = pixel[yoff + xloop];
					*(pvideo + xloop - xoff) =
							colour_to_pixel(
								nsfb,
								abpixel);
				}
			}
			pvideo_pos += width - xoff;
			for (; t < tiles_x - 1; t++) {
				for (xloop = 0; xloop < width; xloop++) {
					abpixel = pixel[yoff + xloop];
					*(pvideo_pos + xloop) =
							colour_to_pixel(
								nsfb,
								abpixel);
				}
				pvideo_pos += width;
			}
			for (; t < tiles_x; t++) {
				for (xloop = 0; xloop < xlim; xloop++) {
					abpixel = pixel[yoff + xloop];
					*(pvideo_pos + xloop) =
							colour_to_pixel(
								nsfb,
								abpixel);
				}
			}
			yoff += bmp_stride;
		}
	}

	return true;
}

static bool
bitmap_tiles(nsfb_t *nsfb,
		const nsfb_bbox_t *loc,
		int tiles_x,
		int tiles_y,
		const nsfb_colour_t *pixel,
		int bmp_width,
		int bmp_height,
		int bmp_stride,
		bool alpha)
{
	nsfb_bbox_t render_area;
	nsfb_bbox_t tloc;
	int tx, ty;
	int width = loc->x1 - loc->x0;
	int height = loc->y1 - loc->y0;
	int skip = 0;
	bool ok = true;
	bool scaled = (width != bmp_width) || (height != bmp_height);
	bool set_dither = false; /* true iff we enabled dithering here */

	/* Avoid pointless rendering */
	if (width == 0 || height == 0)
		return true;

	render_area.x0 = loc->x0;
	render_area.y0 = loc->y0;
	render_area.x1 = loc->x0 + width * tiles_x;
	render_area.y1 = loc->y0 + height * tiles_y;

	if (!nsfb_plot_clip_ctx(nsfb, &render_area))
		return true;

	/* Enable error diffusion for paletted screens, if not already on,
	 * if not scaled or if not repeating in x direction */
	if ((!scaled || tiles_x == 1) && nsfb->palette != NULL &&
			nsfb_palette_dithering_on(nsfb->palette) == false) {
		nsfb_palette_dither_init(nsfb->palette,
				render_area.x1 - render_area.x0);
		set_dither = true;
	}

	/* Given tile location is top left; start with that one. */
	tloc = *loc;

	if (render_area.x0 - tloc.x0 > width) {
		skip = (render_area.x0 - tloc.x0) / width;
		tiles_x -= skip;
		skip *= width;
		tloc.x0 += skip;
		tloc.x1 += skip;
	}

	if (tloc.x1 - render_area.x1 > width) {
		tiles_x -= (tloc.x1 - render_area.x1) / width;
	}

	if (scaled) {
		/* Scaled */
		for (ty = 0; ty < tiles_y; ty++) {
			for (tx = 0; tx < tiles_x; tx++) {
				ok &= bitmap_scaled(nsfb, &tloc, pixel,
						bmp_width, bmp_height,
						bmp_stride, alpha);
				tloc.x0 += width;
				tloc.x1 += width;
			}
			tloc.x0 = loc->x0;
			tloc.y0 += height;
			tloc.x1 = loc->x1;
			tloc.y1 += height;
		}
	} else {
		/* Unscaled */
		if (tiles_x == 1 || !set_dither) {
			for (ty = 0; ty < tiles_y; ty++) {
				for (tx = 0; tx < tiles_x; tx++) {
					ok &= bitmap(nsfb, &tloc, pixel,
							bmp_width, bmp_height,
							bmp_stride, alpha);
					tloc.x0 += width;
					tloc.x1 += width;
				}
				tloc.x0 = loc->x0 + skip;
				tloc.y0 += height;
				tloc.x1 = loc->x1 + skip;
				tloc.y1 += height;
			}
		} else if (tiles_x > 1) {
			for (ty = 0; ty < tiles_y; ty++) {
				ok &= bitmap_tiles_x(nsfb, &tloc, tiles_x,
						pixel, bmp_stride, alpha);
				tloc.y0 += height;
				tloc.y1 += height;
			}
		}
	}

	if (set_dither) {
		nsfb_palette_dither_fini(nsfb->palette);
	}

	return ok;
}

static bool readrect(nsfb_t *nsfb, nsfb_bbox_t *rect, nsfb_colour_t *buffer)
{
        PLOT_TYPE *pvideo;
        int xloop, yloop;
        int width;

        if (!nsfb_plot_clip_ctx(nsfb, rect)) {
                return true;
        }

        width = rect->x1 - rect->x0;

        pvideo = get_xy_loc(nsfb, rect->x0, rect->y0);

        for (yloop = rect->y0; yloop < rect->y1; yloop += 1) {
                for (xloop = 0; xloop < width; xloop++) {
                        *buffer = pixel_to_colour(nsfb, *(pvideo + xloop));
                        buffer++;
                }
                pvideo += PLOT_LINELEN(nsfb->linelen);
        }
        return true;
}


/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
