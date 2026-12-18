/*
 * Copyright 2005-2007 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2003 Phil Mellor <monkeyson@users.sourceforge.net>
 * Copyright 2005 John M Bell <jmb202@ecs.soton.ac.uk>
 * Copyright 2008 Michael Drake <tlsa@netsurf-browser.org>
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
 * implementation of box tree manipulation.
 */


#include "utils/errors.h"
#include "utils/corestrings.h"
#include "utils/talloc.h"
#include "utils/nsurl.h"
#include "netsurf/types.h"
#include "netsurf/mouse.h"
#include "netsurf/bitmap.h"
#include "desktop/gui_internal.h"
#include "desktop/scrollbar.h"
#include "desktop/frames.h"

#include "html/private.h"
#include "html/form_internal.h"
#include "html/interaction.h"
#include "html/box.h"
#include "html/box_manipulate.h"
#include "html/layout_internal.h"
#include "html/box_inspect.h"
#include "netsurf/content.h"

#include "kolibrios/offscreen.h"

/* interaction.c; kept out of the headers so no stale object misses it. */
void html_scrollbar_forget(struct scrollbar *scrollbar);


/**
 * Destructor for box nodes which own styles
 *
 * \param b The box being destroyed.
 * \return 0 to allow talloc to continue destroying the tree.
 */
static int box_talloc_destructor(struct box *b)
{
	struct html_scrollbar_data *data;

	/* NOT the gadget. A form control is owned by html_content::forms,
	 * outlives any one box tree on purpose (html_forms_get_control_for_node
	 * hands the SAME control to each rebuild so the user's typing and
	 * selection survive), and html_destroy() frees the whole form list
	 * BEFORE it frees the box context. Freeing it here was a double free
	 * on every navigation away from a page with a form -- crash in
	 * __free_r under form_free_control under this function, 2026-09-09.
	 * box_free_box() may still do it, because that one runs only when
	 * something removes a box from a LIVE tree. The stale back-pointer a
	 * dying box would leave in control->box is retired by
	 * box_retire_gadgets() instead, on the one path where the control is
	 * certain to still be there. */

	if ((b->flags & STYLE_OWNED) && b->style != NULL) {
		css_computed_style_destroy(b->style);
		b->style = NULL;
	}

	if (b->styles != NULL) {
		css_select_results_destroy(b->styles);
		b->styles = NULL;
	}

	/* A CLONE shares the original's pointer and must not free it. */
	if (b->table_cols != NULL && !(b->flags & CLONE)) {
		struct box_table_cols *tc = b->table_cols;
		unsigned int i;

		for (i = 0; i < tc->nkeep; i++)
			css_select_results_destroy(tc->keep[i]);
		free(tc->keep);
		free(tc->col);
		free(tc->group);
		free(tc->group_start);
		free(tc->group_end);
		free(tc);
		b->table_cols = NULL;
	}

	if (b->href != NULL)
		nsurl_unref(b->href);

	if (b->id != NULL) {
		lwc_string_unref(b->id);
	}

	if (b->node != NULL) {
		void *mapped = NULL;

		/* The node -> box mapping is written when an element's box
		 * is built (box_construct_element) and overwritten when it
		 * is built again -- but an element that is NOT built again
		 * kept it. A full re-box frees the whole previous box
		 * context, and every element a script had removed from the
		 * DOM in the meantime, or that simply produced no box this
		 * time, then mapped to freed memory. box_for_node() handed
		 * that out to whoever asked: the hover walk restyled it as a
		 * live box, installed fresh select results into whatever the
		 * allocator had since put there, and nytimes.com died in
		 * css_select_results_destroy() on a "results block" whose
		 * slot held the integer 4 (2026-09-06). The same stale read
		 * fed CSSOM-view measurements of removed elements.
		 *
		 * So a box's death retires the mapping that names it -- only
		 * that one: on a full re-box the new tree has usually
		 * written its own box over it already, and that one must
		 * stay. */
		if (dom_node_get_user_data(b->node,
				corestring_dom___ns_key_box_node_data,
				&mapped) == DOM_NO_ERR && mapped == b) {
			void *old = NULL;

			dom_node_set_user_data(b->node,
					corestring_dom___ns_key_box_node_data,
					NULL, NULL, &old);
		}
		dom_node_unref(b->node);
	}

	if (b->scroll_x != NULL) {
		html_scrollbar_forget(b->scroll_x);
		data = scrollbar_get_data(b->scroll_x);
		scrollbar_destroy(b->scroll_x);
		free(data);
	}

	if (b->scroll_y != NULL) {
		html_scrollbar_forget(b->scroll_y);
		data = scrollbar_get_data(b->scroll_y);
		scrollbar_destroy(b->scroll_y);
		free(data);
	}

	/* The two offscreen rasters a box owns. box_free_box() releases them
	 * too, but that runs only when something removes a box from a LIVE
	 * tree -- box_normalise(). Every other death is a talloc_free(), of
	 * the box or of the whole box context, and comes through here: which
	 * is to say almost all of them, including every box the incremental
	 * re-box replaces. So these leaked, and they are not small.
	 *
	 * docs.google.com on 2026-08-31: a <div class="docs-icon"> whose
	 * padding box is 10000x338 (a sprite sheet used 20x20) takes a
	 * 13.2 MB blended-background raster, and the sheet re-boxes it on
	 * every menu open. Fifteen of them were live and orphaned when the
	 * browser was killed -- 192 MB of the 627 MB it held, and the direct
	 * cause of an out-of-memory page fault inside __malloc_r that took
	 * the taskbar and Eolite down with it.
	 *
	 * Retired rather than destroyed, for the reason redraw.c retires
	 * them: a re-box can be reached from inside a redraw, and the
	 * knockout plotter may still hold the pointer.
	 *
	 * Not gated on CLONE, unlike everything box_free_box() releases. A
	 * clone shares its original's gadget and styles but never its
	 * rasters -- layout.c nulls both when it splits a box -- so a clone
	 * that goes on to build its own owns it outright, and gating would
	 * leak exactly those.
	 */
	if (b->blend_bg != NULL) {
		nsk_bitmap_retire(b->blend_bg);
		b->blend_bg = NULL;
	}
	if (b->mask_fill != NULL) {
		nsk_bitmap_retire(b->mask_fill);
		b->mask_fill = NULL;
	}

	return 0;
}


