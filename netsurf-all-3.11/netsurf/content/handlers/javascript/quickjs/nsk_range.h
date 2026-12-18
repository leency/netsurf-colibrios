/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 */

/**
 * \file
 * Geometry for DOM Range: the rectangles a range covers on the page.
 *
 * CSSOM-view puts getClientRects()/getBoundingClientRect() on Range as well as
 * on Element, and the Range half is the one that can measure *inside* a text
 * node. That is not a corner case: it is how an editor finds out how wide a
 * character is. CodeMirror's `charWidth` builds a range over one character of
 * a scratch text node and asks for its rect, and with no such method the whole
 * editor threw "Object.getBoundingClientRect is not a function" before it drew
 * a single line -- which is what beautifier.io showed.
 *
 * Element geometry lives in nsk_boxmetrics.[ch] and this leans on it for the
 * re-box flush and the DOMRect push.
 */

#ifndef NETSURF_JAVASCRIPT_QUICKJS_NSK_RANGE_H_
#define NETSURF_JAVASCRIPT_QUICKJS_NSK_RANGE_H_

#include <stdbool.h>
#include <stdint.h>

#include <dom/dom.h>

/** a rectangle in document coordinates */
struct nsk_rect {
	int x;
	int y;
	int w;
	int h;
};

/** most rectangles one range will report; see nsk_range_rects() */
#define NSK_RANGE_MAX_RECTS 64

/**
 * The rectangles covered by a range, in document coordinates.
 *
 * One rect per rendered line fragment, in document order, exactly as
 * getClientRects() wants them. A collapsed range yields a single zero-width
 * caret rect, which is what a range used as a cursor position measures to.
 *
 * \param sc   start container
 * \param so   start offset, in characters for a text node and in child index
 *             for anything else
 * \param ec   end container
 * \param eo   end offset
 * \param out  array of at least \a max rects
 * \param max  capacity of \a out
 * \return number of rects written
 */
size_t nsk_range_rects(dom_node *sc, uint32_t so,
		       dom_node *ec, uint32_t eo,
		       struct nsk_rect *out, size_t max);

/**
 * The union of nsk_range_rects(), in document coordinates.
 *
 * False (and an all-zero rect) when the range covers nothing rendered, which
 * is the right answer for a range inside a display:none subtree.
 */
bool nsk_range_bounds(dom_node *sc, uint32_t so,
		      dom_node *ec, uint32_t eo,
		      struct nsk_rect *out);

/**
 * The deepest node that contains both boundary points, or NULL.
 *
 * The caller owns a reference to the result.
 */
dom_node *nsk_range_common_ancestor(dom_node *a, dom_node *b);

/**
 * Order two boundary points.
 *
 * \return -1 if (an,ao) is before (bn,bo), 0 if they are the same point,
 *          1 if it is after, and 0 for points in unrelated trees.
 */
int nsk_range_compare_points(dom_node *an, uint32_t ao,
			     dom_node *bn, uint32_t bo);

/**
 * The text a range covers, as the stringifier reports it.
 *
 * Returns NULL on failure; the caller frees the result.
 */
char *nsk_range_to_string(dom_node *sc, uint32_t so,
			  dom_node *ec, uint32_t eo);

/** length of a node for boundary purposes: characters, or child count */
uint32_t nsk_node_length(dom_node *node);

#endif
