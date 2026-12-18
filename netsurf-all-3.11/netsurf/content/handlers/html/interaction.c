/*
 * Copyright 2006 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2006 Richard Wilson <info@tinct.net>
 * Copyright 2008 Michael Drake <tlsa@netsurf-browser.org>
 * Copyright 2009 Paul Blokus <paul_pl@users.sourceforge.net>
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
 * implementation of user interaction with a CONTENT_HTML.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <dom/dom.h>

#include "utils/corestrings.h"
#include "utils/messages.h"
#include "utils/utils.h"
#include "utils/log.h"
#include "utils/nsoption.h"
#include "utils/url.h"
#include "netsurf/content.h"
#include "netsurf/browser_window.h"
#include "netsurf/mouse.h"
#include "netsurf/misc.h"
#include "netsurf/layout.h"
#include "netsurf/keypress.h"
#include "content/hlcache.h"
#include "content/textsearch.h"
#include "desktop/frames.h"
#include "desktop/scrollbar.h"
#include "desktop/selection.h"
#include "desktop/textarea.h"
#include "javascript/js.h"
#include "desktop/gui_internal.h"

#include "css/customprops.h"
#include "css/utils.h"
#include "html/box.h"
#include "html/box_manipulate.h"
#include "html/box_construct.h"
#include "html/box_textarea.h"
#include "html/box_inspect.h"
#include "html/dom_event.h"
#include "html/css.h"
#include "html/popover.h"
#include "html/font.h"
#include "html/form_internal.h"
#include "html/hover.h"
#include "html/private.h"
#include "html/imagemap.h"
#include "html/interaction.h"
#include "html/textselection.h"
#include "html/style_features.h"
#include "image/video.h"

/**
 * Get pointer shape for given box
 *
 * \param box       box in question
 * \param imagemap  whether an imagemap applies to the box
 */

static browser_pointer_shape get_pointer_shape(struct box *box, bool imagemap)
{
	browser_pointer_shape pointer;
	css_computed_style *style;
	enum css_cursor_e cursor;
	lwc_string **cursor_uris;

	if (box->type == BOX_FLOAT_LEFT || box->type == BOX_FLOAT_RIGHT)
		style = box->children->style;
	else
		style = box->style;

	if (style == NULL)
		return BROWSER_POINTER_DEFAULT;

	cursor = css_computed_cursor(style, &cursor_uris);

	switch (cursor) {
	case CSS_CURSOR_AUTO:
		if (box->href || (box->gadget &&
				(box->gadget->type == GADGET_IMAGE ||
				box->gadget->type == GADGET_SUBMIT)) ||
				imagemap) {
			/* link */
			pointer = BROWSER_POINTER_POINT;
		} else if (box->gadget &&
				(box->gadget->type == GADGET_TEXTBOX ||
				box->gadget->type == GADGET_PASSWORD ||
				box->gadget->type == GADGET_TEXTAREA)) {
			/* text input */
			pointer = BROWSER_POINTER_CARET;
		} else {
			/* html content doesn't mind */
			pointer = BROWSER_POINTER_AUTO;
		}
		break;
	case CSS_CURSOR_CROSSHAIR:
		pointer = BROWSER_POINTER_CROSS;
		break;
	case CSS_CURSOR_POINTER:
		pointer = BROWSER_POINTER_POINT;
		break;
	case CSS_CURSOR_MOVE:
		pointer = BROWSER_POINTER_MOVE;
		break;
	case CSS_CURSOR_E_RESIZE:
		pointer = BROWSER_POINTER_RIGHT;
		break;
	case CSS_CURSOR_W_RESIZE:
		pointer = BROWSER_POINTER_LEFT;
		break;
	case CSS_CURSOR_N_RESIZE:
		pointer = BROWSER_POINTER_UP;
		break;
	case CSS_CURSOR_S_RESIZE:
		pointer = BROWSER_POINTER_DOWN;
		break;
	case CSS_CURSOR_NE_RESIZE:
		pointer = BROWSER_POINTER_RU;
		break;
	case CSS_CURSOR_SW_RESIZE:
		pointer = BROWSER_POINTER_LD;
		break;
	case CSS_CURSOR_SE_RESIZE:
		pointer = BROWSER_POINTER_RD;
		break;
	case CSS_CURSOR_NW_RESIZE:
		pointer = BROWSER_POINTER_LU;
		break;
	case CSS_CURSOR_TEXT:
		pointer = BROWSER_POINTER_CARET;
		break;
	case CSS_CURSOR_WAIT:
		pointer = BROWSER_POINTER_WAIT;
		break;
	case CSS_CURSOR_PROGRESS:
		pointer = BROWSER_POINTER_PROGRESS;
		break;
	case CSS_CURSOR_HELP:
		pointer = BROWSER_POINTER_HELP;
		break;
	default:
		pointer = BROWSER_POINTER_DEFAULT;
		break;
	}

	return pointer;
}


/**
 * Start drag scrolling the contents of a box
 *
 * \param box	the box to be scrolled
 * \param x	x ordinate of initial mouse position
 * \param y	y ordinate
 */

static void html_box_drag_start(struct box *box, int x, int y)
{
	int box_x, box_y;
	int scroll_mouse_x, scroll_mouse_y;

	box_coords(box, &box_x, &box_y);
	box_y += box_sticky_offset(box);

	if (box->scroll_x != NULL) {
		scroll_mouse_x = x - box_x ;
		scroll_mouse_y = y - (box_y + box->padding[TOP] +
				box->height + box->padding[BOTTOM] -
				SCROLLBAR_WIDTH);
		scrollbar_start_content_drag(box->scroll_x,
				scroll_mouse_x, scroll_mouse_y);
	} else if (box->scroll_y != NULL) {
		scroll_mouse_x = x - (box_x + box->padding[LEFT] +
				box->width + box->padding[RIGHT] -
				SCROLLBAR_WIDTH);
		scroll_mouse_y = y - box_y;

		scrollbar_start_content_drag(box->scroll_y,
				scroll_mouse_x, scroll_mouse_y);
	}
}


/**
 * End overflow scroll scrollbar drags
 *
 * \param html   html content
 * \param mouse  state of mouse buttons and modifier keys
 * \param x	 coordinate of mouse
 * \param y	 coordinate of mouse
 * \param dir    Direction of drag
 */
static size_t html_selection_drag_end(struct html_content *html,
		browser_mouse_state mouse, int x, int y, int dir)
{
	int pixel_offset;
	struct box *box;
	int dx, dy;
	size_t idx = 0;

	box = box_pick_text_box(html, x, y, dir, &dx, &dy);
	if (box) {
		plot_font_style_t fstyle;

		font_plot_style_from_css(&html->unit_len_ctx, box->style, &fstyle);

		guit->layout->position(&fstyle, box->text, box->length,
				       dx, &idx, &pixel_offset);

		idx += box->byte_offset;
	}

	return idx;
}


/**
 * Helper for file gadgets to store their filename.
 *
 * Stores the filename unencoded on the dom node associated with the
 * gadget.
 *
 * \todo Get rid of this crap eventually
 *
 * \param operation DOM operation
 * \param key DOM node key being considerd
 * \param _data The data assocated with the key
 * \param src The source DOM node.
 * \param dst The destination DOM node.
 */
static void
html__image_coords_dom_user_data_handler(dom_node_operation operation,
					 dom_string *key,
					 void *_data,
					 struct dom_node *src,
					 struct dom_node *dst)
{
	struct image_input_coords *oldcoords, *coords = _data, *newcoords;

	if (!dom_string_isequal(corestring_dom___ns_key_image_coords_node_data,
				key) || coords == NULL) {
		return;
	}

	switch (operation) {
	case DOM_NODE_CLONED:
		newcoords = calloc(1, sizeof(*newcoords));
		if (newcoords != NULL) {
			*newcoords = *coords;
			if (dom_node_set_user_data(dst,
				 corestring_dom___ns_key_image_coords_node_data,
				 newcoords,
				 html__image_coords_dom_user_data_handler,
				 &oldcoords) == DOM_NO_ERR) {
				free(oldcoords);
			}
		}
		break;

	case DOM_NODE_DELETED:
		free(coords);
		break;

	case DOM_NODE_RENAMED:
	case DOM_NODE_IMPORTED:
	case DOM_NODE_ADOPTED:
		break;

	default:
		NSLOG(netsurf, INFO, "User data operation not handled.");
		assert(0);
	}
}


/**
 * End overflow scroll scrollbar drags
 *
 * \param  scrollbar  scrollbar widget
 * \param  mouse   state of mouse buttons and modifier keys
 * \param  x	   coordinate of mouse
 * \param  y	   coordinate of mouse
 */
static void
html_overflow_scroll_drag_end(struct scrollbar *scrollbar,
			      browser_mouse_state mouse,
			      int x, int y)
{
	int scroll_mouse_x, scroll_mouse_y, box_x, box_y;
	struct html_scrollbar_data *data = scrollbar_get_data(scrollbar);
	struct box *box;

	box = data->box;
	box_coords(box, &box_x, &box_y);
	box_y += box_sticky_offset(box);

	if (scrollbar_is_horizontal(scrollbar)) {
		scroll_mouse_x = x - box_x;
		scroll_mouse_y = y - (box_y + box->padding[TOP] +
				box->height + box->padding[BOTTOM] -
				SCROLLBAR_WIDTH);
		scrollbar_mouse_drag_end(scrollbar, mouse,
				scroll_mouse_x, scroll_mouse_y);
	} else {
		scroll_mouse_x = x - (box_x + box->padding[LEFT] +
				box->width + box->padding[RIGHT] -
				SCROLLBAR_WIDTH);
		scroll_mouse_y = y - box_y;
		scrollbar_mouse_drag_end(scrollbar, mouse,
				scroll_mouse_x, scroll_mouse_y);
	}
}


/**
 * handle html mouse action when select menu is open
 *
 */
static nserror
mouse_action_select_menu(html_content *html,
			 struct browser_window *bw,
			 browser_mouse_state mouse,
			 int x, int y)
{
	struct box *box;
	int box_x = 0;
	int box_y = 0;
	const char *status;
	int width, height;
	struct hlcache_handle *bw_content;
	browser_drag_type bw_drag_type;

	assert(html->visible_select_menu != NULL);

	bw_drag_type = browser_window_get_drag_type(bw);
	if (bw_drag_type != DRAGGING_NONE && !mouse) {
		/* drag end: select menu */
		form_select_mouse_drag_end(html->visible_select_menu, mouse, x, y);
	}

	box = html->visible_select_menu->box;
	box_coords(box, &box_x, &box_y);
	box_y += box_sticky_offset(box);

	box_x -= box->border[LEFT].width;
	box_y += box->height + box->border[BOTTOM].width +
		box->padding[BOTTOM] + box->padding[TOP];

	status = form_select_mouse_action(html->visible_select_menu,
					  mouse,
					  x - box_x,
					  y - box_y);
	if (status != NULL) {
		/* set status if menu still open */
		union content_msg_data msg_data;
		msg_data.explicit_status_text = status;
		content_broadcast((struct content *)html,
				  CONTENT_MSG_STATUS,
				  &msg_data);
		return NSERROR_OK;
	}

	/* close menu and redraw where it was */
	form_select_get_dimensions(html->visible_select_menu, &width, &height);

	html->visible_select_menu = NULL;

	bw_content = browser_window_get_content(bw);
	content_request_redraw(bw_content,
			       box_x,
			       box_y,
			       width,
			       height);
	return NSERROR_OK;
}


/**
 * Tell the page that the core moved the selection.
 *
 * selectionchange is how every contenteditable editor learns where the
 * user put the caret or what they highlighted; it does not bubble and is
 * not cancelable, and listeners go on the document.
 */
static void html_fire_selectionchange(html_content *html)
{
	dom_string *type;
	dom_exception exc;

	if (html == NULL || html->document == NULL) {
		return;
	}

	exc = dom_string_create((const uint8_t *)"selectionchange", 15, &type);
	if (exc != DOM_NO_ERR) {
		return;
	}

	fire_generic_dom_event(type, (dom_node *)html->document, false, false);
	dom_string_unref(type);
}


/**
 * handle html mouse action when a selection drag is being performed
 *
 */
static nserror
mouse_action_drag_selection(html_content *html,
			    struct browser_window *bw,
			    browser_mouse_state mouse,
			    int x, int y)
{
	struct box *box;
	int dir = -1;
	int dx, dy;
	size_t idx;
	union html_drag_owner drag_owner;
	int pixel_offset;
	plot_font_style_t fstyle;

	if (!mouse) {
		/* End of selection drag */
		if (selection_dragging_start(html->sel)) {
			dir = 1;
		}

		idx = html_selection_drag_end(html, mouse, x, y, dir);

		if (idx != 0) {
			selection_track(html->sel, mouse, idx);
		}

		drag_owner.no_owner = true;
		html_set_drag_type(html, HTML_DRAG_NONE, drag_owner, NULL);

		/* Say who owns the selection now.
		 *
		 * The press that started the drag could not: nothing was
		 * selected yet, so the ownership line in default_mouse_action
		 * saw an inactive selection and left the window's
		 * selection_type at NONE. Nothing put it right afterwards, so
		 * browser_window_get_selection() -- and with it Ctrl+C and
		 * getSelection().toString() -- answered "nothing selected"
		 * for a selection the user could see highlighted. */
		{
			union html_selection_owner sel_owner;

			if (selection_active(html->sel)) {
				sel_owner.none = false;
				html_set_selection(html, HTML_SELECTION_SELF,
						   sel_owner, true);
			} else if (html->selection_type != HTML_SELECTION_NONE) {
				sel_owner.none = true;
				html_set_selection(html, HTML_SELECTION_NONE,
						   sel_owner, true);
			}
		}

		/* Tell the page the selection moved.
		 *
		 * A selection drag is the one gesture that never reaches
		 * mouse_dispatch_dom_events(): html_mouse_action() routes
		 * every event of it here instead, so no mousemove and no
		 * mouseup are ever fired, and the release -- the moment the
		 * selection is final -- is silent. The polyfill's
		 * selectionchange rides on that mouseup, so a selection made
		 * with the mouse was invisible to the page: it highlighted,
		 * and an editor asked to delete it deleted nothing, because
		 * its model still held the collapsed caret the press had
		 * left. Keyboard selection worked only because it goes
		 * through the page's own Range.
		 *
		 * selectionchange rather than a synthetic mouseup: what
		 * changed here IS the selection, and editors listen for
		 * exactly this on the document. */
		html_fire_selectionchange(html);

		return NSERROR_OK;
	}

	if (selection_dragging_start(html->sel)) {
		dir = 1;
	}

	box = box_pick_text_box(html, x, y, dir, &dx, &dy);

	/* TEMPORARY (text selection never reaches the core): does the track
	 * half of the gesture arrive, and does it land on a text box? */
	{
		extern void nsk_log(const char *);
		static int budget = 12;

		if (budget > 0) {
			char b[100];

			budget--;
			snprintf(b, sizeof(b),
				 "SELTRACK mouse=0x%x box=%p at=%d,%d\n",
				 (unsigned)mouse, (void *)box, x, y);
			nsk_log(b);
		}
	}

	if (box != NULL) {
		font_plot_style_from_css(&html->unit_len_ctx, box->style, &fstyle);

		guit->layout->position(&fstyle,
				       box->text,
				       box->length,
				       dx,
				       &idx,
				       &pixel_offset);

		selection_track(html->sel, mouse, box->byte_offset + idx);
	}
	return NSERROR_OK;
}


/**
 * handle html mouse action when a scrollbar drag is being performed
 *
 */
static nserror
mouse_action_drag_scrollbar(html_content *html,
			    struct browser_window *bw,
			    browser_mouse_state mouse,
			    int x, int y)
{
	struct scrollbar *scr;
	struct html_scrollbar_data *data;
	struct box *box;
	int box_x = 0;
	int box_y = 0;
	const char *status;
	int scroll_mouse_x = 0, scroll_mouse_y = 0;
	scrollbar_mouse_status scrollbar_status;

	scr = html->drag_owner.scrollbar;
	data = scrollbar_get_data(scr);
	box = data->box;

	/* box_coords() answers where LAYOUT put the box, and a
	 * `position: fixed` one is painted a whole scroll offset away
	 * from that. Move the pointer the same way before either the
	 * drag end or the strip arithmetic below reads it, or dragging
	 * the scrollbar of a scrollable panel inside a fixed dialog
	 * jumps it to wherever that offset lands. */
	if ((box->flags & FIXED_HIT) != 0) {
		int fox, foy;

		html_fixed_offset(html, &fox, &foy);
		x -= fox;
		y -= foy;
	}

	if (!mouse) {
		/* drag end: scrollbar */
		html_overflow_scroll_drag_end(scr, mouse, x, y);
	}

	box_coords(box, &box_x, &box_y);
	/* The same for a stuck sticky ancestor: box_coords() is the flow
	 * position, the strip is painted box_sticky_offset() away from it,
	 * and a thumb grabbed at the top of the page fell off the pointer
	 * on the first move (tests/sbclip.html: the list's thumb dragged
	 * only with the page scrolled to the very bottom, where the sidebar
	 * is unstuck). Every pointer-to-box conversion in this file needs
	 * it, not just this one. */
	box_y += box_sticky_offset(box);

	if (scrollbar_is_horizontal(scr)) {
		scroll_mouse_x = x - box_x ;
		scroll_mouse_y = y - (box_y + box->padding[TOP] +
				      box->height + box->padding[BOTTOM] -
				      SCROLLBAR_WIDTH);
		scrollbar_status = scrollbar_mouse_action(scr,
							  mouse,
							  scroll_mouse_x,
							  scroll_mouse_y);
	} else {
		scroll_mouse_x = x - (box_x + box->padding[LEFT] +
				      box->width + box->padding[RIGHT] -
				      SCROLLBAR_WIDTH);
		scroll_mouse_y = y - box_y;

		scrollbar_status = scrollbar_mouse_action(scr,
							  mouse,
							  scroll_mouse_x,
							  scroll_mouse_y);
	}
	status = scrollbar_mouse_status_to_message(scrollbar_status);

	if (status != NULL) {
		union content_msg_data msg_data;

		msg_data.explicit_status_text = status;
		content_broadcast((struct content *)html,
				  CONTENT_MSG_STATUS,
				  &msg_data);
	}

	return NSERROR_OK;
}


/**
 * handle mouse actions while dragging in a text area
 */
static nserror
mouse_action_drag_textarea(html_content *html,
			    struct browser_window *bw,
			    browser_mouse_state mouse,
			    int x, int y)
{
	struct box *box;
	int box_x = 0;
	int box_y = 0;

	box = html->drag_owner.textarea;

	assert(box->gadget != NULL);
	assert(box->gadget->type == GADGET_TEXTAREA ||
	       box->gadget->type == GADGET_PASSWORD ||
	       box->gadget->type == GADGET_TEXTBOX);

	box_coords(box, &box_x, &box_y);
	box_y += box_sticky_offset(box);
	textarea_mouse_action(box->gadget->data.text.ta,
			      mouse,
			      x - box_x,
			      y - box_y);

	/* TODO: Set appropriate statusbar message */
	return NSERROR_OK;
}


/**
 * handle mouse actions while dragging in a content
 */
static nserror
mouse_action_drag_content(html_content *html,
			  struct browser_window *bw,
			  browser_mouse_state mouse,
			  int x, int y)
{
	struct box *box;
	int box_x = 0;
	int box_y = 0;

	box = html->drag_owner.content;
	assert(box->object != NULL);

	box_coords(box, &box_x, &box_y);
	box_y += box_sticky_offset(box);
	content_mouse_track(box->object,
			    bw, mouse,
			    x - box_x,
			    y - box_y);
	return NSERROR_OK;
}


/**
 * local structure containing all the mouse action state information
 */
struct mouse_action_state {
	struct {
		const char *status; /**< status text */
		browser_pointer_shape pointer; /**< pointer shape */
		enum {
		      ACTION_NONE,
		      ACTION_NOSEND, /**< do not send status and pointer message */
		      ACTION_SUBMIT,
		      ACTION_GO,
		      ACTION_JS,
		} action;
	} result;

	/** dom node */
	struct dom_node *node;

	/** TEMP: computed style of the box that owned the final hit,
	 * for the pointer-events carrier probe in the click trace. */
	const css_computed_style *pe_probe_style;

	/** html object */
	struct {
		struct box *box;
		int pos_x;
		int pos_y;
	} html_object;

	/** non html object */
	hlcache_handle *object;
	/** the box carrying it, and where that box's padding box starts --
	 * so a click on a media control bar can be placed within it */
	struct box *object_box;
	int object_x;
	int object_y;

	/** iframe */
	struct browser_window *iframe;

	/** link either from href or imagemap */
	struct {
		struct box *box;
		nsurl *url;
		const char *target;
		bool is_imagemap;
		/** fold depth of the box the href FIRST appeared at, so a
		 * link nested inside a form control can be told from one
		 * the control merely inherited (see mouse_action_fold) */
		int depth;
	} link;

	/** gadget */
	struct {
		struct form_control *control;
		struct box *box;
		int depth; /**< fold depth of the gadget box */
		int box_x;
		int box_y;
		const char *target;
	} gadget;

	/** title */
	const char *title;

	/** candidate box for drag operation */
	struct box *drag_candidate;

	/** scrollbar */
	struct {
		struct scrollbar *bar;
		int mouse_x;
		int mouse_y;
	} scroll;

	/** text in box */
	struct {
		struct box *box;
		int box_x;
	} text;

	/** how many boxes of the ancestor chain have been folded in so far;
	 * root-first, so a larger value means nearer the click */
	int fold_depth;
};


/**
 * iterate the box tree for deepest node at coordinates
 *
 * extracts mouse action node information by descending through
 *  visible boxes setting more specific values for:
 *
 * box - deepest box at point
 * html_object_box - html object
 * html_object_pos_x - html object
 * html_object_pos_y - html object
 * object - non html object
 * iframe - iframe
 * url - href or imagemap
 * target - href or imagemap or gadget
 * url_box - href or imagemap
 * imagemap - imagemap
 * gadget - gadget
 * gadget_box - gadget
 * gadget_box_x - gadget
 * gadget_box_y - gadget
 * title - title
 * pointer
 *
 * drag_candidate - first box with scroll
 * padding_left - box with scroll
 * padding_right
 * padding_top
 * padding_bottom
 * scrollbar - inside padding box stops decent
 * scroll_mouse_x - inside padding box stops decent
 * scroll_mouse_y - inside padding box stops decent
 *
 * text_box - text box
 * text_box_x - text_box
 */
/**
 * The inline element a node-less inline-level box belongs to.
 *
 * NetSurf flattens inline nesting: an inline element becomes a BOX_INLINE, its
 * content becomes further boxes, and a BOX_INLINE_END closes it -- all of them
 * SIBLINGS in one BOX_INLINE_CONTAINER. Only the BOX_INLINE carries the DOM
 * node; the BOX_TEXT that actually covers the glyphs (and is therefore what the
 * hit test lands on) has node == NULL and only inherits href/title.
 *
 * So the hit walk's "deepest box with a node" stopped at the enclosing BLOCK.
 * Clicking a nav link dispatched the click at the <li>, and a listener bound to
 * the <a> -- the ordinary way a menu is written -- never ran. The link itself
 * still worked, because that path goes through box->href, which is inherited:
 * the log line read `node=LI ... prevented=0 link=1`.
 *
 * Replay the sibling list up to \a b, pushing on BOX_INLINE and popping on
 * BOX_INLINE_END, and return the innermost element still open. Only inlines
 * that have an inline_end are pushed: a replaced inline (an <img>) is a lone
 * BOX_INLINE with nothing to close it, and would otherwise stay open forever
 * and swallow every later box on the line.
 */