/* Exported function documented in html/box.h */
struct box *
box_create(css_select_results *styles,
	   css_computed_style *style,
	   bool style_owned,
	   nsurl *href,
	   const char *target,
	   const char *title,
	   lwc_string *id,
	   void *context)
{
	unsigned int i;
	struct box *box;

	box = talloc(context, struct box);
	if (!box) {
		return 0;
	}

	talloc_set_destructor(box, box_talloc_destructor);

	box->type = BOX_INLINE;
	box->flags = 0;
	box->flags = style_owned ? (box->flags | STYLE_OWNED) : box->flags;
	box->styles = styles;
	box->style = style;
	box->x = box->y = 0;
	box->width = UNKNOWN_WIDTH;
	box->height = 0;
	box->descendant_x0 = box->descendant_y0 = 0;
	box->descendant_x1 = box->descendant_y1 = 0;
	box->scroll_x1 = box->scroll_y1 = 0;
	box->abs_scroll_x1 = box->abs_scroll_y1 = 0;
	box->sticky_dy = 0;
	for (i = 0; i != 4; i++)
		box->margin[i] = box->padding[i] = box->border[i].width = 0;
	box->scroll_x = box->scroll_y = NULL;
	box->min_width = 0;
	box->max_width = UNKNOWN_MAX_WIDTH;
	box->content_min_width = -1;	/* nothing has measured one */
	box->byte_offset = 0;
	box->text = NULL;
	box->length = 0;
	box->space = 0;
	box->href = (href == NULL) ? NULL : nsurl_ref(href);
	box->target = target;
	box->title = title;
	box->columns = 1;
	box->rows = 1;
	box->start_column = 0;
	box->next = NULL;
	box->prev = NULL;
	box->children = NULL;
	box->last = NULL;
	box->parent = NULL;
	box->inline_end = NULL;
	box->float_children = NULL;
	box->float_container = NULL;
	box->next_float = NULL;
	box->float_seq = 0;
	/* 0 never matches the live stacking-cache generation (it starts at 1
	 * and only grows), so a fresh box always recomputes. */
	box->nsk_stack_gen = 0;
	box->nsk_stack_flags = 0;
	box->nsk_trapped = 0;
	box->cached_place_below_level = 0;
	box->clear_level = 0;
	/* 0 = "no layout memoised yet"; the other flex_memo_* fields are
	 * only read once this matches the current pass generation. */
	box->flex_memo_gen = 0;
	/* -1 = "not an absolute child of a positioned grid, or placed auto";
	 * layout_grid.c fills these in once the tracks are sized. */
	box->grid_abs_w = -1;
	box->grid_abs_h = -1;
	box->list_value = 1;
	box->list_marker = NULL;
	box->col = NULL;
	box->gadget = NULL;
	box->usemap = NULL;
	box->id = id;
	box->background = NULL;
	box->object = NULL;
	box->object_params = NULL;
	box->iframe = NULL;
	box->node = NULL;
	/* ColibriOS gradient extension: boxes are not zero-allocated, so an
	 * uninitialised pointer here crashes the first background paint. */
	box->gradient = NULL;
	box->border_gradient = NULL;
	/* Ditto for the multi-layer `background` extension: every redraw
	 * walks n_bg_layers entries of bg_layers, so uninitialised values
	 * fault immediately (a page fault in
	 * html_redraw_box_has_background() with CSS source text in ecx/ebx). */
	box->bg_layers = NULL;
	box->n_bg_layers = 0;
	box->table_cols = NULL;
	box->mask_layers = NULL;
	box->n_mask_layers = 0;
	/* Same for the mask-image extension: redraw calls
	 * content_get_status(box->mask) for every box it fills, and
	 * box_free_box() destroys box->mask_fill. Left uninitialised, both
	 * dereference whatever the talloc pool last held -- a page fault at
	 * hlcache_handle_get_content with a fragment of CSS source text in
	 * the handle pointer. */
	box->mask = NULL;
	box->mask_fill = NULL;
	box->mask_fill_width = 0;
	box->mask_fill_height = 0;
	box->mask_fill_turns = 0;
	box->mask_fill_colour = 0;
	box->blend_bg = NULL;
	box->blend_bg_width = 0;
	box->blend_bg_height = 0;
	box->blend_bg_mode = 0;
	box->blend_bg_backdrop = 0;
	box->blend_bg_x = 0;
	box->blend_bg_y = 0;
	box->blend_bg_rw = 0;
	box->blend_bg_rh = 0;
	box->wm_extent = 0;

	return box;
}


