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
 * HTML text selection handling
 */

#ifndef NETSURF_HTML_TEXTSELECTION_H
#define NETSURF_HTML_TEXTSELECTION_H

struct content;
struct selection;
struct dom_node;
struct rect;
struct box;

nserror html_textselection_redraw(struct content *c, unsigned start_idx, unsigned end_idx);

nserror html_textselection_copy(struct content *c, unsigned start_idx, unsigned end_idx, struct selection_string *selstr);

/**
 * get maximum index of text section.
 *
 * \param[in] c The content to measure
 * \param[out] end_idx pointer to value to recive result
 * \return NSERROR_OK and \a end_idx updated else error code
 */
nserror html_textselection_get_end(struct content *c, unsigned *end_idx);

/**
 * The DOM position a point inside a text box corresponds to.
 *
 * A click lands on a box and an offset within its laid-out text; the caret
 * has to be recorded as a DOM position instead, because a box does not
 * survive the next re-box and the editor owning the region re-renders on
 * every keystroke.
 *
 * \param[in]  c          the content the box belongs to
 * \param[in]  box        the text box the position is in
 * \param[in]  in_box     offset within that box's text
 * \param[out] node_out   receives the node (borrowed, not reffed)
 * \param[out] offset_out receives the offset within that node's text
 * 
eturn NSERROR_OK, or NSERROR_NOT_FOUND if the box is not in this layout
 */
/**
 * The selection byte offset a DOM position corresponds to.
 *
 * The core's own text selection -- the one that is actually HIGHLIGHTED on
 * screen -- is a pair of byte offsets, so a selection a script made out of
 * DOM positions has to be translated before the reader can see it. Numbers
 * the box tree on the way, because nothing else does.
 *
 * \param[in]  c       the content to look in
 * \param[in]  node    the node the position is in
 * \param[in]  offset  offset within that node's text
 * \param[out] idx_out receives the byte offset
 * eturn NSERROR_OK, NSERROR_NOT_FOUND if the node has no box, or
 *         NSERROR_INVALID if there is no layout
 */
nserror html_textselection_byte_offset(struct content *c,
				       struct dom_node *node,
				       size_t offset,
				       unsigned *idx_out);

nserror html_textselection_dom_position(struct content *c,
					struct box *box,
					size_t in_box,
					struct dom_node **node_out,
					size_t *offset_out);

/**
 * Find the DOM node a selection offset falls in.
 *
 * window.getSelection() reports anchorNode/focusNode, and the core selection
 * knows only byte offsets into the content's textual representation; this
 * walks the box tree to the box covering an offset and hands back the node
 * that box came from.
 *
 * \param[in]  c          the content to look in
 * \param[in]  idx        byte offset within the textual representation
 * \param[out] node_out   receives the node (borrowed, not reffed)
 * \param[out] offset_out receives the offset within that node's text
 * \return NSERROR_OK, NSERROR_NOT_FOUND if the offset is past the text, or
 *         NSERROR_INVALID if there is no layout
 */
nserror html_textselection_node_at(struct content *c,
				   unsigned idx,
				   struct dom_node **node_out,
				   size_t *offset_out);

/**
 * Where a DOM position is on screen.
 *
 * The caret of a `contenteditable` region lives in the DOM -- a scripted
 * editor writes it there and nowhere else -- so painting it means going the
 * other way from html_textselection_node_at(): find the box the node's text
 * ended up in and measure along it.
 *
 * \param[in]  c       the content to look in
 * \param[in]  node    the node the caret is in (text node, or an element)
 * \param[in]  offset  offset within that node's text
 * \param[out] rect    receives a zero-width rectangle at the caret, in
 *                     document coordinates
 * \param[out] idx_out receives the equivalent selection byte offset, or
 *                     NULL if it is not wanted
 * 
eturn NSERROR_OK, NSERROR_NOT_FOUND if the node has no box, or
 *         NSERROR_INVALID if there is no layout
 */
nserror html_textselection_caret_rect(struct content *c,
				      struct dom_node *node,
				      size_t offset,
				      struct rect *rect,
				      unsigned *idx_out);

#endif