static struct box *html_box_inline_owner(struct box *b)
{
#define INLINE_OWNER_MAX 32
	struct box *open[INLINE_OWNER_MAX];
	struct box *c;
	unsigned depth = 0;

	if (b == NULL || b->parent == NULL ||
	    b->parent->type != BOX_INLINE_CONTAINER) {
		return NULL;
	}

	for (c = b->parent->children; c != NULL && c != b; c = c->next) {
		if (c->type == BOX_INLINE && c->inline_end != NULL) {
			if (depth < INLINE_OWNER_MAX) {
				open[depth] = c;
			}
			depth++;
		} else if (c->type == BOX_INLINE_END) {
			if (depth > 0) {
				depth--;
			}
		}
	}

	/* Innermost first; skip any that carry no node of their own. */
	if (depth > INLINE_OWNER_MAX) {
		depth = INLINE_OWNER_MAX;
	}
	while (depth > 0) {
		depth--;
		if (open[depth]->node != NULL) {
			return open[depth];
		}
	}

	return NULL;
#undef INLINE_OWNER_MAX
}

/**
 * Fold one box's contribution into the mouse-action state, ancestors first.
 *
 * The box under the point comes from html_hit_test_box() -- the paint order
 * run backwards -- and everything a mouse action needs (link, gadget, title,
 * scrollbars, pointer shape) is inherited down the ancestor chain: the chain
 * is folded root-to-target so the nearest box's value wins, which is the same
 * "deepest contribution sticks" rule the old descending walk implemented.
 *
 * Two gates from that walk are kept per box: a visibility:hidden or
 * pointer-events:none box contributes nothing itself while its descendants
 * still do, and an ancestor whose scrollbar strip contains the point claims
 * the action outright -- nothing beneath the strip may contribute after it.
 */
static void
mouse_action_fold(html_content *html,
		  struct mouse_action_state *man,
		  struct box *box,
		  int x, int y)
{
	struct box *up = (box->type == BOX_FLOAT_LEFT ||
			  box->type == BOX_FLOAT_RIGHT) ?
				box->float_container : box->parent;
	int box_x, box_y;

	if (up != NULL) {
		mouse_action_fold(html, man, up, x, y);
	}

	/* Layout leaves a `position: fixed` box at the document origin and
	 * paint puts it back on the viewport, so the point has to make the
	 * same trip before it is measured against box_coords() below. Per
	 * frame, not passed down: the ancestors above a fixed box are
	 * ordinary in-flow boxes and keep the raw point.
	 *
	 * airbnb.com's language dialog is `overflow-y:auto` inside a fixed
	 * panel. Without this its scrollbar strip never contained the
	 * pointer, so the wheel and the strip both fell through to the
	 * document and scrolled the page behind the open dialog. */
	if ((box->flags & FIXED_HIT) != 0) {
		int fox, foy;

		html_fixed_offset(html, &fox, &foy);
		x -= fox;
		y -= foy;
	}

	if (man->scroll.bar != NULL) {
		/* an ancestor's scrollbar strip took the point */
		return;
	}

	if (box->style != NULL &&
	    (css_computed_visibility(box->style) == CSS_VISIBILITY_HIDDEN ||
	     css_computed_pointer_events(box->style) ==
			CSS_POINTER_EVENTS_NONE)) {
		return;
	}

	box_coords(box, &box_x, &box_y);
	/* ...and the same for a stuck sticky box and everything in it: paint
	 * moved them, box_coords() did not. Without it the scrollbar strip of
	 * a list in a stuck sidebar was looked for where the sidebar would
	 * sit unstuck, and its arrows and thumb ignored every click
	 * (tests/sbclip.html). */
	box_y += box_sticky_offset(box);
	box_x -= scrollbar_get_offset(box->scroll_x);
	box_y -= scrollbar_get_offset(box->scroll_y);

	man->fold_depth++;

	if (box->node != NULL) {
		man->node = box->node;
		man->pe_probe_style = box->style;
	} else {
		struct box *owner = html_box_inline_owner(box);

		if (owner != NULL) {
			man->node = owner->node;
			man->pe_probe_style = owner->style;
		}
	}

	if (box->object) {
		if (content_get_type(box->object) == CONTENT_HTML) {
			man->html_object.box = box;
			man->html_object.pos_x = box_x;
			man->html_object.pos_y = box_y;
		} else {
			man->object = box->object;
			man->object_box = box;
			man->object_x = box_x;
			man->object_y = box_y;
		}
	}

	if (box->iframe) {
		man->iframe = box->iframe;
	}

	if (box->href) {
		/* href is INHERITED down the box tree, so every descendant of
		 * an <a> carries the same nsurl. Only the box the url first
		 * appears at is the anchor itself -- record its depth there
		 * and nowhere else, so "is this link nested inside the form
		 * control, or does the control just sit inside the link?" has
		 * an answer at click time. */
		if (man->link.url != box->href) {
			man->link.depth = man->fold_depth;
		}
		man->link.url = box->href;
		man->link.target = box->target;
		man->link.box = box;
		man->link.is_imagemap = false;
	}

	if (box->usemap) {
		man->link.url = imagemap_get(html,
					     box->usemap,
					     box_x,
					     box_y,
					     x, y,
					     &man->link.target);
		man->link.box = box;
		man->link.depth = man->fold_depth;
		man->link.is_imagemap = true;
	}

	if (box->gadget) {
		man->gadget.control = box->gadget;
		man->gadget.box = box;
		man->gadget.depth = man->fold_depth;
		man->gadget.box_x = box_x;
		man->gadget.box_y = box_y;
		if (box->gadget->form) {
			man->gadget.target = box->gadget->form->target;
		}
	}

	if (box->title) {
		man->title = box->title;
	}

	man->result.pointer = get_pointer_shape(box, false);

	if (((box->scroll_x != NULL) ||
	     (box->scroll_y != NULL)) &&
	    box_scrollbars_hidden(box) == false) {
		int padding_left;
		int padding_right;
		int padding_top;
		int padding_bottom;

		if (man->drag_candidate == NULL) {
			man->drag_candidate = box;
		}

		padding_left = box_x +
				scrollbar_get_offset(box->scroll_x);
		padding_right = padding_left + box->padding[LEFT] +
				box->width + box->padding[RIGHT];
		padding_top = box_y +
				scrollbar_get_offset(box->scroll_y);
		padding_bottom = padding_top + box->padding[TOP] +
				box->height + box->padding[BOTTOM];

		if ((x > padding_left) &&
		    (x < padding_right) &&
		    (y > padding_top) &&
		    (y < padding_bottom)) {
			/* mouse inside padding box */

			if ((box->scroll_y != NULL) &&
			    (x > (padding_right - SCROLLBAR_WIDTH))) {
				/* mouse above vertical box scroll */

				man->scroll.bar = box->scroll_y;
				man->scroll.mouse_x = x - (padding_right -
						SCROLLBAR_WIDTH);
				man->scroll.mouse_y = y - padding_top;
				return;

			} else if ((box->scroll_x != NULL) &&
				   (y > (padding_bottom -
						SCROLLBAR_WIDTH))) {
				/* mouse above horizontal box scroll */

				man->scroll.bar = box->scroll_x;
				man->scroll.mouse_x = x - padding_left;
				man->scroll.mouse_y = y - (padding_bottom -
						SCROLLBAR_WIDTH);
				return;
			}
		}
	}

	if (box->text && !box->object) {
		man->text.box = box;
		man->text.box_x = box_x;
	}
}

static nserror
get_mouse_action_node(html_content *html,
		      int x, int y,
		      struct mouse_action_state *man)
{
	struct box *target;

	/* initialise the mouse action state data */
	memset(man, 0, sizeof(struct mouse_action_state));
	man->node = html->layout->node; /* Default dom node to the <HTML> */
	man->result.pointer = BROWSER_POINTER_DEFAULT;

	/* The topmost box under the point comes straight from the paint
	 * order: html_hit_test_box() runs html_redraw_box_children()'s passes
	 * in reverse, so hit and paint agree by construction -- CSS 2.1
	 * appendix E to exactly the extent the painter honours it. The old
	 * "slice" restatement of the same rules lived here and kept drifting
	 * from the painter one overlay at a time.
	 *
	 * The winning box's ancestor chain then contributes the link, gadget,
	 * title, scrollbar and pointer state, nearest box winning. */
	target = html_hit_test_box(html, x, y);

	if (target != NULL) {
		mouse_action_fold(html, man, target, x, y);
	}

	assert(man->node != NULL);

	return NSERROR_OK;
}


/**
 * process mouse activity on a form gadget
 */
static nserror
gadget_mouse_action(html_content *html,
		    browser_mouse_state mouse,
		    int x, int y,
		    struct mouse_action_state *mas)
{
	struct content *c = (struct content *)html;
	textarea_mouse_status ta_status;
	union content_msg_data msg_data;
	nserror res;
	bool click;
	click = mouse & (BROWSER_MOUSE_PRESS_1 | BROWSER_MOUSE_PRESS_2 |
			 BROWSER_MOUSE_CLICK_1 | BROWSER_MOUSE_CLICK_2 |
			 BROWSER_MOUSE_DRAG_1 | BROWSER_MOUSE_DRAG_2);

	/* A disabled control takes no input at all: it does not toggle, does
	 * not submit, does not open its menu and does not take the caret. The
	 * gadget used to be handed every click regardless, so a greyed-out
	 * checkbox ticked and a greyed-out submit button posted the form.
	 *
	 * The pointer stays the default arrow rather than becoming a hand or
	 * a caret, which is the only affordance saying so before the click. */
	if (form_control_disabled(mas->gadget.control)) {
		mas->result.pointer = BROWSER_POINTER_DEFAULT;
		return NSERROR_OK;
	}

	/* What the control's own `cursor` asks for. The box walk already set
	 * this from the innermost box under the pointer, so this only matters
	 * where the two differ, but the gadget cases below are written as if
	 * each owns the pointer (a select forces the menu shape, a textarea's
	 * scrollbar forces the arrow) and BUTTON/RESET/FILE set nothing at
	 * all -- which reads as "keep the arrow" and is not what they mean. */
	mas->result.pointer = get_pointer_shape(mas->gadget.box, false);

	switch (mas->gadget.control->type) {
	case GADGET_SELECT:
		mas->result.status = messages_get("FormSelect");
		mas->result.pointer = BROWSER_POINTER_MENU;

		/* A list box has no menu to open -- the options are already on
		 * screen, so the click picks the one it landed in. The box's
		 * own scrollbar was handled before we got here (the scroll
		 * strip claims the action in mouse_action_fold()), so anything
		 * arriving is over the options. */
		if (form_control_is_listbox(mas->gadget.control)) {
			mas->result.pointer = BROWSER_POINTER_DEFAULT;
			if (mouse & BROWSER_MOUSE_CLICK_1) {
				res = form_select_listbox_click(
						mas->gadget.control,
						y - mas->gadget.box_y);
				if (res != NSERROR_OK) {
					NSLOG(netsurf, ERROR, "%s",
					      messages_get_errorcode(res));
				}
			}
			break;
		}

		if (mouse & BROWSER_MOUSE_CLICK_1 &&
		    nsoption_bool(core_select_menu)) {
			html->visible_select_menu = mas->gadget.control;
			res = form_open_select_menu(c,
						    mas->gadget.control,
						    form_select_menu_callback,
						    c);
			if (res != NSERROR_OK) {
				NSLOG(netsurf, ERROR, "%s",
				      messages_get_errorcode(res));
				html->visible_select_menu = NULL;
			}
			mas->result.pointer = BROWSER_POINTER_DEFAULT;
		} else if (mouse & BROWSER_MOUSE_CLICK_1) {
			msg_data.select_menu.gadget = mas->gadget.control;
			content_broadcast(c,
					  CONTENT_MSG_SELECTMENU,
					  &msg_data);
		}
		break;

	case GADGET_RANGE:
		/* Press, drag or click: the thumb jumps to the pointer. The
		 * track as html_redraw_range() lays it out -- the thumb's
		 * centre runs one radius in from either end of the content
		 * box. Each move fires input and change both; Chrome holds
		 * change for the release, which no page here can tell apart
		 * (websdr.org's volume listens to both alike). */
		if (mouse & (BROWSER_MOUSE_PRESS_1 | BROWSER_MOUSE_CLICK_1 |
			     BROWSER_MOUSE_DRAG_1 | BROWSER_MOUSE_HOLDING_1)) {
			struct box *rb = mas->gadget.box;
			/* box_x is the padding edge, as box->x is. */
			int cx = x - mas->gadget.box_x - rb->padding[LEFT];
			float r = form_range_thumb_radius(rb->height,
					box_appearance_is_none(rb) == false);
			float span = rb->width - 2.0f * r;
			double frac = (span > 0.0f) ? (cx - r) / span : 0.0;

			if (form_range_set_fraction(mas->gadget.control,
					frac)) {
				html__redraw_a_box(html, rb);
				form_gadget_fire_input(mas->gadget.control);
				form_gadget_fire_change(mas->gadget.control);
			}
		}
		break;

	case GADGET_CHECKBOX:
		mas->result.status = messages_get("FormCheckbox");
		if (mouse & BROWSER_MOUSE_CLICK_1) {
			mas->gadget.control->selected = !mas->gadget.control->selected;
			dom_html_input_element_set_checked(
				(dom_html_input_element *)(mas->gadget.control->node),
				mas->gadget.control->selected);
			/* Clicking always leaves the third state, whichever
			 * way the checkbox went. */
			if (mas->gadget.control->indeterminate) {
				form_node_set_indeterminate(
					mas->gadget.control->node, false);
			}
			html__redraw_a_box(html, mas->gadget.box);
			form_gadget_fire_input(mas->gadget.control);
			form_gadget_fire_change(mas->gadget.control);
			/* Repainting the box is not enough: :checked follows
			 * live checkedness, which no attribute mutation
			 * reports, so anything the sheets style off this
			 * checkbox -- typically a `:checked ~ .panel` -- was
			 * left selecting against the old state.
			 *
			 * ...when a sheet reads that state at all. The
			 * gadget's own appearance is painted by the widget
			 * code, not selected for. */
			if (html_style_features_checked(html)) {
				html_kos_state_change_noted(html,
						mas->gadget.control->node,
						true);
			}
		}
		break;

	case GADGET_RADIO:
		mas->result.status = messages_get("FormRadio");
		if (mouse & BROWSER_MOUSE_CLICK_1) {
			form_radio_set(mas->gadget.control);
			/* As for the checkbox above, but the group members
			 * this turned off are not reachable from the one
			 * that came on, so the scope has to be everything.
			 *
			 * Which is why the gate earns the most here: a page
			 * with radio buttons and no `:checked` rule -- the
			 * render-type switch on gameLive -- threw away every
			 * cached style in the document and re-selected all
			 * 10141 elements to show a dot in a circle. */
			if (html_style_features_checked(html)) {
				html_style_cache_flush(html);
				html_kos_schedule_reconvert_urgent(html);
			}
		}
		break;

	case GADGET_IMAGE:
		/* This falls through to SUBMIT */
		if (mouse & BROWSER_MOUSE_CLICK_1) {
			struct image_input_coords *coords, *oldcoords;
			/** \todo Find a way to not ignore errors */
			coords = calloc(1, sizeof(*coords));
			if (coords == NULL) {
				return NSERROR_OK;
			}
			coords->x = x - mas->gadget.box_x;
			coords->y = y - mas->gadget.box_y;
			if (dom_node_set_user_data(
				mas->gadget.control->node,
				corestring_dom___ns_key_image_coords_node_data,
				coords,
				html__image_coords_dom_user_data_handler,
				&oldcoords) != DOM_NO_ERR) {
				return NSERROR_OK;
			}
			free(oldcoords);
		}
		/* Fall through */

	case GADGET_SUBMIT:
		if (mas->gadget.control->form) {
			static char status_buffer[200];

			snprintf(status_buffer,
				 sizeof status_buffer,
				 messages_get("FormSubmit"),
				 mas->gadget.control->form->action);
			mas->result.status = status_buffer;
			mas->result.pointer = get_pointer_shape(mas->gadget.box,
								false);
			if (mouse & (BROWSER_MOUSE_CLICK_1 |
				     BROWSER_MOUSE_CLICK_2)) {
				mas->result.action = ACTION_SUBMIT;
			}
		} else {
			/* A submit button with no owning form is just a
			 * button as far as the user is concerned: it is
			 * almost certainly driven from script, so warning
			 * that the form can not be submitted is noise.
			 */
			mas->result.pointer = get_pointer_shape(mas->gadget.box,
								false);
		}
		break;

	case GADGET_TEXTBOX:
	case GADGET_PASSWORD:
	case GADGET_TEXTAREA:
		if (mas->gadget.control->type == GADGET_TEXTAREA) {
			mas->result.status = messages_get("FormTextarea");
		} else {
			mas->result.status = messages_get("FormTextbox");
		}

		if (click &&
		    (html->selection_type != HTML_SELECTION_TEXTAREA ||
		     html->selection_owner.textarea != mas->gadget.box)) {
			union html_selection_owner sel_owner;
			sel_owner.none = true;
			html_set_selection(html,
					   HTML_SELECTION_NONE,
					   sel_owner,
					   true);
		}

		ta_status = textarea_mouse_action(mas->gadget.control->data.text.ta,
						  mouse,
						  x - mas->gadget.box_x,
						  y - mas->gadget.box_y);

		if (ta_status & TEXTAREA_MOUSE_EDITOR) {
			mas->result.pointer = get_pointer_shape(mas->gadget.box, false);
		} else {
			mas->result.pointer = BROWSER_POINTER_DEFAULT;
			mas->result.status = scrollbar_mouse_status_to_message(ta_status >> 3);
		}
		break;

	case GADGET_HIDDEN:
		/* not possible: no box generated */
		break;

	case GADGET_RESET:
		mas->result.status = messages_get("FormReset");
		if ((mouse & BROWSER_MOUSE_CLICK_1) &&
		    mas->gadget.control->form != NULL) {
			form_reset(mas->gadget.control->form);
		}
		break;

	case GADGET_FILE:
		mas->result.status = messages_get("FormFile");
		if (mouse & BROWSER_MOUSE_CLICK_1) {
			msg_data.gadget_click.gadget = mas->gadget.control;
			content_broadcast(c,
					  CONTENT_MSG_GADGETCLICK,
					  &msg_data);
		}
		break;

	case GADGET_BUTTON:
		/* Plain <button> is script-driven; no status message. */
		break;
	}

	return NSERROR_OK;
}


/**
 * process mouse activity on an iframe
 */
static nserror
iframe_mouse_action(struct browser_window *bw,
		    browser_mouse_state mouse,
		    int x, int y,
		    struct mouse_action_state *mas)
{
	int pos_x, pos_y;
	float scale;

	scale = browser_window_get_scale(bw);

	browser_window_get_position(mas->iframe, false, &pos_x, &pos_y);

	if (mouse & BROWSER_MOUSE_CLICK_1 ||
	    mouse & BROWSER_MOUSE_CLICK_2) {
		browser_window_mouse_click(mas->iframe,
					   mouse,
					   (x * scale) - pos_x,
					   (y * scale) - pos_y);
	} else {
		browser_window_mouse_track(mas->iframe,
					   mouse,
					   (x * scale) - pos_x,
					   (y * scale) - pos_y);
	}
	mas->result.action = ACTION_NOSEND;

	return NSERROR_OK;
}


/**
 * process mouse activity on an html object
 */
static nserror
html_object_mouse_action(html_content *html,
			 struct browser_window *bw,
			 browser_mouse_state mouse,
			 int x, int y,
			 struct mouse_action_state *mas)
{
	bool click;
	click = mouse & (BROWSER_MOUSE_PRESS_1 | BROWSER_MOUSE_PRESS_2 |
			 BROWSER_MOUSE_CLICK_1 | BROWSER_MOUSE_CLICK_2 |
			 BROWSER_MOUSE_DRAG_1 | BROWSER_MOUSE_DRAG_2);

	if (click &&
	    (html->selection_type != HTML_SELECTION_CONTENT ||
	     html->selection_owner.content != mas->html_object.box)) {
		union html_selection_owner sel_owner;
		sel_owner.none = true;
		html_set_selection(html, HTML_SELECTION_NONE, sel_owner, true);
	}

	if (mouse & BROWSER_MOUSE_CLICK_1 ||
	    mouse & BROWSER_MOUSE_CLICK_2) {
		content_mouse_action(mas->html_object.box->object,
				     bw,
				     mouse,
				     x - mas->html_object.pos_x,
				     y - mas->html_object.pos_y);
	} else {
		content_mouse_track(mas->html_object.box->object,
				    bw,
				    mouse,
				    x - mas->html_object.pos_x,
				    y - mas->html_object.pos_y);
	}

	mas->result.action = ACTION_NOSEND;
	return NSERROR_OK;
}


/**
 * determine if a url has a javascript scheme
 *
 * \param urm The url to check.
 * \return true if the url is a javascript scheme else false
 */
static bool is_javascript_navigate_url(nsurl *url)
{
	bool is_js = false;
	lwc_string *scheme;

	scheme = nsurl_get_component(url, NSURL_SCHEME);
	if (scheme != NULL) {
		if (scheme == corestring_lwc_javascript) {
			is_js = true;
		}
		lwc_string_unref(scheme);
	}
	return is_js;
}


/**
 * Is the raw href of a link box fragment-only?
 *
 * "", "#" and "#foo" all name the current document, so activating them is a
 * same-document navigation that must never refetch. The joined nnsurl cannot
 * be used to detect the first two: nsurl drops an empty fragment, so
 * <a href="#"> yields exactly the document URL with no fragment component,
 * which is otherwise indistinguishable from a link back to the same page.
 * That is how sites whose menus hang off <a href="#" onclick="..."> ended up
 * reloading the whole document on every click.
 */
