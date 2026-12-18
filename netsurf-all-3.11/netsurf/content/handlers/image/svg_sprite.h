/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 */

/**
 * \file
 * Cutting one symbol out of an SVG sprite sheet.
 *
 * A sprite is a single file holding a hundred-odd `<symbol id="...">`, pulled
 * into pages as `<svg><use xlink:href="sprite.svg#icon"/></svg>` (habr ships
 * 138 icons that way). libsvgtiny has neither `<use>` nor cross-document
 * references, so the referenced symbol has to be lifted out of the sprite
 * source and handed over as a document of its own.
 *
 * Kept apart from svg.c so it can be exercised without a content, a fetch or
 * a plotter: see hosttools/spritetest.c.
 */

#ifndef NETSURF_IMAGE_SVG_SPRITE_H_
#define NETSURF_IMAGE_SVG_SPRITE_H_

#include <stddef.h>

/**
 * Build a standalone SVG document from one symbol of a sprite sheet.
 *
 * The result is `<svg fill=...  viewBox=...>` wrapping the referenced
 * element's children, with `currentColor` rewritten to \a fillin -- the
 * colour lives in the referring page's CSS, which the sprite cannot see.
 *
 * \param src      Sprite source text
 * \param srclen   Length of \a src
 * \param id       Value of the wanted element's id attribute
 * \param fillin   Colour for `currentColor` and the root fill ("#rrggbb"),
 *                 or NULL for black
 * \param vbin     viewBox of the <svg> that referenced the symbol, used when
 *                 the symbol carries none of its own (which is the norm:
 *                 such a symbol is drawn in the referrer's user space), or
 *                 NULL/empty for none
 * \param rootfill Value of the referring <svg>'s fill attribute, used for
 *                 the root fill unless the symbol declares one itself, or
 *                 NULL/empty to fall back to  fillin
 * \param out_len  Updated with the length of the returned document
 * \return malloc'd document, or NULL if \a id names nothing usable
 */
char *svg_sprite_extract(const char *src, size_t srclen, const char *id,
		const char *fillin, const char *vbin, const char *rootfill,
		size_t *out_len);

#endif
