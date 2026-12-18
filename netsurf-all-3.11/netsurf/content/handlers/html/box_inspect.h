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
 * HTML Box tree inspection interface.
 */

#ifndef NETSURF_HTML_BOX_INSPECT_H
#define NETSURF_HTML_BOX_INSPECT_H

/**
 * Find the absolute coordinates of a box.
 *
 * \param  box  the box to calculate coordinates of
 * \param  x    updated to x coordinate
 * \param  y    updated to y coordinate
 */
void box_coords(struct box *box, int *x, int *y);

/**
 * box_coords(), refusing where it would assert.
 *
 * Between an incremental re-box and the reflow it schedules, a float can be
 * freshly rebuilt and not yet placed -- float_container NULL, the one thing
 * box_coords() asserts on. Any caller that can run in that window (a DOM
 * mutation handler, an object finishing mid-load, the text width patch) must
 * use this and treat false as "not placeable yet": skip the repaint, refuse
 * the fast path, fall back to the full band -- the reflow the re-box already
 * scheduled repaints properly.
 *
 * \param  box  the box whose position is required
 * \param  x    out: updated to global x coord iff placeable
 * \param  y    out: updated to global y coord iff placeable
 * eturn true iff every float on the walk up was placed
 */
bool box_coords_safe(struct box *box, int *x, int *y);

/**
 * How far the last paint moved a box off the position box_coords() gives.
 *
 * The sum of box->sticky_dy over the box and its ancestors: a stuck
 * `position: sticky` box drags its whole subtree along. box_coords() is
 * flow position and knows nothing of it, so anything that turns
 * box_coords() into screen space -- a repaint request, the scrollbar strip
 * a click is measured against -- adds this to y.
 *
 * \param  box  the box
 * eturn vertical paint shift in layout px, 0 when nothing above is stuck
 */
int box_sticky_offset(const struct box *box);


/**
 * Used overflow-x of a box.
 *
 * Overflow set on the root element or on its direct child (the <body>
 * box) propagates to the viewport, whose scrolling the browser window
 * provides; those boxes themselves then behave as overflow: visible.
 * Layout/redraw decisions must use these helpers instead of reading
 * css_computed_overflow_* directly, or body{overflow-y:scroll} pages
 * (e.g. MediaWiki) get an in-page scrollbar and a clipped document.
 */
enum css_overflow_e box_used_overflow_x(const struct box *box);


/**
 * Used overflow-y of a box. See box_used_overflow_x().
 */
enum css_overflow_e box_used_overflow_y(const struct box *box);


/**
 * Has this box been told to stop being a native widget?
 *
 * `appearance: none` on a form control means the author is drawing it: the
 * theme must not paint over the box, and the box is not replaced, so its
 * background, border and generated content are its own. It is how every
 * custom checkbox and every styled dropdown on the web is built.
 *
 * \param  box  the box
 * \return true if `appearance` computes to `none`
 */
bool box_appearance_is_none(const struct box *box);


/**
 * Find the bounds of a box.
 *
 * \param  box  the box to calculate bounds of
 * \param  r    receives bounds
 */
void box_bounds(struct box *box, struct rect *r);


/**
 * Find the boxes at a point.
 *
 * \param  unit_len_ctx  CSS length conversion context for document.
 * \param  box      box to search children of
 * \param  x        point to find, in global document coordinates
 * \param  y        point to find, in global document coordinates
 * \param  box_x    position of box, in global document coordinates, updated
 *                  to position of returned box, if any
 * \param  box_y    position of box, in global document coordinates, updated
 *                  to position of returned box, if any
 * \return  box at given point, or 0 if none found
 *
 * To find all the boxes in the hierarchy at a certain point, use code like
 * this:
 * \code
 *	struct box *box = top_of_document_to_search;
 *	int box_x = 0, box_y = 0;
 *
 *	while ((box = box_at_point(unit_len_ctx, box, x, y, 0, 0,
 *			&box_x, &box_y))) {
 *		// process box
 *	}
 * \endcode
 */
/**
 * fixed_x / fixed_y is where the viewport is scrolled to, in document px.
 * A `position: fixed` box is laid out at the document origin and painted on
 * the viewport, so the point is moved back by this much before any box
 * flagged FIXED_HIT is tested. Pass 0,0 for a walk that has no viewport (a
 * thumbnail, a page being printed).
 *
 * The box_x / box_y handed back stay in DOCUMENT coordinates either way, so
 * a caller that wants the point relative to a fixed box has to take the
 * offset off the point itself -- see html_scroll_at_point().
 */
