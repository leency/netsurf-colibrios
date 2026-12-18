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
 * CSSOM-view box metrics shared by the Element and HTMLElement bindings.
 *
 * These used to be statics in HTMLElement.bnd's prologue, which put
 * getBoundingClientRect(), the client* metrics and the scroll* members on
 * HTMLElement alone. CSSOM-view defines all of them on Element, and the
 * difference is not academic: a <math> or <svg> subtree comes out of libdom as
 * a plain Element, so html5test's MathML probe threw
 * "Element.getBoundingClientRect is not a function" and took its whole test
 * run down with it.
 */

#ifndef NETSURF_JAVASCRIPT_QUICKJS_NSK_BOXMETRICS_H_
#define NETSURF_JAVASCRIPT_QUICKJS_NSK_BOXMETRICS_H_

#include <stdbool.h>
#include <dom/dom.h>

#include "quickjs.h"

struct box;
struct browser_window;
struct html_content;
struct scrollbar;

/**
 * The DOM node behind a binding's `this`, or NULL when `this` is not a node.
 *
 * A binding that reads `((node_private_t *)priv)->node` is trusting that the
 * receiver is a node, and script decides the receiver. Call an element method
 * as a bare function -- `var f = canvas.toDataURL; f()` -- and sloppy mode
 * hands it the global object, whose private is a window_private_t: the field
 * where the node should be is then `closed_down`, so the binding reads a node
 * pointer of 0 for a live window and 1 for one that has been shut down. The
 * first crashed neocities.org twice (2026-08-22) and the second would be
 * worse, since no NULL check catches it.
 *
 * `is_node` sits in the shared EventTarget header and is set by Node's init
 * alone, so it is the one honest answer to "is this a node object".  Use it
 * wherever a nodeless receiver has a sensible answer; where it does not, the
 * binding should still refuse rather than cast.
 */
#define NSK_PRIV_NODE(priv)						\
	(((event_target_private_t *) (priv))->is_node ?			\
	 ((node_private_t *) (priv))->node : NULL)

/** viewport scroll offset of the document a node belongs to */
void nsk_node_scroll(dom_node *node, int *sx, int *sy);

/** the html_content a node belongs to, or NULL */
struct html_content *nsk_node_content(dom_node *node);

/** the browser window a node belongs to, or NULL */
struct browser_window *nsk_node_bw(dom_node *node);

/** the box to measure \a node with, flushing a pending re-box first.
 *
 * NULL when the node has no box, or has one that layout has not reached yet.
 * Range geometry needs the same up-to-date tree the Element metrics do, so
 * this is shared rather than being a static here. */
struct box *nsk_box_for_measure(dom_node *node);

/** border box of a node's box, in document coordinates; false if unrendered */
bool nsk_border_box(dom_node *node, int *x, int *y, int *w, int *h);

/* The element's computed scroll-margin, in px: top, right, bottom, left
 * (CSS Scroll Snap 1 section 5 -- the outset scrollIntoView() and a
 * fragment navigation keep clear of). */
void nsk_scroll_margins(dom_node *node, int margins[4]);

/* While non-zero, nsk_box_for_measure() reads the box tree as it stands and
 * never forces a re-box or layout to freshen it. Set only around the
 * __nsRects() batch (the observer polyfills' measuring call), whose callers
 * hold back a "no box" answer and re-measure after the scheduled re-box. */
extern int nsk_measure_passive;

/** padding box of a node's box; false if unrendered */
bool nsk_padding_box(dom_node *node, int *left, int *top, int *w, int *h);

/** a DOMRect (own members, DOMRect prototype) */
JSValue nsk_dom_rect(JSContext *ctx, int left, int top, int width, int height);

/** is this node the document element? */
bool nsk_is_root_element(dom_node *node);

/** is this node the document's <body>? */
bool nsk_is_body(dom_node *node);

/** viewport size in CSS pixels along one axis */
int nsk_viewport(dom_node *node, bool vertical);

/** the scrollbar of a node's own box, or NULL if it does not scroll */
struct scrollbar *nsk_box_scrollbar(dom_node *node, bool vertical);

/** scrollWidth/scrollHeight of a node's box */
int nsk_scroll_extent(dom_node *node, bool vertical);

/** read one axis of a node's scroll offset */
int nsk_scroll_offset(dom_node *node, bool vertical);

/**
 * Scrolling between a node and an ancestor, to undo what box_coords() took
 * off. offsetLeft/offsetTop are layout coordinates, not painted ones.
 */
void nsk_scroll_between(dom_node *node, dom_node *ancestor, int *dx, int *dy);

/** write one axis of a node's scroll offset */
void nsk_scroll_to(dom_node *node, bool vertical, int value);

/** one axis of scrollIntoView(): the scroll offset to move to */
int nsk_align_scroll(int pos, int size, int viewport, int scroll, char align);

/** read an alignment out of an options object property */
char nsk_align_option(JSContext *ctx, JSValueConst opts, const char *name,
		      char dflt);

#endif
