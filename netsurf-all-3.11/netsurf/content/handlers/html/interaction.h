/*
 * Copyright 2004 James Bursa <bursa@users.sourceforge.net>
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
 * HTML content user interaction handling
 */

#ifndef NETSURF_HTML_INTERACTION_H
#define NETSURF_HTML_INTERACTION_H

#include <stddef.h>

#include "desktop/search.h" /* search flags enum */

struct dom_node;
struct rect;

/**
 * Context for scrollbar
 */
struct html_scrollbar_data {
	struct content *c;
	struct box *box;
};

/**
 * Handle mouse tracking (including drags) in an HTML content window.
 *
 * \param  c	  content of type html
 * \param  bw	  browser window
 * \param  mouse  state of mouse buttons and modifier keys
 * \param  x	  coordinate of mouse
 * \param  y	  coordinate of mouse
 */
nserror html_mouse_track(struct content *c, struct browser_window *bw,
			browser_mouse_state mouse, int x, int y);


/**
 * Handle mouse clicks and movements in an HTML content window.
 *
 * This function handles both hovering and clicking. It is important that the
 * code path is identical (except that hovering doesn't carry out the action),
 * so that the status bar reflects exactly what will happen. Having separate
 * code paths opens the possibility that an attacker will make the status bar
 * show some harmless action where clicking will be harmful.
 *
 * \param c content of type html
 * \param bw browser window
 * \param mouse state of mouse buttons and modifier keys
 * \param x x coordinate of mouse
 * \param y y coordinate of mouse
 * \return NSERROR_OK or appropriate error code.
 */
nserror html_mouse_action(struct content *c, struct browser_window *bw,
			browser_mouse_state mouse, int x, int y);


bool html_keypress(struct content *c, uint32_t key);

/**
 * Handle key releases (fires DOM keyup only).
 *
 * \param  c	content of type HTML
 * \param  key	The UCS4 character codepoint
 * \return true if key handled, false otherwise
 */
bool html_keyup(struct content *c, uint32_t key);


/**
 * Bring a scroll container to rest on a CSS scroll-snap position.
 *
 * Does nothing unless the box is a scroll container with a scroll-snap-type
 * other than `none`.
 *
 * \param box  The scroll container
 */
void html_scroll_snap(struct box *box);

void html_overflow_scroll_callback(void *client_data,
		struct scrollbar_msg_data *scrollbar_data);


void html_search(struct content *c, void *context,
		search_flags_t flags, const char *string);


void html_search_clear(struct content *c);


/**
 * Set our drag status, and inform whatever owns the content
 *
 * \param html		HTML content
 * \param drag_type	Type of drag
 * \param drag_owner	What owns the drag
 * \param rect		Pointer movement bounds
 */
void html_set_drag_type(html_content *html, html_drag_type drag_type,
		union html_drag_owner drag_owner, const struct rect *rect);


/**
 * Set our selection status, and inform whatever owns the content
 *
 * \param html			HTML content
 * \param selection_type	Type of selection
 * \param selection_owner	What owns the selection
 * \param read_only		True iff selection is read only
 */
void html_set_selection(html_content *html, html_selection_type selection_type,
		union html_selection_owner selection_owner, bool read_only);


/**
 * Set our input focus, and inform whatever owns the content
 *
 * \param html			HTML content
 * \param focus_type		Type of input focus
 * \param focus_owner		What owns the focus
 * \param hide_caret		True iff caret to be hidden
 * \param x			Carret x-coord rel to owner
 * \param y			Carret y-coord rel to owner
 * \param height		Carret height
 * \param clip			Carret clip rect
 */
void html_set_focus(html_content *html, html_focus_type focus_type,
		union html_focus_owner focus_owner, bool hide_caret,
		int x, int y, int height, const struct rect *clip);

/**
 * The element that currently has input focus.
 *
 * Answers for both kinds of focus this content tracks: the core's own, which
 * only ever lands on a text gadget, and the script slot set by
 * element.focus() for everything else.  This is what document.activeElement
 * reads; the spec's fallback to <body> is applied by the caller, because the
 * distinction between "nothing is focused" and "the body is" still matters
 * inside the engine.
 *
 * \param html HTML content
 * \return the focused node, borrowed not owned, or NULL if none
 */
struct dom_node *html_get_focused_node(html_content *html);

/**
 * Where the last click inside a contenteditable region landed.
 *
 * A byte index into the same textual representation the text selection is
 * measured in, so html_textselection_node_at() turns it into a DOM node and
 * offset.  This is the caret of an editable region: the core keeps no other
 * record of one, because a collapsed selection is not a selection.
 *
 * \param c    HTML content
 * \param idx  Filled in with the index, if there is one
 * \return true if a click has placed a caret in an editable region
 */
bool html_get_caret(struct content *c, struct dom_node **node,
		    size_t *offset);