struct box *box_at_point(const css_unit_ctx *unit_len_ctx, struct box *box, const int x, const int y, const int fixed_x, const int fixed_y, int *box_x, int *box_y);


/**
 * Determine if a point lies within a box.
 *
 * \param[in]  unit_len_ctx  CSS length conversion context to use.
 * \param[in]  box         Box to consider
 * \param[in]  x           Coordinate relative to box
 * \param[in]  y           Coordinate relative to box
 * \param[out] physically  If function returning true, physically is set true
 *                         iff point is within the box's physical dimensions and
 *                         false if the point is not within the box's physical
 *                         dimensions but is in the area defined by the box's
 *                         descendants.  If function returns false, physically
 *                         is undefined.
 * \return  true if the point is within the box or a descendant box
 */
bool box_contains_point(const css_unit_ctx *unit_len_ctx, const struct box *box, int x, int y, bool *physically);


/**
 * box_at_point() with the pointer remapped per box before it is tested.
 *
 * A box painted through a `transform` is not where layout put it, so a hit test
 * done purely in layout coordinates asks the wrong question of it. \a remap is
 * given the candidate box and the point, and moves the point into that box's
 * own coordinate space; it is called only for boxes flagged SCALED_HIT, so an
 * untransformed page pays a bit test per box and nothing else.
 *
 * \param  remap      point remapper, or NULL for the plain behaviour
 * \param  remap_ctx  passed through to \a remap
 */
struct box *box_at_point_remapped(const css_unit_ctx *unit_len_ctx,
		struct box *box, const int x, const int y,
		const int fixed_x, const int fixed_y,
		int *box_x, int *box_y,
		void (*remap)(void *ctx, struct box *box, int *x, int *y),
		void *remap_ctx);


/**
 * Find a box based upon its id attribute.
 *
 * \param  box  box tree to search
 * \param  id   id to look for
 * \return  the box or 0 if not found
 */
struct box *box_find_by_id(struct box *box, lwc_string *id);


/**
 * Determine if a box is visible when the tree is rendered.
 *
 * \param  box  box to check
 * \return  true iff the box is rendered
 */
bool box_visible(struct box *box);


/**
 * Print a box tree to a file.
 */
void box_dump(const css_unit_ctx *len_ctx, FILE *stream, struct box *box,
		unsigned int depth, bool style);


/**
 * Does `scrollbar-width: none` hide this box's scrollbars?
 *
 * Hidden means not painted, no space reserved, and no hit-testing -- the
 * scrollbar OBJECTS are still made, because they hold the scroll offset
 * element.scrollLeft reads and writes, and that is how a carousel moves.
 *
 * \param  box  scrolling box
 * \return true when the style says scrollbar-width: none
 */
bool box_scrollbars_hidden(const struct box *box);

/**
 * Determine if a box has a vertical scrollbar.
 *
 * \param  box  scrolling box
 * \return the box has a vertical scrollbar
 */
bool box_vscrollbar_present(const struct box *box);


/**
 * Determine if a box has a horizontal scrollbar.
 *
 * \param  box  scrolling box
 * \return the box has a horizontal scrollbar
 */
bool box_hscrollbar_present(const struct box *box);


/**
 * Does this box exist without ever having been through layout?
 *
 * Its used values are not answers yet: every margin and padding is still
 * zero and `width` is UNKNOWN_WIDTH (INT_MAX). A re-box leaves the whole
 * tree in that state until the reformat runs, and a script reading between
 * the two -- which is every DOMContentLoaded handler, since the first layout
 * comes later -- must be told what the CASCADE says, not what the empty box
 * holds.
 *
 * \param  box  box to test
 * \return true when the box has no used values to report
 */
bool box_unlaid(const struct box *box);


/**
 * Does this box show a scrollbar on an axis with nothing to scroll?
 *
 * `overflow: scroll` means "always show the bar", and the room it takes is
 * part of the box whether or not it can move: that is how a page can measure
 * a scrollbar at all -- append an offscreen `overflow: scroll` div and read
 * `offsetWidth - clientWidth` -- and how it knows to compensate elsewhere for
 * strips it makes scroll. Answering "no bar" to boxes that do not overflow
 * made the port claim overlay scrollbars it does not have, and every page
 * that compensates was then 16px out.
 *
 * One shape keeps the old behaviour, see the implementation: `overflow:
 * scroll` written as the shorthand on a box that has content, which is how a
 * rail asks for the one bar it uses and hides the other.
 *
 * \param  box       box to test
 * \param  vertical  true for the vertical bar, false for the horizontal one
 * \return the bar is there although this axis does not overflow
 */