static bool link_href_is_fragment(struct box *link_box)
{
	dom_node *node;
	bool ret = false;

	/* Not every box has a node: a pseudo-element carries none, and the
	 * chevron in freebsd.org's menu is exactly that -- `<i class="fa
	 * fa-angle-down">` with the glyph in `::before`. Clicking the word
	 * "About" hit the text box and took the same-document path; clicking
	 * the chevron beside it hit the pseudo-element's box, was declared not
	 * a fragment, and refetched the document -- which is why the menu
	 * opened and then vanished. Climb the box tree to the nearest box that
	 * does have one; boxes only ever gain their href by propagation from
	 * an ancestor, so that box's node is under the same anchor. */
	while (link_box != NULL && link_box->node == NULL) {
		link_box = link_box->parent;
	}

	if (link_box == NULL || link_box->node == NULL) {
		return false;
	}

	/* box->href is propagated from the anchor down to every descendant
	 * box (box_construct.c), so the hit box is usually an inline or
	 * replaced child -- clicking the flag <img> inside the anchor lands
	 * on the img box, which carries no href attribute of its own. Walk
	 * up until an element that actually has one is found. */
	node = link_box->node;
	dom_node_ref(node);

	while (node != NULL) {
		dom_node_type type = DOM_ELEMENT_NODE;
		dom_node *parent = NULL;
		dom_string *href = NULL;
		dom_exception exc;

		exc = dom_node_get_node_type(node, &type);
		if (exc == DOM_NO_ERR && type == DOM_ELEMENT_NODE) {
			exc = dom_element_get_attribute((dom_element *)node,
							corestring_dom_href,
							&href);
			if (exc == DOM_NO_ERR && href != NULL) {
				if (dom_string_length(href) == 0 ||
				    dom_string_data(href)[0] == '#') {
					ret = true;
				}
				dom_string_unref(href);
				dom_node_unref(node);
				return ret;
			}
		}

		exc = dom_node_get_parent_node(node, &parent);
		dom_node_unref(node);
		if (exc != DOM_NO_ERR) {
			return false;
		}
		node = parent;
	}

	return false;
}


/**
 * process mouse activity on a link
 */
static nserror
link_mouse_action(html_content *html,
		  struct browser_window *bw,
		  browser_mouse_state mouse,
		  int x, int y,
		  struct mouse_action_state *mas)
{
	nserror res;
	char *url_s = NULL;
	size_t url_l = 0;
	static char status_buffer[200];
	union content_msg_data msg_data;

	if (nsoption_bool(display_decoded_idn) == true) {
		res = nsurl_get_utf8(mas->link.url, &url_s, &url_l);
		if (res != NSERROR_OK) {
			/* Unable to obtain a decoded IDN. This is not
			 *  a fatal error.  Ensure the string pointer
			 *  is NULL so we use the encoded version.
			 */
			url_s = NULL;
		}
	}

	if (mas->title) {
		snprintf(status_buffer,
			 sizeof status_buffer,
			 "%s: %s",
			 url_s ? url_s : nsurl_access(mas->link.url),
			 mas->title);
	} else {
		snprintf(status_buffer,
			 sizeof status_buffer,
			 "%s",
			 url_s ? url_s : nsurl_access(mas->link.url));
	}

	if (url_s != NULL) {
		free(url_s);
	}

	mas->result.status = status_buffer;

	mas->result.pointer = get_pointer_shape(mas->link.box,
						mas->link.is_imagemap);

	if (mouse & BROWSER_MOUSE_CLICK_1 &&
	    mouse & BROWSER_MOUSE_MOD_1) {
		/* force download of link */
		browser_window_navigate(bw,
					mas->link.url,
					content_get_url((struct content *)html),
					BW_NAVIGATE_DOWNLOAD,
					NULL,
					NULL,
					NULL);

	} else if (mouse & BROWSER_MOUSE_CLICK_2 &&
		   mouse & BROWSER_MOUSE_MOD_1) {
		msg_data.savelink.url = mas->link.url;
		msg_data.savelink.title = mas->title;
		content_broadcast((struct content *)html,
				  CONTENT_MSG_SAVELINK,
				  &msg_data);

	} else if (mouse & (BROWSER_MOUSE_CLICK_1 | BROWSER_MOUSE_CLICK_2)) {
		if (is_javascript_navigate_url(mas->link.url)) {
			mas->result.action = ACTION_JS;
		} else {
			mas->result.action = ACTION_GO;
		}
	}

	return NSERROR_OK;
}



/**
 * The contenteditable element this node is being edited inside, or NULL.
 *
 * The attribute is inherited, and `contenteditable="false"` on a child of an
 * editable region turns it back off, so the nearest ancestor carrying the
 * attribute decides and walking up is the definition rather than an
 * optimisation. Same reading as the CSS side's :read-write and the
 * querySelector matcher's, deliberately: a script and a stylesheet must not
 * disagree about what is editable.
 *
 * \param node The node the click landed in.
 * \return the editable host, borrowed not owned, or NULL if none.
 */
static dom_node *html_editable_host(dom_node *node)
{
	dom_node *cur = node;
	dom_node *host = NULL;

	if (cur == NULL) {
		return NULL;
	}

	dom_node_ref(cur);
	while (cur != NULL) {
		dom_node_type type;
		dom_node *parent = NULL;
		dom_string *val = NULL;

		if (dom_node_get_node_type(cur, &type) != DOM_NO_ERR) {
			break;
		}

		if (type == DOM_ELEMENT_NODE &&
		    dom_element_get_attribute((dom_element *)cur,
				corestring_dom_contenteditable, &val) ==
				DOM_NO_ERR && val != NULL) {
			const char *s = (const char *)dom_string_data(val);
			size_t n = dom_string_byte_length(val);
			bool on = (n == 0) ||
				  (n == 4 && strncasecmp(s, "true", 4) == 0);
			bool off = (n == 5 && strncasecmp(s, "false", 5) == 0);

			dom_string_unref(val);
			if (on || off) {
				/* Borrowed: the tree holds it for as long as
				 * the caller is inside this mouse action. */
				host = on ? cur : NULL;
				break;
			}
			/* "inherit", or anything else: keep looking up. */
		}

		dom_node_get_parent_node(cur, &parent);
		dom_node_unref(cur);
		cur = parent;
	}
	if (cur != NULL) {
		dom_node_unref(cur);
	}

	return host;
}


/**
 * The best text box in an editable region for a click that missed every one.
 *
 * A click only produces `mouse_action_state::text.box` when it lands on the
 * glyphs themselves. Most of an editable region is not glyphs: the space to
 * the right of every line, the gap between two block children, the whole of
 * an empty paragraph. In a real browser all of those still place a caret --
 * at the end of the nearest line -- and doing anything else here is worse
 * than useless, because the press has already retired the previous caret
 * (see default_mouse_action), so a miss does not leave the old point alone,
 * it destroys it. playground.lexical.dev showed this as "typing only ever
 * appends": every click past the end of a heading cleared the caret, and
 * with no selection to read Lexical fell back to the end of its document.
 *
 * Scored so that a box on the same line as the click always beats a nearer
 * one on another line: vertical distance dominates, horizontal breaks ties.
 *
 * \param box    Subtree to search; the editable host's box on entry.
 * \param x      Click point, document coordinates.
 * \param y      Click point, document coordinates.
 * \param best   Updated with the winning box, set to NULL by the caller.
 * \param best_x Absolute x of \a best.
 * \param best_y Absolute y of \a best.
 * \param best_d Score of \a best; must start at INT_MAX.
 */
static void
html_nearest_text_box(struct box *box,
		int x, int y,
		struct box **best,
		int *best_x, int *best_y,
		int *best_d)
{
	struct box *child;

	if (box == NULL) {
		return;
	}

	if (box->type == BOX_TEXT && box->text != NULL) {
		int bx = 0, by = 0;
		int vd, hd, score;

		if (box_coords_safe(box, &bx, &by)) {
			if (y < by) {
				vd = by - y;
			} else if (y > by + box->height) {
				vd = y - (by + box->height);
			} else {
				vd = 0;
			}

			if (x < bx) {
				hd = bx - x;
			} else if (x > bx + box->width) {
				hd = x - (bx + box->width);
			} else {
				hd = 0;
			}

			/* Vertical distance in whole "lines" first: two boxes
			 * on the same line score equal on it and the click's
			 * column decides between them. */
			score = (vd > 0) ? (vd * 4096 + 4096) : 0;
			score += (hd > INT_MAX / 2) ? (INT_MAX / 2) : hd;

			if (score < *best_d) {
				*best_d = score;
				*best = box;
				*best_x = bx;
				*best_y = by;
			}
		}
	}

	for (child = box->children; child != NULL; child = child->next) {
		html_nearest_text_box(child, x, y, best, best_x, best_y,
				      best_d);
	}
	for (child = box->float_children; child != NULL;
	     child = child->next_float) {
		html_nearest_text_box(child, x, y, best, best_x, best_y,
				      best_d);
	}
}


/**
 * Tell the front end where the editable region's caret is.
 *
 * The core only ever did this for a text gadget, whose textarea owns a caret
 * of its own; a `<div contenteditable>` has no gadget, takes HTML_FOCUS_SELF,
 * and html_set_focus() returns from that case before any CONTENT_MSG_CARET is
 * sent -- which is why an editable region never showed a caret at all, only a
 * blinking one inside `<input>`. The message is the same one, built from the
 * point the click landed on, in document coordinates as the textarea path
 * sends it.
 */
static void html_broadcast_edit_caret(html_content *html)
{
	union content_msg_data msg_data;

	if (html->caret_node == NULL) {
		return;
	}

	msg_data.caret.type = CONTENT_CARET_SET_POS;
	msg_data.caret.pos.x = html->caret_x;
	msg_data.caret.pos.y = html->caret_y;
	msg_data.caret.pos.height = html->caret_h;
	msg_data.caret.pos.clip = NULL;

	content_broadcast((struct content *)html, CONTENT_MSG_CARET,
			  &msg_data);
}


/**
 * Take (or drop) the reference the caret holds on its node.
 *
 * The caret outlives the box it was placed from -- that is the whole point
 * of storing a DOM position -- so it has to keep the node alive itself.
 */
static void
html_caret_hold(html_content *html, dom_node *node, size_t offset)
{
	dom_node *stale = html->caret_node;

	html->caret_node = (node != NULL) ? dom_node_ref(node) : NULL;
	html->caret_offset = offset;
	if (stale != NULL) {
		dom_node_unref(stale);
	}
}


/**
 * Place the editable caret at a byte offset within a text box.
 *
 * Records both halves of it: the index the script side reads back through
 * html_get_caret(), and the pixel position the front end paints.
 */
static bool
html_set_edit_caret(html_content *html, struct box *text,
		int box_x, int box_y, int x)
{
	plot_font_style_t fstyle;
	size_t idx = 0;
	int pixel_offset = 0;
	dom_node *node = NULL;
	size_t offset = 0;

	font_plot_style_from_css(&html->unit_len_ctx, text->style, &fstyle);

	guit->layout->position(&fstyle, text->text, text->length,
			       x - box_x, &idx, &pixel_offset);

	if (html_textselection_dom_position(&html->base, text, idx,
					    &node, &offset) != NSERROR_OK) {
		return false;
	}

	html_caret_hold(html, node, offset);
	html->caret_x = box_x + pixel_offset;
	html->caret_y = box_y;
	html->caret_h = (text->height > 0) ? text->height : 16;

	return true;
}


/* Documented in interaction.h */
bool
html_select_dom_range(struct content *c,
		struct dom_node *anchor_node, size_t anchor_offset,
		struct dom_node *focus_node, size_t focus_offset)
{
	html_content *html = (html_content *)c;
	union html_selection_owner sel_owner;
	unsigned a = 0, f = 0;

	if (html == NULL || html->sel == NULL) {
		return false;
	}

	if (anchor_node == NULL || focus_node == NULL) {
		/* Collapsed, or gone: no highlight. The caret, if there is
		 * one, is drawn separately. */
		if (selection_active(html->sel)) {
			selection_clear(html->sel, true);
			sel_owner.none = true;
			html_set_selection(html, HTML_SELECTION_NONE,
					   sel_owner, true);
		}
		return true;
	}

	if (html_textselection_byte_offset(c, anchor_node, anchor_offset,
					   &a) != NSERROR_OK ||
	    html_textselection_byte_offset(c, focus_node, focus_offset,
					   &f) != NSERROR_OK) {
		return false;
	}

	if (a == f) {
		if (selection_active(html->sel)) {
			selection_clear(html->sel, true);
			sel_owner.none = true;
			html_set_selection(html, HTML_SELECTION_NONE,
					   sel_owner, true);
		}
		return true;
	}

	/* The core stores start <= end; which end the user dragged from is
	 * not modelled, and nothing on screen shows it. */
	selection_set_position(html->sel, (a < f) ? a : f, (a < f) ? f : a);

	sel_owner.none = false;
	html_set_selection(html, HTML_SELECTION_SELF, sel_owner, true);

	return true;
}


/* Documented in interaction.h */
void html_refresh_edit_caret(void *pw)
{
	struct content *c = pw;
	html_content *html = (html_content *)c;
	struct rect rect;

	if (html == NULL) {
		return;
	}

	/* A focused textarea re-places its caret during the layout itself,
	 * before the reformat message hides it -- so it stayed hidden until
	 * the next keystroke or click (translate.google.com's source box
	 * never showed a caret). Announce it again now. */
	if (html->caret_node == NULL) {
		struct box *tabox = html_focused_textarea_box(html);

		if (tabox != NULL && tabox->gadget != NULL &&
		    tabox->gadget->data.text.ta != NULL) {
			textarea_refresh_caret(tabox->gadget->data.text.ta);
		}
		return;
	}

	/* Scheduled rather than called from the end of html_reformat(): the
	 * hide happens in the CONTENT_MSG_REFORMAT handler, which runs after
	 * the reformat returns, so a caret placed inside it is taken straight
	 * back off again. That is exactly what happened -- the log showed the
	 * caret's own redraw running with no caret left to draw.
	 *
	 * A reformat HIDES the caret rather than removing it
	 * (browser_window_reformat -> browser_window_remove_caret(bw, true)),
	 * and the only thing that ever brought one back was a textarea
	 * re-placing its own. An editable region has no textarea, so the
	 * caret went out on the first re-render and stayed out -- which on a
	 * React editor is the very first keystroke, and looked exactly like
	 * "the caret is never drawn".
	 *
	 * Re-placing it from the DOM position rather than from the old
	 * rectangle is also what makes it follow the text: the layout that
	 * just finished is where the character it sits after has moved to.
	 */
	if (html_textselection_caret_rect(c, html->caret_node,
					  html->caret_offset, &rect,
					  NULL) != NSERROR_OK) {
		return;
	}

	html->caret_x = rect.x0;
	html->caret_y = rect.y0;
	html->caret_h = rect.y1 - rect.y0;

	html_broadcast_edit_caret(html);
}


/* Documented in interaction.h */
bool
html_pos_at_point(struct content *c,
		struct dom_node *host,
		int x, int y,
		struct dom_node **node_out,
		size_t *offset_out)
{
	html_content *html = (html_content *)c;
	struct box *host_box;
	struct box *best = NULL;
	int best_x = 0, best_y = 0, best_d = INT_MAX;
	plot_font_style_t fstyle;
	size_t idx = 0;
	int pixel_offset = 0;

	if (html == NULL || host == NULL) {
		return false;
	}

	host_box = box_for_node(host);
	if (host_box == NULL) {
		return false;
	}

	html_nearest_text_box(host_box, x, y, &best, &best_x, &best_y,
			      &best_d);
	if (best == NULL) {
		return false;
	}

	font_plot_style_from_css(&html->unit_len_ctx, best->style, &fstyle);
	guit->layout->position(&fstyle, best->text, best->length,
			       x - best_x, &idx, &pixel_offset);

	return html_textselection_dom_position(c, best, idx,
					       node_out, offset_out) ==
			NSERROR_OK;
}


/* Documented in interaction.h */
bool
html_caret_rect(struct content *c,
		struct dom_node *node,
		size_t offset,
		struct rect *rect)
{
	return html_textselection_caret_rect(c, node, offset, rect, NULL) ==
			NSERROR_OK;
}


/* Documented in interaction.h */
bool html_set_caret_at(struct content *c, struct dom_node *node, size_t offset)
{
	html_content *html = (html_content *)c;
	union content_msg_data msg_data;
	struct rect rect;

	if (html == NULL) {
		return false;
	}

	if (node == NULL) {
		if (html->caret_node == NULL) {
			return false;
		}
		html_caret_hold(html, NULL, 0);
		msg_data.caret.type = CONTENT_CARET_REMOVE;
		content_broadcast(c, CONTENT_MSG_CARET, &msg_data);
		return true;
	}

	if (html_textselection_caret_rect(c, node, offset, &rect, NULL) !=
			NSERROR_OK) {
		/* No box for it yet -- the editor reconciled ahead of layout.
		 * The position is still the truth, so keep it; the next
		 * selectionchange after the re-box paints it. */
		html_caret_hold(html, node, offset);
		return false;
	}

	html_caret_hold(html, node, offset);
	html->caret_x = rect.x0;
	html->caret_y = rect.y0;
	html->caret_h = rect.y1 - rect.y0;

	html_broadcast_edit_caret(html);

	return true;
}


/* Documented in interaction.h */
bool html_get_caret(struct content *c, struct dom_node **node, size_t *offset)
{
	html_content *html = (html_content *)c;

	if (html == NULL || html->caret_node == NULL) {
		return false;
	}
	if (node != NULL) {
		*node = html->caret_node;
	}
	if (offset != NULL) {
		*offset = html->caret_offset;
	}
	return true;
}


/**
 * process mouse activity if it is not anything else
 */
static nserror
default_mouse_action(html_content *html,
		  struct browser_window *bw,
		  browser_mouse_state mouse,
		  int x, int y,
		  struct mouse_action_state *mas)
{
	struct content *c = (struct content *)html;
	bool done = false;

	/* frame resizing */
	if (browser_window_frame_resize_start(bw, mouse, x, y, &mas->result.pointer)) {
		if (mouse & (BROWSER_MOUSE_DRAG_1 | BROWSER_MOUSE_DRAG_2)) {
			mas->result.status = messages_get("FrameDrag");
		}
		done = true;
	}

	/* A script that called preventDefault() on mousedown owns the pointer
	 * until the button comes back up: neither the text selection nor the
	 * page drag this would otherwise start may run, or the script's own
	 * drag fights the browser's. */
	if (!done && html->mouse_default_prevented) {
		done = true;
	}

	/* if clicking in the main page, remove the selection from any
	 * text areas */
	if (!done) {
		union html_selection_owner sel_owner;
		bool click;
		/* Is this the press that moves an editable region's caret?
		 * Decided from the node the hit walk settled on rather than
		 * from the text box, because a click in the empty part of an
		 * editable box -- below its last line, which is most of an
		 * empty one -- finds no text box at all. */
		bool edit_press;
		/* The editable region the press landed in, borrowed. Kept
		 * because a press that misses every glyph still has to place
		 * a caret, and the search for the nearest line is bounded by
		 * this element's box. */
		dom_node *edit_host = NULL;
		bool edit_caret_moved = false;
		bool edit_caret_cleared = false;

		click = mouse & (BROWSER_MOUSE_PRESS_1 | BROWSER_MOUSE_PRESS_2 |
				 BROWSER_MOUSE_CLICK_1 | BROWSER_MOUSE_CLICK_2 |
				 BROWSER_MOUSE_DRAG_1 | BROWSER_MOUSE_DRAG_2);

		/* The PRESS only. The release arrives as a second mouse
		 * action and used to run all of this again -- retiring the
		 * caret the press had just placed and then trying to place it
		 * afresh from a new hit walk. On a page that re-renders
		 * between the two (which is every React editor: the press
		 * fires mousedown, the page rebuilds, the release lands on a
		 * different tree) the second walk found no text box, so the
		 * click ended with no caret at all. A browser places the
		 * caret on mousedown and leaves it alone on mouseup. */
		edit_press = (mouse & BROWSER_MOUSE_PRESS_1) != 0;
		if (edit_press) {
			/* A press outside every editable region retires the
			 * caret. One inside a region keeps it only until the
			 * new point is worked out below. */
			edit_caret_cleared = (html->caret_node != NULL);
			html_caret_hold(html, NULL, 0);
			edit_host = html_editable_host(mas->node);
			edit_press = (edit_host != NULL);
		}

		if (click && html->focus_type != HTML_FOCUS_SELF) {
			union html_focus_owner fo;
			fo.self = true;
			html_set_focus(html, HTML_FOCUS_SELF, fo,
				       true, 0, 0, 0, NULL);
		}
		if (click && html->selection_type != HTML_SELECTION_SELF) {
			sel_owner.none = true;
			html_set_selection(html, HTML_SELECTION_NONE,
					   sel_owner, true);
		}

		/* TEMPORARY (text selection never reaches the core): which of
		 * the three gates the gesture falls out of. */
		if (mouse & (BROWSER_MOUSE_DRAG_1 | BROWSER_MOUSE_PRESS_1)) {
			extern void nsk_log(const char *);
			static int budget = 12;

			if (budget > 0) {
				char b[100];

				budget--;
				snprintf(b, sizeof(b),
					 "SELBLK mouse=0x%x textbox=%p prevented=%d\n",
					 (unsigned)mouse, (void *)mas->text.box,
					 (int)html->mouse_default_prevented);
				nsk_log(b);
			}
		}

		if (mas->text.box) {
			int pixel_offset;
			size_t idx;
			plot_font_style_t fstyle;

			font_plot_style_from_css(&html->unit_len_ctx,
						 mas->text.box->style,
						 &fstyle);

			guit->layout->position(&fstyle,
					       mas->text.box->text,
					       mas->text.box->length,
					       x - mas->text.box_x,
					       &idx,
					       &pixel_offset);

			{
				extern void nsk_log(const char *);
				static int budget = 12;

				if (budget > 0 &&
				    (mouse & (BROWSER_MOUSE_DRAG_1 |
					      BROWSER_MOUSE_PRESS_1))) {
					char b[100];

					budget--;
					snprintf(b, sizeof(b),
						 "SELHIT idx=%u len=%u\n",
						 (unsigned)(mas->text.box->byte_offset + idx),
						 (unsigned)mas->text.box->length);
					nsk_log(b);
				}
			}

			/* Remember where a press inside an editable region
			 * landed: that point is the caret, and the core keeps
			 * no other record of it (a collapsed selection is not
			 * "defined"). See html_content::caret_idx. */
			if (edit_press) {
				int cx = 0, cy = 0;

				if (box_coords_safe(mas->text.box, &cx, &cy)) {
					edit_caret_moved =
						html_set_edit_caret(html,
							mas->text.box,
							cx, cy, x);
				}
			}

			if (selection_click(html->sel,
					    html->bw,
					    mouse,
					    mas->text.box->byte_offset + idx)) {
				/* key presses must be directed at the
				 * main browser window, paste text
				 * operations ignored */
				html_drag_type drag_type;
				union html_drag_owner drag_owner;

				if (selection_dragging(html->sel)) {
					drag_type = HTML_DRAG_SELECTION;
					drag_owner.no_owner = true;
					html_set_drag_type(html,
							   drag_type,
							   drag_owner,
							   NULL);
					mas->result.status = messages_get("Selecting");
				}

				done = true;
			}

		} else if (mouse & BROWSER_MOUSE_PRESS_1) {
			sel_owner.none = true;
			selection_clear(html->sel, true);
		}

		/* A press inside an editable region that hit no glyph: the
		 * right of a line, the gap between two paragraphs, an empty
		 * box. Every one of those places a caret in a real browser,
		 * and here it used to leave none at all -- the press above
		 * had already cleared the old one. Fall back to the nearest
		 * text on the nearest line. */
		if (edit_press && !edit_caret_moved) {
			struct box *host_box = box_for_node(edit_host);
			struct box *best = NULL;
			int best_x = 0, best_y = 0, best_d = INT_MAX;

			html_nearest_text_box(host_box, x, y, &best,
					      &best_x, &best_y, &best_d);
			if (best != NULL) {
				edit_caret_moved =
					html_set_edit_caret(html, best,
							    best_x, best_y, x);
			}
		}

		if (edit_caret_moved) {
			/* A press that places a caret collapses whatever was
			 * highlighted, as it does in a browser. Without this
			 * the old highlight stayed lit and, worse, stayed the
			 * selection the page could read -- so the next
			 * Shift+arrow extended from where the PREVIOUS drag
			 * had started rather than from the click. */
			if (selection_active(html->sel)) {
				union html_selection_owner none_owner;

				selection_clear(html->sel, true);
				none_owner.none = true;
				html_set_selection(html, HTML_SELECTION_NONE,
						   none_owner, true);
			}
			html_broadcast_edit_caret(html);
		} else if (edit_caret_cleared) {
			/* Clicked out of the region that had the caret: take
			 * the drawn one away with it, or it blinks on in a
			 * place nothing is being typed. */
			union content_msg_data caret_msg;

			caret_msg.caret.type = CONTENT_CARET_REMOVE;
			content_broadcast((struct content *)html,
					  CONTENT_MSG_CARET, &caret_msg);
		}

		if (selection_active(html->sel)) {
			sel_owner.none = false;
			html_set_selection(html,
					   HTML_SELECTION_SELF,
					   sel_owner,
					   true);
		} else if (click &&
			   html->selection_type != HTML_SELECTION_NONE) {
			sel_owner.none = true;
			html_set_selection(html,
					   HTML_SELECTION_NONE,
					   sel_owner,
					   true);
		}

	}