/* Exported function documented in html/box.h */
void box_add_child(struct box *parent, struct box *child)
{
	assert(parent);
	assert(child);

	if (parent->children != 0) {	/* has children already */
		parent->last->next = child;
		child->prev = parent->last;
	} else {			/* this is the first child */
		parent->children = child;
		child->prev = 0;
	}

	parent->last = child;
	child->parent = parent;
}


/* Exported function documented in html/box.h */
void box_insert_sibling(struct box *box, struct box *new_box)
{
	new_box->parent = box->parent;
	new_box->prev = box;
	new_box->next = box->next;
	box->next = new_box;
	if (new_box->next)
		new_box->next->prev = new_box;
	else if (new_box->parent)
		new_box->parent->last = new_box;
}


/* Exported function documented in html/box.h */
void box_unlink_and_free(struct box *box)
{
	struct box *parent = box->parent;
	struct box *next = box->next;
	struct box *prev = box->prev;

	if (parent) {
		if (parent->children == box)
			parent->children = next;
		if (parent->last == box)
			parent->last = next ? next : prev;
	}

	if (prev)
		prev->next = next;
	if (next)
		next->prev = prev;

	box_free(box);
}


/* Exported function documented in html/box.h */
void box_free(struct box *box)
{
	struct box *child, *next;

	/* free children first */
	for (child = box->children; child; child = next) {
		next = child->next;
		box_free(child);
	}

	/* last this box */
	box_free_box(box);
}


