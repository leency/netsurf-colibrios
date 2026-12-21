/*
 * Copyright 2020 Vincent Sanders <vince@netsurf-browser.org>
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
 * HTML Box tree construction interface.
 *
 * This stage of rendering converts a tree of dom_nodes (produced by libdom)
 * to a tree of struct box. The box tree represents the structure of the
 * document as given by the CSS display and float properties.
 *
 * For example, consider the following HTML:
 * \code
 *   <h1>Example Heading</h1>
 *   <p>Example paragraph <em>with emphasised text</em> etc.</p>       \endcode
 *
 * This would produce approximately the following box tree with default CSS
 * rules:
 * \code
 *   BOX_BLOCK (corresponds to h1)
 *     BOX_INLINE_CONTAINER
 *       BOX_INLINE "Example Heading"
 *   BOX_BLOCK (p)
 *     BOX_INLINE_CONTAINER
 *       BOX_INLINE "Example paragraph "
 *       BOX_INLINE "with emphasised text" (em)
 *       BOX_INLINE "etc."                                             \endcode
 *
 * Note that the em has been collapsed into the INLINE_CONTAINER.
 *
 * If these CSS rules were applied:
 * \code
 *   h1 { display: table-cell }
 *   p { display: table-cell }
 *   em { float: left; width: 5em }                                    \endcode
 *
 * then the box tree would instead look like this:
 * \code
 *   BOX_TABLE
 *     BOX_TABLE_ROW_GROUP
 *       BOX_TABLE_ROW
 *         BOX_TABLE_CELL (h1)
 *           BOX_INLINE_CONTAINER
 *             BOX_INLINE "Example Heading"
 *         BOX_TABLE_CELL (p)
 *           BOX_INLINE_CONTAINER
 *             BOX_INLINE "Example paragraph "
 *             BOX_FLOAT_LEFT (em)
 *               BOX_BLOCK
 *                 BOX_INLINE_CONTAINER
 *                   BOX_INLINE "with emphasised text"
 *             BOX_INLINE "etc."                                       \endcode
 *
 * Here implied boxes have been added and a float is present.
 */

#ifndef NETSURF_HTML_BOX_CONSTRUCT_H
#define NETSURF_HTML_BOX_CONSTRUCT_H

#include "html/box.h"

/**
 * Construct a box tree from a dom and html content
 *
 * \param n dom document
 * \param c content of type CONTENT_HTML to construct box tree in
 * \param cb callback to report conversion completion
 * \param box_conversion_context pointer that recives the conversion context
 * \return netsurf error code indicating status of call
 */
nserror dom_to_box(struct dom_node *n, struct html_content *c, box_construct_complete_cb cb, void **box_conversion_context);

/**
 * As dom_to_box(), but finished by the time it returns.
 *
 * The asynchronous form converts the tree a few elements at a time so a long
 * document does not lock the browser up, which is right for a page that is
 * loading and wrong for a script that has just changed the DOM and is asking
 * where something ended up. The completion callback runs before this returns,
 * so the caller's box_conversion_context has already been cleared by it.
 *
 * \param n                      Node to construct for
 * \param c                      Content to construct in
 * \param cb                     Callback to invoke on completion
 * \param box_conversion_context Pointer to receive the context
 * 
eturn NSERROR_OK on success, appropriate error otherwise
 */
nserror dom_to_box_sync(struct dom_node *n, struct html_content *c, box_construct_complete_cb cb, void **box_conversion_context);

/**
 * As dom_to_box_sync(), but converts ONLY the subtree rooted at \a n.
 *
 * The walk stops when it would leave \a n's subtree instead of continuing
 * into the rest of the document, and completion does not touch the content's
 * root layout: the new box for \a n is built attached (appended) under the
 * nearest ancestor with a live box, exactly where the ordinary walk would
 * have put it, and it is the CALLER's job to splice it into the old box's
 * position and to unlink the old box. The box generation is NOT bumped --
 * every box outside the subtree stays current.
 *
 * This is the machinery of the incremental re-box: a DOM mutation confined
 * to one card of a page must not cost a full-document rebuild (~2s and 35k
 * style selects on bbc.com -- which it did, on every mutation batch).
 */
nserror dom_to_box_subtree_sync(struct dom_node *n, struct html_content *c, box_construct_complete_cb cb, void **box_conversion_context);