bool box_idle_scrollbar_shows(const struct box *box, bool vertical);


/**
 * Peform pick text on browser window contents to locate the box under
 * the mouse pointer, or nearest in the given direction if the pointer is
 * not over a text box.
 *
 * \param html	an HTML content
 * \param x	coordinate of mouse
 * \param y	coordinate of mouse
 * \param dir	direction to search (-1 = above-left, +1 = below-right)
 * \param dx	receives x ordinate of mouse relative to text box
 * \param dy	receives y ordinate of mouse relative to text box
 */
struct box *box_pick_text_box(struct html_content *html, int x, int y, int dir, int *dx, int *dy);


/**
 * Is \a style still a live computed style?
 *
 * Logs STYLEDEAD with \a what, the box and the reading stack when it is not.
 * web.telegram.org, 2026-09-13: a text box's style was freed and reused, and
 * the fault surfaced in fb_webfont_lookup() reading its font-family list.
 */
bool box_style_sound(const struct box *box, const css_computed_style *style,
		const char *what);

/**
 * Read a box's computed `transform` list, refusing a style that has been freed.
 *
 * Every other computed getter answers a dead style with a wrong number;
 * this one answers with a POINTER, and the caller then walks it -- so it is
 * where a style released one time too many stops being a rendering glitch and
 * becomes a page fault. The check is the style's own refcount, which survives
 * the free until the block is reused (libcss's
 * css_computed_style_is_live()), so a failure names the box HERE rather than
 * faulting three frames deeper.
 *
 * \param box    Box the style belongs to; used only to name it in the log,
 *               and may be NULL.
 * \param style  Style to read; \a box->style at nearly every call site, but
 *               taken separately because some callers hold a different one.
 * \param items  Updated with the function list, terminated by an item of type
 *               CSS_TRANSFORM_FN_END. Set to NULL whenever false is returned.
 * \return true only if the style is sound and declares a transform.
 */
bool box_transform_items(const struct box *box,
		const css_computed_style *style,
		const css_computed_transform_item **items);

/**
 * Check if layout box is a first child.
 *
 * \param[in] b  Box to check.
 * \return true iff box is first child.
 */
static inline bool box_is_first_child(struct box *b)
{
	return (b->parent == NULL || b == b->parent->children);
}

/**
 * The box after \a last in an inline run, crossing inline containers.
 *
 * A block inside an inline (`<a><div>card</div>more</a>`) goes to the
 * containing block, and the rest of the run -- the BOX_INLINE_END included
 * -- lands in a NEW inline container after it. Walking `->next` stops at the
 * end of the first container and never sees that tail: its underline,
 * background, relative offset and client rect all went missing. See
 * hover_run_next() in hover.c for the crash the same walk caused.
 *
 * The containers are siblings, so a caller holding coordinates relative to
 * the first one adds the difference: \a dx / \a dy (may be NULL) grow by
 * the step from the container just left to the one entered.
 *
 * \param last  box just visited
 * \param dx    accumulated x offset between containers, or NULL
 * \param dy    accumulated y offset between containers, or NULL
 * \return the next box of the run, or NULL past the last container
 */
static inline struct box *
box_inline_run_next(const struct box *last, int *dx, int *dy)
{
	struct box *ic;

	if (last->next != NULL)
		return last->next;

	if (last->parent == NULL ||
	    last->parent->type != BOX_INLINE_CONTAINER)
		return NULL;

	for (ic = last->parent->next; ic != NULL; ic = ic->next) {
		if (ic->type == BOX_INLINE_CONTAINER && ic->children != NULL) {
			if (dx != NULL)
				*dx += ic->x - last->parent->x;
			if (dy != NULL)
				*dy += ic->y - last->parent->y;
			return ic->children;
		}
	}
	return NULL;
}

/**
 * Whether the run of inline \a box continues past its own container.
 *
 * Only then is the cross-container walk needed; a run that ends where it
 * starts keeps the plain `->next` walk it always had.
 */
static inline bool box_inline_run_is_split(const struct box *box)
{
	return box->type == BOX_INLINE && box->inline_end != NULL &&
		box->inline_end->parent != box->parent &&
		box->parent != NULL && box->inline_end->parent != NULL &&
		box->inline_end->parent->parent == box->parent->parent;
}

static inline unsigned box_count_children(const struct box *b)
{
	const struct box *c = b->children;
	unsigned count = 0;

	while (c != NULL) {
		count++;
		c = c->next;
	}

	return count;
}

#endif