/* Retire the control back-pointers a dying tree leaves behind.
 *
 * A form control is NOT owned by its box: html_forms_get_control_for_node()
 * hands the same control to every rebuild, so it outlives any number of box
 * trees and the user's typing survives a re-box. What does not survive is
 * `control->box`, which names a box in the generation about to be freed --
 * and interaction.c and form submission both read it.
 *
 * So the superseded tree retires its own entries and only its own: a control
 * the NEW tree has already re-boxed names that box, not this one, and must be
 * left alone. Same rule, and the same reason, as the node -> box mapping in
 * box_talloc_destructor().
 *
 * Called on the old tree at the moment the new one is installed, where the
 * control is certain to still exist -- unlike the destructor, which also runs
 * during html_destroy(), after the form list has been freed.
 */
void box_retire_gadgets(struct box *box)
{
	struct box *child;

	if (box == NULL)
		return;

	if (box->gadget != NULL && box->gadget->box == box)
		box->gadget->box = NULL;

	for (child = box->children; child != NULL; child = child->next)
		box_retire_gadgets(child);
}


/* Exported interface documented in html/box_manipulate.h */
void box_retire_iframes(struct box *box)
{
	struct box *child;

	if (box == NULL)
		return;

	if (box->iframe != NULL) {
		browser_window_iframe_forget_box(box->iframe, box);
		box->iframe = NULL;
	}

	for (child = box->children; child != NULL; child = child->next)
		box_retire_iframes(child);
}


/* Exported interface documented in html/box_manipulate.h */
void box_retire_rasters(struct box *box)
{
	struct box *child;

	if (box == NULL)
		return;

	if (box->blend_bg != NULL) {
		nsk_bitmap_retire(box->blend_bg);
		box->blend_bg = NULL;
	}
	if (box->mask_fill != NULL) {
		nsk_bitmap_retire(box->mask_fill);
		box->mask_fill = NULL;
	}

	/* Recurse on children only; siblings iterate, so the stack grows
	 * with the tree's depth and not its width. */
	for (child = box->children; child != NULL; child = child->next)
		box_retire_rasters(child);
}


/* Exported function documented in html/box.h */
void box_free_box(struct box *box)
{
	if (!(box->flags & CLONE)) {
		if (box->gadget) {
			form_free_control(box->gadget);
			box->gadget = NULL;
		}
		/* Cleared as they go, because talloc_free() below runs
		 * box_talloc_destructor(), which releases `styles`, `scroll_x`
		 * and `scroll_y` as well -- it has to, since a box usually
		 * dies with its context and never comes through here at all.
		 * Leaving the pointers set made this function the second
		 * release of each:
		 *
		 *   css_select_results_destroy() frees the result block after
		 *   dropping a reference to every computed style in it, so the
		 *   destructor's repeat read every style pointer out of freed
		 *   memory and dropped a second reference. Styles are interned
		 *   and reference counted, so that drove live ones to zero,
		 *   handed them back to the allocator while the arena and other
		 *   boxes still pointed at them, and the damage surfaced much
		 *   later as an abort inside dlmalloc's own corruption check --
		 *   typically under some unrelated free(), which is why it read
		 *   as "the incremental re-box corrupts the heap".
		 *
		 *   The scrollbars are the same shape: destroyed here, then
		 *   scrollbar_get_data() reads the freed scrollbar and
		 *   scrollbar_destroy() runs on it again.
		 *
		 * Reached only when something removes a box from a live tree,
		 * which is box_normalise() -- and on a full re-box the boxes it
		 * removes are the anonymous ones it created itself, which carry
		 * no `styles` and no scrollbars. That is why this sat dormant
		 * until the incremental re-box began normalising rebuilt
		 * subtrees, where a real element box can be the one removed. */
		if (box->scroll_x != NULL) {
			struct html_scrollbar_data *d =
				scrollbar_get_data(box->scroll_x);

			html_scrollbar_forget(box->scroll_x);
			scrollbar_destroy(box->scroll_x);
			free(d);
			box->scroll_x = NULL;
		}
		if (box->scroll_y != NULL) {
			struct html_scrollbar_data *d =
				scrollbar_get_data(box->scroll_y);

			html_scrollbar_forget(box->scroll_y);
			scrollbar_destroy(box->scroll_y);
			free(d);
			box->scroll_y = NULL;
		}
		if (box->styles != NULL) {
			css_select_results_destroy(box->styles);
			box->styles = NULL;
		}
		if (box->mask_fill != NULL) {
			guit->bitmap->destroy(box->mask_fill);
			box->mask_fill = NULL;
		}
		if (box->blend_bg != NULL) {
			guit->bitmap->destroy(box->blend_bg);
			box->blend_bg = NULL;
		}
	}

	talloc_free(box);
}