/**
 * Run an ALREADY STARTED conversion to the end, here and now.
 *
 * dom_to_box() yields to the scheduler every few elements, and for as long as
 * it does the content has a half-built box tree that nothing may touch. A
 * script that measures a node in that window gets no box and no way to make
 * one. This takes the walk's scheduled next step back and finishes it inline,
 * exactly as dom_to_box_sync() does with a walk that has not begun. The
 * completion callback runs before this returns, so the caller's
 * box_conversion_context has already been cleared by it.
 *
 * \param box_conversion_context The context of the walk to finish
 * \return NSERROR_OK on success, appropriate error otherwise
 */
nserror finish_dom_to_box(void *box_conversion_context);


/**
 * aborts any ongoing box construction
 */
nserror cancel_dom_to_box(void *box_conversion_context);


/**
 * Retrieve the box for a dom node, if there is one
 *
 * \param node The DOM node
 * \return The box if there is one
 */
struct box *box_for_node(struct dom_node *node);

/**
 * The computed style an element inherits from.
 *
 * Up the FLAT tree to the nearest ancestor that carries a style: an ordinary
 * boxed element, or the boxless carrier a `display: contents` element keeps.
 * This is what box construction hands the selector for every element, and
 * anything that re-selects one later has to agree with it.
 *
 * The box tree is not that answer. The children of an inline element are
 * appended to the enclosing block's inline container, so the DOM parent's box
 * is their SIBLING and box->parent skips past it to the block -- a different
 * element with a different style. Reading inheritance off the box tree made
 * kolibrios.org's `<span id=lang-switch><img>` inherit `cursor` from `#menu`
 * (default) instead of the span (pointer), so the flag lost its hand the
 * moment a hover restyle touched it.
 *
 * \param node  the element
 * \return the style to inherit from, or NULL for the root element (and for a
 *         node whose ancestors have no style yet)
 */
const css_computed_style *box_parent_style_for_node(struct dom_node *node);

/**
 * The computed style of a `display: contents` element.
 *
 * Such an element generates no box, so box_for_node() has nothing for it,
 * but its style is kept (it is what its children inherit from) and this is
 * where a computed-style read for it should look before selecting afresh.
 *
 * \param node  DOM node
 * \return the style, or NULL if \a node is not a boxless display:contents
 *         element of the current box tree
 */
const css_computed_style *box_contents_style_of_node(struct dom_node *node);

/** A text node's first box, stamped with the tree generation that built it. */
struct box_text_reg {
	struct box *box;
	unsigned int generation;
};

/**
 * Retrieve the first text box a DOM text node produced, if there is one.
 *
 * Text boxes carry no `node` back-pointer and are not registered under the
 * ordinary box_for_node() key: several places -- the redraw pass among them --
 * read box->node as a dom_element without checking, and the anonymous-box
 * walks take a NULL node to mean "anonymous". So the mapping lives under its
 * own key, and it exists for one reason: DOM Range measures character
 * positions, and a character position is only findable through the box that
 * holds the text.
 *
 * The remaining fragments of a wrapped line follow the returned box through
 * ->next, sharing its text buffer (see layout_text_box_split()).
 *
 * \param node        the DOM text node
 * \param generation  html_content::kos_box_generation of the tree being
 *                    measured; a registration from an earlier one is stale
 *                    and NULL is returned for it
 * \return the box, or NULL
 */
struct box *box_text_for_node(struct dom_node *node, unsigned int generation);

/**
 * Extract a URL from a relative link, handling junk like whitespace and
 * attempting to read a real URL from "javascript:" links.
 *
 * \param content html content
 * \param dsrel relative URL text taken from page
 * \param base base for relative URLs
 * \param result updated to target URL on heap, unchanged if extract failed
 * \return true on success, false on memory exhaustion
 */
bool box_extract_link(const struct html_content *content, const struct dom_string *dsrel, struct nsurl *base, struct nsurl **result);

/**
 * Discard an element's cached CSS selection result.
 *
 * Safe on a node that has none. Used when a change is known to affect only
 * this element's own computed style -- see the style cache commentary in
 * box_construct.c for what "known" covers.
 *
 * \param n The DOM node
 */
void html_style_cache_drop(struct dom_node *n);

