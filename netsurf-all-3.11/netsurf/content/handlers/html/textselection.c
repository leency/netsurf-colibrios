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
 * implementation of text selection for a HTML content.
 */

#include <stdlib.h>

#include "utils/errors.h"
#include "utils/utils.h"
#include "netsurf/types.h"
#include "netsurf/plot_style.h"
#include "desktop/selection.h"
#include "desktop/save_text.h"

#include "html/private.h"
#include "html/box.h"
#include "html/box_inspect.h"
#include "html/box_construct.h"
#include "html/font.h"
#include "desktop/gui_internal.h"
#include "netsurf/layout.h"
#include "html/textselection.h"

#define SPACE_LEN(b) ((b->space == 0) ? 0 : 1)

struct rdw_info {
	bool inited;
	struct rect r;
};


/**
 * Tests whether a text box lies partially within the given range of
 * byte offsets, returning the start and end indexes of the bytes
 * that are enclosed.
 *
 * \param box box to be tested
 * \param start_idx byte offset of start of range
 * \param end_idx byte offset of end of range
 * \param start_offset receives the start offset of the selected part
 * \param end_offset receives the end offset of the selected part
 * \return true iff the range encloses at least part of the box
 */
static bool
selected_part(struct box *box,
	      unsigned start_idx,
	      unsigned end_idx,
	      unsigned *start_offset,
	      unsigned *end_offset)
{
	size_t box_length = box->length + SPACE_LEN(box);

	if (box_length > 0) {
		if ((box->byte_offset >= start_idx) &&
		    (box->byte_offset + box_length <= end_idx)) {

			/* fully enclosed */
			*start_offset = 0;
			*end_offset = box_length;
			return true;
		} else if ((box->byte_offset + box_length > start_idx) &&
			   (box->byte_offset < end_idx)) {
			/* partly enclosed */
			int offset = 0;
			int len;

			if (box->byte_offset < start_idx) {
				offset = start_idx - box->byte_offset;
			}

			len = box_length - offset;

			if (box->byte_offset + box_length > end_idx) {
				len = end_idx - (box->byte_offset + offset);
			}

			*start_offset = offset;
			*end_offset = offset + len;

			return true;
		}
	}
	return false;
}


/**
 * Traverse the given box subtree adding the boxes inside the
 *   selection to the coordinate range.
 *
 * \param box box subtree
 * \param start_idx start of range within textual representation (bytes)
 * \param end_idx end of range
 * \param rdwi redraw range to fill in
 * \param do_marker whether deal enter any marker box
 * \return NSERROR_OK on success else error code
 */
