/*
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
 * implementation of box tree inspection.
 */

#include <stdio.h>
#include <dom/dom.h>

#include "utils/nsurl.h"
#include "utils/errors.h"
#include "utils/corestrings.h"
#include "netsurf/types.h"
#include "netsurf/content.h"
#include "netsurf/plot_style.h"
#include "netsurf/mouse.h"
#include "css/utils.h"
#include "css/dump.h"
#include "desktop/scrollbar.h"

#include "html/private.h"
#include "html/box.h"
#include "html/box_inspect.h"
#include "html/box_manipulate.h"
#include "html/font.h"
#include "html/layout_internal.h"

/**
 * Direction to move in a box-tree walk
 */
enum box_walk_dir {
		   BOX_WALK_CHILDREN,
		   BOX_WALK_PARENT,
		   BOX_WALK_NEXT_SIBLING,
		   BOX_WALK_FLOAT_CHILDREN,
		   BOX_WALK_NEXT_FLOAT_SIBLING,
		   BOX_WALK_FLOAT_CONTAINER
};

#define box_is_float(box) (box->type == BOX_FLOAT_LEFT ||	\
			   box->type == BOX_FLOAT_RIGHT)

/**
 * Determine if a point lies within a box.
 *
 * \param[in]  unit_len_ctx     CSS length conversion context to use.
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
 *
 * This is a helper function for box_at_point().
 */
/* exported interface documented in html/box_inspect.h */
bool box_appearance_is_none(const struct box *box)
{
	return box != NULL && box->style != NULL &&
			css_computed_appearance(box->style) ==
				CSS_APPEARANCE_NONE;
}

/* exported interface documented in html/box_inspect.h */
enum css_overflow_e box_used_overflow_x(const struct box *box)
{
	enum css_overflow_e x, y;

	if (box->style == NULL ||
	    box->parent == NULL || box->parent->parent == NULL)
		return CSS_OVERFLOW_VISIBLE;
	x = css_computed_overflow_x(box->style);
	y = css_computed_overflow_y(box->style);
	/* CSS Overflow 3, 'Overflow Properties': when one axis is `visible`
	 * and the other is neither `visible` nor `clip`, the visible one
	 * computes to `auto`. Carousels rely on this -- CNN's video rail is
	 * `display:flex; overflow-y:hidden` with no overflow-x at all, so
	 * taking overflow-x literally left the row unscrollable and spilling
	 * out of its container. `clip` must NOT trigger it: apple.com's
	 * `main { overflow-x: clip }` would otherwise coerce overflow-y to
	 * auto and grow a page-height scrollbar beside the window one. */
	if (x == CSS_OVERFLOW_VISIBLE && y != CSS_OVERFLOW_VISIBLE &&
	    y != CSS_OVERFLOW_CLIP)
		return CSS_OVERFLOW_AUTO;
	return x;
}

/* exported interface documented in html/box_inspect.h */
enum css_overflow_e box_used_overflow_y(const struct box *box)
{
	enum css_overflow_e x, y;

	if (box->style == NULL ||
	    box->parent == NULL || box->parent->parent == NULL)
		return CSS_OVERFLOW_VISIBLE;
	x = css_computed_overflow_x(box->style);
	y = css_computed_overflow_y(box->style);
	if (y == CSS_OVERFLOW_VISIBLE && x != CSS_OVERFLOW_VISIBLE &&
	    x != CSS_OVERFLOW_CLIP)
		return CSS_OVERFLOW_AUTO;
	return y;
}

/**
 * Vertical extent of an inline box, for hit testing.
 *
 * `line-height` says how much room a box claims on the LINE. It is NOT the
 * height of the box's content area -- CSS 2.1 10.6.1 leaves that to the font,
 * and 10.8.1 makes the difference between the two the leading, which may be
 * negative. Layout keeps only one number, box->height, and sets it from the
 * line height, so `line-height: 0` leaves an inline measuring ZERO tall while
 * its glyphs are still drawn at full size.
 *
 * Painting survives that (it works from the baseline) but hit testing does
 * not: the box owns no pixels, so nothing can be clicked. TrustArc's consent
 * dialog styles its footer `.footer a { line-height: 0; vertical-align:
 * middle }`, which left redhat.com's "Privacy Statement" link visible and
 * completely dead -- Chrome gives the same <a> a 135x21 client rect.
 *
 * layout_get_box_bbox() already asks the font this exact question so a short
 * line box does not CLIP its own glyphs; this is the same answer, used so it
 * does not swallow their clicks either.
 *
 * \param unit_len_ctx  length conversion context
 * \param box           the box
 * \param y0            receives the topmost offset (negative = above the box)
 * \param y1            receives the bottommost offset
 */
static void box_inline_vextent(const css_unit_ctx *unit_len_ctx,
		const struct box *box, int *y0, int *y1)
{
	css_fixed font_size = 0;
	css_unit font_unit = CSS_UNIT_PT;
	int ink_top, ink_bottom;

	*y0 = 0;
	*y1 = box->height;

	if (box->style == NULL) {
		return;
	}
	switch (box->type) {
	case BOX_TEXT:
	case BOX_INLINE:
	case BOX_INLINE_END:
		break;
	default:
		return;
	}

	/* Cheap gate first: a box at least as tall as its own font size is
	 * not the case this exists for, and asking the frontend for metrics
	 * runs once per box per hit test. */
	css_computed_font_size(box->style, &font_size, &font_unit);
	if (box->height >= FIXTOINT(css_unit_len2device_px(box->style,
			unit_len_ctx, font_size, font_unit))) {
		return;
	}

	if (font_text_ink_extent(unit_len_ctx, box->style, box->height,
			&ink_top, &ink_bottom) == false) {
		return;
	}

	if (ink_top < *y0) {
		*y0 = ink_top;
	}
	if (ink_bottom > *y1) {
		*y1 = ink_bottom;
	}
}