/**
 * Put the editable caret at a DOM position and paint it there.
 *
 * The caret of a `<div contenteditable>` moves for two reasons: the user
 * clicked, which the core sees and handles itself, and the page's editor
 * wrote a new DOM selection, which it does not -- Lexical and everything
 * like it reconcile their model and call Selection.setBaseAndExtent(), and
 * before this the browser had no way to hear about it. The polyfill's
 * selectionchange path calls in here so that the caret the reader sees
 * follows the one the editor believes in, keystroke by keystroke.
 *
 * \param c      the HTML content
 * \param node   the node the caret is in, or NULL to take the caret away
 * \param offset offset within that node's text
 * 
eturn true if the caret moved (or was removed)
 */
bool html_set_caret_at(struct content *c, struct dom_node *node,
		       size_t offset);

/**
 * The DOM position nearest a point inside an editable region.
 *
 * What the arrow keys need. A contenteditable region has no widget behind
 * it, so moving the caret up a line is not "the textarea's next line" but a
 * question about the page's geometry: which text is nearest this point. The
 * same search a click that missed every glyph uses.
 *
 * \param[in]  c          the HTML content
 * \param[in]  host       the editable element to search within
 * \param[in]  x          document coordinates
 * \param[in]  y          document coordinates
 * \param[out] node_out   receives the node (borrowed, not reffed)
 * \param[out] offset_out receives the offset within that node's text
 * 
eturn true if a position was found
 */
bool html_pos_at_point(struct content *c, struct dom_node *host,
		       int x, int y,
		       struct dom_node **node_out, size_t *offset_out);

/**
 * Where a DOM position is on screen, in document coordinates.
 *
 * The other direction, for the same reason: moving up a line means knowing
 * which line the caret is on now.
 *
 * \param[in]  c      the HTML content
 * \param[in]  node   the node the position is in
 * \param[in]  offset offset within that node's text
 * \param[out] rect   receives a zero-width rectangle at the position
 * 
eturn true if the position has a box to measure
 */
bool html_caret_rect(struct content *c, struct dom_node *node, size_t offset,
		     struct rect *rect);

/**
 * Put the editable caret back after a reformat.
 *
 * A reformat hides the caret instead of removing it, on the understanding
 * that whatever owns it will place it again -- which for a text field its
 * own redraw does. A `<div contenteditable>` owns no widget, so without
 * this the caret disappears at the first re-render and never returns.
 * Recomputed from the DOM position, so it also follows text that moved.
 */
/**
 * Highlight a selection the page described in DOM positions.
 *
 * Shift+arrow inside an editable region moves the DOM selection, and the
 * DOM selection is invisible: what the reader sees highlighted is the
 * CORE's selection, a pair of byte offsets that until now only the mouse
 * ever set. Without this the keys selected text that `getSelection()`
 * reported correctly and the screen showed no sign of.
 *
 * Passing NULL for either end, or two positions that resolve to the same
 * offset, clears the highlight -- a collapsed selection is a caret, and the
 * caret is drawn by its own path.
 *
 * \param c             the HTML content
 * \param anchor_node   where the selection starts
 * \param anchor_offset offset within it
 * \param focus_node    where it ends
 * \param focus_offset  offset within it
 * eturn true if the highlight was updated
 */
bool html_select_dom_range(struct content *c,
			   struct dom_node *anchor_node, size_t anchor_offset,
			   struct dom_node *focus_node, size_t focus_offset);

void html_refresh_edit_caret(void *pw);

/**
 * The box of the text field that holds the core's caret, re-resolved.
 *
 * html_content::focus_owner is a raw box pointer and boxes do not survive a
 * re-box, so every use of the focused field has to go back to the DOM: this
 * looks the element up through box_for_node() and checks that what it finds
 * is still a text gadget with a live widget.  It refreshes the cached
 * focus_owner as a side effect.
 *
 * \param html HTML content
 * 
eturn the current box, or NULL if the focus no longer names a text field
 */
struct box *html_focused_textarea_box(html_content *html);

/**
 * Scheduled task: blur the focused element if it is no longer rendered.
 *
 * The WHATWG focus fixup rule, restricted to the visibility:hidden case.
 * Scheduled (never called directly) from the tail of a reformat, so the
 * blur's JS listeners run outside layout and outside the conversion window.
 *
 * \param pw The html content.
 */
void html_focus_fixup_cb(void *pw);

/**
 * Focus an element from script, firing the focus/blur event pairs.
 *
 * Where the element has a text gadget this delegates to html_set_focus() so
 * the caret really moves; otherwise it only records the element and fires the
 * events.  Passing NULL blurs whatever is focused.
 *
 * \param html HTML content
 * \param node element to focus, or NULL to blur
 */
void html_set_script_focus(html_content *html, struct dom_node *node);

/**
 * Is \a node not being rendered (no box in a laid-out document)?
 *
 * element.focus() on such a node is a no-op. Flushes a pending re-box first.
 */
bool html_node_unrendered_for_focus(html_content *html, struct dom_node *node);


/**
 * Run the activation behaviour of an <input type=file>: open the picker.
 *
 * The mouse path reaches this through the box tree (GADGET_FILE in
 * html_mouse_action()), but the way an upload button is actually built is a
 * hidden file input plus `input.click()` from script, which has no box
 * involved.  This is that path.
 *
 * \param html HTML content
 * \param node element clicked
 * \return true iff the node was a file control and the picker was asked for
 */
bool html_script_file_gadget_click(html_content *html, struct dom_node *node);


#endif