/* exported interface documented in html/box_manipulate.h */
nserror box_ensure_scrollbars(struct content *c, struct box *box)
{
	enum css_overflow_e overflow_x = CSS_OVERFLOW_VISIBLE;
	enum css_overflow_e overflow_y = CSS_OVERFLOW_VISIBLE;
	bool has_x_scroll, has_y_scroll;

	if (box == NULL) {
		return NSERROR_BAD_PARAMETER;
	}

	if (box->style != NULL) {
		overflow_x = box_used_overflow_x(box);
		overflow_y = box_used_overflow_y(box);
	}

	/* The root box (box->parent == NULL) never gets its own scrollbars.
	 * Neither does a direct child of the root (the <body> box): per CSS,
	 * overflow set on body propagates to the viewport, whose scrolling the
	 * front end window already provides. Without this, MediaWiki's
	 * "body { overflow-y: scroll }" produced a second, in-page scrollbar
	 * next to the window one. */
	/* BOX_TEXT and BOX_INLINE_END are not boxes of an element: they carry
	 * the enclosing element's computed style by SHARING the pointer, so
	 * asking them for `overflow` asks the element again -- and answering
	 * gives one element two scrollbars, the second of them inside the
	 * first, sized to a run of glyphs.
	 *
	 * photopea.com's menu bar is what that looked like. Its buttons are
	 * `overflow-x: hidden` with overflow-y left alone, which CSS Overflow
	 * 3 turns into `overflow-y: auto` (box_used_overflow_y()), and a text
	 * box's descendant extent is its INK extent -- 18px of glyph for a
	 * 17px line, because "p" hangs below the baseline. One pixel of
	 * descender therefore "overflowed", and every text button on the page
	 * -- File, Edit, Image, ... -- was painted with a 16px dropdown-looking
	 * scrollbar sitting on top of its own label. */
	if (!(((box->style != NULL && box->type != BOX_BR &&
		box->type != BOX_TABLE && box->type != BOX_INLINE &&
		box->type != BOX_TEXT && box->type != BOX_INLINE_END &&
		(box->gadget == NULL ||
		 box->gadget->type != GADGET_TEXTAREA) &&
		(overflow_x == CSS_OVERFLOW_SCROLL ||
		 overflow_x == CSS_OVERFLOW_AUTO ||
		 overflow_y == CSS_OVERFLOW_SCROLL ||
		 overflow_y == CSS_OVERFLOW_AUTO)) ||
	       (box->object != NULL &&
		content_get_type(box->object) == CONTENT_HTML)) &&
	      box->parent != NULL && box->parent->parent != NULL)) {
		return NSERROR_OK;
	}

	/* `scroll` is treated like `auto`: a bar appears only on an axis that
	 * actually overflows. Per CSS, `overflow:scroll` should show both bars
	 * unconditionally, but sites that scroll one axis write the shorthand
	 * (`overflow:scroll`) and then hide the bars with
	 * `scrollbar-width:none` / the -webkit-scrollbar pseudo -- neither of
	 * which libcss knows. Honouring the letter of the spec therefore put a
	 * permanent dead vertical bar beside content that fits (bbc.com's audio
	 * carousel: a horizontal rail with a useless vertical scrollbar).
	 * Showing only bars that can do something matches what those pages look
	 * like in a real browser. */
	/* descendant_x1 measures every descendant, including out-of-flow ones
	 * anchored outside this box; layout_content_right_edge() measures the
	 * scrollable overflow CSS actually defines. Requiring both keeps this
	 * decision in step with the room layout_block_add_scrollbar() reserved,
	 * which is the whole point -- the two disagreeing is what paints a bar
	 * over content. */
	/* box_idle_scrollbar_shows(): the one place the letter of the spec is
	 * kept, an EMPTY `overflow: scroll` box. layout_block_add_scrollbar()
	 * reserves the strip there, so the bar has to exist to fill it -- and
	 * clientWidth/clientHeight subtract it from the padding box on the
	 * strength of the bar being here, which is what makes the standard
	 * `offsetWidth - clientWidth` scrollbar probe answer 16 instead of 0. */
	has_x_scroll = ((overflow_x == CSS_OVERFLOW_SCROLL ||
			overflow_x == CSS_OVERFLOW_AUTO) &&
		box_hscrollbar_present(box) &&
		layout_content_right_edge(box, 8) >
			box->padding[LEFT] + box->width +
			box->padding[RIGHT] + box->border[RIGHT].width) ||
		box_idle_scrollbar_shows(box, false);
	has_y_scroll = ((overflow_y == CSS_OVERFLOW_SCROLL ||
			overflow_y == CSS_OVERFLOW_AUTO) &&
		box_vscrollbar_present(box)) ||
		box_idle_scrollbar_shows(box, true);

	return box_handle_scrollbars(c, box, has_x_scroll, has_y_scroll);
}