	if (!done) {
		union content_msg_data msg_data;
		if (mas->title) {
			mas->result.status = mas->title;
		}

		if (mouse & BROWSER_MOUSE_DRAG_1) {
			if (mouse & BROWSER_MOUSE_MOD_2) {
				msg_data.dragsave.type = CONTENT_SAVE_COMPLETE;
				msg_data.dragsave.content = NULL;
				content_broadcast(c,
						  CONTENT_MSG_DRAGSAVE,
						  &msg_data);
			} else if (mas->drag_candidate != NULL) {
				html_box_drag_start(mas->drag_candidate, x, y);
				mas->result.pointer = BROWSER_POINTER_MOVE;
			}
			/* A left-button drag over ordinary content used to
			 * start a page-scroll drag here. That is a RISC OS
			 * convenience, not web behaviour -- and it is not
			 * merely cosmetic: once bw->drag.type is
			 * DRAGGING_PAGE_SCROLL, browser_window_mouse_track()
			 * turns every following move into a scroll and never
			 * reaches the content, so the page is told nothing.
			 * Every mousemove-with-a-button-down interface --
			 * drawing on a canvas, panning a map, dragging a
			 * slider a script implements itself -- was dead:
			 * measured on a Game of Life board, the press painted
			 * one cell and the 22 moves that followed reached the
			 * core (DRAG_ON|HOLDING_1) but never the DOM.
			 * Dragging the page to scroll stays on the middle
			 * button below, where no page expects the events. */
		} else if (mouse & BROWSER_MOUSE_DRAG_2) {
			if (mouse & BROWSER_MOUSE_MOD_2) {
				msg_data.dragsave.type = CONTENT_SAVE_SOURCE;
				msg_data.dragsave.content = NULL;
				content_broadcast(c,
						  CONTENT_MSG_DRAGSAVE,
						  &msg_data);
			} else {
				if (mas->drag_candidate == NULL) {
					browser_window_page_drag_start(bw,
								       x, y);
				} else {
					html_box_drag_start(mas->drag_candidate,
							    x, y);
				}
				mas->result.pointer = BROWSER_POINTER_MOVE;
			}
		}
	}

	/* Hand the keyboard back to the browser window: a press that landed on
	 * nothing focusable takes the focus off whatever had it.
	 *
	 * On the PRESS alone, and only if a script did not cancel it -- the
	 * same rule the focus-on-click above follows, and for the same reason.
	 * This used to run for every mouse event, cancelled or not, and it is
	 * the last thing default_mouse_action() does, so it undid whatever a
	 * mousedown handler had just focused. CodeMirror focuses its hidden
	 * <textarea> from that handler; the focus was established (FOCUSDONE
	 * said type=2) and then reset to SELF -- which is enum value 0, the
	 * `focus=0` every dropped keystroke reported -- before the first key
	 * arrived. The release re-ran it too, so gating on the cancel alone
	 * would not have been enough: mouse_dispatch_dom_events() clears the
	 * flag when the button comes back up. */
	if ((mouse & (BROWSER_MOUSE_PRESS_1 | BROWSER_MOUSE_PRESS_2)) &&
	    mouse < BROWSER_MOUSE_MOD_1 &&
	    html->mouse_default_prevented == false) {
		union html_focus_owner fo;
		fo.self = true;
		html_set_focus(html, HTML_FOCUS_SELF, fo, true, 0, 0, 0, NULL);
	}

	return NSERROR_OK;
}


/* ---- DOM mouse events ---------------------------------------------------
 *
 * Only "click" used to reach the DOM, and as a bare Event at that: no
 * coordinates, no button, no relatedTarget. Everything a page builds out of
 * the pointer -- menus, tooltips, hover effects, drags -- needs the rest of
 * the set, so mousedown/mouseup/mousemove/mouseover/mouseout and the
 * non-bubbling mouseenter/mouseleave pair are dispatched here too.
 */

/**
 * MouseEvent.button: which button changed state.
 *
 * The core knows two buttons; the DOM numbers the middle one 1 and the right
 * one 2. The core's "button 2" is the one the front end binds to both the
 * middle and the right physical button, and reporting it as the right button
 * is what a context-menu handler expects.
 */
static unsigned short mouse_dom_button(browser_mouse_state mouse)
{
	if (mouse & (BROWSER_MOUSE_PRESS_2 | BROWSER_MOUSE_CLICK_2 |
		     BROWSER_MOUSE_DRAG_2 | BROWSER_MOUSE_HOLDING_2)) {
		return 2;
	}

	return 0;
}

/**
 * MouseEvent.buttons: the mask of buttons still held.
 *
 * A click is a release, so it contributes nothing; a press or a drag in
 * progress does. This is what a script watches to decide a drag has ended.
 */
static unsigned short mouse_dom_buttons(browser_mouse_state mouse)
{
	unsigned short buttons = 0;

	if (mouse & (BROWSER_MOUSE_PRESS_1 | BROWSER_MOUSE_DRAG_1 |
		     BROWSER_MOUSE_HOLDING_1)) {
		buttons |= 1; /* primary */
	}
	if (mouse & (BROWSER_MOUSE_PRESS_2 | BROWSER_MOUSE_DRAG_2 |
		     BROWSER_MOUSE_HOLDING_2)) {
		buttons |= 2; /* secondary */
	}

	return buttons;
}

/**
 * Whether ancestor is node, or one of its ancestors.
 */
static bool mouse_node_contains(struct dom_node *ancestor,
				struct dom_node *node)
{
	struct dom_node *n = NULL;
	bool found = false;

	if (ancestor == NULL || node == NULL) {
		return false;
	}
	if (ancestor == node) {
		return true;
	}

	if (dom_node_get_parent_node(node, &n) != DOM_NO_ERR) {
		return false;
	}

	while (n != NULL) {
		struct dom_node *parent = NULL;

		if (n == ancestor) {
			dom_node_unref(n);
			found = true;
			break;
		}
		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
			parent = NULL;
		}
		dom_node_unref(n);
		n = parent;
	}

	return found;
}

/** Everything a dispatch needs that does not change between the events. */
struct mouse_dom_event_ctx {
	html_content *html;
	int page_x, page_y;
	int client_x, client_y;
	unsigned short button;
	unsigned short buttons;
	bool ctrl, shift, alt;
};

/* Defined with the focus code below; used by the press trace. */
static void html_focus_describe(dom_node *node, char *buf, size_t len);

static bool mouse_dom_fire(struct mouse_dom_event_ctx *ectx,
			   dom_string *type,
			   struct dom_node *target,
			   bool bubbles,
			   bool cancelable,
			   int detail,
			   struct dom_node *related)
{
	if (target == NULL) {
		return true;
	}

	return fire_dom_mouse_event(type, target, bubbles, cancelable,
				    ectx->page_x, ectx->page_y,
				    ectx->client_x, ectx->client_y,
				    detail, ectx->button, ectx->buttons,
				    ectx->ctrl, ectx->shift, ectx->alt,
				    related, ectx->html->jsthread);
}

/** How deep a mouseenter/mouseleave chain is walked. */
#define MOUSE_BOUNDARY_MAX 64

/**
 * Dispatch the mouseenter/mouseleave pair for a change of hovered node.
 *
 * These do not bubble, so one event on the node under the pointer would be
 * invisible to a handler on the element that actually owns the menu. They are
 * specified per ancestor crossed instead: leave from the old node up to the
 * common ancestor, enter from the common ancestor down to the new one.
 */
static void mouse_dom_boundary_events(struct mouse_dom_event_ctx *ectx,
				      dom_string *leave_type,
				      dom_string *enter_type,
				      struct dom_node *old_node,
				      struct dom_node *new_node)
{
	struct dom_node *chain[MOUSE_BOUNDARY_MAX];
	struct dom_node *n;
	int depth = 0;

	/* Left: innermost first, stopping at the first node still under the
	 * pointer. */
	for (n = dom_node_ref(old_node); n != NULL; ) {
		struct dom_node *parent = NULL;

		if (mouse_node_contains(n, new_node)) {
			dom_node_unref(n);
			break;
		}
		mouse_dom_fire(ectx, leave_type, n,
			       false, false, 0, new_node);
		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
			parent = NULL;
		}
		dom_node_unref(n);
		n = parent;
	}

	/* Entered: collected upwards, fired outermost first. */
	for (n = dom_node_ref(new_node);
	     n != NULL && depth < MOUSE_BOUNDARY_MAX; ) {
		struct dom_node *parent = NULL;

		if (mouse_node_contains(n, old_node)) {
			dom_node_unref(n);
			n = NULL;
			break;
		}
		chain[depth++] = n; /* keeps the reference */
		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
			parent = NULL;
		}
		n = parent;
	}
	if (n != NULL) {
		/* Ran out of room: the remaining ancestors go unreported. */
		dom_node_unref(n);
	}
	while (depth-- > 0) {
		mouse_dom_fire(ectx, enter_type, chain[depth],
			       false, false, 0, old_node);
		dom_node_unref(chain[depth]);
	}
}

/**
 * Dispatch the DOM mouse events a core mouse action implies.
 *
 * Called before the action is interpreted, so that a handler which calls
 * preventDefault() on mousedown is able to suppress the text selection or
 * page drag the press would otherwise start -- which is how a script runs a
 * drag of its own.
 *
 * \param node  the node under the pointer, may be NULL
 */
static bool
mouse_dom_ctx_init(struct mouse_dom_event_ctx *ectx,
		   html_content *html,
		   struct browser_window *bw,
		   browser_mouse_state mouse,
		   int x, int y)
{
	int scroll_x = 0, scroll_y = 0;

	if (html->jsthread == NULL) {
		return false;
	}

	/* The core works in document coordinates throughout; clientX/clientY
	 * are relative to the viewport, and the scroll offset lives in the
	 * front end. */
	if (browser_window_get_scroll(bw, &scroll_x, &scroll_y) != NSERROR_OK) {
		scroll_x = scroll_y = 0;
	}

	ectx->html = html;
	ectx->page_x = x;
	ectx->page_y = y;
	ectx->client_x = x - scroll_x;
	ectx->client_y = y - scroll_y;
	ectx->button = mouse_dom_button(mouse);
	ectx->buttons = mouse_dom_buttons(mouse);
	ectx->shift = (mouse & BROWSER_MOUSE_MOD_1) != 0;
	ectx->ctrl = (mouse & BROWSER_MOUSE_MOD_2) != 0;
	ectx->alt = (mouse & BROWSER_MOUSE_MOD_3) != 0;

	return true;
}

/**
 * Where a pointer event goes: the capture target if one is set, else the node
 * under the pointer.
 *
 * setPointerCapture() is the only reason a drag built on pointer events keeps
 * working once the pointer leaves the handle -- without the retarget the
 * moves land on whatever is underneath and the drag stalls the instant it
 * gets going.
 */
static struct dom_node *pointer_target(html_content *html,
				       struct dom_node *node)
{
	if (html->pointer_capture_node != NULL) {
		return html->pointer_capture_node;
	}

	return node;
}

/**
 * Deliver the deferred gotpointercapture, and drop a capture whose element
 * has since left the document.
 *
 * The spec runs capture as a pending state that is committed just before the
 * next pointer event, which is what makes a setPointerCapture() call from
 * inside a pointerdown handler apply from the following move onwards.
 */
static void pointer_capture_settle(html_content *html,
				   struct mouse_dom_event_ctx *ectx)
{
	if (html->pointer_capture_node == NULL) {
		return;
	}

	if (html->pointer_capture_pending) {
		html->pointer_capture_pending = false;
		mouse_dom_fire(ectx, corestring_dom_gotpointercapture,
			       html->pointer_capture_node, true, false, 0,
			       NULL);
	}
}

/* Exported interface, see html/private.h */
void html_pointer_capture_release(html_content *html, bool notify)
{
	struct dom_node *was = html->pointer_capture_node;

	if (was == NULL) {
		return;
	}

	html->pointer_capture_node = NULL;
	html->pointer_capture_pending = false;

	if (notify && html->jsthread != NULL) {
		fire_dom_mouse_event(corestring_dom_lostpointercapture, was,
				     true, false, 0, 0, 0, 0, 0, 0, 0,
				     false, false, false, NULL,
				     html->jsthread);
	}

	dom_node_unref(was);
}

/* Exported interface, see html/private.h */
bool html_pointer_capture_set(html_content *html, struct dom_node *node)
{
	if (node == NULL) {
		return false;
	}
	if (html->pointer_capture_node == node) {
		return true;
	}

	html_pointer_capture_release(html, true);

	html->pointer_capture_node = dom_node_ref(node);
	html->pointer_capture_pending = true;

	return true;
}

/* Exported interface, see html/private.h */
bool html_pointer_capture_has(html_content *html, struct dom_node *node)
{
	return html->pointer_capture_node != NULL &&
		html->pointer_capture_node == node;
}

static void
mouse_dispatch_dom_events_inner(html_content *html,
			  struct browser_window *bw,
			  browser_mouse_state mouse,
			  int x, int y,
			  struct dom_node *node)
{
	struct mouse_dom_event_ctx ectx;
	struct dom_node *ptarget;

	if (!mouse_dom_ctx_init(&ectx, html, bw, mouse, x, y)) {
		return;
	}

	pointer_capture_settle(html, &ectx);
	ptarget = pointer_target(html, node);

	if (node != html->mouse_over_node) {
		struct dom_node *was = html->mouse_over_node;

		/* TEMPORARY (coffee-stream menu): the hovered node and the
		 * ancestors mouseover will bubble through. A page whose menu
		 * hangs its hover handlers on the <li> sees nothing if the
		 * chain the event walks does not contain one, and there is no
		 * other way to tell that apart from a handler that runs and
		 * computes the wrong number. Budgeted: this is one line per
		 * boundary crossing, and the pointer crosses a lot. */
		{
			extern void nsk_log(const char *);
			static int budget = 120;

			if (budget > 0) {
				char b[240];
				size_t o = 0;
				dom_node *n = node;
				int up = 0;

				budget--;
				o += snprintf(b + o, sizeof(b) - o, "HOVERNODE");
				if (n != NULL) {
					dom_node_ref(n);
				}
				while (n != NULL && up < 6 &&
				       o + 24 < sizeof(b)) {
					dom_node *p = NULL;
					char nb[40];

					html_focus_describe(n, nb, sizeof nb);
					o += snprintf(b + o, sizeof(b) - o,
						      " %s", nb);
					if (dom_node_get_parent_node(n, &p) !=
					    DOM_NO_ERR) {
						p = NULL;
					}
					dom_node_unref(n);
					n = p;
					up++;
				}
				if (n != NULL) {
					dom_node_unref(n);
				}
				snprintf(b + o, sizeof(b) - o, "\n");
				nsk_log(b);
			}
		}

		html->mouse_over_node = dom_node_ref(node);

		/* Each pointer event precedes its mouse twin, which is the
		 * order the spec gives and the order a page that listens for
		 * both depends on. While the pointer is captured the boundary
		 * events are suppressed: the target is not changing, whatever
		 * the pointer happens to be over. */
		if (html->pointer_capture_node == NULL) {
			mouse_dom_fire(&ectx, corestring_dom_pointerout, was,
				       true, true, 0, node);
			mouse_dom_fire(&ectx, corestring_dom_pointerover, node,
				       true, true, 0, was);
			mouse_dom_boundary_events(&ectx,
						  corestring_dom_pointerleave,
						  corestring_dom_pointerenter,
						  was, node);
		}

		/* mouseout/mouseover bubble and name the other node as
		 * relatedTarget; mouseenter/mouseleave do not bubble and are
		 * fired per ancestor crossed. */
		mouse_dom_fire(&ectx, corestring_dom_mouseout, was,
			       true, true, 0, node);
		mouse_dom_fire(&ectx, corestring_dom_mouseover, node,
			       true, true, 0, was);
		mouse_dom_boundary_events(&ectx, corestring_dom_mouseleave,
					  corestring_dom_mouseenter,
					  was, node);

		dom_node_unref(was);
	}

	if (node == NULL) {
		return;
	}

	if (mouse & (BROWSER_MOUSE_PRESS_1 | BROWSER_MOUSE_PRESS_2)) {
		bool prevented;

		/* Arm the trace from the press: the click gesture starts
		 * here, and a popup toggled from a mousedown handler would
		 * otherwise have its first half unlogged. */
		{
			extern int nsk_dom_trace;
			extern int nsk_dom_trace_ever;
			extern int nsk_dom_trace_arm;
			if (nsk_dom_trace_arm) {
				nsk_dom_trace = 3000;
				nsk_dom_trace_ever = 1;
			}
		}


		/* pointerdown runs first, and a preventDefault() on it
		 * suppresses the same default the mousedown one would --
		 * a script that drags from pointerdown alone still has to be
		 * able to stop the text selection. */
		prevented = !mouse_dom_fire(&ectx, corestring_dom_pointerdown,
					    ptarget, true, true, 1, NULL);

		/* The handler may have taken capture; from here on the press
		 * belongs to it. */
		pointer_capture_settle(html, &ectx);

		/* Remember what the press landed on: the click that ends this
		 * gesture is dispatched at the nearest inclusive ancestor of
		 * this node and the release's, not at the release's alone.
		 * Taken BEFORE the handlers run, which is the node the press
		 * was actually delivered to. */
		if (html->mousedown_node != NULL) {
			dom_node_unref(html->mousedown_node);
		}
		html->mousedown_node = (dom_node *) dom_node_ref(node);

		if (!mouse_dom_fire(&ectx, corestring_dom_mousedown,
				    node, true, true, 1, NULL)) {
			prevented = true;
		}
		html->mouse_default_prevented = prevented;

		/* TEMPORARY (beautifier.io editor keeps no focus): whether
		 * the press was cancelled, and at what it was dispatched.
		 * CodeMirror cancels its own mousedown and focuses its hidden
		 * textarea; the log says the cancel never arrives, so the
		 * question is whether its handler ran at all and on which
		 * target -- its eventInWidget() bails out (without
		 * cancelling) for any target it cannot walk up to the
		 * editor's wrapper from. */
		{
			extern void nsk_log(const char *);
			/* Generous: presses are rare, and a budget small
			 * enough to be spent by the pages visited BEFORE the
			 * one being investigated is a trace that is never
			 * there when it is wanted. */
			static int budget = 200;

			if (budget > 0) {
				char nb[80], b[180];

				budget--;
				html_focus_describe(node, nb, sizeof nb);
				snprintf(b, sizeof b,
					 "MDOWN prevented=%d client=%d,%d "
					 "target=%s\n",
					 (int)prevented,
					 ectx.client_x, ectx.client_y, nb);
				nsk_log(b);
			}
		}

	} else if (mouse & (BROWSER_MOUSE_CLICK_1 | BROWSER_MOUSE_CLICK_2)) {
		/* The release; "click" itself is fired further down, once the
		 * action the click resolved to is known. */
		mouse_dom_fire(&ectx, corestring_dom_pointerup, ptarget,
			       true, true, 1, NULL);

		/* Implicit release: a capture lasts for one press-drag-release
		 * gesture and no longer, so a handle that forgot to release
		 * cannot swallow the rest of the session. */
		html_pointer_capture_release(html, true);

		mouse_dom_fire(&ectx, corestring_dom_mouseup, node,
			       true, true, 1, NULL);
		html->drag_buttons = 0;
		/* NOT cleared here. This runs before the release's action is
		 * interpreted, and the flag's whole job -- see where it is
		 * read -- is to say "a script owns this gesture" for as long
		 * as the gesture lasts. Clearing it mid-way let the release
		 * re-run the very defaults the press had cancelled. It is
		 * cleared at the end of html_mouse_action() instead. */

	} else if ((mouse & (BROWSER_MOUSE_DRAG_1 | BROWSER_MOUSE_DRAG_2)) == 0) {
		/* A move: either a plain hover or a drag in progress. The
		 * drag-start notifications are not moves and carry the
		 * coordinates of where the press began. */
		if (mouse & (BROWSER_MOUSE_HOLDING_1 |
			     BROWSER_MOUSE_HOLDING_2)) {
			html->drag_buttons = mouse_dom_buttons(mouse);
		} else if (html->drag_buttons != 0) {
			/* The release that ends a drag reaches the core as
			 * this bare move -- the front end never reports it
			 * as a CLICK -- so the DOM release pair has to be
			 * synthesized. Without it a page that pans from
			 * mousemove until mouseup (Google Maps) keeps
			 * dragging after the button is let go. */
			ectx.button = (html->drag_buttons & 2) ? 2 : 0;
			html->drag_buttons = 0;
			mouse_dom_fire(&ectx, corestring_dom_pointerup,
				       ptarget, true, true, 1, NULL);
			html_pointer_capture_release(html, true);
			ptarget = pointer_target(html, node);
			mouse_dom_fire(&ectx, corestring_dom_mouseup, node,
				       true, true, 1, NULL);
			ectx.button = mouse_dom_button(mouse);
		}
		mouse_dom_fire(&ectx, corestring_dom_pointermove, ptarget,
			       true, true, 0, NULL);
		mouse_dom_fire(&ectx, corestring_dom_mousemove, node,
			       true, true, 0, NULL);
	}
}

/**
 * Dispatch the DOM events for a hardware mouse event.
 *
 * The whole dispatch -- boundary events, press/release, move -- is a user
 * activation: a hover handler that flips a class is something the reader is
 * waiting to see, exactly like a click handler, so it is held inside the
 * html_kos_user_gesture window too (the click path in html_mouse_action()
 * holds its own, longer, one around the activation behaviour as well). The
 * timestamp covers the asynchronous tail: the hover state a page writes
 * from the next animation frame.
 */