/* exported interface documented in html/box_inspect.h */
bool
box_contains_point(const css_unit_ctx *unit_len_ctx,
		   const struct box *box,
		   int x,
		   int y,
		   bool *physically)
{
	css_computed_clip_rect css_rect;
	int vy0, vy1;

	box_inline_vextent(unit_len_ctx, box, &vy0, &vy1);

	if (box->style != NULL &&
	    css_computed_position(box->style) == CSS_POSITION_ABSOLUTE &&
	    css_computed_clip(box->style, &css_rect) == CSS_CLIP_RECT) {
		/* We have an absolutly positioned box with a clip rect */
		struct rect r = {
				 .x0 = box->border[LEFT].width,
				 .y0 = box->border[TOP].width,
				 .x1 = box->padding[LEFT] + box->width +
				 box->border[RIGHT].width +
				 box->padding[RIGHT],
				 .y1 = box->padding[TOP] + box->height +
				 box->border[BOTTOM].width +
				 box->padding[BOTTOM]
		};
		if (x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1) {
			*physically = true;
		} else {
			*physically = false;
		}

		/* Adjust rect to css clip region */
		if (css_rect.left_auto == false) {
			r.x0 += FIXTOINT(css_unit_len2device_px(
						box->style,
						unit_len_ctx,
						css_rect.left,
						css_rect.lunit));
		}
		if (css_rect.top_auto == false) {
			r.y0 += FIXTOINT(css_unit_len2device_px(
						box->style,
						unit_len_ctx,
						css_rect.top,
						css_rect.tunit));
		}
		if (css_rect.right_auto == false) {
			r.x1 = box->border[LEFT].width +
				FIXTOINT(css_unit_len2device_px(
						box->style,
						unit_len_ctx,
						css_rect.right,
						css_rect.runit));
		}
		if (css_rect.bottom_auto == false) {
			r.y1 = box->border[TOP].width +
				FIXTOINT(css_unit_len2device_px(
						box->style,
						unit_len_ctx,
						css_rect.bottom,
						css_rect.bunit));
		}

		/* Test if point is in clipped box */
		if (x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1) {
			/* inside clip area */
			return true;
		}

		/* Not inside clip area */
		return false;
	}
	/* An inline element is not one box: layout flattens it into a zero-width
	 * BOX_INLINE that opens it, the content, and a BOX_INLINE_END that
	 * closes it. The two markers are where its padding and border live --
	 * the opener holds the left edge, the closer the right -- so the generic
	 * rect above is wrong for both: it grants each of them the OTHER's
	 * horizontal padding (a strip outside the element that then swallows
	 * clicks meant for the text after it) while placing the vertical padding
	 * below the content, when an inline's padding-top paints ABOVE it. That
	 * is why the padded area of a link was dead: `<a style="padding:8px 12px">`
	 * only answered to clicks on the glyphs themselves.
	 *
	 * A replaced inline (an <img>) has no closer and is a real box; it keeps
	 * the generic rect. */
	if ((box->type == BOX_INLINE && box->inline_end != NULL) ||
	    box->type == BOX_INLINE_END) {
		int x0, x1;

		if (box->type == BOX_INLINE) {
			const struct box *end = box->inline_end;

			/* Opener: [border-left, padding-left) is its own strip.
			 * But the padding ABOVE and BELOW the text in between
			 * belongs to no box at all -- the text boxes sit on the
			 * line, the two markers only hold the ends -- so a
			 * padded link answered along a band the height of its
			 * glyphs and was dead over the rest of what it paints.
			 * Where the element begins and ends on ONE line, the
			 * opener stands in for the whole run and the strip
			 * becomes the element's full width. A wrapped inline
			 * keeps the narrow strip: its fragments are not one
			 * rectangle, and layout does not record them. */
			x0 = -box->border[LEFT].width;
			x1 = box->padding[LEFT];

			if (end != NULL && end->y == box->y &&
			    end->x > box->x) {
				x1 = (end->x - box->x) +
					end->padding[RIGHT] +
					end->border[RIGHT].width;
			}
		} else {
			/* Closer: sits where the content ended. */
			x0 = 0;
			x1 = box->padding[RIGHT] + box->border[RIGHT].width;
		}

		if (x >= x0 && x < x1 &&
		    y >= vy0 - (box->padding[TOP] + box->border[TOP].width) &&
		    y < vy1 + box->padding[BOTTOM] +
			box->border[BOTTOM].width) {
			*physically = true;
			return true;
		}
	} else if (x >= -box->border[LEFT].width &&
	    x < box->padding[LEFT] + box->width +
	    box->padding[RIGHT] + box->border[RIGHT].width &&
	    y >= vy0 - box->border[TOP].width &&
	    y < box->padding[TOP] + vy1 +
	    box->padding[BOTTOM] + box->border[BOTTOM].width) {
		*physically = true;
		return true;
	}
	if (box->list_marker && box->list_marker->x - box->x <= x +
	    box->list_marker->border[LEFT].width &&
	    x < box->list_marker->x - box->x +
	    box->list_marker->padding[LEFT] +
	    box->list_marker->width +
	    box->list_marker->border[RIGHT].width +
	    box->list_marker->padding[RIGHT] &&
	    box->list_marker->y - box->y <= y +
	    box->list_marker->border[TOP].width &&
	    y < box->list_marker->y - box->y +
	    box->list_marker->padding[TOP] +
	    box->list_marker->height +
	    box->list_marker->border[BOTTOM].width +
	    box->list_marker->padding[BOTTOM]) {
		*physically = true;
		return true;
	}
	if (box_used_overflow_x(box) == CSS_OVERFLOW_VISIBLE) {
		if (box->descendant_x0 <= x &&
		    x < box->descendant_x1) {
			*physically = false;
			return true;
		}
	}
	if (box_used_overflow_y(box) == CSS_OVERFLOW_VISIBLE) {
		if (box->descendant_y0 <= y &&
		    y < box->descendant_y1) {
			*physically = false;
			return true;
		}
	}
	return false;
}


/**
 * Move from box to next box in given direction, adjusting for box coord change
 *
 * \param b box to move from from
 * \param dir direction to move in
 * \param x box's global x-coord, updated to position of next box
 * \param y box's global y-coord, updated to position of next box
 *
 * If no box can be found in given direction, NULL is returned.
 */