static nserror
coords_from_range(struct box *box,
		  unsigned start_idx,
		  unsigned end_idx,
		  struct rdw_info *rdwi,
		  bool do_marker)
{
	struct box *child;
	nserror res;

	assert(box);

	/* If selection starts inside marker */
	if (box->parent &&
	    box->parent->list_marker == box &&
	    !do_marker) {
		/* set box to main list element */
		box = box->parent;
	}

	/* If box has a list marker */
	if (box->list_marker) {
		/* do the marker box before continuing with the rest of the
		 * list element */
		res = coords_from_range(box->list_marker,
					start_idx,
					end_idx,
					rdwi,
					true);
		if (res != NSERROR_OK) {
			return res;
		}
	}

	/* we can prune this subtree, it's after the selection */
	if (box->byte_offset >= end_idx) {
		return NSERROR_OK;
	}

	/* read before calling the handler in case it modifies the tree */
	child = box->children;

	if ((box->type != BOX_BR) &&
	    !((box->type == BOX_FLOAT_LEFT ||
	       box->type == BOX_FLOAT_RIGHT) &&
	      !box->text)) {
		unsigned start_off;
		unsigned end_off;

		if (selected_part(box, start_idx, end_idx, &start_off, &end_off)) {
			int width, height;
			int x, y;

			/**
			 * \todo it should be possible to reduce the redrawn
			 *        area using the offsets
			 */
			box_coords(box, &x, &y);

			width = box->padding[LEFT] + box->width + box->padding[RIGHT];
			height = box->padding[TOP] + box->height + box->padding[BOTTOM];

			if ((box->type == BOX_TEXT) &&
			    (box->space != 0)) {
				width += box->space;
			}

			if (rdwi->inited) {
				if (x < rdwi->r.x0) {
					rdwi->r.x0 = x;
				}
				if (y < rdwi->r.y0) {
					rdwi->r.y0 = y;
				}
				if (x + width > rdwi->r.x1) {
					rdwi->r.x1 = x + width;
				}
				if (y + height > rdwi->r.y1) {
					rdwi->r.y1 = y + height;
				}
			} else {
				rdwi->inited = true;
				rdwi->r.x0 = x;
				rdwi->r.y0 = y;
				rdwi->r.x1 = x + width;
				rdwi->r.y1 = y + height;
			}
		}
	}

	/* find the first child that could lie partially within the selection;
	 * this is important at the top-levels of the tree for pruning subtrees
	 * that lie entirely before the selection */

	if (child) {
		struct box *next = child->next;

		while (next && next->byte_offset < start_idx) {
			child = next;
			next = child->next;
		}

		while (child) {
			/* read before calling the handler in case it modifies
			 * the tree */
			struct box *next = child->next;

			res = coords_from_range(child,
						start_idx,
						end_idx,
						rdwi,
						false);
			if (res != NSERROR_OK) {
				return res;
			}

			child = next;
		}
	}

	return NSERROR_OK;
}


/**
 * Append the contents of a box to a selection along with style information
 *
 * \param text         pointer to text being added, or NULL for newline
 * \param length       length of text to be appended (bytes)
 * \param box          pointer to text box, or NULL if from textplain
 * \param unit_len_ctx      Length conversion context
 * \param handle       selection string to append to
 * \param whitespace_text    whitespace to place before text for formatting
 *                            may be NULL
 * \param whitespace_length  length of whitespace_text
 * \return NSERROR_OK iff successful and traversal should continue else error code
 */
static nserror
selection_copy_box(const char *text,
		   size_t length,
		   struct box *box,
		   const css_unit_ctx *unit_len_ctx,
		   struct selection_string *handle,
		   const char *whitespace_text,
		   size_t whitespace_length)
{
	bool add_space = false;
	plot_font_style_t style;
	plot_font_style_t *pstyle = NULL;

	/* add any whitespace which precedes the text from this box */
	if (whitespace_text != NULL &&
	    whitespace_length > 0) {
		if (!selection_string_append(whitespace_text,
					     whitespace_length,
					     false,
					     pstyle,
					     handle)) {
			return NSERROR_NOMEM;
		}
	}

	if (box != NULL) {
		/* HTML */
		add_space = (box->space != 0);

		if (box->style != NULL) {
			/* Override default font style */
			font_plot_style_from_css(unit_len_ctx, box->style, &style);
			pstyle = &style;
		} else {
			/* If there's no style, there must be no text */
			assert(box->text == NULL);
		}
	}

	/* add the text from this box */
	if (!selection_string_append(text, length, add_space, pstyle, handle)) {
		return NSERROR_NOMEM;
	}

	return NSERROR_OK;
}


/**
 * Traverse the given box subtree, calling selection copy for all
 * boxes that lie (partially) within the given range
 *
 * \param box        box subtree
 * \param unit_len_ctx    Length conversion context.
 * \param start_idx  start of range within textual representation (bytes)
 * \param end_idx    end of range
 * \param handler    handler function to call
 * \param handle     handle to pass
 * \param before     type of whitespace to place before next encountered text
 * \param first      whether this is the first box with text
 * \param do_marker  whether deal enter any marker box
 * \return NSERROR_OK on sucess else error code
 */