static void
mouse_dispatch_dom_events(html_content *html,
			  struct browser_window *bw,
			  browser_mouse_state mouse,
			  int x, int y,
			  struct dom_node *node)
{
	nsu_getmonotonic_ms(&html_kos_last_pointer_ms);
	html_kos_user_gesture++;
	mouse_dispatch_dom_events_inner(html, bw, mouse, x, y, node);
	html_kos_user_gesture--;
}

/* Exported interface, see html/html.h */
bool html_mouse_contextmenu(struct hlcache_handle *h,
			    struct browser_window *bw,
			    bool press, int x, int y)
{
	html_content *html = (html_content *) hlcache_handle_get_content(h);
	static struct mouse_action_state mas;
	struct mouse_dom_event_ctx ectx;
	struct dom_node *node;
	bool proceed = true;

	if (html == NULL || html->layout == NULL ||
	    !mouse_dom_ctx_init(&ectx, html, bw, press ?
			BROWSER_MOUSE_PRESS_2 : BROWSER_MOUSE_CLICK_2, x, y)) {
		return false;
	}
	if (get_mouse_action_node(html, x, y, &mas) != NSERROR_OK ||
	    mas.node == NULL) {
		return false;
	}
	/* Held: the handlers may detach it. */
	node = dom_node_ref(mas.node);

	nsu_getmonotonic_ms(&html_kos_last_pointer_ms);
	html_kos_user_gesture++;
	pointer_capture_settle(html, &ectx);
	if (press) {
		/* Right-button press: mousedown, then contextmenu, as on
		 * X11/macOS. Monaco opens its own menu from the latter. */
		mouse_dom_fire(&ectx, corestring_dom_pointerdown,
			       pointer_target(html, node), true, true, 1, NULL);
		mouse_dom_fire(&ectx, corestring_dom_mousedown, node,
			       true, true, 1, NULL);
		proceed = mouse_dom_fire(&ectx, corestring_dom_contextmenu,
					 node, true, true, 0, NULL);
	} else {
		mouse_dom_fire(&ectx, corestring_dom_pointerup,
			       pointer_target(html, node), true, true, 1, NULL);
		html_pointer_capture_release(html, true);
		mouse_dom_fire(&ectx, corestring_dom_mouseup, node,
			       true, true, 1, NULL);
	}
	html_kos_user_gesture--;
	dom_node_unref(node);

	return !proceed;
}


/**
 * Does \a n name this HTML element?
 *
 * dom_node_get_node_name() uppercases HTML element names, but an element from
 * an XML-parsed document keeps its source case, so the compare is caseless.
 */
static bool nojs_node_is(dom_node *n, lwc_string *name)
{
	dom_string *node_name = NULL;
	bool match;

	if (n == NULL ||
	    dom_node_get_node_name(n, &node_name) != DOM_NO_ERR ||
	    node_name == NULL) {
		return false;
	}

	match = dom_string_caseless_lwc_isequal(node_name, name);
	dom_string_unref(node_name);

	return match;
}


/**
 * First labelable element in \a n's subtree, in tree order.
 *
 * \return referenced element, or NULL
 */
static dom_node *nojs_first_labelable(dom_node *n)
{
	dom_node *child = NULL;

	if (dom_node_get_first_child(n, &child) != DOM_NO_ERR)
		return NULL;

	while (child != NULL) {
		dom_node *next = NULL;
		dom_node_type type;

		if (dom_node_get_node_type(child, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE) {
			dom_node *found;

			if (nojs_node_is(child, corestring_lwc_input) ||
			    nojs_node_is(child, corestring_lwc_select) ||
			    nojs_node_is(child, corestring_lwc_textarea) ||
			    nojs_node_is(child, corestring_lwc_button)) {
				return child; /* reference handed on */
			}

			found = nojs_first_labelable(child);
			if (found != NULL) {
				dom_node_unref(child);
				return found;
			}
		}

		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(child);
		child = next;
	}

	return NULL;
}


/**
 * The control a `<label>` labels: the element its `for` names, or -- only
 * when there is no `for` at all -- its first labelable descendant.
 *
 * \return referenced element, or NULL
 */
static dom_node *nojs_labelled_control(html_content *html, dom_node *label)
{
	dom_string *id = NULL;
	dom_node *control = NULL;

	if (dom_element_get_attribute(label, corestring_dom_for, &id) ==
			DOM_NO_ERR && id != NULL) {
		/* A `for` that names nothing labels nothing: it does not fall
		 * back to the descendant search. */
		if (dom_string_length(id) > 0 && html->document != NULL) {
			dom_document_get_element_by_id(html->document, id,
					&control);
		}
		dom_string_unref(id);
		return control;
	}

	return nojs_first_labelable(label);
}


/**
 * Flip a checkbox or radio's checkedness the way a click on it would.
 *
 * gadget_mouse_action() cannot be reused for this: a control the author has
 * hidden generates no box, and so has no form_control to act on -- only the
 * DOM node. brave.com's menu checkbox is exactly that, Tailwind's `hidden`
 * (display:none) on an `<input type=checkbox>` whose `<label>` is the visible
 * hamburger. Where a box does exist it is kept in step here.
 */
static void nojs_input_set_checked(html_content *html, dom_node *input,
		bool checked, bool radio)
{
	struct box *box = box_for_node(input);
	struct form_control *gadget = (box != NULL) ? box->gadget : NULL;

	if (radio && gadget != NULL) {
		/* Turning a radio on turns the rest of its group off, in the
		 * gadget list as well as the DOM; form_radio_set() is the one
		 * place that knows to do both, and it fires input/change. */
		form_radio_set(gadget);
	} else {
		dom_html_input_element_set_checked(
				(dom_html_input_element *) input, checked);

		if (gadget != NULL) {
			gadget->selected = checked;
			html__redraw_a_box(html, box);
		}

		/* input/change are fired at the NODE, not through the gadget.
		 * A control the author has hidden has no gadget at all, and
		 * that is exactly the shape a scripted toggle takes: the
		 * checkbox is `display:none`, the visible switch is the
		 * label, and the page listens for `change` on the input.
		 * Firing only when a box existed meant the toggle flipped in
		 * the DOM and nothing was ever told -- beautifier.io's
		 * "Enable Light Mode" set `checked` and stayed dark. */
		fire_generic_dom_event(corestring_dom_input, input,
				       true, false);
		fire_generic_dom_event(corestring_dom_change, input,
				       true, false);
	}

	/* :checked reads live checkedness, not the `checked` attribute, so no
	 * attribute was mutated and no DOMAttrModified will arrive to
	 * invalidate on this change's behalf -- it has to be done here. The
	 * sibling scope is precisely what a `:checked ~ .panel` rule needs --
	 * and the panel has to be NOTED for the re-box as well as
	 * invalidated, or it keeps its old (absent) box; see
	 * html_kos_state_change_noted(). A radio is the exception: checking
	 * one unchecks another elsewhere in the group, which is outside any
	 * scope reachable from this node.
	 *
	 * All of it is for the sheets' benefit, so it is skipped whole when
	 * no sheet reads the state (see html_style_features_checked()).
	 */
	if (html_style_features_checked(html) == false)
		return;

	if (radio) {
		html_style_cache_flush(html);
		html_kos_schedule_reconvert_urgent(html);
	} else {
		html_kos_state_change_noted(html, input, true);
	}
}


/**
 * Pass a click on a `<label>` to the control it labels.
 *
 * \return true if the click was consumed
 */
static bool nojs_activate_label(html_content *html, dom_node *label,
		struct mouse_dom_event_ctx *ectx)
{
	dom_node *control;
	dom_string *type = NULL;
	bool checkbox = false;
	bool radio = false;
	bool file = false;
	bool acted = false;

	control = nojs_labelled_control(html, label);
	if (control == NULL) {
		return false;
	}

	/* The label's activation behaviour is to run the CONTROL's, and that
	 * starts by dispatching a click at the control -- so a page sees two
	 * clicks, one at whatever inside the label was hit and one at the
	 * input. Flipping `checked` here without it left the DOM right and
	 * the page ignorant, which is invisible on a page that reads the
	 * checkbox but fatal to a controlled component, whose rendered state
	 * comes from its own store and never moves.
	 *
	 * compressor.io's LOSSY/LOSSLESS/CUSTOM is that: ant-design radio
	 * buttons, whose input is `width:0;height:0;opacity:0` inside the
	 * <label>, so the click can only ever arrive this way. React derives
	 * `onChange` for a checkbox or radio from the CLICK on the input, so
	 * with no such click the group's state never changed and LOSSLESS
	 * never lit up, however often it was pressed.
	 *
	 * A handler that cancels this click cancels the activation, exactly
	 * as it would on the control itself -- but the click is still ours,
	 * so it is consumed either way. */
	if (ectx != NULL ?
	    !mouse_dom_fire(ectx, corestring_dom_click, control, true, true,
			    1, NULL) :
	    !fire_generic_dom_event(corestring_dom_click, control,
				    true, true)) {
		dom_node_unref(control);
		return true;
	}

	if (nojs_node_is(control, corestring_lwc_input) &&
	    dom_element_get_attribute(control, corestring_dom_type, &type) ==
			DOM_NO_ERR && type != NULL) {
		checkbox = dom_string_caseless_lwc_isequal(type,
				corestring_lwc_checkbox);
		radio = dom_string_caseless_lwc_isequal(type,
				corestring_lwc_radio);
		file = dom_string_caseless_lwc_isequal(type,
				corestring_lwc_file);
		dom_string_unref(type);
	}

	if (file) {
		/* The activation behaviour of a file input is to show the
		 * picker, and running the control's activation behaviour is
		 * the whole point of a label. We dispatched the click at the
		 * input above and stopped there, so the ONE way a page can
		 * offer an upload button -- a styled <label for> over an
		 * invisible <input type=file> -- did nothing at all.
		 *
		 * imgur's upload dialog is exactly that shape: clicking
		 * "Choose Photo/Video" logged `click node=LABEL.
		 * [PopUpActions-filePicker] gadget=-1 action=0`, the synthetic
		 * click went to #file-input, and no dialog ever opened.
		 *
		 * The forms layer, not box->gadget, is what answers here: the
		 * input is hidden and so has no box of its own. That is what
		 * html_script_file_gadget_click() already does for a scripted
		 * input.click(), and this is the same activation. */
		acted = html_script_file_gadget_click(html, control);
	} else if (checkbox || radio) {
		bool checked = false;

		dom_html_input_element_get_checked(
				(dom_html_input_element *) control, &checked);

		/* a radio only ever turns on; re-clicking a checked one is a
		 * no-op, and must not be reported as a change */
		if (checkbox) {
			nojs_input_set_checked(html, control, !checked, false);
		} else if (checked == false) {
			nojs_input_set_checked(html, control, true, true);
		}
		acted = true;
	} else {
		/* A text-entry control: clicking its label focuses it, caret
		 * at the end -- github.com's email field is a floating
		 * `<label for=...>` laid over the input, so most clicks on
		 * the control land on the label. Placing the caret raises
		 * TEXTAREA_MSG_CARET_UPDATE, whose handler does the actual
		 * html_set_focus(). */
		struct box *cbox = box_for_node(control);
		struct form_control *gadget =
				(cbox != NULL) ? cbox->gadget : NULL;

		if (gadget != NULL &&
				(gadget->type == GADGET_TEXTAREA ||
				 gadget->type == GADGET_TEXTBOX ||
				 gadget->type == GADGET_PASSWORD) &&
				gadget->data.text.ta != NULL) {
			textarea_set_caret(gadget->data.text.ta, -1);
			acted = true;
		}
	}

	dom_node_unref(control);

	return acted;
}


/**
 * Open or close the `<details>` a clicked `<summary>` discloses.
 *
 * \return true if the click was consumed
 */
static bool nojs_activate_summary(html_content *html, dom_node *summary)
{
	dom_node *details = NULL;
	dom_node *child = NULL;
	dom_string *open = NULL;
	bool is_widget = false;

	if (dom_node_get_parent_node(summary, &details) != DOM_NO_ERR ||
	    details == NULL) {
		return false;
	}

	if (nojs_node_is(details, corestring_lwc_details) == false) {
		dom_node_unref(details);
		return false;
	}

	/* Only the FIRST summary is the disclosure widget; a later one is
	 * ordinary content that stays hidden with the rest. This is the same
	 * line box_in_closed_details() draws. */
	if (dom_node_get_first_child(details, &child) == DOM_NO_ERR) {
		while (child != NULL) {
			dom_node *next = NULL;

			if (nojs_node_is(child, corestring_lwc_summary)) {
				is_widget = (child == summary);
				dom_node_unref(child);
				break;
			}

			if (dom_node_get_next_sibling(child, &next) !=
					DOM_NO_ERR) {
				next = NULL;
			}
			dom_node_unref(child);
			child = next;
		}
	}

	if (is_widget == false) {
		dom_node_unref(details);
		return false;
	}

	if (dom_element_get_attribute(details, corestring_dom_open, &open) ==
			DOM_NO_ERR && open != NULL) {
		dom_string_unref(open);
		dom_element_remove_attribute(details, corestring_dom_open);
	} else {
		dom_string *empty = NULL;

		if (dom_string_create((const uint8_t *) "", 0, &empty) !=
				DOM_NO_ERR) {
			dom_node_unref(details);
			return false;
		}
		dom_element_set_attribute(details, corestring_dom_open, empty);
		dom_string_unref(empty);
	}

	/* The attribute mutation dispatches DOMAttrModified, which invalidates
	 * and schedules the re-box that actually shows or hides the content.
	 * Asked for again here because whether the content is boxed at all is
	 * not a matching question -- it must not hinge on the mutation event
	 * reaching us. */
	html_style_cache_invalidate_scope(html, details);
	html_kos_schedule_reconvert_urgent_noted(html, details);

	/* `toggle`, which HTML says fires whenever the element's open state
	 * changes. Flipping the attribute is only half the behaviour, and a
	 * page that BUILDS the disclosed content on the event gets nothing
	 * from the other half: browserscore.dev renders a group's children
	 * only once `@toggle` has told it the group was opened, so every
	 * accordion on the page opened onto nothing at all.
	 *
	 * Fired here rather than queued as the spec's task, which means it
	 * runs before the re-box scheduled above rather than after -- and
	 * that is the order that works: whatever the handler builds is in the
	 * DOM by the time the re-box reads it. It does not bubble and is not
	 * cancelable. */
	fire_generic_dom_event(corestring_dom_toggle, details, false, false);

	dom_node_unref(details);

	return true;
}


/**
 * Run the activation behaviours HTML provides without any script.
 *
 * Two of them, and pages built to survive scripting being off lean on both:
 * a `<label>` passes its click to the control it labels, and clicking a
 * `<details>`'s first `<summary>` toggles `open`. brave.com is the whole
 * catalogue in one page -- its navigation menu is the checkbox form of the
 * first (`.nav-control:checked ~ .site-nav { display:block }`, the input
 * itself display:none), and its feature and FAQ accordions are sixteen of the
 * second.
 *
 * The nearest such ancestor of the hit node wins. The box tree cannot be
 * walked for this: a `<label>` is inline and its block content gets reparented
 * into an anonymous block during normalisation, so the label's box is not an
 * ancestor of the box that was actually clicked.
 *
 * \param stop  element the click has already been given to -- the link that
 *              was followed, if any. A `<label>` OUTSIDE that link does not
 *              get the click as well, so the walk ends there. A label INSIDE
 *              it still runs: freebsd.org's menu is
 *              `<a href="#"><label for=about>About</label></a>`, and the
 *              label's activation behaviour is what opens the section.
 *
 * \return true if the click was consumed
 */
static bool html_nojs_activate(html_content *html, dom_node *node,
		dom_node *stop, struct mouse_dom_event_ctx *ectx)
{
	dom_node *n = node;
	int depth;

	if (n == NULL) {
		return false;
	}

	dom_node_ref(n);

	for (depth = 0; n != NULL && depth < 64; depth++) {
		dom_node *parent = NULL;
		bool acted = false;

		if (stop != NULL && n == stop) {
			dom_node_unref(n);
			return false;
		}

		if (nojs_node_is(n, corestring_lwc_label)) {
			acted = nojs_activate_label(html, n, ectx);
		} else if (nojs_node_is(n, corestring_lwc_summary)) {
			acted = nojs_activate_summary(html, n);
		}

		if (acted) {
			dom_node_unref(n);
			return true;
		}

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
			parent = NULL;
		}
		dom_node_unref(n);
		n = parent;
	}

	if (n != NULL) {
		dom_node_unref(n);
	}

	return false;
}


/**
 * Does this control get a pressed look while the button is held on it?
 *
 * Only the things a user reads as a button. A checkbox or a radio already
 * shows the press by toggling, and a text field would just flash.
 */
static bool gadget_takes_press(struct form_control *control)
{
	if (control == NULL || form_control_disabled(control)) {
		return false;
	}

	switch (control->type) {
	case GADGET_SUBMIT:
	case GADGET_RESET:
	case GADGET_BUTTON:
	case GADGET_FILE:
		return true;
	default:
		return false;
	}
}


/* Defined further down, called from the mouse-press path below. */
static void html_focus_click(html_content *html, dom_node *node);

/**
 * Move one tracked-button slot, repainting the boxes on both ends.
 *
 * \param html  the content
 * \param slot  the html_content member to move
 * \param want  the node it should now hold, or NULL
 */
static void
html_move_button_state(html_content *html, struct dom_node **slot,
		       struct dom_node *want)
{
	struct dom_node *was = *slot;
	struct box *box;

	if (want == was) {
		return;
	}

	*slot = (want != NULL) ? dom_node_ref(want) : NULL;

	if (was != NULL) {
		box = box_for_node(was);
		if (box != NULL) {
			html__redraw_a_box(html, box);
		}
		dom_node_unref(was);
	}

	if (want != NULL) {
		box = box_for_node(want);
		if (box != NULL) {
			html__redraw_a_box(html, box);
		}
	}
}


/**
 * Remember which button is under the pointer and which is held down, and
 * repaint what changed.
 *
 * The port has neither :hover nor :active -- node_is_hover() and
 * node_is_active() both answer false and nothing restyles on a mouse event --
 * so a button used to give no feedback at all until whatever it did
 * completed, which on a slow fetch reads as a dead page. Tracking the two
 * states here lets html_redraw_box() wash the button, and it does so without
 * a style pass per mouse move.
 *
 * The frontend sends PRESS_1 on the way down and CLICK_1 on the way up, with
 * plain tracking events (mouse == 0) in between, so anything that is not a
 * press releases the button -- including the pointer being dragged off it.
 */
static void
html_set_button_states(html_content *html,
		       browser_mouse_state mouse,
		       struct mouse_action_state *mas)
{
	struct dom_node *over = NULL;

	if (gadget_takes_press(mas->gadget.control) &&
	    mas->gadget.box != NULL) {
		over = mas->gadget.box->node;
	}

	html_move_button_state(html, &html->hovered_node, over);
	html_move_button_state(html, &html->pressed_node,
			       (mouse & BROWSER_MOUSE_PRESS_1) ? over : NULL);
}


/**
 * The node a `click` is dispatched at, given the node the release landed on.
 *
 * A click is not simply "mouseup, again": UI Events 3 defines its target as
 * the nearest inclusive ancestor of the mousedown target and the mouseup
 * target. Press and release inside one element is the ordinary case and the
 * rule is invisible there; it matters when the page moves something under a
 * stationary pointer between the two.
 *
 * Which is exactly what a Material select does. support.google.com's language
 * picker opens its list ON mousedown and positions it so the CURRENT item
 * sits over the button -- under the cursor. The release therefore lands on an
 * <li>, and dispatching the click there ran that item's own handler: it
 * "chose" the language already chosen and closed the list again, so the menu
 * shut the instant it opened and no other language could be reached. Chrome
 * dispatches the click at the wrapper the press began in, which is inside the
 * widget (so its outside-click dismissal does not fire either) but is not an
 * item, so the list simply stays open.
 *
 * The press node is consumed here: one gesture, one click.
 *
 * \param  html  Content the gesture belongs to
 * \param  node  DOM event target of the release, or NULL
 * \return the click target with a reference taken, or NULL
 */
static dom_node *html_click_target(html_content *html, dom_node *node)
{
	dom_node *down = html->mousedown_node;
	dom_node *up;
	dom_node *found = NULL;

	html->mousedown_node = NULL;

	if (node == NULL || down == NULL || down == node) {
		if (down != NULL) {
			dom_node_unref(down);
		}
		return node != NULL ? (dom_node *) dom_node_ref(node) : NULL;
	}

	/* Walk up from the release, asking at each step whether the press was
	 * inside it. The first that says yes is the nearest common inclusive
	 * ancestor. Depths here are tens of nodes, so the nested walk costs
	 * less than building a set would. */
	for (up = (dom_node *) dom_node_ref(node);
	     up != NULL && found == NULL; ) {
		dom_node *cur;
		dom_node *parent = NULL;

		for (cur = (dom_node *) dom_node_ref(down); cur != NULL; ) {
			dom_node *cp = NULL;

			if (cur == up) {
				found = (dom_node *) dom_node_ref(up);
				dom_node_unref(cur);
				break;
			}
			if (dom_node_get_parent_node(cur, &cp) != DOM_NO_ERR) {
				cp = NULL;
			}
			dom_node_unref(cur);
			cur = cp;
		}

		if (found != NULL) {
			dom_node_unref(up);
			break;
		}

		if (dom_node_get_parent_node(up, &parent) != DOM_NO_ERR) {
			parent = NULL;
		}
		dom_node_unref(up);
		up = parent;
	}

	dom_node_unref(down);

	/* No common ancestor: the press was in a subtree the handlers have
	 * since detached. A browser dispatches no click at all then; this
	 * port keeps the release's node, which is the behaviour every page
	 * that never moves anything already relied on. */
	if (found == NULL) {
		found = (dom_node *) dom_node_ref(node);
	}

	return found;
}


/**
 * handle non dragging mouse actions
 */