static inline struct box *
box_move_xy(struct box *b, enum box_walk_dir dir, int *x, int *y)
{
	struct box *rb = NULL;

	/* A stuck `position: sticky` box is painted sticky_dy off its flow
	 * position, and its subtree with it; the walk has to meet it where
	 * it is drawn. Otherwise the wheel and every click over a stuck
	 * sidebar fall through to whatever flows under its paint --
	 * tests/sbclip.html: the wheel over the stuck list scrolled the
	 * page, and the list's own scrollbar arrows were dead, until the
	 * page was scrolled far enough for the sidebar to come unstuck.
	 * Moving the box keeps x and y one coordinate system for the callers
	 * that turn them into box-local coordinates. */
#define b_y(bx) ((bx)->y + (bx)->sticky_dy)

	switch (dir) {
	case BOX_WALK_CHILDREN:
		b = b->last;
		if (b == NULL)
			break;
		*x += b->x;
		*y += b_y(b);
		if (!box_is_float(b)) {
			rb = b;
			break;
		}
		/* fall through */

	case BOX_WALK_NEXT_SIBLING:
		do {
			*x -= b->x;
			*y -= b_y(b);
			b = b->prev;
			if (b == NULL)
				break;
			*x += b->x;
			*y += b_y(b);
		} while (box_is_float(b));
		rb = b;
		break;

	case BOX_WALK_PARENT:
		*x -= b->x;
		*y -= b_y(b);
		rb = b->parent;
		break;

	case BOX_WALK_FLOAT_CHILDREN:
		b = b->float_children;
		if (b == NULL)
			break;
		*x += b->x;
		*y += b_y(b);
		rb = b;
		break;

	case BOX_WALK_NEXT_FLOAT_SIBLING:
		*x -= b->x;
		*y -= b_y(b);
		b = b->next_float;
		if (b == NULL)
			break;
		*x += b->x;
		*y += b_y(b);
		rb = b;
		break;

	case BOX_WALK_FLOAT_CONTAINER:
		*x -= b->x;
		*y -= b_y(b);
		rb = b->float_container;
		break;

	default:
		assert(0 && "Bad box walk type.");
	}

	return rb;
#undef b_y
}


/**
 * Itterator for walking to next box in interaction order
 *
 * \param b	box to find next box from
 * \param x	box's global x-coord, updated to position of next box
 * \param y	box's global y-coord, updated to position of next box
 * \param skip_children	whether to skip box's children
 *
 * This walks to a boxes float children before its children.  When walking
 * children, floating boxes are skipped.
 *
 * Children and siblings are walked in REVERSE tree order, because the only
 * caller is box_at_point(), which returns the first box it finds under the
 * pointer -- and of two overlapping in-flow siblings CSS paints the LATER one
 * on top, so that is the one the click belongs to. Forward order gave it to
 * the earlier box: nike.com's mega-menu <nav> is 1253px wide inside a 676px
 * grid cell, so it lay over the header search field that follows it in the
 * tree, and every click on that field landed on the nav instead -- the field
 * could not be focused or typed into. Float children stay ahead of ordinary
 * children either way: floats paint above in-flow content.
 */
static inline struct box *
box_next_xy(struct box *b, int *x, int *y, bool skip_children)
{
	struct box *n;
	int tx, ty;

	assert(b != NULL);

	if (skip_children) {
		/* Caller is not interested in any kind of children */
		goto skip_children;
	}

	tx = *x; ty = *y;
	n = box_move_xy(b, BOX_WALK_FLOAT_CHILDREN, &tx, &ty);
	if (n) {
		/* Next node is float child */
		*x = tx;
		*y = ty;
		return n;
	}
 done_float_children:

	tx = *x; ty = *y;
	n = box_move_xy(b, BOX_WALK_CHILDREN, &tx, &ty);
	if (n) {
		/* Next node is child */
		*x = tx;
		*y = ty;
		return n;
	}

 skip_children:
	tx = *x; ty = *y;
	n = box_move_xy(b, BOX_WALK_NEXT_FLOAT_SIBLING, &tx, &ty);
	if (n) {
		/* Go to next float sibling */
		*x = tx;
		*y = ty;
		return n;
	}

	if (box_is_float(b)) {
		/* Done floats, but the float container may have children,
		 * or siblings, or ansestors with siblings.  Change to
		 * float container and move past handling its float children.
		 */
		b = box_move_xy(b, BOX_WALK_FLOAT_CONTAINER, x, y);
		goto done_float_children;
	}

	/* Go to next sibling, or nearest ancestor with next sibling. */
	while (b) {
		while (!b->prev && b->parent) {
			b = box_move_xy(b, BOX_WALK_PARENT, x, y);
			if (box_is_float(b)) {
				/* Go on to next float, if there is one */
				goto skip_children;
			}
		}
		if (!b->prev) {
			/* No more boxes */
			return NULL;
		}

		tx = *x; ty = *y;
		n = box_move_xy(b, BOX_WALK_NEXT_SIBLING, &tx, &ty);
		if (n) {
			/* Go to non-float (ancestor) sibling */
			*x = tx;
			*y = ty;
			return n;

		} else if (b->parent) {
			b = box_move_xy(b, BOX_WALK_PARENT, x, y);
			if (box_is_float(b)) {
				/* Go on to next float, if there is one */
				goto skip_children;
			}

		} else {
			/* No more boxes */
			return NULL;
		}
	}

	assert(b != NULL);
	return NULL;
}


/**
 * Check whether box is nearer mouse coordinates than current nearest box
 *
 * \param  box      box to test
 * \param  bx	    position of box, in global document coordinates
 * \param  by	    position of box, in global document coordinates
 * \param  x	    mouse point, in global document coordinates
 * \param  y	    mouse point, in global document coordinates
 * \param  dir      direction in which to search (-1 = above-left,
 *						  +1 = below-right)
 * \param  nearest  nearest text box found, or NULL if none
 *		    updated if box is nearer than existing nearest
 * \param  tx	    position of text_box, in global document coordinates
 *		    updated if box is nearer than existing nearest
 * \param  ty	    position of text_box, in global document coordinates
 *		    updated if box is nearer than existing nearest
 * \param  nr_xd    distance to nearest text box found
 *		    updated if box is nearer than existing nearest
 * \param  nr_yd    distance to nearest text box found
 *		    updated if box is nearer than existing nearest
 * \return true if mouse point is inside box
 */