static nserror
selection_copy(struct box *box,
	       const css_unit_ctx *unit_len_ctx,
	       unsigned start_idx,
	       unsigned end_idx,
	       struct selection_string *selstr,
	       save_text_whitespace *before,
	       bool *first,
	       bool do_marker)
{
	nserror res;
	struct box *child;
	const char *whitespace_text = "";
	size_t whitespace_length = 0;

	assert(box);

	/* If selection starts inside marker */
	if (box->parent &&
	    box->parent->list_marker == box &&
	    !do_marker) {
		/* set box to main list element */
		box = box->parent;
	}

	/* If box has a list marker */
	if (box->list_marker) {
		/* do the marker box before continuing with the rest of the
		 * list element */
		res = selection_copy(box->list_marker,
				     unit_len_ctx,
				     start_idx,
				     end_idx,
				     selstr,
				     before,
				     first,
				     true);
		if (res != NSERROR_OK) {
			return res;
		}
	}

	/* we can prune this subtree, it's after the selection */
	if (box->byte_offset >= end_idx) {
		return NSERROR_OK;
	}

	/* read before calling the handler in case it modifies the tree */
	child = box->children;

	/* If nicely formatted output of the selected text is required, work
	 * out what whitespace should be placed before the next bit of text */
	if (before) {
		save_text_solve_whitespace(box,
					   first,
					   before,
					   &whitespace_text,
					   &whitespace_length);
	} else {
		whitespace_text = NULL;
	}

	if ((box->type != BOX_BR) &&
	    !((box->type == BOX_FLOAT_LEFT ||
	       box->type == BOX_FLOAT_RIGHT) &&
	      !box->text)) {
		unsigned start_off;
		unsigned end_off;

		if (selected_part(box, start_idx, end_idx, &start_off, &end_off)) {
			res = selection_copy_box(box->text + start_off,
						 min(box->length, end_off) - start_off,
						 box,
						 unit_len_ctx,
						 selstr,
						 whitespace_text,
						 whitespace_length);
			if (res != NSERROR_OK) {
				return res;
			}
			if (before) {
				*first = false;
				*before = WHITESPACE_NONE;
			}
		}
	}

	/* find the first child that could lie partially within the selection;
	 * this is important at the top-levels of the tree for pruning subtrees
	 * that lie entirely before the selection */

	if (child) {
		struct box *next = child->next;

		while (next && next->byte_offset < start_idx) {
			child = next;
			next = child->next;
		}

		while (child) {
			/* read before calling the handler in case it modifies
			 * the tree */
			struct box *next = child->next;

			res = selection_copy(child,
					     unit_len_ctx,
					     start_idx,
					     end_idx,
					     selstr,
					     before,
					     first,
					     false);
			if (res != NSERROR_OK) {
				return res;
			}

			child = next;
		}
	}

	return NSERROR_OK;
}


/**
 * Label each text box in the given box subtree with its position
 * in a textual representation of the content.
 *
 * \param box The box at root of subtree
 * \param idx current position within textual representation
 * \return updated position
 */
static unsigned selection_label_subtree(struct box *box, unsigned idx)
{
	struct box *child;

	assert(box != NULL);

	child = box->children;

	box->byte_offset = idx;

	if (box->text) {
		idx += box->length + SPACE_LEN(box);
	}

	while (child) {
		if (child->list_marker) {
			idx = selection_label_subtree(child->list_marker, idx);
		}

		idx = selection_label_subtree(child, idx);
		child = child->next;
	}

	return idx;
}


/* exported interface documented in html/textselection.h */
nserror
html_textselection_redraw(struct content *c,
			  unsigned start_idx,
			  unsigned end_idx)
{
	nserror res;
	html_content *html = (html_content *)c;
	struct rdw_info rdw;

	if (html->layout == NULL) {
		return NSERROR_INVALID;
	}

	rdw.inited = false;

	res = coords_from_range(html->layout, start_idx, end_idx, &rdw, false);
	if (res != NSERROR_OK) {
		return res;
	}

	if (rdw.inited) {
		content__request_redraw(c,
					rdw.r.x0,
					rdw.r.y0,
					rdw.r.x1 - rdw.r.x0,
					rdw.r.y1 - rdw.r.y0);
	}

	return NSERROR_OK;
}