/* ---- scroll offsets that outlive the box tree --------------------------
 *
 * A re-box destroys the box tree and builds a new one, and a fresh box gets a
 * fresh scrollbar at offset 0 -- so every scrolled-in-page element jumped
 * back to the start whenever anything caused a rebuild. On a page that
 * re-boxes on a timer that is at once, and the jump is not cosmetic:
 * tomshardware.com's video carousel moves its strip by assigning
 * `scrollLeft`, the full re-box that followed put the strip back at zero
 * before the next frame, and the "next" arrow looked dead however many times
 * it was clicked. The same applies to a user drag of any in-page scrollbar.
 *
 * The offset therefore belongs to the ELEMENT, not to the box: it is stashed
 * on the DOM node as user data, which lives and dies with the node. Only
 * elements that have actually been scrolled get an entry.
 */
struct box_scroll_pos {
	int x;
	int y;
};

/* exported interface documented in html/box.h */
bool box_scroll_restoring;

static void box_scroll_pos_handler(dom_node_operation op, dom_string *key,
		void *data, struct dom_node *src, struct dom_node *dst)
{
	(void) key;
	(void) src;
	(void) dst;

	/* Cloning a node does not clone where it was scrolled to, and
	 * importing one into another document does not either. */
	if (op == DOM_NODE_DELETED) {
		free(data);
	}
}

/* exported interface documented in html/box.h */
void box_scroll_pos_note(struct box *box)
{
	struct box_scroll_pos *pos;
	void *old = NULL;
	int x, y;

	if (box == NULL || box->node == NULL) {
		return;
	}
	if (box->scroll_x == NULL && box->scroll_y == NULL) {
		return;
	}

	x = (box->scroll_x != NULL) ? scrollbar_get_offset(box->scroll_x) : 0;
	y = (box->scroll_y != NULL) ? scrollbar_get_offset(box->scroll_y) : 0;

	if (dom_node_get_user_data(box->node,
			corestring_dom___ns_key_scroll_pos_node_data,
			(void *) &pos) == DOM_NO_ERR && pos != NULL) {
		/* Only the axis this box actually has a bar for: a box that
		 * scrolls one way must not zero the other way's memory. */
		if (box->scroll_x != NULL) {
			pos->x = x;
		}
		if (box->scroll_y != NULL) {
			pos->y = y;
		}
		return;
	}

	pos = malloc(sizeof(*pos));
	if (pos == NULL) {
		return;
	}
	pos->x = x;
	pos->y = y;

	if (dom_node_set_user_data(box->node,
			corestring_dom___ns_key_scroll_pos_node_data,
			pos, box_scroll_pos_handler,
			(void *) &old) != DOM_NO_ERR) {
		free(pos);
		return;
	}
	free(old);
}

/* Where this element was scrolled to before the box tree was rebuilt, or 0. */
static int box_scroll_pos_get(struct box *box, bool vertical)
{
	struct box_scroll_pos *pos = NULL;

	if (box->node == NULL) {
		return 0;
	}
	if (dom_node_get_user_data(box->node,
			corestring_dom___ns_key_scroll_pos_node_data,
			(void *) &pos) != DOM_NO_ERR || pos == NULL) {
		return 0;
	}

	return vertical ? pos->y : pos->x;
}