static bool
box_nearer_text_box(struct box *box,
		    int bx, int by,
		    int x, int y,
		    int dir,
		    struct box **nearest,
		    int *tx, int *ty,
		    int *nr_xd, int *nr_yd)
{
	int w = box->padding[LEFT] + box->width + box->padding[RIGHT];
	int h = box->padding[TOP] + box->height + box->padding[BOTTOM];
	int y1 = by + h;
	int x1 = bx + w;
	int yd = INT_MAX;
	int xd = INT_MAX;

	if (x >= bx && x1 > x && y >= by && y1 > y) {
		*nearest = box;
		*tx = bx;
		*ty = by;
		return true;
	}

	if (box->parent->list_marker != box) {
		if (dir < 0) {
			/* consider only those children (partly) above-left */
			if (by <= y && bx < x) {
				yd = y <= y1 ? 0 : y - y1;
				xd = x <= x1 ? 0 : x - x1;
			}
		} else {
			/* consider only those children (partly) below-right */
			if (y1 > y && x1 > x) {
				yd = y > by ? 0 : by - y;
				xd = x > bx ? 0 : bx - x;
			}
		}

		/* give y displacement precedence over x */
		if (yd < *nr_yd || (yd == *nr_yd && xd <= *nr_xd)) {
			*nr_yd = yd;
			*nr_xd = xd;
			*nearest = box;
			*tx = bx;
			*ty = by;
		}
	}
	return false;
}


/**
 * Pick the text box child of 'box' that is closest to and above-left
 * (dir -ve) or below-right (dir +ve) of the point 'x,y'
 *
 * \param  box      parent box
 * \param  bx	    position of box, in global document coordinates
 * \param  by	    position of box, in global document coordinates
 * \param  fx	    position of float parent, in global document coordinates
 * \param  fy	    position of float parent, in global document coordinates
 * \param  x	    mouse point, in global document coordinates
 * \param  y	    mouse point, in global document coordinates
 * \param  dir      direction in which to search (-1 = above-left,
 *						  +1 = below-right)
 * \param  nearest  nearest text box found, or NULL if none
 *		    updated if a descendant of box is nearer than old nearest
 * \param  tx	    position of nearest, in global document coordinates
 *		    updated if a descendant of box is nearer than old nearest
 * \param  ty	    position of nearest, in global document coordinates
 *		    updated if a descendant of box is nearer than old nearest
 * \param  nr_xd    distance to nearest text box found
 *		    updated if a descendant of box is nearer than old nearest
 * \param  nr_yd    distance to nearest text box found
 *		    updated if a descendant of box is nearer than old nearest
 * \return true if mouse point is inside text_box
 */
static bool
box_nearest_text_box(struct box *box,
		     int bx, int by,
		     int fx, int fy,
		     int x, int y,
		     int dir,
		     struct box **nearest,
		     int *tx, int *ty,
		     int *nr_xd, int *nr_yd)
{
	struct box *child = box->children;
	int c_bx, c_by;
	int c_fx, c_fy;
	bool in_box = false;

	if (*nearest == NULL) {
		*nr_xd = INT_MAX / 2; /* displacement of 'nearest so far' */
		*nr_yd = INT_MAX / 2;
	}
	if (box->type == BOX_INLINE_CONTAINER) {
		int bw = box->padding[LEFT] + box->width + box->padding[RIGHT];
		int bh = box->padding[TOP] + box->height + box->padding[BOTTOM];
		int b_y1 = by + bh;
		int b_x1 = bx + bw;
		if (x >= bx && b_x1 > x && y >= by && b_y1 > y) {
			in_box = true;
		}
	}

	while (child) {
		if (child->type == BOX_FLOAT_LEFT ||
		    child->type == BOX_FLOAT_RIGHT) {
			c_bx = fx + child->x -
				scrollbar_get_offset(child->scroll_x);
			c_by = fy + child->y -
				scrollbar_get_offset(child->scroll_y);
		} else {
			c_bx = bx + child->x -
				scrollbar_get_offset(child->scroll_x);
			c_by = by + child->y -
				scrollbar_get_offset(child->scroll_y);
		}
		if (child->float_children) {
			c_fx = c_bx;
			c_fy = c_by;
		} else {
			c_fx = fx;
			c_fy = fy;
		}
		if (in_box && child->text && !child->object) {
			if (box_nearer_text_box(child,
						c_bx, c_by, x, y, dir, nearest,
						tx, ty, nr_xd, nr_yd))
				return true;
		} else {
			if (child->list_marker) {
				if (box_nearer_text_box(
						child->list_marker,
						c_bx + child->list_marker->x,
						c_by + child->list_marker->y,
						x, y, dir, nearest,
						tx, ty, nr_xd, nr_yd))
					return true;
			}
			if (box_nearest_text_box(child, c_bx, c_by,
						 c_fx, c_fy,
						 x, y, dir, nearest, tx, ty,
						 nr_xd, nr_yd))
				return true;
		}
		child = child->next;
	}

	return false;
}


/* A box whose `type` is not a box_type at all is memory that USED to be a
 * box: someone is walking a chain a re-box already freed, and every field
 * read after that is whatever malloc has put there since. youtube.com's
 * watch page faulted in scrollbar_get_offset() on a `scroll_y` of
 * 0x65680000 -- two bytes of a string -- reached from this walk.
 *
 * One compare against the last enumerator, on a loop that is already several
 * loads per level: cheap enough for a path this hot, and it turns the page
 * fault into the answer every caller of box_coords_safe() already handles --
 * "cannot place this box", i.e. repaint everything. */
static bool box_chain_alive(const struct box *box)
{
	/* NULL first: on ColibriOS address 0 is mapped -- it holds the
	 * MENUET02 header -- so a NULL box reads `type` as 'MENU' and a
	 * `parent` invented out of the header rather than faulting here. */
	if (box == NULL)
		return false;
	return (unsigned int) box->type <= (unsigned int) BOX_INLINE_GRID;
}

/* Say so once, with the stack, so the walker holding the stale pointer can be
 * named instead of guessed at. Budgeted: a freed subtree gets walked again on
 * every mutation until whoever holds it lets go. */
static void box_chain_dead_report(const struct box *box)
{
	extern void nsk_log(const char *);
	extern void nsk_log_stack(const char *, int);
	static int budget = 6;
	char b[120];

	if (budget <= 0)
		return;
	budget--;
	if (box == NULL) {
		snprintf(b, sizeof(b), "BOXDEAD box=NULL\n");
	} else {
		snprintf(b, sizeof(b),
			 "BOXDEAD box=%p type=%08x parent=%p\n",
			 (const void *) box, (unsigned int) box->type,
			 (const void *) box->parent);
	}
	nsk_log(b);
	nsk_log_stack("BOXDEADSTK", 0);
}

