/*
 * Copyright 2007-2008 James Bursa <bursa@users.sourceforge.net>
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

/** \file
 * Content for image/svg (interface).
 */

#ifndef _NETSURF_IMAGE_SVG_H_
#define _NETSURF_IMAGE_SVG_H_

nserror svg_init(void);

/**
 * A CONTENT_SVG rasterised to a bitmap, for a caller that can only take one.
 *
 * An SVG has no bitmap of its own: it is drawn through the plotters, and
 * content_get_bitmap() on one answers NULL. That is the right answer for
 * layout, and the wrong one for canvas drawImage(), which samples pixels --
 * so it silently drew nothing at all. web.telegram.org/k paints its login QR
 * by serialising an SVG into a data: URL, loading it as an Image and drawing
 * that onto a canvas, and the canvas stayed empty.
 *
 * The bitmap is the content's own raster cache, so the ordinary redraw path
 * and this one share it, and asking for the same size twice costs nothing.
 * Owned by the content: the caller must not free it, and must not hold it
 * across a size change.
 *
 * \param c       the content, which must be CONTENT_SVG
 * \param width   width to rasterise at, in pixels
 * \param height  height to rasterise at, in pixels
 * \return the bitmap, or NULL if it could not be produced
 */
struct bitmap *svg_get_raster(struct content *c, int width, int height);

extern unsigned int nsk_svg_stat_direct;
extern unsigned int nsk_svg_stat_discard_reparse;
extern unsigned int nsk_svg_stat_discard_size;
extern unsigned int nsk_svg_stat_fill;

#endif