static nserror
mouse_action_drag_none(html_content *html,
		       struct browser_window *bw,
		       browser_mouse_state mouse,
		       int x, int y)
{
	nserror res;
	struct content *c = (struct content *)html;
	union content_msg_data msg_data;
	bool gesture = false;
	unsigned int gen;
	struct dom_node *pressed;
	/* What the deferred actions need, taken BEFORE the click handlers
	 * run: they may free the box tree these came from. */
	nsurl *act_url = NULL;
	char *act_target = NULL;
	bool act_frag = false;
	struct dom_node *clicked = NULL;

	/**
	 * computed state
	 *
	 * not on heap to avoid allocation or stack because it is large
	 */
	static struct mouse_action_state mas;

	{
		/* TEMPORARY: trace the hit test's stacking passes, but only
		 * for real clicks -- every pointer move runs one too. */
		extern bool nsk_hit_trace;

		nsk_hit_trace = (mouse & (BROWSER_MOUSE_PRESS_1 |
					  BROWSER_MOUSE_CLICK_1)) != 0;
		res = get_mouse_action_node(html, x, y, &mas);
		nsk_hit_trace = false;
	}
	if (res != NSERROR_OK) {
		return res;
	}

	/* :hover follows the pointer itself, so it is updated ahead of the
	 * DOM events -- those are suppressed entirely without a script
	 * thread, and retargeted by pointer capture, neither of which has
	 * anything to do with what the pointer is over. */
	html_hover_update(html, mas.node);

	/* Before the action is interpreted: a mousedown handler must get its
	 * chance to preventDefault() the selection or drag the press would
	 * start. Handlers may mutate the DOM. Reboxing is deferred as a rule,
	 * but a handler that then asks for geometry forces it synchronously
	 * (`REBOX start sync=1` from inside `JSEVENT pointerdown`), and a
	 * FULL re-box frees the previous generation of boxes -- every box
	 * mas points at with it. google.com/maps: a press on a map control
	 * ran such a handler, and html_set_button_states() then read
	 * mas.gadget.box->node out of the freed box, got 0x12, and
	 * box_for_node(0x12) took a page fault (2026-09-09). The generation
	 * stamp is checked below and the hit test re-run when it moved; the
	 * node itself is held across the handlers, since they may detach it. */
	gen = html->kos_box_generation;
	pressed = (mas.node != NULL) ? dom_node_ref(mas.node) : NULL;
	mouse_dispatch_dom_events(html, bw, mouse, x, y, pressed);

	/* The press is what moves the focus, as in every other browser -- and
	 * after the mousedown handlers, so the order a script sees is
	 * mousedown, blur, focus.
	 *
	 * Moving it is a DEFAULT ACTION of the press, so a mousedown handler
	 * that called preventDefault() has cancelled it. That is not a corner
	 * case: it is how an editor keeps the keyboard while you click its
	 * visible surface. CodeMirror cancels the mousedown and focuses its
	 * own hidden <textarea>; we ignored the cancel and focused
	 * `div.CodeMirror-scroll` instead -- focusable only because CodeMirror
	 * puts tabindex="-1" on it -- and since arriving focus drops the
	 * core's caret first, html->focus_type fell back to NONE and every
	 * subsequent key was discarded (`NSKEY core key=8 focus=0`). The
	 * editor on beautifier.io could not be typed into at all. */
	if ((mouse & BROWSER_MOUSE_PRESS_1) &&
	    html->mouse_default_prevented == false)
		html_focus_click(html, pressed);

	/* The handlers (or the focus move, which runs handlers of its own)
	 * replaced the box tree: everything in mas is dangling. Look again
	 * at the same point -- what is under the pointer NOW is what the
	 * default action applies to. */
	if (html->kos_box_generation != gen) {
		extern void nsk_log(const char *);
		char b[96];

		snprintf(b, sizeof(b), "MASREHIT gen=%u->%u at=%d,%d\n",
			 gen, html->kos_box_generation, x, y);
		nsk_log(b);
		res = get_mouse_action_node(html, x, y, &mas);
		if (res != NSERROR_OK) {
			if (pressed != NULL)
				dom_node_unref(pressed);
			return res;
		}
		html_hover_update(html, mas.node);
	}
	if (pressed != NULL)
		dom_node_unref(pressed);

	html_set_button_states(html, mouse, &mas);

	if (mas.scroll.bar) {
		mas.result.status = scrollbar_mouse_status_to_message(
				scrollbar_mouse_action(mas.scroll.bar,
						       mouse,
						       mas.scroll.mouse_x,
						       mas.scroll.mouse_y));
		mas.result.pointer = BROWSER_POINTER_DEFAULT;

	} else if (mas.gadget.control != NULL &&
		   (mas.link.url == NULL ||
		    mas.link.depth <= mas.gadget.depth)) {
		/* The NEARER of the two interactive ancestors takes the
		 * click, which is what the spec's activation target is:
		 * the first element with an activation behaviour walking
		 * outwards from the target.
		 *
		 * Gitea hangs its dropdown menus INSIDE the button that
		 * opens them (`<button class="ui dropdown"><div
		 * class="menu"><a href=...>`), so every item is an <a>
		 * nested in a form control. Handing the click to the
		 * control unconditionally meant "New File"/"Upload
		 * File"/"Apply Patch" did nothing at all: the button has
		 * no form, so there was nothing to submit, and the anchor
		 * beneath it was never followed.
		 *
		 * A control nested inside a link keeps the click, as
		 * before: the link depth is the depth of the <a> that OWNS
		 * the href, not of whichever descendant inherited it, so
		 * `<a><button>` still submits. */
		res = gadget_mouse_action(html, mouse, x, y, &mas);

	} else if ((mas.object != NULL) && (mouse & BROWSER_MOUSE_MOD_2)) {

		if (mouse & BROWSER_MOUSE_DRAG_2) {
			msg_data.dragsave.type = CONTENT_SAVE_NATIVE;
			msg_data.dragsave.content = mas.object;
			content_broadcast(c, CONTENT_MSG_DRAGSAVE, &msg_data);

		} else if (mouse & BROWSER_MOUSE_DRAG_1) {
			msg_data.dragsave.type = CONTENT_SAVE_ORIG;
			msg_data.dragsave.content = mas.object;
			content_broadcast(c, CONTENT_MSG_DRAGSAVE, &msg_data);
		}

		/* \todo should have a drag-saving object msg */

	} else if (mas.object != NULL &&
		   nsvideo_is_video(hlcache_handle_get_content(mas.object)) &&
		   (mouse & BROWSER_MOUSE_CLICK_1)) {
		/* A video has no control bar, so the picture is the button:
		 * play what has stopped, pause what is running. A video that
		 * has played to its end starts again (nsvideo_play rewinds an
		 * ended decoder), which is the whole reason this exists --
		 * otherwise a finished video is a still image with no way
		 * back. Sound-only content DOES have a bar (image/video.c),
		 * and the click's place along it decides between the glyph
		 * and a seek on the track. */
		{
			struct box *ob = mas.object_box;
			int rx = 0, ow = 0;

			if (ob != NULL) {
				rx = x - mas.object_x - ob->padding[LEFT];
				ow = ob->width;
			}
			nsvideo_click(hlcache_handle_get_content(mas.object),
					rx, ow);
		}
		mas.result.action = ACTION_NOSEND;

	} else if (mas.iframe != NULL) {
		/* mas is static, and the iframe's document runs THIS function
		 * for the same event: on return it holds the child's hit test
		 * -- its node, gadget, link. The parent then fired its own DOM
		 * click at that node, i.e. at the element inside the frame, a
		 * second time. reCAPTCHA got two `userverify` POSTs from one
		 * press of VERIFY, the second answer arrived first, and it
		 * said "Cannot contact reCAPTCHA". Put ours back. */
		struct mouse_action_state outer = mas;

		res = iframe_mouse_action(bw, mouse, x, y, &outer);
		mas = outer;

	} else if (mas.html_object.box != NULL) {
		res = html_object_mouse_action(html, bw, mouse, x, y, &mas);

	} else if (mas.link.url != NULL) {
		res = link_mouse_action(html, bw, mouse, x, y, &mas);

	} else {
		res = default_mouse_action(html, bw, mouse, x, y, &mas);

	}
	if (res != NSERROR_OK) {
		return res;
	}

	/* send status and pointer message */
	if (mas.result.action != ACTION_NOSEND) {
		msg_data.explicit_status_text = mas.result.status;
		content_broadcast(c, CONTENT_MSG_STATUS, &msg_data);

		msg_data.pointer = mas.result.pointer;
		content_broadcast(c, CONTENT_MSG_POINTER, &msg_data);
	}

	/* The click handlers are the same hazard as the mousedown ones above:
	 * a handler that asks for geometry forces a synchronous FULL re-box,
	 * and that frees the previous generation of boxes -- the link box,
	 * its nsurl (box->href dies with the box) and its target string
	 * (talloc'd on the box context) with it. wikipedia.org 2026-09-10:
	 * the fundraising banner's `<a href="#" class="frb-iad">` built its
	 * <dialog> in the click handler (`REBOX start sync=1` -> `REBOXFULL`
	 * between `NSDBG click` and `NSDBG navigate`), ACTION_GO then handed
	 * the dead nsurl to browser_window_navigate(): the log shows the url
	 * as `https://www.wikipedia.or(` -- a chunk header written through
	 * the string -- and the NEXT navigation (tiktok.com) freed it a
	 * second time out of loading_parameters, `int3` in _free_r. So take
	 * a reference to the url, a copy of the target and the fragment
	 * verdict now, while the boxes are alive, and use those below. The
	 * form control is safe as it is: html_content::forms owns it, not
	 * the box tree. The node is held for the same reason `pressed` is. */
	if (mas.link.url != NULL) {
		act_url = nsurl_ref(mas.link.url);
		act_frag = mas.link.is_imagemap == false &&
			   link_href_is_fragment(mas.link.box);
		if (mas.link.target != NULL) {
			act_target = strdup(mas.link.target);
		}
	}
	if (mas.node != NULL) {
		clicked = dom_node_ref(mas.node);
	}
	gen = html->kos_box_generation;

	/* fire dom click event -- not for a click that went into an iframe:
	 * the frame's document has had it, and the <iframe> element in this
	 * one gets no click in any other browser. */
	if ((mouse & BROWSER_MOUSE_CLICK_1) && mas.iframe == NULL) {
		dom_node *click_node = html_click_target(html, mas.node);
		struct mouse_dom_event_ctx ectx;
		bool have_ectx = false;
		bool proceed = true;

		/* Held across the handlers AND the activation behaviour below
		 * (a `javascript:` href runs there, not in the dispatch), so
		 * every re-box they ask for goes at the debounce floor. */
		html_kos_user_gesture++;
		gesture = true;

		/* A real button press from the hardware. Marks the point after
		 * which a page is allowed a fresh burst of synthetic clicks --
		 * see the storm cap in HTMLElement.bnd. */
		nsk_user_input_seq++;

		/* Arm the trace BEFORE the dispatch: the handlers this click
		 * runs are exactly what it exists to record. (The line the
		 * budget used to be armed from prints after the dispatch, so
		 * the "show" half of a popup toggle was always missing.) */
		{
			extern int nsk_dom_trace;
			extern int nsk_dom_trace_ever;
			extern int nsk_dom_trace_arm;
			if (nsk_dom_trace_arm) {
				nsk_dom_trace = 3000;
				nsk_dom_trace_ever = 1;
			}
		}

		if ((have_ectx = mouse_dom_ctx_init(&ectx, html, bw,
						    mouse, x, y))) {
			int detail = (mouse & BROWSER_MOUSE_TRIPLE_CLICK) ? 3 :
				     (mouse & BROWSER_MOUSE_DOUBLE_CLICK) ? 2 : 1;

			proceed = mouse_dom_fire(&ectx, corestring_dom_click,
						 click_node, true, true,
						 detail, NULL);
			if (detail > 1) {
				mouse_dom_fire(&ectx, corestring_dom_dblclick,
					       click_node, true, true,
					       detail, NULL);
			}
		}
		if (click_node != NULL) {
			dom_node_unref(click_node);
			click_node = NULL;
		}
		/* The handlers replaced the box tree: every box mas still
		 * points at is freed memory. The deferred actions below run
		 * from act_url/act_target/act_frag and the held node; drop
		 * the box-owned pointers that anything else here would read. */
		if (html->kos_box_generation != gen) {
			extern void nsk_log(const char *);
			char b[96];

			snprintf(b, sizeof(b),
				 "MASREHIT click gen=%u->%u at=%d,%d\n",
				 gen, html->kos_box_generation, x, y);
			nsk_log(b);
			mas.link.box = NULL;
			mas.pe_probe_style = NULL;
		}
		/* Click-path trace, one line per click into the session log.
		 * (It used to go to the ColibriOS debug board as well; that
		 * cost one int-0x40 per character and buried the kernel's own
		 * messages, so the board half is gone.) */
		{
			dom_string *nn = NULL;
			char b[256];

			dom_string *cls = NULL;

			if (mas.node != NULL) {
				dom_node_get_node_name(mas.node, &nn);
				dom_element_get_attribute(mas.node,
						corestring_dom_class, &cls);
			}
			int32_t horph = -1;

			if (mas.pe_probe_style != NULL) {
				css_computed_orphans(mas.pe_probe_style,
						&horph);
			}
			snprintf(b, sizeof(b),
				 "NSDBG click xy=%d,%d node=%s.[%s] "
				 "prevented=%d action=%d "
				 "link=%d imap=%d frag=%d gadget=%d orph=%d\n",
				 x, y,
				 nn ? dom_string_data(nn) : "(null)",
				 cls ? dom_string_data(cls) : "-",
				 proceed ? 0 : 1,
				 (int)mas.result.action,
				 act_url != NULL,
				 mas.link.is_imagemap,
				 act_frag,
				 mas.gadget.control != NULL ?
					(int)mas.gadget.control->type : -1,
				 (int) horph);
			/* Arm the dynamic-DOM trace for the mutations this
			 * click sets off: enough lines to cover one re-box of
			 * a page the size of Gitea's, then it falls silent.
			 * Rebox/paint events stay logged past the budget --
			 * see nsk_dom_trace_ever. */
			{
				extern int nsk_dom_trace;
				extern int nsk_dom_trace_ever;
				extern int nsk_dom_trace_arm;
				if (nsk_dom_trace_arm) {
					nsk_dom_trace = 3000;
					nsk_dom_trace_ever = 1;
				}
			}
			{
				extern void nsk_log(const char *);
				nsk_log(b);
			}
			if (cls != NULL) {
				dom_string_unref(cls);
			}
			if (nn != NULL) {
				dom_string_unref(nn);
			}
		}
		/* A handler that called preventDefault() (or an inline
		 * onclick that returned false) cancels the activation
		 * behaviour of the clicked element. Without this, sites
		 * whose menus hang off <a href="#" onclick="...;return
		 * false"> both open the menu *and* navigate, which reloads
		 * the document and instantly discards the menu. Only honour
		 * this when we actually had a node to dispatch at, since
		 * fire_generic_dom_event() also returns false on internal
		 * DOM failure. */
		if (proceed == false && mas.node != NULL) {
			switch (mas.result.action) {
			case ACTION_GO:
			case ACTION_SUBMIT:
			case ACTION_JS:
				mas.result.action = ACTION_NONE;
				break;
			default:
				break;
			}
		}

		/* The script-free activation behaviours, run at the point the
		 * spec runs them: after the click has been dispatched, and
		 * cancelled by preventDefault() like any other. A form control
		 * inside the label or summary has already taken the click in
		 * the branches above and keeps it. A link does too -- but only
		 * against the labels it sits inside, which is where `stop`
		 * ends the walk; a label nested within the link is nearer the
		 * click than the link is, and still runs. */
		if (proceed) {
			/* The popover half runs first and outside the gadget
			 * gate below: a popover invoker is a <button>, so it
			 * always HAS a form control, and gating on the absence
			 * of one meant the click never reached it. This also
			 * light-dismisses an open menu on a click anywhere
			 * else, which is why it runs even when nothing here
			 * is an invoker. */
			bool popped = html_popover_click(html, mas.node);

			if (popped == false && mas.gadget.control == NULL) {
				html_nojs_activate(html, mas.node,
						   mas.link.box != NULL ?
							mas.link.box->node : NULL,
						   have_ectx ? &ectx : NULL);
			}
		}
	}

	/* deferred actions that can cause this browser_window to be destroyed
	 * and must therefore be done after set_status/pointer
	 */
	switch (mas.result.action) {
	case ACTION_SUBMIT:
		res = form_submit_activated(content_get_url(c),
				  browser_window_find_target(bw,
							     mas.gadget.target,
							     mouse),
				  mas.gadget.control->form,
				  mas.gadget.control);
		break;

	case ACTION_GO:
	{
		enum browser_window_nav_flags nav_flags = BW_NAVIGATE_HISTORY;

		if (act_url == NULL) {
			res = NSERROR_OK;
			break;
		}

		if (act_frag) {
			nav_flags |= BW_NAVIGATE_FRAGMENT;
		}

		res = browser_window_navigate(
				browser_window_find_target(bw,
							   act_target,
							   mouse),
				act_url,
				content_get_url(c),
				nav_flags,
				NULL,
				NULL,
				NULL);
		break;
	}

	case ACTION_JS:
	{
		/* The script body is everything after "javascript:",
		 * percent-decoded. The PATH component alone loses both the
		 * decoding (nsurl escapes '<' to %3C, so a string argument
		 * arrives corrupted) and anything past a '?' or '#'. */
		const char *url_s = act_url != NULL ? nsurl_access(act_url) : "";
		const char *colon = strchr(url_s, ':');
		char *src = NULL;
		size_t srclen = 0;

		if (colon != NULL &&
		    url_unescape(colon + 1, 0, &srclen, &src) == NSERROR_OK) {
			html_exec(c, src, srclen);
			free(src);
		}
		break;
	}

	case ACTION_NOSEND:
	case ACTION_NONE:
		res = NSERROR_OK;
		break;
	}

	if (gesture) {
		html_kos_user_gesture--;
	}

	/* The gesture is over, so the script no longer owns the pointer. This
	 * is the point the release's own defaults have all been decided at;
	 * clearing it any earlier hands them back to the browser halfway
	 * through a gesture the page had cancelled. */
	if (mouse & (BROWSER_MOUSE_CLICK_1 | BROWSER_MOUSE_CLICK_2)) {
		html->mouse_default_prevented = false;
	}

	if (act_url != NULL) {
		nsurl_unref(act_url);
	}
	free(act_target);
	if (clicked != NULL) {
		dom_node_unref(clicked);
	}

	return res;
}


/* exported interface documented in html/interaction.h */
nserror html_mouse_track(struct content *c,
			 struct browser_window *bw,
			 browser_mouse_state mouse,
			 int x, int y)
{
	return html_mouse_action(c, bw, mouse, x, y);
}


/* exported interface documented in html/interaction.h */
nserror
html_mouse_action(struct content *c,
		  struct browser_window *bw,
		  browser_mouse_state mouse,
		  int x, int y)
{
	html_content *html = (html_content *)c;
	nserror res;

	/* handle open select menu */
	if (html->visible_select_menu != NULL) {
		return mouse_action_select_menu(html, bw, mouse, x, y);
	}

	/* handle content drag */
	switch (html->drag_type) {
	case HTML_DRAG_SELECTION:
		res = mouse_action_drag_selection(html, bw, mouse, x, y);
		break;

	case HTML_DRAG_SCROLLBAR:
		res = mouse_action_drag_scrollbar(html, bw, mouse, x, y);
		break;

	case HTML_DRAG_TEXTAREA_SELECTION:
	case HTML_DRAG_TEXTAREA_SCROLLBAR:
		res = mouse_action_drag_textarea(html, bw, mouse, x, y);
		break;

	case HTML_DRAG_CONTENT_SELECTION:
	case HTML_DRAG_CONTENT_SCROLL:
		res = mouse_action_drag_content(html, bw, mouse, x, y);
		break;

	case HTML_DRAG_NONE:
		res =  mouse_action_drag_none(html, bw, mouse, x, y);
		break;

	default:
		/* Unknown content related drag type */
		assert(0 && "Unknown content related drag type");
	}

	if (res != NSERROR_OK) {
		NSLOG(netsurf, ERROR, "%s", messages_get_errorcode(res));
	}

	return res;
}


/**
 * Handle keypresses.
 *
 * \param  c	content of type HTML
 * \param  key	The UCS4 character codepoint
 * \return true if key handled, false otherwise
 */
/**
 * Pick the node a keyboard event should be dispatched at.
 *
 * Keyboard events target the focused element, which is what lets a listener
 * bound to an input or textarea see the user's typing at all: dispatching
 * everything at the root element means the event never passes through the
 * field, and `event.target` is the document element rather than the control.
 * Falls back to the root when nothing is focused, so shortcut handlers bound
 * to the document keep working.
 *
 * A focused element that is not a text gadget counts just as much. This named
 * html->focus_node only for HTML_FOCUS_TEXTAREA, so anything focused by
 * script -- a contenteditable region above all -- had every key dispatched at
 * <html> instead. An element is not on the propagation path of an event
 * dispatched at one of its own ancestors, so a listener bound to that region
 * never ran: codemirror.net took no keystroke at all (2026-09-03), while its
 * mouse handlers, which are hit-tested and therefore dispatched at a
 * descendant, worked throughout. Bubbling still carries the event on up to
 * any document-level shortcut handler.
 *
 * \param html The html content the key was delivered to.
 * \return the node to dispatch at, or NULL if there is no box tree yet.
 */
static dom_node *html_keyboard_event_target(html_content *html)
{
	dom_node *focused = html_get_focused_node(html);

	if (focused != NULL) {
		return focused;
	}

	if (html->layout != NULL) {
		return html->layout->node;
	}

	return NULL;
}


static struct textarea *html_node_textarea(dom_node *node);