/**
 * Name the box whose computed style has gone, and who was reading it.
 *
 * The same shape as BOXDEAD above, for the other half of the same problem: a
 * box tree that outlives what it points at. A style released once too often
 * leaves `box->style` pointing into freed memory, and every getter then reads
 * whatever the allocator handed the block to next. Most of them return a
 * small enum and merely lie; `transform` returns a POINTER, and layout walks
 * it -- ebay.com faulted in layout_get_translate_style() on a `transform`
 * slot holding four bytes of CSS text ("ize:", the tail of a property name).
 *
 * Budgeted, and paired with the stack scan: the release is what wants finding,
 * and the reader is only where it surfaced.
 */
static void box_style_dead_report(const struct box *box,
		const css_computed_style *style, const void *items,
		uint32_t count, const char *what)
{
	extern void nsk_log(const char *);
	extern void nsk_log_stack(const char *, int);
	/* 8 was spent by layout's `baseline` reports long before the paint
	 * that faulted on the same kind of style (telegram, 2026-09-13). */
	static int budget = 40;
	dom_string *nm = NULL, *cls = NULL;
	bool alive = box != NULL && box_chain_alive(box);
	char b[240];

	if (budget <= 0)
		return;
	budget--;

	/* Only if the BOX itself is sound: a dead box reached through a dead
	 * style would fault in here instead of reporting. */
	if (alive && box->node != NULL) {
		(void) dom_node_get_node_name(box->node, &nm);
		(void) dom_element_get_attribute((dom_element *) box->node,
				corestring_dom_class, &cls);
	}

	snprintf(b, sizeof(b),
		 "STYLEDEAD %s box=%p live=%d type=%d style=%p count=%08x "
		 "items=%p par=%p/t%d <%.16s.%.48s>\n",
		 what, (const void *) box, (int) alive,
		 alive ? (int) box->type : -1,
		 (const void *) style, (unsigned int) count, items,
		 alive ? (const void *) box->parent : NULL,
		 (alive && box->parent != NULL) ? (int) box->parent->type : -1,
		 nm != NULL ? dom_string_data(nm) : "-",
		 cls != NULL ? dom_string_data(cls) : "-");
	nsk_log(b);

	if (nm != NULL)
		dom_string_unref(nm);
	if (cls != NULL)
		dom_string_unref(cls);

	nsk_log_stack("STYLEDEADSTK", 0);
}

/* Exported function documented in html/box_inspect.h */
bool box_style_sound(const struct box *box, const css_computed_style *style,
		const char *what)
{
	uint32_t count = 0;

	if (style == NULL)
		return false;
	if (css_computed_style_is_live(style, &count))
		return true;
	box_style_dead_report(box, style, NULL, count, what);
	return false;
}

/* Exported function documented in html/box_inspect.h */
bool box_transform_items(const struct box *box,
		const css_computed_style *style,
		const css_computed_transform_item **items)
{
	const css_computed_transform_item *list = NULL;
	uint32_t count = 0;

	if (items != NULL) {
		*items = NULL;
	}

	if (style == NULL) {
		return false;
	}

	if (css_computed_style_is_live(style, &count) == false) {
		box_style_dead_report(box, style, NULL, count, "style");
		return false;
	}

	if (css_computed_transform(style, &list) != CSS_TRANSFORM_SET) {
		return false;
	}

	/* The list is malloc()ed and its first member is a byte, but every
	 * member after that is 4-aligned, so the block is too. A style that
	 * passed the refcount test above and still has a specifier here that
	 * cannot be an allocation is a block whose tail survived reuse. */
	if (list == NULL || (((uintptr_t) list) & 3u) != 0) {
		box_style_dead_report(box, style, list, count, "items");
		return false;
	}

	if (items != NULL) {
		*items = list;
	}

	return true;
}

/* The other arm of box_coords_safe(): a float layout has not placed yet.
 *
 * BOXDEAD covers the freed-chain arm; this one had no trace at all, so a
 * caller that still used box_coords() showed up only as the bare
 * "ASSERT box_inspect.c (box_coords): placed" that killed roblox.com. Name
 * the box and the caller the same way, budgeted -- a page mid-re-box can
 * refuse many times over, and the refusal itself is correct.
 */
static void box_unplaced_float_report(const struct box *box)
{
	extern void nsk_log(const char *);
	extern void nsk_log_stack(const char *, int);
	static int budget = 6;
	dom_string *nm = NULL, *cls = NULL;
	char b[220];

	const struct box *named = box;

	if (budget <= 0)
		return;
	budget--;

	/* The float box is the anonymous wrapper box_construct puts around
	 * a floated element; its node is NULL and every line read `<-.->`
	 * (2026-09-06 sweep, all 41). The element is the wrapper's child. */
	if (named->node == NULL && named->children != NULL &&
	    named->children->node != NULL)
		named = named->children;

	if (named->node != NULL) {
		dom_node_type nt = DOM_TEXT_NODE;

		(void) dom_node_get_node_name(named->node, &nm);
		/* Only on an element. A dom_element_* call on a text node
		 * does not fail, it dispatches through the wrong vtable slot
		 * and runs a different method entirely -- and an anonymous
		 * box's node is exactly that. */
		if (dom_node_get_node_type(named->node, &nt) == DOM_NO_ERR &&
		    nt == DOM_ELEMENT_NODE) {
			(void) dom_element_get_attribute(
				(dom_element *) named->node,
				corestring_dom_class, &cls);
		}
	}

	snprintf(b, sizeof(b),
		 "BOXUNPLACED box=%p type=%d par=%p wh=%dx%d <%.16s.%.40s>%s\n",
		 (const void *) box, (int) box->type,
		 (const void *) box->parent, box->width, box->height,
		 nm != NULL ? dom_string_data(nm) : "-",
		 cls != NULL ? dom_string_data(cls) : "-",
		 named != box ? " (child)" : "");
	nsk_log(b);

	if (nm != NULL)
		dom_string_unref(nm);
	if (cls != NULL)
		dom_string_unref(cls);

	nsk_log_stack("BOXUNPLACEDSTK", 0);
}