/* exported interface documented in html/textselection.h */
nserror
html_textselection_copy(struct content *c,
			unsigned start_idx,
			unsigned end_idx,
			struct selection_string *selstr)
{
	html_content *html = (html_content *)c;
	save_text_whitespace before = WHITESPACE_NONE;
	bool first = true;

	if (html->layout == NULL) {
		return NSERROR_INVALID;
	}

	return selection_copy(html->layout,
			      &html->unit_len_ctx,
			      start_idx,
			      end_idx,
			      selstr,
			      &before,
			      &first,
			      false);
}


/* exported interface documented in html/textselection.h */
nserror
html_textselection_get_end(struct content *c, unsigned *end_idx)
{
	html_content *html = (html_content *)c;
	unsigned root_idx;

	if (html->layout == NULL) {
		return NSERROR_INVALID;
	}

	root_idx = 0;

	*end_idx = selection_label_subtree(html->layout, root_idx);

	return NSERROR_OK;
}


/**
 * Find the text box that covers a byte offset.
 *
 * Depth-first in document order, which is the order the offsets were
 * assigned in (selection_label_subtree), so the first box whose range
 * contains the offset is the right one. A box that only touches the offset
 * with its trailing space is not it -- the space belongs to the gap between
 * two boxes, and reporting the earlier one would put the caret in the wrong
 * node at every word boundary.
 *
 * \param box    subtree to search
 * \param idx    byte offset within the textual representation
 * \param offset receives the offset within the box's text
 * \return the box, or NULL if the offset is past the end of the text
 */
static struct box *
box_at_byte_offset(struct box *box, unsigned idx, size_t *offset)
{
	struct box *child;
	struct box *found;

	if (box->list_marker != NULL) {
		found = box_at_byte_offset(box->list_marker, idx, offset);
		if (found != NULL) {
			return found;
		}
	}

	if (box->text != NULL && box->length > 0) {
		if (idx >= box->byte_offset &&
		    idx <= box->byte_offset + box->length) {
			*offset = idx - box->byte_offset;
			return box;
		}
	}

	for (child = box->children; child != NULL; child = child->next) {
		found = box_at_byte_offset(child, idx, offset);
		if (found != NULL) {
			return found;
		}
	}

	return NULL;
}


/**
 * Re-label the box tree before an offset is used.
 *
 * box->byte_offset is not maintained by layout: it is written only by
 * selection_label_subtree(), which upstream runs from the selection
 * machinery, and a re-box replaces every box with a fresh one whose offset
 * is whatever box_construct() left there. Everything that maps between an
 * offset and a box therefore has to label first, or it is reading the
 * numbering of a box tree that no longer exists.
 *
 * This is why window.getSelection() answered with a null anchorNode on
 * playground.lexical.dev after every click: the caret index was right, the
 * tree it indexed had been rebuilt by the editor's own re-render, and
 * box_at_byte_offset() walked the new one looking for a number that was not
 * in it any more. Lexical was handed a selection with no node in it and
 * kept the one it already had -- the end of the document.
 *
 * A full walk of the tree per call, which is what the selection code has
 * always done for the same reason.
 */
static void label_layout(html_content *html)
{
	if (html->layout != NULL) {
		selection_label_subtree(html->layout, 0);
	}
}



static struct box *first_text_box(struct box *box);


/**
 * The length of a DOM node's text, in bytes.
 */
static size_t node_text_length(dom_node *node)
{
	dom_string *content = NULL;
	size_t len = 0;

	if (dom_node_get_text_content(node, &content) == DOM_NO_ERR &&
	    content != NULL) {
		len = dom_string_byte_length(content);
		dom_string_unref(content);
	}

	return len;
}