/* exported interface documented in html/box_manipulate.h */
bool box_scroll_pos_nudge(struct box *box, int dy)
{
	struct box_scroll_pos *pos = NULL;
	void *old = NULL;
	int visible, max, y;

	if (box == NULL || box->node == NULL || dy == 0) {
		return false;
	}

	/* Same range box_handle_scrollbars() will give the bar. */
	visible = box->height + box->padding[TOP] + box->padding[BOTTOM];
	max = box->scroll_y1 + box->padding[BOTTOM] - visible;
	if (max <= 0) {
		return false;
	}

	y = box_scroll_pos_get(box, true) + dy;
	if (y < 0) {
		y = 0;
	} else if (y > max) {
		y = max;
	}

	if (dom_node_get_user_data(box->node,
			corestring_dom___ns_key_scroll_pos_node_data,
			(void *) &pos) == DOM_NO_ERR && pos != NULL) {
		if (pos->y == y) {
			return false;
		}
		pos->y = y;
		return true;
	}
	if (y == 0) {
		return false;
	}

	pos = malloc(sizeof(*pos));
	if (pos == NULL) {
		return false;
	}
	pos->x = 0;
	pos->y = y;
	if (dom_node_set_user_data(box->node,
			corestring_dom___ns_key_scroll_pos_node_data,
			pos, box_scroll_pos_handler,
			(void *) &old) != DOM_NO_ERR) {
		free(pos);
		return false;
	}
	free(old);
	return true;
}

static void box_scroll_log(struct box *box, const char *what,
		int from, int to, int vis, int full);

/* exported interface documented in html/box_manipulate.h */
int box_scroll_offset_y(struct box *box)
{
	enum css_overflow_e ovy;
	int y;

	if (box->scroll_y != NULL) {
		return scrollbar_get_offset(box->scroll_y);
	}
	if (box->node == NULL || box->style == NULL) {
		return 0;
	}
	ovy = box_used_overflow_y(box);
	if (ovy != CSS_OVERFLOW_AUTO && ovy != CSS_OVERFLOW_SCROLL) {
		return 0;
	}

	y = box_scroll_pos_get(box, true);
	if (y > 0) {
		extern void nsk_log(const char *);
		extern int nsk_log_enabled;
		static int budget = 40;

		if (nsk_log_enabled && budget > 0) {
			budget--;
			box_scroll_log(box, "PAINTNOBAR", 0, y, box->height,
				       box->scroll_y1);
		}
	}
	return y;
}

/* HUNTING (chatgpt.com: after a send the thread scrolls up, then down).
 * Every change to an element's vertical offset that script did not ask
 * for happens in box_handle_scrollbars() -- a new bar put back where the
 * old one was, a range that no longer reaches the offset, a bar dropped
 * -- and none of them shows as SCRLSET. Say which, and to what. */
static void box_scroll_log(struct box *box, const char *what,
		int from, int to, int vis, int full)
{
	extern void nsk_log(const char *);
	static int budget = 150;
	char tag[16] = "?";
	char cls[40] = "";
	char s[200];

	if (budget <= 0 || box->node == NULL) {
		return;
	}
	budget--;

	{
		dom_string *v = NULL;

		if (dom_node_get_node_name(box->node, &v) == DOM_NO_ERR &&
				v != NULL) {
			snprintf(tag, sizeof(tag), "%.15s",
				 dom_string_data(v));
			dom_string_unref(v);
			v = NULL;
		}
		if (dom_element_get_attribute((dom_element *) box->node,
				corestring_dom_class, &v) == DOM_NO_ERR &&
				v != NULL) {
			snprintf(cls, sizeof(cls), "%.39s",
				 dom_string_data(v));
			dom_string_unref(v);
		}
	}

	snprintf(s, sizeof(s), "%s <%s> %d->%d vis=%d full=%d cls=%s\n",
		 what, tag, from, to, vis, full, cls);
	nsk_log(s);
}