/* Exported function documented in html/box_inspect.h */
bool box_coords_safe(struct box *box, int *x, int *y)
{
	if (box_chain_alive(box) == false) {
		box_chain_dead_report(box);
		return false;
	}
	*x = box->x;
	*y = box->y;
	while (box->parent) {
		if (box_is_float(box)) {
			if (box->float_container == NULL) {
				box_unplaced_float_report(box);
				return false;
			}
			box = box->float_container;
		} else {
			box = box->parent;
		}
		if (box_chain_alive(box) == false) {
			box_chain_dead_report(box);
			return false;
		}
		*x += box->x - scrollbar_get_offset(box->scroll_x);
		*y += box->y - box_scroll_offset_y(box);
	}
	return true;
}

/* Exported function documented in html/box.h */
int box_sticky_offset(const struct box *box)
{
	int dy = 0;

	for (; box != NULL; box = box->parent)
		dy += box->sticky_dy;
	return dy;
}


/* Exported function documented in html/box.h */
void box_coords(struct box *box, int *x, int *y)
{
	bool placed = box_coords_safe(box, x, y);

	assert(placed);
	(void) placed;
}


/* Exported function documented in html/box.h */
void box_bounds(struct box *box, struct rect *r)
{
	int width, height;

	box_coords(box, &r->x0, &r->y0);

	width = box->padding[LEFT] + box->width + box->padding[RIGHT];
	height = box->padding[TOP] + box->height + box->padding[BOTTOM];

	r->x1 = r->x0 + width;
	r->y1 = r->y0 + height;
}


/* Exported function documented in html/box_inspect.h */
struct box *
box_at_point_remapped(const css_unit_ctx *unit_len_ctx,
	     struct box *box,
	     const int x, const int y,
	     const int fixed_x, const int fixed_y,
	     int *box_x, int *box_y,
	     void (*remap)(void *ctx, struct box *box, int *x, int *y),
	     void *remap_ctx)
{
	bool skip_children;
	bool physically;

	assert(box);

	skip_children = false;
	while ((box = box_next_xy(box, box_x, box_y, skip_children))) {
		int px = x;
		int py = y;

		/* A `position: fixed` box is painted on the viewport, not
		 * at the document origin layout left it at, so the point
		 * makes the same trip before it is asked about. box_x /
		 * box_y keep accumulating in document space -- they are
		 * threaded back in for the next call and have to stay in
		 * one coordinate system. */
		if ((box->flags & FIXED_HIT) != 0) {
			px -= fixed_x;
			py -= fixed_y;
		}

		if (remap != NULL && (box->flags & SCALED_HIT) != 0) {
			remap(remap_ctx, box, &px, &py);
		}

		if (box_contains_point(unit_len_ctx, box, px - *box_x,
				       py - *box_y, &physically)) {
			*box_x -= scrollbar_get_offset(box->scroll_x);
			*box_y -= box_scroll_offset_y(box);

			if (physically)
				return box;

			skip_children = false;
		} else {
			skip_children = true;
		}
	}

	return NULL;
}


/* Exported function documented in html/box_inspect.h */
struct box *
box_at_point(const css_unit_ctx *unit_len_ctx,
	     struct box *box,
	     const int x, const int y,
	     const int fixed_x, const int fixed_y,
	     int *box_x, int *box_y)
{
	return box_at_point_remapped(unit_len_ctx, box, x, y,
				     fixed_x, fixed_y, box_x, box_y,
				     NULL, NULL);
}


/* Exported function documented in html/box.h */
struct box *box_find_by_id(struct box *box, lwc_string *id)
{
	struct box *a, *b;
	bool m;

	if (box->id != NULL &&
	    lwc_string_isequal(id, box->id, &m) == lwc_error_ok &&
	    m == true) {
		return box;
	}

	for (a = box->children; a; a = a->next) {
		if ((b = box_find_by_id(a, id)) != NULL) {
			return b;
		}
	}

	return NULL;
}


/* Exported function documented in html/box.h */
bool box_visible(struct box *box)
{
	/* visibility: hidden */
	if (box->style &&
	    css_computed_visibility(box->style) == CSS_VISIBILITY_HIDDEN) {
		return false;
	}

	return true;
}


/**
 * Print a grid container's computed column and row track lists.
 *
 * The track lists are pointer-valued computed properties, so
 * nscss_dump_computed_style() does not reach them -- and they are exactly
 * what tells a track-sizing bug apart from a cascade bug when a grid comes
 * out with the wrong number of columns.
 */
static void box_dump_grid_template(FILE *stream, const css_computed_style *s)
{
	static const struct {
		bool column;
		const char *label;
		uint8_t (*get)(const css_computed_style *style,
				const css_computed_grid_track **tracks);
	} lists[] = {
		{ true,  "cols", css_computed_grid_template_columns },
		{ false, "rows", css_computed_grid_template_rows },
	};
	size_t l;

	if (s == NULL)
		return;

	for (l = 0; l < sizeof(lists) / sizeof(lists[0]); l++) {
		const css_computed_grid_track *t = NULL;
		uint8_t type = lists[l].get(s, &t);
		size_t i;

		if (type != CSS_GRID_TEMPLATE_SET || t == NULL) {
			fprintf(stream, "%s[%s] ", lists[l].label,
				(type == CSS_GRID_TEMPLATE_NONE) ?
					"none" : "inherit");
			continue;
		}

		fprintf(stream, "%s[", lists[l].label);
		for (i = 0; t[i].min_type != CSS_GRID_TRACK_END; i++) {
			if (i > 0)
				fprintf(stream, " ");
			if (t[i].name != NULL)
				fprintf(stream, "[%.*s]",
					(int) lwc_string_length(t[i].name),
					lwc_string_data(t[i].name));
			fprintf(stream, "%u/%u", t[i].min_type, t[i].max_type);
			if (t[i].min_type == CSS_GRID_TRACK_LENGTH ||
					t[i].min_type == CSS_GRID_TRACK_FR)
				fprintf(stream, ":%g",
					FIXTOFLT(t[i].min_value));
			if (t[i].max_type == CSS_GRID_TRACK_LENGTH ||
					t[i].max_type == CSS_GRID_TRACK_FR)
				fprintf(stream, "/%g",
					FIXTOFLT(t[i].max_value));
			if (t[i].repeat != CSS_GRID_TRACK_REPEAT_NONE)
				fprintf(stream, "*rep%u", t[i].repeat);
		}
		if (t[i].name != NULL)
			fprintf(stream, " [%.*s]",
				(int) lwc_string_length(t[i].name),
				lwc_string_data(t[i].name));
		fprintf(stream, "] ");
	}
}