bool html_keypress(struct content *c, uint32_t key)
{
	html_content *html = (html_content *) c;
	struct selection *sel = html->sel;

	/** \todo
	 * At the moment, the front end interface for keypress only gives
	 * us a UCS4 key value.  This doesn't doesn't have all the information
	 * we need to fill out the event properly.  We don't get to know about
	 * modifier keys, and things like CTRL+C are passed in as
	 * \ref NS_KEY_COPY_SELECTION, a magic value outside the valid Unicode
	 * range.
	 *
	 * We need to:
	 *
	 * 1. Update the front end interface so that both press and release
	 *    events reach the core.
	 * 2. Stop encoding the special keys like \ref NS_KEY_COPY_SELECTION as
	 *    magic values in the front ends, so we just get the events, e.g.:
	 *    1. Press ctrl
	 *    2. Press c
	 *    3. Release c
	 *    4. Release ctrl
	 * 3. Pass all the new info to the DOM KeyboardEvent events.
	 * 5. Rebuild the \ref NS_KEY_COPY_SELECTION values from the info we
	 *    now get given, and use that for the code below this
	 *    \ref fire_dom_keyboard_event call.
	 * 6. Move the code after this \ref fire_dom_keyboard_event call into
	 *    the default action handler for DOM events.
	 */
	/* A script focused a text control BEFORE it had a box -- Monaco
	 * creates its hidden <textarea>, focuses it in the same tick, and
	 * the re-box that builds the widget runs later. At that point
	 * html_set_script_focus_inner() found no widget to hand the caret
	 * to and recorded the node as a plain scripted focus, so
	 * document.activeElement said TEXTAREA while focus_type stayed SELF
	 * and every key was dropped (`NSKEY core ... focus=0`; the editor
	 * took no typing, tests/vscode 2026-09-05). The widget exists by the
	 * time a key arrives, so complete the hand-over now: placing the
	 * caret raises CARET_UPDATE, which is how a text gadget takes the
	 * focus. Same element, so no blur/focus events are due. */
	if (html->focus_type == HTML_FOCUS_SELF && html->script_focus != NULL) {
		struct textarea *late = html_node_textarea(html->script_focus);

		if (late != NULL) {
			dom_node *n = html->script_focus;

			html->script_focus = NULL;
			textarea_set_caret(late, -1);
			dom_node_unref(n);
		}
	}

	{
		dom_node *target = html_keyboard_event_target(html);

		/* TEMPORARY key trace -- co-tree/building.html, where the
		 * fancybox arrows work exactly once. The JS side is proven
		 * healthy (handler bound, $.fancybox.next() advances), and a
		 * document-level listener sees nothing, so the question is
		 * whether the event is dispatched at all and at what. Keys
		 * are rare enough to log unconditionally. */
		{
			extern void nsk_log(const char *);
			char b[192];

			snprintf(b, sizeof(b),
				 "NSKEY core key=%u focus=%d target=%p "
				 "layout=%p jsthread=%p\n",
				 (unsigned)key, (int)html->focus_type,
				 (void *)target, (void *)html->layout,
				 (void *)html->jsthread);
			nsk_log(b);
		}

		if (target != NULL &&
		    fire_dom_keyboard_event(corestring_dom_keydown, target,
				true, true, key, html->jsthread) == false) {
			/* A listener called preventDefault(): the key has no
			 * default action. Text fields whose script handles
			 * Return itself rely on this -- Google's search box
			 * is a <textarea>, where the default action is to
			 * insert a newline, so without honouring the cancel
			 * Return put the caret on a second line instead of
			 * searching. */
			return true;
		}
	}

	/* Ctrl+<printable> is a chord, not text. The frontend now passes
	 * the bare character through (fbtk_keycode_to_ucs4) so the page
	 * sees the keydown with ctrlKey set; a page that binds it cancels
	 * the event above, and one that does not must not find an "s" typed
	 * into its field. The NS_KEY_* specials sit below 0x20, and the
	 * layout-mapped ones above 0x7f, so the plain ASCII band is exactly
	 * the set this concerns. */
	{
		extern void nsk_key_modifier_state(bool *ctrl, bool *shift);
		bool ctrl = false, shift = false;

		nsk_key_modifier_state(&ctrl, &shift);
		if (ctrl && key >= 0x20 && key < 0x7f) {
			return true;
		}
	}

	switch (html->focus_type) {
	case HTML_FOCUS_CONTENT:
		return content_keypress(html->focus_owner.content->object, key);

	case HTML_FOCUS_TEXTAREA: {
		/* Re-resolve: the keydown dispatched above ran the page's own
		 * listeners, and anything they did that reads geometry flushes
		 * a pending re-box synchronously -- so the box this focus named
		 * a few lines ago can already have been retired, along with the
		 * form control the widget hangs off. support.google.com toggles
		 * the search field's class from its key handler and killed the
		 * browser on the first character typed (2026-08-30). */
		struct box *tabox = html_focused_textarea_box(html);

		if (tabox == NULL) {
			{ extern void nsk_log(const char *); static int budget = 20;
			  if (budget > 0) { budget--;
				nsk_log("NSKEY focus box gone\n"); } }
			return false;
		}

		if (box_textarea_keypress(html, tabox, key) == NSERROR_OK) {
			return true;
		} else {
			return false;
		}
	}

	default:
		/* Deal with it below */
		break;
	}

	switch (key) {
	case NS_KEY_COPY_SELECTION:
		selection_copy_to_clipboard(sel);
		return true;

	case NS_KEY_CLEAR_SELECTION:
		selection_clear(sel, true);
		return true;

	case NS_KEY_SELECT_ALL:
		selection_select_all(sel);
		return true;

	case NS_KEY_ESCAPE:
		/* Escape closes the topmost open popover before it does
		 * anything else -- that is the whole of an `auto` popover
		 * dismissal apart from the click-outside handled on the
		 * mouse path. */
		if (html_popover_dismiss_top(html)) {
			return true;
		}
		/* if there's no selection, leave Escape for the caller */
		return selection_clear(sel, true);
	}

	return false;
}


/**
 * Handle key releases: fire the DOM keyup event.
 *
 * There is no editing default action for a release, so this only exists
 * for scripts (games track held keys with keydown/keyup flag pairs).
 *
 * \param  c	content of type HTML
 * \param  key	The UCS4 character codepoint
 * \return true if key handled, false otherwise
 */
bool html_keyup(struct content *c, uint32_t key)
{
	html_content *html = (html_content *) c;
	dom_node *target = html_keyboard_event_target(html);

	if (target != NULL) {
		fire_dom_keyboard_event(corestring_dom_keyup, target,
				true, true, key, html->jsthread);
	}

	return false;
}


/**
 * CSS Scroll Snap 1: does this snap axis apply to the given scrollbar?
 *
 * The block axis is vertical and the inline axis horizontal, which holds for
 * `writing-mode: horizontal-tb` -- the only mode laid out here.
 */
static bool html_snap_axis_active(uint8_t type, bool horizontal)
{
	switch (type) {
	case CSS_SCROLL_SNAP_TYPE_X:
	case CSS_SCROLL_SNAP_TYPE_INLINE:
		return horizontal;
	case CSS_SCROLL_SNAP_TYPE_Y:
	case CSS_SCROLL_SNAP_TYPE_BLOCK:
		return !horizontal;
	case CSS_SCROLL_SNAP_TYPE_BOTH:
		return true;
	}

	return false;
}

/** Candidate search state for one axis */
struct html_snap_axis {
	bool active;		/**< Axis participates in snapping */
	int snapport;		/**< Scrollport size less scroll-padding */
	int lead;		/**< scroll-padding at the start edge */
	int current;		/**< Current scroll offset */
	int best;		/**< Closest snap offset found */
	int best_dist;		/**< Its distance from the current offset */
	bool found;
};

/**
 * Offer one snap area to an axis
 *
 * \param axis   Axis state to update
 * \param align  css_scroll_snap_align_e for this axis
 * \param pos    Position of the snap area within the scroll container
 * \param size   Size of the snap area along the axis
 */
static void html_snap_offer(struct html_snap_axis *axis, uint8_t align,
		int pos, int size)
{
	int offset, dist;

	if (axis->active == false)
		return;

	/* The snapport is the scrollport shrunk by the container's
	 * scroll-padding (CSS Scroll Snap 1, 4.1), so every alignment is
	 * measured from its start edge, `lead` into the scrollport. Telegram
	 * Web A snaps its message list to the end of a sentinel with
	 * `scroll-padding-bottom` set to the composer's height: ignoring it
	 * put the snap point that far short of the bottom, and every script
	 * scroll to the bottom was pulled back up by it. */
	switch (align) {
	case CSS_SCROLL_SNAP_ALIGN_START:
		offset = pos - axis->lead;
		break;
	case CSS_SCROLL_SNAP_ALIGN_CENTER:
		offset = pos + size / 2 - axis->snapport / 2 - axis->lead;
		break;
	case CSS_SCROLL_SNAP_ALIGN_END:
		offset = pos + size - axis->snapport - axis->lead;
		break;
	default:
		return;
	}

	if (size > axis->snapport) {
		/* A snap area larger than the scrollport does not pin the
		 * scroll to one position: any offset that keeps the port
		 * inside the area is a valid resting place (CSS Scroll Snap 1,
		 * section 5.2), so the alignment only matters once the port
		 * has left the area. Otherwise a carousel whose cards are
		 * wider than the rail could never be scrolled within a card.
		 */
		int lo = pos - axis->lead;
		int hi = pos + size - axis->snapport - axis->lead;

		offset = (axis->current < lo) ? lo :
				(axis->current > hi) ? hi : axis->current;
	}

	if (offset < 0)
		offset = 0;

	dist = abs(offset - axis->current);

	if (axis->found == false || dist < axis->best_dist) {
		axis->best = offset;
		axis->best_dist = dist;
		axis->found = true;
	}
}

/**
 * Walk a scroll container's descendants, collecting snap areas
 *
 * \param box  Box to consider
 * \param x    Its position within the scroll container's content
 * \param y    Likewise, vertically
 */
static void html_snap_collect(const css_unit_ctx *ctx, struct box *box,
		int x, int y,
		struct html_snap_axis *horiz, struct html_snap_axis *vert)
{
	struct box *child;

	if (box->style != NULL) {
		uint8_t inl = CSS_SCROLL_SNAP_ALIGN_NONE;
		uint8_t block = css_computed_scroll_snap_align(box->style,
				&inl);

		if (block != CSS_SCROLL_SNAP_ALIGN_NONE ||
				inl != CSS_SCROLL_SNAP_ALIGN_NONE) {
			int w = box->width + box->padding[LEFT] +
					box->padding[RIGHT] +
					box->border[LEFT].width +
					box->border[RIGHT].width;
			int h = box->height + box->padding[TOP] +
					box->padding[BOTTOM] +
					box->border[TOP].width +
					box->border[BOTTOM].width;
			int m[4] = { 0, 0, 0, 0 };
			int side;

			/* The snap area is the border box grown by the
			 * element's scroll-margin (top, right, bottom, left). */
			for (side = 0; side < 4 && ctx != NULL; side++) {
				css_fixed len = 0;
				css_unit unit = CSS_UNIT_PX;

				if (css_computed_scroll_margin(box->style, side,
						&len, &unit) ==
						CSS_SCROLL_MARGIN_SET)
					m[side] = nscss_len2px_pct(box->style,
							ctx, len, unit, 0);
			}

			html_snap_offer(horiz, inl, x - m[3], w + m[3] + m[1]);
			html_snap_offer(vert, block, y - m[0], h + m[0] + m[2]);
		}
	}

	for (child = box->children; child != NULL; child = child->next) {
		/* A nested scroll container scrolls its own contents: their
		 * snap areas belong to it, not to us. */
		if (child->scroll_x != NULL || child->scroll_y != NULL)
			continue;

		html_snap_collect(ctx, child, x + child->x, y + child->y,
				horiz, vert);
	}
}

/* Documented in interaction.h */
void html_scroll_snap(struct box *box)
{
	struct html_snap_axis horiz = { 0 };
	struct html_snap_axis vert = { 0 };
	uint8_t strictness = CSS_SCROLL_SNAP_STRICTNESS_PROXIMITY;
	const css_unit_ctx *ctx = NULL;
	int pad[4] = { 0, 0, 0, 0 };
	struct box *child;
	int side;
	uint8_t type;

	if (box == NULL || box->style == NULL)
		return;

	if (box->scroll_x == NULL && box->scroll_y == NULL)
		return;

	type = css_computed_scroll_snap_type(box->style, &strictness);
	if (type == CSS_SCROLL_SNAP_TYPE_NONE)
		return;

	horiz.snapport = box->width + box->padding[LEFT] +
			box->padding[RIGHT];
	vert.snapport = box->height + box->padding[TOP] + box->padding[BOTTOM];

	horiz.active = box->scroll_x != NULL &&
			html_snap_axis_active(type, true);
	vert.active = box->scroll_y != NULL &&
			html_snap_axis_active(type, false);

	if (horiz.active == false && vert.active == false)
		return;

	/* The content owns the length context; the scrollbar's client data
	 * is the only way back to it from a bare box. */
	{
		struct html_scrollbar_data *sd = scrollbar_get_data(
				box->scroll_y != NULL ? box->scroll_y :
							box->scroll_x);

		if (sd != NULL && sd->c != NULL)
			ctx = &((html_content *) sd->c)->unit_len_ctx;
	}

	/* scroll-padding (top, right, bottom, left) shrinks the snapport.
	 * Percentages are of the scrollport along the same axis. */
	for (side = 0; side < 4 && ctx != NULL; side++) {
		css_fixed len = 0;
		css_unit unit = CSS_UNIT_PX;

		if (css_computed_scroll_padding(box->style, side, &len,
				&unit) == CSS_SCROLL_PADDING_SET)
			pad[side] = nscss_len2px_pct(box->style, ctx, len,
					unit, (side % 2 == 0) ?
					vert.snapport : horiz.snapport);
	}
	vert.lead = pad[0];
	vert.snapport -= pad[0] + pad[2];
	horiz.lead = pad[3];
	horiz.snapport -= pad[3] + pad[1];

	if (horiz.active)
		horiz.current = scrollbar_get_offset(box->scroll_x);
	if (vert.active)
		vert.current = scrollbar_get_offset(box->scroll_y);

	for (child = box->children; child != NULL; child = child->next) {
		if (child->scroll_x != NULL || child->scroll_y != NULL)
			continue;

		html_snap_collect(ctx, child, child->x, child->y,
				&horiz, &vert);
	}

	{
		extern void nsk_log(const char *);
		extern int nsk_log_enabled;
		static int budget = 60;
		char b[160];

		if (nsk_log_enabled && budget > 0) {
			budget--;
			snprintf(b, sizeof(b),
				 "SNAP y cur=%d best=%d found=%d port=%d "
				 "pad=%d,%d strict=%d\n",
				 vert.current, vert.best, (int) vert.found,
				 vert.snapport, pad[0], pad[2],
				 (int) strictness);
			nsk_log(b);
		}
	}

	/* `proximity` only snaps when the scroll already came to rest near a
	 * snap position; `mandatory` always does. Half the scrollport is the
	 * threshold, which is what leaves a carousel free to be scrolled a
	 * card at a time without fighting the drag. */
	if (horiz.found && (strictness == CSS_SCROLL_SNAP_STRICTNESS_MANDATORY ||
			horiz.best_dist * 2 <= horiz.snapport)) {
		scrollbar_set(box->scroll_x, horiz.best, false);
	}

	if (vert.found && (strictness == CSS_SCROLL_SNAP_STRICTNESS_MANDATORY ||
			vert.best_dist * 2 <= vert.snapport)) {
		scrollbar_set(box->scroll_y, vert.best, false);
	}
}


/**
 * Callback for in-page scrollbars.
 */
void html_overflow_scroll_callback(void *client_data,
		struct scrollbar_msg_data *scrollbar_data)
{
	struct html_scrollbar_data *data = client_data;
	html_content *html = (html_content *)data->c;
	struct box *box = data->box;
	union content_msg_data msg_data;
	html_drag_type drag_type;
	union html_drag_owner drag_owner;

	switch(scrollbar_data->msg) {
	case SCROLLBAR_MSG_MOVED:

		/* Where the element is now, so the next re-box can put it
		 * back: the box tree is rebuilt often and the new box's
		 * scrollbar would otherwise start at zero. */
		box_scroll_pos_note(box);

		/* Tell script the box moved. Queued even mid-reflow: the
		 * event is delivered from a timer, not from here, and a
		 * windowed list that misses one never renders the rows the
		 * user just scrolled to.
		 *
		 * ...but not when the move IS that restore: nothing scrolled,
		 * and on a page that re-boxes on a timer a scroll event per
		 * rebuild is both a lie and a bill (tomshardware.com's feed
		 * spends ~2 s in its own scroll handler). */
		if (box->node != NULL && box_scroll_restoring == false) {
			html_fire_element_scroll_event((struct content *)html,
						       box->node);
		}

		if (html->reflowing == true) {
			/* Can't redraw during layout, and it will
			 * be redrawn after layout anyway. */
			break;
		}

		html__redraw_a_box(html, box);
		break;
	case SCROLLBAR_MSG_SCROLL_START:
	{
		struct rect rect = {
			.x0 = scrollbar_data->x0,
			.y0 = scrollbar_data->y0,
			.x1 = scrollbar_data->x1,
			.y1 = scrollbar_data->y1
		};
		drag_type = HTML_DRAG_SCROLLBAR;
		drag_owner.scrollbar = scrollbar_data->scrollbar;
		html_set_drag_type(html, drag_type, drag_owner, &rect);
	}
		break;
	case SCROLLBAR_MSG_SCROLL_FINISHED:
		/* The drag has come to rest: this is the moment CSS Scroll
		 * Snap acts. */
		html_scroll_snap(box);

		drag_type = HTML_DRAG_NONE;
		drag_owner.no_owner = true;
		html_set_drag_type(html, drag_type, drag_owner, NULL);

		msg_data.pointer = BROWSER_POINTER_AUTO;
		content_broadcast(data->c, CONTENT_MSG_POINTER, &msg_data);
		break;
	}
}


/**
 * A scrollbar is about to be destroyed: stop dragging it.
 *
 * The drag owner is a bare pointer to the scrollbar, and nothing cleared it
 * when the box that owns the scrollbar died. web.telegram.org re-boxes the
 * message list while its scrollbar is held, and the next mouse move read
 * scrollbar_get_data() out of freed memory in html_mouse_action().
 */
void html_scrollbar_forget(struct scrollbar *scrollbar)
{
	extern void nsk_log(const char *);
	struct html_scrollbar_data *data;
	html_content *html;
	union html_drag_owner none;

	if (scrollbar == NULL)
		return;
	data = scrollbar_get_data(scrollbar);
	if (data == NULL || data->c == NULL)
		return;
	html = (html_content *) data->c;
	if ((html->drag_type == HTML_DRAG_SCROLLBAR ||
	     html->drag_type == HTML_DRAG_TEXTAREA_SCROLLBAR) &&
	    html->drag_owner.scrollbar == scrollbar) {
		nsk_log("DRAGFORGET scrollbar destroyed mid-drag\n");
		none.no_owner = true;
		html_set_drag_type(html, HTML_DRAG_NONE, none, NULL);
	}
}

/* Documented in html_internal.h */
void html_set_drag_type(html_content *html, html_drag_type drag_type,
		union html_drag_owner drag_owner, const struct rect *rect)
{
	union content_msg_data msg_data;

	assert(html != NULL);

	html->drag_type = drag_type;
	html->drag_owner = drag_owner;

	switch (drag_type) {
	case HTML_DRAG_NONE:
		assert(drag_owner.no_owner == true);
		msg_data.drag.type = CONTENT_DRAG_NONE;
		break;

	case HTML_DRAG_SCROLLBAR:
	case HTML_DRAG_TEXTAREA_SCROLLBAR:
	case HTML_DRAG_CONTENT_SCROLL:
		msg_data.drag.type = CONTENT_DRAG_SCROLL;
		break;

	case HTML_DRAG_SELECTION:
		assert(drag_owner.no_owner == true);
		/* Fall through */
	case HTML_DRAG_TEXTAREA_SELECTION:
	case HTML_DRAG_CONTENT_SELECTION:
		msg_data.drag.type = CONTENT_DRAG_SELECTION;
		break;
	}
	msg_data.drag.rect = rect;

	/* Inform of the content's drag status change */
	content_broadcast((struct content *)html, CONTENT_MSG_DRAG, &msg_data);
}

/* Documented in html_internal.h */
void html_set_focus(html_content *html, html_focus_type focus_type,
		union html_focus_owner focus_owner, bool hide_caret,
		int x, int y, int height, const struct rect *clip)
{
	union content_msg_data msg_data;
	int x_off = 0;
	int y_off = 0;
	struct rect cr;
	dom_node *was_focus;
	bool textarea_lost_focus = html->focus_type == HTML_FOCUS_TEXTAREA &&
			focus_type != HTML_FOCUS_TEXTAREA;

	assert(html != NULL);

	switch (focus_type) {
	case HTML_FOCUS_SELF:
		assert(focus_owner.self == true);
		if (html->focus_type == HTML_FOCUS_SELF)
			/* Don't need to tell anyone anything */
			return;
		break;

	case HTML_FOCUS_CONTENT:
		if (focus_owner.content == NULL)
			return;
		box_coords(focus_owner.content, &x_off, &y_off);
		break;

	case HTML_FOCUS_TEXTAREA:
		/* An owner without a box has nothing to place the caret in;
		 * box_coords() would assert on it. A control's back-pointer can
		 * be empty while its element is still boxed -- see
		 * box_construct_drop_gadget(). */
		if (focus_owner.textarea == NULL)
			return;
		box_coords(focus_owner.textarea, &x_off, &y_off);
		break;
	}

	/* Referenced across the events below, which can drop the last one the
	 * old focus held. Taken after the switch, whose HTML_FOCUS_SELF case
	 * returns without changing anything. */
	was_focus = dom_node_ref(html_get_focused_node(html));

	/* Focus events key off the owning DOM node changing, not the box or
	 * the focus type: a caret update inside the focused textarea comes
	 * through here too, a jump between two text gadgets never leaves
	 * HTML_FOCUS_TEXTAREA, and a rebox (e.g. script mutating the input's
	 * class from an input handler) recreates the box — and its widget —
	 * for the same element. Firing blur on that recreation loses focus
	 * mid-keystroke: React blur handlers reset the field and every typed
	 * character is wiped as it lands. */
	{
		/* The box that HAD the focus is re-resolved from its element:
		 * the cached pointer can name a box a re-box retired, and
		 * reaching through that for the gadget is a read of freed
		 * memory. The element is taken from the anchor for the same
		 * reason -- and it stays valid even when the box is gone, so
		 * blur still fires at the right place. */
		struct box *lost = html_focused_textarea_box(html);
		struct box *got = (focus_type == HTML_FOCUS_TEXTAREA) ?
				focus_owner.textarea : NULL;
		dom_node *lost_node = (html->focus_type == HTML_FOCUS_TEXTAREA) ?
				html->focus_node : NULL;
		dom_node *got_node = (got != NULL && got->gadget != NULL) ?
				(dom_node *)got->gadget->node : NULL;

		/* A caret update from the field that already holds the core
		 * focus (a re-box recreates its widget) is not focus arriving:
		 * it must not blur what element.focus() moved to since. Monaco
		 * focuses its context menu, its hidden <textarea> is re-boxed,
		 * and the blur closed the menu the moment it opened. A real
		 * click on the field goes through html_focus_click(). */
		bool refresh = got_node != NULL && got_node == lost_node &&
				html->script_focus != NULL &&
				html->script_focus != got_node;

		if (refresh) {
			hide_caret = true;
		}

		/* Commit the new focus BEFORE dispatching, so that a listener
		 * re-entering this function sees where the focus already is.
		 *
		 * These two used to be assigned after the block. Every event
		 * below runs its JS listeners synchronously, and a listener
		 * that touches the caret again -- gitea's clone field calls
		 * select() from its own focus handler -- came back in here
		 * still reading the OLD owner, so `lost_node != got_node` was
		 * true a second time and fired focus again. That recursed
		 * until duktape's callstack limit threw, and the unwind (one
		 * restyle and one re-box request per level) is what the
		 * browser spent minutes on: a growing run of `JSEVENT slow
		 * type=[focus]` with `REBOXREQ pending=1` between the lines
		 * (2026-08-15). Nothing below this point reads html->focus_*;
		 * they all use the locals. */
		html->focus_type = focus_type;
		html->focus_owner = focus_owner;

		/* Move the anchor with them. Everything below, and every later
		 * use of the focus, resolves the box from this node rather than
		 * from the box pointer just stored. */
		if (html->focus_node != got_node) {
			dom_node *stale_anchor = html->focus_node;

			html->focus_node = (got_node != NULL) ?
					dom_node_ref(got_node) : NULL;
			if (stale_anchor != NULL) {
				dom_node_unref(stale_anchor);
			}
		}

		/* A real focus arriving anywhere supersedes whatever
		 * element.focus() last pointed at, and that element has to
		 * hear about losing it. */
		if (!refresh && got_node != NULL && html->script_focus != NULL &&
		    html->script_focus != got_node) {
			dom_node *stale = html->script_focus;

			html->script_focus = NULL;
			fire_generic_dom_event(corestring_dom_blur,
					stale, false, false);
			fire_generic_dom_event(corestring_dom_focusout,
					stale, true, false);
			dom_node_unref(stale);
		}

		if (lost_node != got_node) {
			if (lost != NULL && lost->gadget != NULL) {
				form_gadget_blur(lost->gadget);
			}
			if (lost_node != NULL) {
				fire_generic_dom_event(corestring_dom_blur,
						lost_node, false, false);
				fire_generic_dom_event(corestring_dom_focusout,
						lost_node, true, false);
			}
			if (got_node != NULL) {
				fire_generic_dom_event(corestring_dom_focus,
						got_node, false, false);
				fire_generic_dom_event(corestring_dom_focusin,
						got_node, true, false);
			}
		}
	}

	/* html->focus_type/focus_owner were committed above, before the events
	 * were dispatched. */

	if (textarea_lost_focus) {
		msg_data.caret.type = CONTENT_CARET_REMOVE;
	} else if (focus_type != HTML_FOCUS_SELF && hide_caret) {
		msg_data.caret.type = CONTENT_CARET_HIDE;
	} else {
		if (clip != NULL) {
			cr = *clip;
			cr.x0 += x_off;
			cr.y0 += y_off;
			cr.x1 += x_off;
			cr.y1 += y_off;
		}

		msg_data.caret.type = CONTENT_CARET_SET_POS;
		msg_data.caret.pos.x = x + x_off;
		msg_data.caret.pos.y = y + y_off;
		msg_data.caret.pos.height = height;
		msg_data.caret.pos.clip = (clip == NULL) ? NULL : &cr;
	}

	/* Inform of the content's drag status change */
	content_broadcast((struct content *)html, CONTENT_MSG_CARET, &msg_data);

	/* A field gaining or losing the caret is a change of `:focus` too. */
	html_focus_restyle(html, was_focus, html_get_focused_node(html));
	dom_node_unref(was_focus);

	/* And a focus arriving on an element that is already
	 * visibility:hidden must not stick -- schedule the fixup rule to
	 * look at the new owner. See html_focus_fixup_cb(). */
	guit->misc->schedule(0, html_focus_fixup_cb, html);
}


