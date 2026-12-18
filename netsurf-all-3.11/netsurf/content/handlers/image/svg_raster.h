/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Raster images embedded in an SVG (svgtiny_shape::fill_image).
 */

#ifndef NETSURF_IMAGE_SVG_RASTER_H_
#define NETSURF_IMAGE_SVG_RASTER_H_

struct bitmap;

/**
 * The decoded bitmap for one `svgtiny_image::href`.
 *
 * libsvgtiny hands back the reference exactly as the file wrote it, which for
 * a design-tool export is always a `data:image/png;base64,...` URI holding the
 * screenshot or photograph the drawing is built around. Decoding it needs no
 * fetch, so it happens here rather than through the content system -- which is
 * asynchronous and could not answer a redraw that is already under way.
 *
 * The result is cached: a page scrolling past such an SVG would otherwise
 * base64-decode and inflate a megabyte of PNG on every single redraw. The
 * cache owns the bitmaps and holds a small fixed number of them, evicting the
 * least recently used.
 *
 * \param href  the reference as written in the SVG
 * \return the bitmap, owned by the cache, or NULL if it cannot be decoded
 *         (a non-data URI, or a format this build has no decoder for)
 */
struct bitmap *svg_raster_get(const char *href);

/** Drop every cached bitmap. */
void svg_raster_flush(void);

#endif