/* exported interface documented in html/box.h */
nserror
box_handle_scrollbars(struct content *c,
		      struct box *box,
		      bool bottom,
		      bool right)
{
	struct html_scrollbar_data *data;
	int visible_width, visible_height;
	int full_width, full_height;
	int restore;
	nserror res;

	if (!bottom && box->scroll_x != NULL) {
		html_scrollbar_forget(box->scroll_x);
		data = scrollbar_get_data(box->scroll_x);
		scrollbar_destroy(box->scroll_x);
		free(data);
		box->scroll_x = NULL;
	}

	if (!right && box->scroll_y != NULL) {
		box_scroll_log(box, "SCRLDROP",
			       scrollbar_get_offset(box->scroll_y), 0,
			       box->height, box->scroll_y1);
		html_scrollbar_forget(box->scroll_y);
		data = scrollbar_get_data(box->scroll_y);
		scrollbar_destroy(box->scroll_y);
		free(data);
		box->scroll_y = NULL;
	}

	if (!bottom && !right) {
		return NSERROR_OK;
	}

	visible_width = box->width + box->padding[RIGHT] + box->padding[LEFT];
	visible_height = box->height + box->padding[TOP] + box->padding[BOTTOM];

	/* scroll_[xy]1, not descendant_[xy]1: the scrollable range must not
	 * include fixed-position descendants (see box_vscrollbar_present()). */
	full_width = ((box->scroll_x1 - box->border[RIGHT].width) >
			visible_width) ?
			box->scroll_x1 + box->padding[RIGHT] :
			visible_width;
	full_height = ((box->scroll_y1 - box->border[BOTTOM].width) >
			visible_height) ?
			box->scroll_y1 + box->padding[BOTTOM] :
			visible_height;

	if (right) {
		if (box->scroll_y == NULL) {
			data = malloc(sizeof(struct html_scrollbar_data));
			if (data == NULL) {
				return NSERROR_NOMEM;
			}
			data->c = c;
			data->box = box;
			res = scrollbar_create(false,
					       visible_height,
					       full_height,
					       visible_height,
					       data,
					       html_overflow_scroll_callback,
					       &(box->scroll_y));
			if (res != NSERROR_OK) {
				return res;
			}
			/* Put it back where the element was: this bar is new
			 * only because the box tree is. */
			restore = box_scroll_pos_get(box, true);
			if (restore > 0) {
				box_scroll_restoring = true;
				scrollbar_set(box->scroll_y, restore, false);
				box_scroll_restoring = false;
				box_scroll_log(box, "SCRLRESTORE", restore,
					       scrollbar_get_offset(box->scroll_y),
					       visible_height, full_height);
			} else {
				box_scroll_log(box, "SCRLNEW", 0, 0,
					       visible_height, full_height);
			}
		} else  {
			int was = scrollbar_get_offset(box->scroll_y);

			scrollbar_set_extents(box->scroll_y,
					      visible_height,
					      visible_height,
					      full_height);
			if (scrollbar_get_offset(box->scroll_y) != was) {
				box_scroll_log(box, "SCRLEXT", was,
					       scrollbar_get_offset(
						       box->scroll_y),
					       visible_height, full_height);
			}
		}
	}
	if (bottom) {
		if (box->scroll_x == NULL) {
			data = malloc(sizeof(struct html_scrollbar_data));
			if (data == NULL) {
				return NSERROR_OK;
			}
			data->c = c;
			data->box = box;
			res = scrollbar_create(true,
					       visible_width - (right ? SCROLLBAR_WIDTH : 0),
					       full_width,
					       visible_width,
					       data,
					       html_overflow_scroll_callback,
					       &box->scroll_x);
			if (res != NSERROR_OK) {
				return res;
			}
			restore = box_scroll_pos_get(box, false);
			if (restore > 0) {
				box_scroll_restoring = true;
				scrollbar_set(box->scroll_x, restore, false);
				box_scroll_restoring = false;
			}
		} else {
			scrollbar_set_extents(box->scroll_x,
					visible_width -
					(right ? SCROLLBAR_WIDTH : 0),
					visible_width, full_width);
		}
	}

	if (right && bottom) {
		scrollbar_make_pair(box->scroll_x, box->scroll_y);
	}

	return NSERROR_OK;
}