/**
 * Walk the text boxes under a box, in document order.
 *
 * Note that this does NOT stop at nested elements, and must not: NetSurf's
 * inline model is FLAT. `<span>text</span>` does not put the text inside the
 * span's box -- it emits BOX_INLINE for the span and BOX_TEXT for the text
 * as SIBLINGS in an inline container, so "the span's box subtree" contains
 * no text at all. Walking the whole subtree of the nearest ancestor that
 * has a node is what makes the box order and the DOM text order line up.
 *
 * \param b       box to visit
 * \param want    stop when this box is reached (may be NULL)
 * \param seen    running total of text passed so far
 * \param done    set when \a want is reached
 * The running total counts SPACE_LEN(b) as well as box->length, because
 * that is what selection_label_subtree() counts: a text box drops the
 * whitespace that followed it into box->space, while the DOM text node it
 * came from still holds that space as a character. Counting only ->length
 * made the two walks drift a byte apart per collapsed space, so a position
 * several inline runs into a paragraph resolved to the node BEFORE it --
 * which is how a selection dragged across a <code> run deleted everything
 * up to the run and left the tail after it standing.
 *
 * \param at      if not NULL, receives the box covering \a target
 * \param at_base offset of \a at within the walk
 * \param last    if not NULL, receives the last text box visited
 * \param last_base offset of \a last within the walk
 * \param target  offset being looked for, when \a at is wanted
 */
static void
walk_text_boxes(struct box *b,
		struct box *want,
		size_t *seen,
		bool *done,
		struct box **at,
		size_t *at_base,
		struct box **last,
		size_t *last_base,
		size_t target)
{
	struct box *child;

	if (*done) {
		return;
	}

	if (b == want) {
		*done = true;
		return;
	}

	/* Generated content has no DOM text to match: walk_text_nodes() never
	 * sees it, so counting it here shifted every later position. */
	if (b->flags & GENERATED_CONTENT) {
		return;
	}

	if (b->text != NULL) {
		size_t len = b->length + SPACE_LEN(b);

		/* Strictly inside: a target sitting exactly on the join
		 * between two boxes belongs to the one that STARTS there,
		 * not to the end of the one before it. `last` catches the
		 * one position that leaves out -- the very end. */
		if (at != NULL && *at == NULL &&
		    target >= *seen && target < *seen + len) {
			*at = b;
			*at_base = *seen;
		}
		if (last != NULL) {
			*last = b;
			*last_base = *seen;
		}
		*seen += len;
	}

	/* b->list_marker is not walked: the bullet or number is layout's
	 * text, not the document's (see GENERATED_CONTENT above). */
	for (child = b->children; child != NULL; child = child->next) {
		walk_text_boxes(child, want, seen, done, at, at_base,
				last, last_base, target);
		if (*done) {
			return;
		}
	}
}


/**
 * Walk the DOM text nodes under a node, in document order.
 *
 * The other side of walk_text_boxes(): the same sequence of text, named in
 * the DOM rather than in boxes.
 */
static void
walk_text_nodes(dom_node *n,
		dom_node *want,
		size_t *seen,
		bool *done,
		dom_node **at,
		size_t *at_base,
		dom_node **last,
		size_t *last_base,
		size_t target)
{
	dom_node_type type;
	dom_node *child = NULL;

	if (*done) {
		return;
	}

	if (dom_node_get_node_type(n, &type) != DOM_NO_ERR) {
		return;
	}

	if (type == DOM_TEXT_NODE) {
		size_t len;

		if (n == want) {
			*done = true;
			return;
		}
		len = node_text_length(n);
		/* Strictly inside, as in walk_text_boxes(): the end of one
		 * node is the start of the next, and answering with the end
		 * of the earlier one is what stopped a selection dead on a
		 * node boundary. */
		if (at != NULL && *at == NULL && target < *seen + len) {
			*at = n;
			*at_base = *seen;
		}
		if (last != NULL) {
			*last = n;
			*last_base = *seen;
		}
		*seen += len;
		return;
	}

	if (type != DOM_ELEMENT_NODE) {
		return;
	}

	if (dom_node_get_first_child(n, &child) != DOM_NO_ERR) {
		return;
	}
	while (child != NULL) {
		dom_node *next = NULL;
		dom_node_type ctype;

		/* An element that produced no box -- display:none, <style>,
		 * <script>, <template> -- has no text in walk_text_boxes()
		 * either. Counting its text here pointed the caret into
		 * invisible text (`Hello <span hidden>xx</span>world`: a
		 * caret in "world" reported the "xx" node). */
		if (dom_node_get_node_type(child, &ctype) == DOM_NO_ERR &&
		    ctype == DOM_ELEMENT_NODE && box_for_node(child) == NULL) {
			if (dom_node_get_next_sibling(child, &next) !=
					DOM_NO_ERR) {
				next = NULL;
			}
			dom_node_unref(child);
			child = next;
			continue;
		}

		walk_text_nodes(child, want, seen, done, at, at_base,
				last, last_base, target);
		if (*done) {
			/* Borrowed on the way out; the tree holds it. */
			dom_node_unref(child);
			return;
		}
		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(child);
		child = next;
	}
}