/* Exported function documented in html/box.h */
void box_dump(const css_unit_ctx *len_ctx, FILE *stream, struct box *box,
		unsigned int depth, bool style)
{
	unsigned int i;
	struct box *c, *prev;

	for (i = 0; i != depth; i++) {
		fprintf(stream, "  ");
	}

	fprintf(stream, "%p ", box);
	fprintf(stream, "x%i y%i w%i h%i ",
		box->x, box->y, box->width, box->height);
	if (box->max_width != UNKNOWN_MAX_WIDTH) {
		fprintf(stream, "min%i max%i ", box->min_width, box->max_width);
	}
	fprintf(stream, "desc(%i %i %i %i) ",
		box->descendant_x0, box->descendant_y0,
		box->descendant_x1, box->descendant_y1);

	fprintf(stream, "m(%i %i %i %i) ",
		box->margin[TOP], box->margin[LEFT],
		box->margin[BOTTOM], box->margin[RIGHT]);

	/* Used padding, not the computed value the style dump already shows.
	 * The two differ wherever layout reserves space -- most visibly the
	 * SCROLLBAR_WIDTH a scrolling box adds to padding[BOTTOM]/[RIGHT] --
	 * and without it there is no way to tell from a dump whether that
	 * reservation actually happened. */
	fprintf(stream, "p(%i %i %i %i) ",
		box->padding[TOP], box->padding[LEFT],
		box->padding[BOTTOM], box->padding[RIGHT]);

	/* Tag and class of the originating element. Without these a dump of a
	 * Tailwind page is unreadable: every box is an anonymous <div> and
	 * there is no way to tie a wrong width back to the markup that asked
	 * for it. */
	if (box->node != NULL) {
		dom_string *v = NULL;

		if (dom_node_get_node_name(box->node, &v) == DOM_NO_ERR &&
				v != NULL) {
			fprintf(stream, "<%.*s> ",
				(int) dom_string_byte_length(v),
				dom_string_data(v));
			dom_string_unref(v);
			v = NULL;
		}
		if (dom_element_get_attribute((struct dom_element *) box->node,
				corestring_dom_class, &v) == DOM_NO_ERR &&
				v != NULL) {
			fprintf(stream, "cls[%.*s] ",
				(int) dom_string_byte_length(v),
				dom_string_data(v));
			dom_string_unref(v);
		}
	}

	switch (box->type) {
	case BOX_BLOCK:
		fprintf(stream, "BLOCK ");
		break;

	case BOX_INLINE_CONTAINER:
		fprintf(stream, "INLINE_CONTAINER ");
		/* The strut layout_line() starts each of this container's lines
		 * from, taken from the same style by the same helper, so a dump
		 * shows directly whether it agrees with the text boxes inside. */
		if (box->parent != NULL && box->parent->style != NULL &&
				len_ctx != NULL)
			fprintf(stream, "strut%i ",
					lh__line_height_px(len_ctx,
							box->parent->style));
		break;

	case BOX_INLINE:
		fprintf(stream, "INLINE ");
		break;

	case BOX_INLINE_END:
		fprintf(stream, "INLINE_END ");
		break;

	case BOX_INLINE_BLOCK:
		fprintf(stream, "INLINE_BLOCK ");
		break;

	case BOX_TABLE:
		fprintf(stream, "TABLE [columns %i] ", box->columns);
		break;

	case BOX_TABLE_ROW:
		fprintf(stream, "TABLE_ROW ");
		break;

	case BOX_TABLE_CELL:
		fprintf(stream, "TABLE_CELL [columns %i, start %i, rows %i] ",
			box->columns,
			box->start_column,
			box->rows);
		break;

	case BOX_TABLE_ROW_GROUP:
		fprintf(stream, "TABLE_ROW_GROUP ");
		break;

	case BOX_FLOAT_LEFT:
		fprintf(stream, "FLOAT_LEFT ");
		break;

	case BOX_FLOAT_RIGHT:
		fprintf(stream, "FLOAT_RIGHT ");
		break;

	case BOX_BR:
		fprintf(stream, "BR ");
		break;

	case BOX_TEXT:
		/* The baseline is where the glyphs actually land, and it is not
		 * derivable from the box geometry alone once real font metrics
		 * are in play -- print it so a dump can be compared against
		 * another engine's text position directly. */
		fprintf(stream, "TEXT ");
		if (box->style != NULL && len_ctx != NULL) {
			plot_font_style_t fstyle;

			font_plot_style_from_css(len_ctx, box->style, &fstyle);
			fprintf(stream, "base%i pt%i lh%i ",
					font_baseline(&fstyle, box->height),
					fstyle.size / PLOT_STYLE_SCALE,
					lh__line_height_px(len_ctx,
							box->style));
		}
		break;

	case BOX_FLEX:
		fprintf(stream, "FLEX ");
		break;

	case BOX_INLINE_FLEX:
		fprintf(stream, "INLINE_FLEX ");
		break;

	case BOX_GRID:
		fprintf(stream, "GRID ");
		box_dump_grid_template(stream, box->style);
		break;

	case BOX_INLINE_GRID:
		fprintf(stream, "INLINE_GRID ");
		box_dump_grid_template(stream, box->style);
		break;

	default:
		fprintf(stream, "Unknown box type ");
	}

	if (box->text)
		fprintf(stream, "%li '%.*s' ", (unsigned long) box->byte_offset,
			(int) box->length, box->text);
	if (box->space)
		fprintf(stream, "space ");
	if (box->object) {
		fprintf(stream, "(object '%s') ",
			nsurl_access(hlcache_handle_get_url(box->object)));
	}
	if (box->iframe) {
		fprintf(stream, "(iframe) ");
	}
	if (box->gadget)
		fprintf(stream, "(gadget) ");
	if (style && box->style)
		nscss_dump_computed_style(stream, box->style);
	if (box->href)
		fprintf(stream, " -> '%s'", nsurl_access(box->href));
	if (box->target)
		fprintf(stream, " |%s|", box->target);
	if (box->title)
		fprintf(stream, " [%s]", box->title);
	if (box->id)
		fprintf(stream, " ID:%s", lwc_string_data(box->id));
	if (box->type == BOX_INLINE || box->type == BOX_INLINE_END)
		fprintf(stream, " inline_end %p", box->inline_end);
	if (box->float_children)
		fprintf(stream, " float_children %p", box->float_children);
	if (box->next_float)
		fprintf(stream, " next_float %p", box->next_float);
	if (box->float_container)
		fprintf(stream, " float_container %p", box->float_container);
	if (box->col) {
		fprintf(stream, " (columns");
		for (i = 0; i != box->columns; i++) {
			fprintf(stream, " (%s %s %i %i %i)",
				((const char *[]) {
					"UNKNOWN",
					"FIXED",
					"AUTO",
					"PERCENT",
					"RELATIVE"
						})
				[box->col[i].type],
				((const char *[]) {
					"normal",
					"positioned"})
				[box->col[i].positioned],
				box->col[i].width,
				box->col[i].min, box->col[i].max);
		}
		fprintf(stream, ")");
	}
	if (box->node != NULL) {
		dom_string *name;
		if (dom_node_get_node_name(box->node, &name) == DOM_NO_ERR) {
			fprintf(stream, " <%s>", dom_string_data(name));
			dom_string_unref(name);
		}
	}
	fprintf(stream, "\n");

	if (box->list_marker) {
		for (i = 0; i != depth; i++)
			fprintf(stream, "  ");
		fprintf(stream, "list_marker:\n");
		box_dump(len_ctx, stream, box->list_marker, depth + 1, style);
	}

	for (c = box->children; c && c->next; c = c->next)
		;
	if (box->last != c)
		fprintf(stream, "warning: box->last %p (should be %p) "
			"(box %p)\n", box->last, c, box);
	for (prev = 0, c = box->children; c; prev = c, c = c->next) {
		if (c->parent != box)
			fprintf(stream, "warning: box->parent %p (should be "
				"%p) (box on next line)\n",
				c->parent, box);
		if (c->prev != prev)
			fprintf(stream, "warning: box->prev %p (should be "
				"%p) (box on next line)\n",
				c->prev, prev);
		box_dump(len_ctx, stream, c, depth + 1, style);
	}
}