/**
 * The text gadget behind an element, if it has one.
 *
 * Only these can hold the core's own focus, because only these own a caret.
 */
static struct textarea *html_node_textarea(dom_node *node)
{
	struct box *box = box_for_node(node);

	if (box == NULL || box->gadget == NULL) {
		return NULL;
	}

	if (box->gadget->type != GADGET_TEXTAREA &&
	    box->gadget->type != GADGET_TEXTBOX &&
	    box->gadget->type != GADGET_PASSWORD) {
		return NULL;
	}

	return box->gadget->data.text.ta;
}


/* Documented in interaction.h */
bool html_script_file_gadget_click(html_content *html, dom_node *node)
{
	struct form_control *control;
	union content_msg_data msg_data;
	dom_string *type = NULL;
	dom_html_element_type tag_type;
	bool is_file;

	if (html == NULL || node == NULL) {
		return false;
	}

	/* Settle the cheap question first.  This runs for every synthetic
	 * click on the page, and html_forms_get_control_for_node() below
	 * walks every form's control list -- and BUILDS a control when it
	 * finds none, which must not happen for a <div>. */
	if (dom_html_element_get_tag_type((dom_html_element *)node,
					  &tag_type) != DOM_NO_ERR ||
	    tag_type != DOM_HTML_ELEMENT_TYPE_INPUT) {
		return false;
	}

	if (dom_element_get_attribute((dom_element *)node,
				      corestring_dom_type,
				      &type) != DOM_NO_ERR || type == NULL) {
		return false;
	}
	is_file = dom_string_caseless_lwc_isequal(type, corestring_lwc_file);
	dom_string_unref(type);

	if (is_file == false) {
		return false;
	}

	/* Not box->gadget: the input that carries an upload is usually
	 * display:none or a zero-opacity shim, and the first of those has no
	 * box.  Asking the forms layer keeps a control that box construction
	 * never built (and registers it with its form, so what the user picks
	 * is submitted with everything else). */
	control = html_forms_get_control_for_node(html, node);
	if (control == NULL || control->type != GADGET_FILE ||
	    form_control_disabled(control)) {
		return false;
	}

	msg_data.gadget_click.gadget = control;
	content_broadcast((struct content *)html, CONTENT_MSG_GADGETCLICK,
			  &msg_data);

	return true;
}


/* Documented in interaction.h */
dom_node *html_get_focused_node(html_content *html)
{
	if (html == NULL) {
		return NULL;
	}

	/* Read the anchor, not the box: the box may belong to a superseded
	 * generation, and reaching through it for the element is exactly the
	 * use-after-free html_content::focus_node exists to avoid. */
	/* element.focus() on anything else hides the field's caret but
	 * leaves the core focus on it; the scripted focus is the newer one.
	 * A real focus on a field clears script_focus (html_set_focus(),
	 * html_focus_click()). */
	if (html->script_focus != NULL) {
		return html->script_focus;
	}

	if (html->focus_type == HTML_FOCUS_TEXTAREA &&
	    html->focus_node != NULL) {
		return html->focus_node;
	}

	return NULL;
}


/* Documented in interaction.h -- the WHATWG focus fixup rule, scheduled
 * from the tail of a reformat.
 *
 * An element that is no longer being rendered is not a focusable area, so
 * a browser blurs it; ours kept the focus. Google Sheets is where that
 * shows: on a view-only spreadsheet the inline-rename title <input> starts
 * out click-focusable, and the widget only learns the document is
 * read-only when the model arrives -- minutes into our load, seconds into
 * Chrome's. A click on the title in that window focuses the input (its
 * focus handler hides the measuring label over it), and when the widget
 * then sets `visibility:hidden` on the input, only its blur handler would
 * bring the label back. Chrome delivers that blur through this rule; we
 * left the focus sitting on the invisible input and the document title
 * stayed blank until something else was clicked (2026-09-01, F8 dump:
 * label hidden inline, input matching :focus).
 *
 * Only the visibility:hidden case is acted on. An element with no box is
 * indistinguishable here from one the incremental conversion has not
 * reached yet, and blurring a script-focused element for merely not being
 * boxed YET would break pages that focus first and render second. */
void html_focus_fixup_cb(void *pw)
{
	html_content *html = pw;
	dom_node *node;
	struct box *box;

	node = html_get_focused_node(html);
	if (node == NULL) {
		return;
	}

	box = box_for_node(node);
	if (box == NULL || box->style == NULL ||
	    css_computed_visibility(box->style) != CSS_VISIBILITY_HIDDEN) {
		return;
	}

	{
		extern void nsk_log(const char *);
		static int budget = 20;

		if (budget > 0) {
			char nb[80], b[120];

			budget--;
			html_focus_describe(node, nb, sizeof nb);
			snprintf(b, sizeof b, "FOCUSFIXUP blur %s\n", nb);
			nsk_log(b);
		}
	}

	if (html->script_focus == node) {
		/* Fires blur/focusout at the element on its way out. */
		html_set_script_focus(html, NULL);
		return;
	}

	if (html->focus_type == HTML_FOCUS_TEXTAREA) {
		/* The same call a click on empty page makes: blurs the
		 * gadget, fires blur/focusout at the field, removes the
		 * caret and commits SELF. (Merely dropping the caret with
		 * textarea_set_caret(-1) does none of the focus half -- the
		 * first cut looped on that.) */
		union html_focus_owner fo = { .self = true };

		html_set_focus(html, HTML_FOCUS_SELF, fo, true, 0, 0, 0,
				NULL);
	}
}

/* Documented in interaction.h */
struct box *html_focused_textarea_box(html_content *html)
{
	struct box *box;

	if (html == NULL || html->focus_type != HTML_FOCUS_TEXTAREA ||
	    html->focus_node == NULL) {
		return NULL;
	}

	box = box_for_node(html->focus_node);
	if (box == NULL || box->gadget == NULL ||
	    box->gadget->box != box || box->gadget->html != html ||
	    box->gadget->node != html->focus_node) {
		/* The element lost its box (display:none, removed from the
		 * document) or the box no longer carries its control. There is
		 * nowhere for the caret to be. */
		return NULL;
	}

	if (box->gadget->type != GADGET_TEXTAREA &&
	    box->gadget->type != GADGET_TEXTBOX &&
	    box->gadget->type != GADGET_PASSWORD) {
		/* A script retyped the input under the focus (input.type =
		 * 'checkbox'); the widget is gone with the old control. */
		return NULL;
	}

	if (box->gadget->data.text.ta == NULL) {
		return NULL;
	}

	/* And still in the tree. The node -> box mapping is rewritten by
	 * whichever conversion boxes the element next, so an element REMOVED
	 * from the document is never reconverted and keeps its last box: live
	 * memory, correct-looking gadget, but unlinked from the layout and
	 * laid out by nothing. */
	{
		struct box *up;

		for (up = box; up->parent != NULL; up = up->parent)
			;
		if (up != html->layout) {
			return NULL;
		}
	}

	/* Refresh the cache for the paths that still read it straight (caret
	 * placement, the redraw's caret rectangle, tab cycling). */
	html->focus_owner.textarea = box;

	return box;
}


/**
 * Is this element focusable by a click?
 *
 * The spec's "interactive content" set, plus anything the page has put into
 * the tab order itself. A negative `tabindex` keeps an element out of the tab
 * ORDER but still allows the focus to be given to it; only the absence of the
 * attribute on a non-interactive element rules it out.
 *
 * An editable region is focusable too, and that is not a nicety: it is where
 * the keyboard has to arrive for anything to be typed into it, and what
 * document.activeElement must name for the editing default actions to find
 * it. Nothing else would give it the focus -- the core only tracks focus for
 * what it can put its own caret in (a text gadget), and the script slot is
 * set by element.focus(), which a page with a plain <div contenteditable>
 * never calls. An editor that focuses its own content div (CodeMirror does)
 * is unaffected: it cancels the mousedown, so this path does not run at all.
 */
static bool html_node_is_click_focusable(dom_node *n)
{
	dom_html_element_type tag_type;
	dom_string *value = NULL;
	bool has = false;

	if (dom_element_get_attribute((dom_element *)n,
			corestring_dom_contenteditable, &value) == DOM_NO_ERR &&
			value != NULL) {
		const char *s = (const char *)dom_string_data(value);
		size_t len = dom_string_byte_length(value);
		bool on = (len == 0) ||
			  (len == 4 && strncasecmp(s, "true", 4) == 0);

		dom_string_unref(value);
		value = NULL;
		if (on) {
			return true;
		}
	}

	if (dom_element_has_attribute((dom_element *)n,
			corestring_dom_tabindex, &has) == DOM_NO_ERR && has) {
		/* `tabindex=""` is not a tab index at all. */
		if (dom_element_get_attribute((dom_element *)n,
				corestring_dom_tabindex, &value) == DOM_NO_ERR &&
				value != NULL) {
			bool empty = (dom_string_length(value) == 0);

			dom_string_unref(value);
			if (empty == false)
				return true;
		} else {
			return true;
		}
	}

	if (dom_html_element_get_tag_type((dom_html_element *)n,
			&tag_type) != DOM_NO_ERR) {
		return false;
	}

	switch (tag_type) {
	case DOM_HTML_ELEMENT_TYPE_A:
	case DOM_HTML_ELEMENT_TYPE_AREA:
		dom_element_has_attribute((dom_element *)n,
				corestring_dom_href, &has);
		return has;

	case DOM_HTML_ELEMENT_TYPE_BUTTON:
	case DOM_HTML_ELEMENT_TYPE_INPUT:
	case DOM_HTML_ELEMENT_TYPE_SELECT:
	case DOM_HTML_ELEMENT_TYPE_TEXTAREA:
		dom_element_has_attribute((dom_element *)n,
				corestring_dom_disabled, &has);
		return !has;

	default:
		return false;
	}
}

/**
 * The element a click on \a node gives the focus to, or NULL for none.
 *
 * The focus lands on the nearest focusable ANCESTOR, not on whatever the
 * pointer happened to hit: the hit is usually a text node or an image inside
 * the thing the page made focusable.
 *
 * \return a new reference, or NULL
 */
static dom_node *html_focus_target_for_click(dom_node *node)
{
	dom_node *n = dom_node_ref(node);
	int depth = 0;

	while (n != NULL && depth++ < 256) {
		dom_node_type type = DOM_ELEMENT_NODE;
		dom_node *parent = NULL;

		if (dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE &&
		    html_node_is_click_focusable(n)) {
			return n;
		}

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR)
			parent = NULL;
		dom_node_unref(n);
		n = parent;
	}

	dom_node_unref(n);

	return NULL;
}

/**
 * Move the input focus to what a click at \a node hit, and restyle.
 *
 * This is what makes `:focus` and `:focus-within` follow the pointer. Without
 * it the focus only ever moved for a text field or a script's focus() call,
 * so a page whose menu is a `tabindex` span opened by `:focus-within` --
 * kolibrios.org's language switcher -- had no way to open at all.
 */
static void html_focus_click(html_content *html, dom_node *node)
{
	dom_node *target = (node == NULL) ? NULL :
			html_focus_target_for_click(node);

	if (target != html_get_focused_node(html)) {
		/* Clicking nothing focusable clears only a focus this path (or
		 * a script) set. A text field's caret focus is the core's, and
		 * default_mouse_action() drops it on its own terms -- doing it
		 * here as well blurs the field before its own click handler
		 * has run. */
		if (target != NULL || html->script_focus != NULL) {
			/* Restyles on its own. */
			html_set_script_focus(html, target);
		}
	}

	dom_node_unref(target);
}

static void html_set_script_focus_inner(html_content *html, dom_node *node)
{
	struct textarea *ta;
	dom_node *stale;

	/* Drop the core's caret first, whichever kind of focus is arriving.
	 * This runs html_set_focus(), which fires blur/focusout on the field
	 * that had it -- so the ordering scripts see is the specified one:
	 * the old element is blurred before the new one is focused. */
	{
		struct box *tabox = html_focused_textarea_box(html);

		if (tabox != NULL) {
			textarea_set_caret(tabox->gadget->data.text.ta, -1);
		}
	}

	stale = html->script_focus;
	html->script_focus = NULL;
	if (stale != NULL) {
		fire_generic_dom_event(corestring_dom_blur, stale,
				false, false);
		fire_generic_dom_event(corestring_dom_focusout, stale,
				true, false);
		dom_node_unref(stale);
	}

	if (node == NULL) {
		return;
	}

	/* A text field gets the real thing: placing the caret runs back
	 * through html_set_focus(), which fires focus/focusin for us. */
	ta = html_node_textarea(node);
	if (ta != NULL) {
		textarea_set_caret(ta, 0);
		return;
	}

	html->script_focus = node;
	dom_node_ref(node);
	fire_generic_dom_event(corestring_dom_focus, node, false, false);
	fire_generic_dom_event(corestring_dom_focusin, node, true, false);
}

/**
 * Describe a node for the FOCUSTRACE lines below: <TAG cls=[...]>.
 */
static void html_focus_describe(dom_node *node, char *buf, size_t len)
{
	dom_string *tag = NULL;
	dom_string *cls = NULL;

	if (node == NULL) {
		snprintf(buf, len, "(none)");
		return;
	}

	dom_node_get_node_name(node, &tag);
	dom_element_get_attribute(node, corestring_dom_class, &cls);
	snprintf(buf, len, "<%.20s cls=[%.40s]>",
		 tag != NULL ? dom_string_data(tag) : "?",
		 cls != NULL ? dom_string_data(cls) : "");
	if (tag != NULL)
		dom_string_unref(tag);
	if (cls != NULL)
		dom_string_unref(cls);
}

/**
 * Nesting depth of script-driven focus changes.
 *
 * element.focus() fires focus/focusin synchronously, so a listener that
 * focuses something else re-enters this function from inside the dispatch.
 * Two elements handing the focus back and forth then recurse without bound:
 * one native frame and one duktape call frame per hop, until duktape's
 * callstack limit throws (the "[cannot convert to string]" RangeError, whose
 * own stacktrace cannot be built at that depth) -- and the unwind is worse
 * than the descent, because every level restyles and schedules a re-box on
 * the way out. gitea's "Tea CLI" clone dropdown did exactly this and the
 * browser sat there for minutes (2026-08-15).
 */
static unsigned int html_script_focus_depth;
#define HTML_SCRIPT_FOCUS_MAX_DEPTH 8

/* Documented in interaction.h */
bool html_node_unrendered_for_focus(html_content *html, dom_node *node)
{
	dom_document *doc = NULL;
	dom_element *root = NULL;
	dom_html_element_type tag = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
	bool laid_out;

	if (html == NULL || node == NULL || html->layout == NULL)
		return false;

	/* AREA and OPTION are focusable without boxes of their own. */
	if (dom_html_element_get_tag_type(node, &tag) == DOM_NO_ERR &&
	    (tag == DOM_HTML_ELEMENT_TYPE_AREA ||
	     tag == DOM_HTML_ELEMENT_TYPE_OPTION))
		return false;

	/* A dialog that drops display:none and focuses its field at once
	 * has its box only after the pending re-box. */
	html_css_flush_pending_styles(html);
	html_kos_flush_reconvert_style(html);

	if (box_for_node(node) != NULL)
		return false;

	/* No box only means "not rendered" once the document has boxes. */
	if (dom_node_get_owner_document(node, &doc) != DOM_NO_ERR ||
	    doc == NULL)
		return false;
	if (dom_document_get_document_element(doc, &root) != DOM_NO_ERR)
		root = NULL;
	dom_node_unref(doc);
	if (root == NULL)
		return false;
	laid_out = box_for_node((dom_node *) root) != NULL;
	dom_node_unref(root);
	if (!laid_out)
		return false;

	/* Detached nodes are not focusable either, but say so only for
	 * nodes in this document's tree. */
	{
		dom_node *n = dom_node_ref(node);

		while (n != NULL) {
			dom_node *p = NULL;
			dom_node_type t;

			if (dom_node_get_node_type(n, &t) == DOM_NO_ERR &&
			    t == DOM_DOCUMENT_NODE) {
				dom_node_unref(n);
				return true;
			}
			if (dom_node_get_parent_node(n, &p) != DOM_NO_ERR)
				p = NULL;
			dom_node_unref(n);
			n = p;
		}
	}

	return false;
}

/* Documented in interaction.h */
void html_set_script_focus(html_content *html, dom_node *node)
{
	dom_node *was;

	if (html == NULL) {
		return;
	}

	if (node != NULL && node == html_get_focused_node(html)) {
		/* Already focused: focus() is specified to be a no-op, and
		 * re-firing the events here would double up every handler. */
		return;
	}

	{ extern void nsk_log(const char *);
	  static int budget = 60;

	  if (budget > 0) {
		char nb[80], fb[80], b[220];

		budget--;
		html_focus_describe(node, nb, sizeof nb);
		html_focus_describe(html_get_focused_node(html), fb, sizeof fb);
		snprintf(b, sizeof b,
			 "FOCUSTRACE depth=%u to=%s from=%s\n",
			 html_script_focus_depth, nb, fb);
		nsk_log(b);
	  } }

	if (html_script_focus_depth >= HTML_SCRIPT_FOCUS_MAX_DEPTH) {
		/* Refuse the hop rather than recurse. The focus stays where the
		 * last accepted call put it, which is what a focus trap fighting
		 * itself would have settled on anyway. */
		extern void nsk_log(const char *);
		static int budget = 5;

		if (budget > 0) {
			budget--;
			nsk_log("FOCUSTRACE refused (max depth)\n");
		}
		return;
	}

	/* Referenced: the blur below drops the reference the focus held. */
	was = dom_node_ref(html_get_focused_node(html));

	html_script_focus_depth++;
	html_set_script_focus_inner(html, node);
	html_script_focus_depth--;

	/* TEMPORARY (beautifier.io editor takes no keys): the press is
	 * cancelled now and CodeMirror focuses its hidden <textarea>, yet
	 * html->focus_type stays NONE and every key is dropped -- and the
	 * FOCUSTRACE above reports from=(none) each time, so nothing the
	 * previous call did survived. This says which half failed: a text
	 * gadget hands the focus over by placing the caret, which comes back
	 * through html_set_focus(); anything else is recorded directly.
	 *
	 *   ta=1 type=2 -> focus was established here and is lost afterwards
	 *   ta=1 type=0 -> the caret was placed but raised no CARET_UPDATE
	 *   ta=0        -> the node has no text gadget (no box, or no widget)
	 */
	{
		extern void nsk_log(const char *);
		static int budget = 200;

		if (budget > 0) {
			struct box *b = (node == NULL) ? NULL :
					box_for_node(node);
			char s[160];

			budget--;
			snprintf(s, sizeof s,
				 "FOCUSDONE ta=%d type=%d box=%p gadget=%p "
				 "gtype=%d script=%p\n",
				 (int)(node != NULL &&
				       html_node_textarea(node) != NULL),
				 (int)html->focus_type,
				 (void *)b,
				 (void *)(b != NULL ? b->gadget : NULL),
				 (int)(b != NULL && b->gadget != NULL ?
				       b->gadget->type : -1),
				 (void *)html->script_focus);
			nsk_log(s);
		}
	}

	/* `:focus` and `:focus-within` moved with it. Cheap when no sheet
	 * mentions either -- the re-selected styles come back identical and
	 * the walk stops at the first element. */
	html_focus_restyle(html, was, html_get_focused_node(html));
	dom_node_unref(was);
}


/* Documented in html_internal.h */
void html_set_selection(html_content *html, html_selection_type selection_type,
		union html_selection_owner selection_owner, bool read_only)
{
	union content_msg_data msg_data;
	struct box *box;
	bool changed = false;
	bool same_type = html->selection_type == selection_type;

	assert(html != NULL);

	if ((selection_type == HTML_SELECTION_NONE &&
			html->selection_type != HTML_SELECTION_NONE) ||
			(selection_type != HTML_SELECTION_NONE &&
			html->selection_type == HTML_SELECTION_NONE))
		/* Existance of selection has changed, and we'll need to
		 * inform our owner */
		changed = true;

	/* Clear any existing selection */
	if (html->selection_type != HTML_SELECTION_NONE) {
		switch (html->selection_type) {
		case HTML_SELECTION_SELF:
			if (same_type)
				break;
			selection_clear(html->sel, true);
			break;
		case HTML_SELECTION_TEXTAREA:
			if (same_type && html->selection_owner.textarea ==
					selection_owner.textarea)
				break;
			box = html->selection_owner.textarea;
			textarea_clear_selection(box->gadget->data.text.ta);
			break;
		case HTML_SELECTION_CONTENT:
			if (same_type && html->selection_owner.content ==
					selection_owner.content)
				break;
			box = html->selection_owner.content;
			content_clear_selection(box->object);
			break;
		default:
			break;
		}
	}

	html->selection_type = selection_type;
	html->selection_owner = selection_owner;

	if (!changed)
		/* Don't need to report lack of change to owner */
		return;

	/* Prepare msg */
	switch (selection_type) {
	case HTML_SELECTION_NONE:
		assert(selection_owner.none == true);
		msg_data.selection.selection = false;
		break;
	case HTML_SELECTION_SELF:
		assert(selection_owner.none == false);
		/* fall through */
	case HTML_SELECTION_TEXTAREA:
	case HTML_SELECTION_CONTENT:
		msg_data.selection.selection = true;
		break;
	default:
		break;
	}
	msg_data.selection.read_only = read_only;

	/* Inform of the content's selection status change */
	content_broadcast((struct content *)html, CONTENT_MSG_SELECTION,
			&msg_data);
}