/**
 * The box whose subtree covers a text box, and its node.
 *
 * The nearest ancestor that carries a DOM node. For inline text that is the
 * block container, not the inline element the text is written inside --
 * see walk_text_boxes().
 */
static struct box *owner_element_box(struct box *box)
{
	struct box *up;

	for (up = box; up != NULL && up->node == NULL; up = up->parent) {
		/* nothing */
	}

	return up;
}


/**
 * The DOM text node a text box came from, and the box's offset within it.
 *
 * A BOX_TEXT has no `node` of its own -- box_construct_text() calls
 * box_create() with a NULL node -- so reading box->node on one always
 * answers NULL. That is what made window.getSelection() report a null
 * anchorNode for every caret: the code asked the box which node it was and
 * believed the answer.
 *
 * The port does keep a node->first-box registry (box_text_register()), but
 * it is stamped with the box generation, and an INCREMENTAL re-box bumps
 * that while leaving most of the tree alone -- so for every node outside the
 * rebuilt subtree the registry answers "stale" and hands back nothing. On a
 * React editor, which re-renders on every keystroke, that is almost always.
 * So this does not use it either.
 *
 * What it does instead is match the two walks: the text boxes under the
 * nearest boxed ancestor, and the DOM text nodes under that ancestor's
 * node. Both are in document order and carry the same text, so a position
 * in one is a position in the other.
 *
 * \param html   the content the box belongs to
 * \param box    the text box
 * \param base   receives the box's offset within the node's text
 * \return the text node, borrowed, or NULL
 */
static dom_node *
text_node_for_box(html_content *html, struct box *box, size_t *base)
{
	struct box *elem_box;
	dom_node *at = NULL;
	size_t at_base = 0;
	size_t seen = 0;
	bool done = false;

	if (box == NULL || box->text == NULL) {
		return NULL;
	}

	elem_box = owner_element_box(box);
	if (elem_box == NULL || elem_box->node == NULL) {
		return NULL;
	}

	walk_text_boxes(elem_box, box, &seen, &done, NULL, NULL, NULL, NULL,
			0);
	if (!done) {
		return NULL;
	}

	done = false;
	{
		size_t nseen = 0;
		dom_node *last = NULL;
		size_t last_base = 0;

		walk_text_nodes(elem_box->node, NULL, &nseen, &done, &at,
				&at_base, &last, &last_base, seen);
		if (at == NULL) {
			/* Past the last character: the end of the last node
			 * is a real position, and the only one that no node
			 * contains. */
			at = last;
			at_base = last_base;
		}
	}
	if (at == NULL) {
		return NULL;
	}

	*base = seen - at_base;
	if (*base > node_text_length(at)) {
		*base = node_text_length(at);
	}

	return at;
}


/**
 * The box covering an offset within a text node, and the offset within it.
 *
 * The inverse of text_node_for_box(), through the same pair of walks.
 */