/* exported interface documented in html/box_inspect.h */
bool box_scrollbars_hidden(const struct box *box)
{
	return box->style != NULL &&
		css_computed_scrollbar_width(box->style) ==
			CSS_SCROLLBAR_WIDTH_NONE;
}


/* exported interface documented in html/box.h */
/* Measured against scroll_[xy]1, not descendant_[xy]1: the descendant bbox
 * is the PAINT extent and deliberately includes fixed-position descendants,
 * which are anchored to the viewport and create no scrollable overflow.
 * speedtest.net's Download menu keeps three `position:fixed; inset:0`
 * backdrops inside its 194px-tall `overflow-y:auto` body; the viewport-sized
 * bbox they contributed grew a vertical scrollbar Chrome does not draw. */
bool box_vscrollbar_present(const struct box * const box)
{
	return box->padding[TOP] +
		box->height +
		box->padding[BOTTOM] +
		box->border[BOTTOM].width < box->scroll_y1;
}


/* exported interface documented in html/box.h */
bool box_hscrollbar_present(const struct box * const box)
{
	return box->padding[LEFT] +
		box->width +
		box->padding[RIGHT] +
		box->border[RIGHT].width < box->scroll_x1;
}


/* exported interface documented in html/box_inspect.h */
bool box_unlaid(const struct box * const box)
{
	/* AUTO is INT_MIN, but it is defined in layout_internal.h, which is
	 * private to layout -- spell the sentinel rather than reach in. */
	return box->width == UNKNOWN_WIDTH || box->width == INT_MIN ||
			box->height == INT_MIN;
}


/* exported interface documented in html/box_inspect.h */
bool box_idle_scrollbar_shows(const struct box * const box, bool vertical)
{
	enum css_overflow_e ox, oy;

	if (box->style == NULL || box_scrollbars_hidden(box)) {
		return false;
	}

	ox = box_used_overflow_x(box);
	oy = box_used_overflow_y(box);

	if ((vertical ? oy : ox) != CSS_OVERFLOW_SCROLL) {
		return false;
	}

	/* `overflow: scroll` as the SHORTHAND, on a box that has content, is
	 * the one shape left on the old "scroll behaves like auto" rule:
	 * pages write it for a rail and hide the bar the rail cannot use with
	 * `::-webkit-scrollbar`, which libcss does not parse -- obeying the
	 * spec there put a permanent dead bar beside bbc.com's audio
	 * carousel. An author who writes `overflow-x: scroll` by itself has
	 * asked for that one bar and means it, and an EMPTY box has no
	 * content for a dead bar to sit beside -- which is every
	 * scrollbar-measuring probe on the web, an offscreen empty
	 * `overflow: scroll` div read for `offsetWidth - clientWidth`. */
	if (ox == CSS_OVERFLOW_SCROLL && oy == CSS_OVERFLOW_SCROLL &&
			box->children != NULL) {
		return false;
	}

	return true;
}


/* Exported function documented in html/box.h */
struct box *
box_pick_text_box(struct html_content *html,
		  int x, int y,
		  int dir,
		  int *dx, int *dy)
{
	struct box *text_box = NULL;
	struct box *box;
	int nr_xd, nr_yd;
	int bx, by;
	int fx, fy;
	int tx, ty;

	if (html == NULL)
		return NULL;

	box = html->layout;
	bx = box->margin[LEFT];
	by = box->margin[TOP];
	fx = bx;
	fy = by;

	if (!box_nearest_text_box(box, bx, by, fx, fy, x, y,
				  dir, &text_box, &tx, &ty, &nr_xd, &nr_yd)) {
		if (text_box && text_box->text && !text_box->object) {
			int w = (text_box->padding[LEFT] +
				 text_box->width +
				 text_box->padding[RIGHT]);
			int h = (text_box->padding[TOP] +
				 text_box->height +
				 text_box->padding[BOTTOM]);
			int x1, y1;

			y1 = ty + h;
			x1 = tx + w;

			/* ensure point lies within the text box */
			if (x < tx) x = tx;
			if (y < ty) y = ty;
			if (y > y1) y = y1;
			if (x > x1) x = x1;
		}
	}

	/* return coordinates relative to box */
	*dx = x - tx;
	*dy = y - ty;

	return text_box;
}