/**
 * Re-select elements whose cqw font-size was sized against the wrong width.
 *
 * Call after layout. Each such element gets the width of its nearest
 * ancestor whose width does not depend on its content (a stand-in for the
 * query container: container-type is not parsed), and a re-box of its
 * subtree is scheduled when that differs from what its font was sized by.
 *
 * \param c The HTML content just laid out
 */
void html_cq_font_check(struct html_content *c);

/**
 * Discard an element's on-demand selection -- the one made for it while it
 * had no box (html_computed_style_for_node()'s fallback).
 *
 * That cache is validated against style_cache_generation alone, and a
 * narrowed per-element invalidation deliberately does not move the
 * generation, so it has to be retired by name. html_style_cache_drop() does
 * exactly that; this is exported for anyone who has to reach it directly.
 *
 * \param n The DOM node
 */
void html_unboxed_style_drop(struct dom_node *n);

/**
 * Does this node have a cached selection at all?
 *
 * "Nothing cached AND no box" is how an element created moments ago looks:
 * a mutation on one has nothing to invalidate and nothing to repaint.
 *
 * \param n The DOM node
 * \return true if a cache entry exists
 */
bool html_style_cache_has_entry(struct dom_node *n);

/**
 * Does this node have a cached selection from the CURRENT generation?
 *
 * The invalidation paths retire an element's entry when anything that can
 * change its own selection happens (its attributes, an ancestor's, a sheet);
 * a child text node coming or going does not. So a current entry is the
 * proof the text-patch path needs that the element's style is what its box
 * was built with, and only its text moved.
 *
 * \param c  The content the cache belongs to
 * \param n  The DOM node
 * \return true if a current entry exists
 */
bool html_style_cache_entry_current(struct html_content *c,
		struct dom_node *n);

/**
 * Point a text node's box registration at \a box.
 *
 * What box_text_register() does at construction, for the text-patch path
 * that swaps a text box's node without rebuilding it.
 *
 * \param c     The content
 * \param node  The (new) text node
 * \param box   The BOX_TEXT that now shows it
 * \return true on success
 */
bool box_text_reregister(struct html_content *c, struct dom_node *node,
		struct box *box);

/**
 * Is this element a child of the root element that builds no box?
 *
 * The root's box is an ordinary block container, so a script that appends to
 * document.documentElement gets a rendered element there, exactly as it would
 * in a browser. The exception is the throwaway-probe idiom (a custom element
 * inserted to be measured and removed again) and the metadata elements that
 * render nowhere; those keep the no-box shortcut, which is also what lets the
 * note filters in dom_event.c drop their mutations without a full re-box.
 *
 * \param n  Element to test
 * \return true if \a n generates no box at all
 */
bool box_root_child_unrendered(struct dom_node *n);

/**
 * Re-select one element and compare with its cached selection.
 *
 * The no-op-mutation gate: a referenced attribute changed on  n, no
 * selector lets that attribute reach other elements (subject-only, see
 * html_style_features_*_reach()), so if n's own selection outcome is
 * unchanged the mutation changed nothing renderable and the whole
 * re-box/reformat/repaint pipeline can be skipped.
 *
 * eturn true if the fresh selection is identical to the cached one (entry
 * kept); false if it differs (entry dropped -- schedule the re-box), or if
 * there is nothing cached to compare against.
 */
bool html_style_cache_recheck(struct html_content *c, struct dom_node *n);

/**
 * Select the computed styles for one element.
 *
 * This is what box construction does per element; it is exposed so that a
 * change of dynamic state (:hover) can re-select a handful of elements in
 * place instead of rebuilding the box tree.
 *
 * \param c            html content the element belongs to
 * \param parent_style style of the element's parent box, or NULL for root
 * \param root_style   root element's style, or NULL for root
 * \param n            the element
 * \param cache        consult and populate the per-element style cache.
 *                     A hover-state selection passes false: the cache is
 *                     keyed on the element and its inherited styles alone,
 *                     so a hovered result stored in it would go on being
 *                     handed out after the pointer had left.
 * \return the styles, or NULL on error
 */
css_select_results *html_box_get_style(struct html_content *c,
		const css_computed_style *parent_style,
		const css_computed_style *root_style,
		struct dom_node *n,
		bool cache);

void nsk_selmiss_dump(void);
extern int nsk_selmiss_lines;
extern unsigned int nsk_style_cache_dropped;
extern const char *nsk_style_ctx;
extern unsigned int nsk_style_ctx_gen;

#endif