static struct box *
box_for_node_offset(html_content *html,
		dom_node *node,
		size_t offset,
		size_t *in_box)
{
	dom_node *cur;
	int climb;

	/* Climb until an ancestor's box subtree actually holds the text.
	 *
	 * The nearest ancestor that HAS a box is usually not it: NetSurf's
	 * inline model is flat, so `<span>text</span>` gives the span a
	 * BOX_INLINE with no children and puts the text in a SIBLING box.
	 * Asking the span produced "no box for this offset" for every
	 * position inside an editor that wraps each run in a span -- which
	 * is every Lexical document -- so the selection resolved to nothing
	 * and no highlight was ever drawn. Keep going up; the block
	 * container is where the text boxes live.
	 */
	cur = node;
	dom_node_ref(cur);
	for (climb = 0; cur != NULL && climb < 16; climb++) {
		dom_node *parent = NULL;
		struct box *elem_box;

		if (dom_node_get_parent_node(cur, &parent) != DOM_NO_ERR) {
			parent = NULL;
		}
		dom_node_unref(cur);
		cur = parent;
		if (cur == NULL) {
			break;
		}

		elem_box = box_for_node(cur);
		if (elem_box == NULL) {
			continue;
		}

		{
			size_t seen = 0;
			bool done = false;
			struct box *at = NULL;
			size_t at_base = 0;
			struct box *blast = NULL;
			size_t blast_base = 0;
			size_t bseen = 0;
			bool bdone = false;

			/* Where this node's text starts within the
			 * ancestor's. */
			walk_text_nodes(cur, node, &seen, &done, NULL, NULL,
					NULL, NULL, 0);
			if (!done) {
				continue;
			}

			walk_text_boxes(elem_box, NULL, &bseen, &bdone, &at,
					&at_base, &blast, &blast_base,
					seen + offset);
			if (at == NULL) {
				at = blast;
				at_base = blast_base;
			}
			if (at == NULL) {
				continue;
			}

			dom_node_unref(cur);

			*in_box = (seen + offset) - at_base;
			if (*in_box > at->length) {
				*in_box = at->length;
			}

			return at;
		}
	}
	if (cur != NULL) {
		dom_node_unref(cur);
	}

	return NULL;
}


/* exported interface documented in html/textselection.h */
nserror
html_textselection_byte_offset(struct content *c,
			       struct dom_node *node,
			       size_t offset,
			       unsigned *idx_out)
{
	html_content *html = (html_content *)c;
	struct box *box;
	size_t in_box = 0;
	dom_node_type type = DOM_ELEMENT_NODE;

	if (html->layout == NULL || node == NULL) {
		return NSERROR_INVALID;
	}

	/* The core selection is a pair of byte offsets into the numbering
	 * selection_label_subtree() writes, and nothing maintains that
	 * numbering between selections -- so number the tree now. */
	label_layout(html);

	if (dom_node_get_node_type(node, &type) == DOM_NO_ERR &&
	    type == DOM_TEXT_NODE) {
		box = box_for_node_offset(html, node, offset, &in_box);
	} else {
		struct box *elem = box_for_node(node);

		box = (elem != NULL) ? first_text_box(elem) : NULL;
		in_box = 0;
	}

	if (box == NULL) {
		return NSERROR_NOT_FOUND;
	}

	if (in_box > box->length) {
		in_box = box->length;
	}

	*idx_out = (unsigned)(box->byte_offset + in_box);

	return NSERROR_OK;
}


/* exported interface documented in html/textselection.h */
nserror
html_textselection_dom_position(struct content *c,
				struct box *box,
				size_t in_box,
				struct dom_node **node_out,
				size_t *offset_out)
{
	html_content *html = (html_content *)c;
	size_t base = 0;
	size_t offset;
	dom_node *node;

	if (box == NULL || html->layout == NULL) {
		return NSERROR_NOT_FOUND;
	}

	node = text_node_for_box(html, box, &base);
	if (node == NULL) {
		return NSERROR_NOT_FOUND;
	}

	offset = base + in_box;

	/* Clamped: box->text is the collapsed form of the node's text and the
	 * two only line up where the whitespace was tame. */
	{
		size_t len = node_text_length(node);

		if (offset > len) {
			offset = len;
		}
	}

	*node_out = node;
	*offset_out = offset;

	return NSERROR_OK;
}


/**
 * The first text box anywhere under a box, in document order.
 *
 * Where a caret goes when the position names an ELEMENT rather than a text
 * node -- `collapse(p, 0)` on a paragraph, which is what an editor writes
 * for an empty block.
 */
static struct box *first_text_box(struct box *box)
{
	struct box *child, *found;

	if (box->text != NULL) {
		return box;
	}
	for (child = box->children; child != NULL; child = child->next) {
		found = first_text_box(child);
		if (found != NULL) {
			return found;
		}
	}
	return NULL;
}


/* exported interface documented in html/textselection.h */
nserror
html_textselection_caret_rect(struct content *c,
			      struct dom_node *node,
			      size_t offset,
			      struct rect *rect,
			      unsigned *idx_out)
{
	html_content *html = (html_content *)c;
	struct box *box = NULL;
	size_t in_box = 0;
	int bx = 0, by = 0;
	int pixel_offset = 0;
	dom_node_type type = DOM_ELEMENT_NODE;
	plot_font_style_t fstyle;

	if (html->layout == NULL || node == NULL) {
		return NSERROR_INVALID;
	}

	if (dom_node_get_node_type(node, &type) == DOM_NO_ERR &&
	    type == DOM_TEXT_NODE) {
		box = box_for_node_offset(html, node, offset, &in_box);
	}

	if (box == NULL) {
		/* An element position, or a text node layout dropped. The
		 * element's first text is as close as this gets. */
		struct box *elem = box_for_node(node);

		if (elem == NULL) {
			return NSERROR_NOT_FOUND;
		}

		box = first_text_box(elem);
		in_box = 0;
		if (box == NULL) {
			/* Nothing to measure inside -- an empty paragraph.
			 * Its own content box is where the caret belongs. */
			if (!box_coords_safe(elem, &bx, &by)) {
				return NSERROR_NOT_FOUND;
			}
			rect->x0 = bx;
			rect->y0 = by;
			rect->x1 = bx;
			rect->y1 = by + (elem->height > 0 ? elem->height : 16);
			if (idx_out != NULL) {
				*idx_out = elem->byte_offset;
			}
			return NSERROR_OK;
		}
	}

	if (!box_coords_safe(box, &bx, &by)) {
		return NSERROR_NOT_FOUND;
	}

	if (in_box > box->length) {
		in_box = box->length;
	}

	font_plot_style_from_css(&html->unit_len_ctx, box->style, &fstyle);
	if (guit->layout->width(&fstyle, box->text, in_box,
				&pixel_offset) != NSERROR_OK) {
		pixel_offset = 0;
	}

	rect->x0 = bx + pixel_offset;
	rect->y0 = by;
	rect->x1 = rect->x0;
	rect->y1 = by + (box->height > 0 ? box->height : 16);

	if (idx_out != NULL) {
		*idx_out = (unsigned)(box->byte_offset + in_box);
	}

	return NSERROR_OK;
}


/* exported interface documented in html/textselection.h */
nserror
html_textselection_node_at(struct content *c,
			   unsigned idx,
			   struct dom_node **node_out,
			   size_t *offset_out)
{
	html_content *html = (html_content *)c;
	struct box *box;
	size_t offset = 0;

	*node_out = NULL;
	*offset_out = 0;

	if (html->layout == NULL) {
		return NSERROR_INVALID;
	}

	label_layout(html);

	box = box_at_byte_offset(html->layout, idx, &offset);
	if (box == NULL) {
		return NSERROR_NOT_FOUND;
	}

	/* box->node is NULL on every text box -- see text_node_for_box(). */
	{
		size_t base = 0;
		dom_node *node = text_node_for_box(html, box, &base);

		if (node == NULL) {
			return NSERROR_NOT_FOUND;
		}

		offset += base;
		if (offset > node_text_length(node)) {
			offset = node_text_length(node);
		}

		*node_out = node;
		*offset_out = offset;

		return NSERROR_OK;
	}
}
