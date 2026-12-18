/*
 * Copyright 2003 James Bursa <bursa@users.sourceforge.net>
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
 * HTML layout private interface.
 */

#ifndef NETSURF_HTML_LAYOUT_INTERNAL_H
#define NETSURF_HTML_LAYOUT_INTERNAL_H

#include "css/utils.h"
#include "html/font.h"
#include "html/form_internal.h"

#define AUTO INT_MIN

/**
 * Layout a block formatting context.
 *
 * \param  block            BLOCK, INLINE_BLOCK, or TABLE_CELL to layout
 * \param  viewport_height  Height of viewport in pixels or -ve if unknown
 * \param  content          Memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 *
 * This function carries out layout of a block and its children, as described
 * in CSS 2.1 9.4.1.
 */
bool layout_block_context(
		struct box *block,
		int viewport_height,
		html_content *content);

/**
 * Layout a table.
 *
 * \param  table            table to layout
 * \param  available_width  width of containing block
 * \param  content          memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
bool layout_table(
		struct box *table,
		int available_width,
		html_content *content);

/**
 * Centre a <select> gadget's label vertically in its box.
 *
 * Idempotent, so it can be called again once a later pass -- a flex line's
 * cross-axis stretch -- has changed the control's height.
 *
 * \param[in] box  box to adjust; ignored unless it is a select gadget
 */
void layout_select_centre_content(struct box *box);

/**
 * Layout a flex container.
 *
 * \param[in] flex             table to layout
 * \param[in] available_width  width of containing block
 * \param[in] content          memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
bool layout_flex(
		struct box *flex,
		int available_width,
		html_content *content);

/**
 * Current reflow pass generation for the flex layout memo (see
 * layout_flex_item()). Bumped by layout_flex_new_pass() at every
 * layout_document() entry, so memos recorded under an older generation --
 * i.e. against a box tree or styles that may since have changed -- can only
 * miss. Starts at 1; box_create() initialises boxes to 0.
 */
extern unsigned layout_flex__memo_gen;

/**
 * Invalidate every flex layout memo: the next reflow pass begins.
 */
void layout_flex_new_pass(void);

/**
 * Lay out a flex or grid item whose box type is not one an item may have.
 *
 * The recovery both container engines share for a stray child, in place of
 * the upstream assert; see the definition in layout_flex.c for what it can
 * and cannot lay out. Logs FLEXSTRAY naming the box and its element.
 *
 * \param[in] b                Item box of an unexpected type
 * \param[in] content          Content the box belongs to
 * \param[in] available_width  Width to lay a nested container out at
 * \return true on success, false on memory exhaustion
 */
bool layout_flex__item_stray_box(
		struct box *b,
		html_content *content,
		int available_width);

/**
 * Put a flex or grid container's child list back in a shape its items may
 * have, if something reached layout without box_normalise_flex() having
 * visited the container. See the definition in layout_flex.c.
 *
 * \param[in] flex     Flex or grid container about to be laid out
 * \param[in] content  Content the container belongs to
 */
void layout_flex__repair_items(struct box *flex, html_content *content);

/**
 * Layout a grid container.
 *
 * \param[in] grid             grid container box to layout
 * \param[in] available_width  width of containing block
 * \param[in] content          memory pool for any new boxes
 * 
eturn  true on success, false on memory exhaustion
 */
bool layout_grid(
		struct box *grid,
		int available_width,
		html_content *content);

/**
 * Intrinsic min/max content width of a grid container.
 *
 * A grid's columns sit side by side, so its intrinsic widths are the SUM of
 * the per-column contributions plus the column gaps -- not the maximum over
 * its children, which is what the generic block code computes.
 *
 * \param[in]  grid     grid container box, children already measured
 * \param[out] min_out  updated with the min-content width (content box)
 * \param[out] max_out  updated with the max-content width (content box)
 * \param[in]  content  content the box belongs to
 */
void layout_minmax_grid(
		struct box *grid,
		int *min_out,
		int *max_out,
		const html_content *content);

/**
 * Reserve room in a box's padding for a scrollbar it will be given.
 *
 * Only boxes whose axis really overflows get the space, matching
 * box_ensure_scrollbars()' decision at redraw time -- reserving for a bar
 * that will not be painted would leave a dead strip.  The box's size on the
 * axis must already be resolved.
 *
 * \param  box    Box to make room in. BOX_BLOCK, BOX_FLEX or BOX_GRID
 *                (or their inline-level forms).
 * \param  which  Which scrollbar to make space for. Must be RIGHT or BOTTOM.
 */
void layout_block_add_scrollbar(struct box *box, int which);

/**
 * Rightmost edge of a box's laid-out content, in the box's own coordinate
 * space.
 *
 * The scrollable overflow of a box, as CSS defines it: out-of-flow
 * descendants anchored outside the box do not count, however far right they
 * sit. Both the layout-time reservation (layout_block_add_scrollbar()) and
 * the redraw-time decision (box_ensure_scrollbars()) ask this, so the two
 * cannot disagree and paint a bar over content no room was left for.
 *
 * \param  box    Box whose content extent is wanted.
 * \param  depth  Recursion budget; 8 is what layout uses.
 * 
eturn rightmost content edge relative to box's left padding edge.
 */
int layout_content_right_edge(struct box *box, int depth);

/**
 * Lowest edge of a box's laid-out content, in the box's own coordinate
 * space: layout_content_right_edge() down the other axis.
 *
 * \param  box    Box whose content extent is wanted.
 * \param  depth  Recursion budget; 8 is what layout uses.
 * \return lowest content edge relative to box's top padding edge.
 */
int layout_content_bottom_edge(struct box *box, int depth);


/**
 * Baseline of the FIRST in-flow line box inside an already laid out box.
 *
 * The mirror of the last-line baseline that inline layout wants: a flex item
 * aligns on its first baseline (CSS Flexbox 8.5), not its last.
 *
 * \param  unit_len_ctx  length conversion context
 * \param  b             box to inspect, already laid out
 * \param  baseline      updated with the distance from b's content-box top
 *                       down to that baseline
 * \return true if an in-flow line box was found
 */
bool layout_first_line_baseline(const css_unit_ctx *unit_len_ctx,
		const struct box *b, int *baseline);

typedef uint8_t (*css_len_func)(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);
typedef uint8_t (*css_border_style_func)(
		const css_computed_style *style);
typedef uint8_t (*css_border_color_func)(
		const css_computed_style *style,
		css_color *color);

/** Array of per-side access functions for computed style margins. */
extern const css_len_func margin_funcs[4];

/** Array of per-side access functions for computed style paddings. */
extern const css_len_func padding_funcs[4];

/** Array of per-side access functions for computed style border_widths. */
extern const css_len_func border_width_funcs[4];

/** Array of per-side access functions for computed style border styles. */
extern const css_border_style_func border_style_funcs[4];

/** Array of per-side access functions for computed style border colors. */
extern const css_border_color_func border_color_funcs[4];

/** Layout helper: Check whether box is a float. */
static inline bool lh__box_is_float_box(const struct box *b)
{
	return b->type == BOX_FLOAT_LEFT ||
	       b->type == BOX_FLOAT_RIGHT;
}

/** Layout helper: Check whether box takes part in inline flow. */
static inline bool lh__box_is_inline_flow(const struct box *b)
{
	return b->type == BOX_INLINE ||
	       b->type == BOX_INLINE_FLEX ||
	       b->type == BOX_INLINE_GRID ||
	       b->type == BOX_INLINE_BLOCK ||
	       b->type == BOX_TEXT ||
	       b->type == BOX_INLINE_END;
}

/** Layout helper: Check whether box takes part in inline flow. */
static inline bool lh__box_is_flex_container(const struct box *b)
{
	return b->type == BOX_FLEX ||
	       b->type == BOX_INLINE_FLEX;
}

/** Layout helper: Check whether box takes part in inline flow. */
static inline bool lh__box_is_flex_item(const struct box *b)
{
	return (b->parent != NULL) && lh__box_is_flex_container(b->parent);
}

/**
 * Layout helper: does this box establish a block formatting context?
 *
 * A block whose overflow is not `visible` does, and so does
 * `display: flow-root` -- which exists for no other reason. CSS 2.1 left
 * authors reaching for `overflow: hidden` to contain a float and living with
 * the clipping that came with it; flow-root is the same containment without
 * it, and it is what a modern stylesheet writes instead of a clearfix.
 */
static inline bool lh__box_establishes_bfc(const struct box *b)
{
	if (b->style == NULL)
		return false;

	if (css_computed_display(b->style, false) == CSS_DISPLAY_FLOW_ROOT)
		return true;

	return css_computed_overflow_x(b->style) != CSS_OVERFLOW_VISIBLE ||
	       css_computed_overflow_y(b->style) != CSS_OVERFLOW_VISIBLE;
}

/** Layout helper: Check whether box is a grid container. */
static inline bool lh__box_is_grid_container(const struct box *b)
{
	return b->type == BOX_GRID ||
	       b->type == BOX_INLINE_GRID;
}

/** Layout helper: Check whether box is a grid item. */
static inline bool lh__box_is_grid_item(const struct box *b)
{
	return (b->parent != NULL) && lh__box_is_grid_container(b->parent);
}

/** Layout helper: Check whether box is inline level. (Includes BR.) */
static inline bool lh__box_is_inline_level(const struct box *b)
{
	return lh__box_is_inline_flow(b) ||
	       b->type == BOX_BR;
}

/** Layout helper: Check whether box is inline level. (Includes BR, floats.) */
static inline bool lh__box_is_inline_content(const struct box *b)
{
	return lh__box_is_float_box(b) ||
	       lh__box_is_inline_level(b);
}

/** Layout helper: Check whether box is an object. */
static inline bool lh__box_is_object(const struct box *b)
{
	return b->object ||
	       (b->flags & (IFRAME | REPLACE_DIM));
}

/**
 * Layout helper: fetch a usable declared `aspect-ratio` from a box.
 *
 * Both terms may be fractional (`1.85 / 1`), so they come back scaled by a
 * thousand; only their quotient is ever used.
 *
 * \param  box  Box to inspect
 * \param  num  Updated with the width part of the ratio
 * \param  den  Updated with the height part of the ratio
 * \return true if the box carries a usable ratio
 */
static inline bool lh__box_declared_ratio(const struct box *box,
		int *num, int *den)
{
	css_fixed n = 0, d = 0;

	if (box->style == NULL)
		return false;

	if (css_computed_aspect_ratio(box->style, &n, &d) !=
			CSS_ASPECT_RATIO_SET)
		return false;

	/* Hand back the raw 22.10 fixed values. Only the quotient is ever
	 * used, and both terms carry the same scale, so this is exact -- and
	 * it does not overflow. Scaling by a thousand first did: css_fixed
	 * saturates at INT_MAX, so `aspect-ratio: 2291/1080` (shopify.com's
	 * hero card) came back as 2097151/1080000 -- a ratio of 1.94 instead
	 * of 2.12 -- while `9/11` was small enough to survive. The fixed
	 * point's own 1/1024 is finer than the 1/1000 it replaces. */
	*num = (int) n;
	*den = (int) d;

	return *num > 0 && *den > 0;
}

/** Layout helper: Check whether box is replaced. */
static inline bool lh__box_is_replace(const struct box *b)
{
	return b->gadget ||
	       lh__box_is_object(b);
}

/** Layout helper: Check for CSS border on given side. */
static inline bool lh__have_border(
		enum box_side side,
		const css_computed_style *style)
{
	return border_style_funcs[side](style) != CSS_BORDER_STYLE_NONE;
}

static inline bool lh__box_is_absolute(const struct box *b)
{
	return css_computed_position(b->style) == CSS_POSITION_ABSOLUTE ||
	       css_computed_position(b->style) == CSS_POSITION_FIXED;
}

/**
 * Used value, in device pixels, of a box's row-gap or column-gap.
 *
 * `normal` -- the initial value, and the only sensible one for multicol --
 * means "no gap" for flex and grid containers, which is what every caller
 * here wants. A negative gap is not a thing; clamp it away.
 */
static inline int lh__gap_px(
		const struct box *b,
		bool row,
		const css_unit_ctx *unit_len_ctx)
{
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type;
	int gap;

	if (b->style == NULL) {
		return 0;
	}

	type = row ? css_computed_row_gap(b->style, &len, &unit) :
		     css_computed_column_gap(b->style, &len, &unit);

	if (type != (row ? CSS_ROW_GAP_SET : CSS_COLUMN_GAP_SET)) {
		return 0;
	}

	/* A percentage gap resolves against the container's own content box
	 * in the gap's axis (CSS Box Alignment 3 8.3), which
	 * css_unit_len2device_px() cannot do: it has no basis to multiply by
	 * and returns the raw number, so `column-gap: 10%` came out as 10px
	 * -- and `gap: 2%`, the common Tailwind-ish idiom, as 2px.
	 *
	 * An indefinite basis makes the percentage resolve to zero rather
	 * than to something invented, which is what a block-axis percentage
	 * gets in an auto-height container. */
	if (unit == CSS_UNIT_PCT) {
		int basis = row ? b->height : b->width;

		if (basis == AUTO || basis < 0) {
			return 0;
		}

		gap = FIXTOINT(FDIV(FMUL(len, INTTOFIX(basis)),
				INTTOFIX(100)));

		return gap > 0 ? gap : 0;
	}

	gap = nscss_px_trunc(css_unit_len2device_px(b->style, unit_len_ctx,
			len, unit));

	return gap > 0 ? gap : 0;
}

static inline bool lh__flex_main_is_horizontal(const struct box *flex)
{
	const css_computed_style *style = flex->style;

	assert(style != NULL);

	switch (css_computed_flex_direction(style)) {
	default:                        /* Fallthrough. */
	case CSS_FLEX_DIRECTION_ROW:    /* Fallthrough. */
	case CSS_FLEX_DIRECTION_ROW_REVERSE:
		return true;
	case CSS_FLEX_DIRECTION_COLUMN: /* Fallthrough. */
	case CSS_FLEX_DIRECTION_COLUMN_REVERSE:
		return false;
	}
}

static inline bool lh__flex_direction_reversed(const struct box *flex)
{
	switch (css_computed_flex_direction(flex->style)) {
	default:                             /* Fallthrough. */
	case CSS_FLEX_DIRECTION_ROW_REVERSE: /* Fallthrough. */
	case CSS_FLEX_DIRECTION_COLUMN_REVERSE:
		return true;
	case CSS_FLEX_DIRECTION_ROW: /* Fallthrough. */
	case CSS_FLEX_DIRECTION_COLUMN:
		return false;
	}
}

static inline int lh__non_auto_margin(const struct box *b, enum box_side side)
{
	return (b->margin[side] == AUTO) ? 0 : b->margin[side];
}

static inline int lh__delta_outer_height(const struct box *b)
{
	return b->padding[TOP] +
	       b->padding[BOTTOM] +
	       b->border[TOP].width +
	       b->border[BOTTOM].width +
	       lh__non_auto_margin(b, TOP) +
	       lh__non_auto_margin(b, BOTTOM);
}

static inline int lh__delta_outer_width(const struct box *b)
{
	return b->padding[LEFT] +
	       b->padding[RIGHT] +
	       b->border[LEFT].width +
	       b->border[RIGHT].width +
	       lh__non_auto_margin(b, LEFT) +
	       lh__non_auto_margin(b, RIGHT);
}

static inline int lh__delta_outer_main(
		const struct box *flex,
		const struct box *b)
{
	if (lh__flex_main_is_horizontal(flex)) {
		return lh__delta_outer_width(b);
	} else {
		return lh__delta_outer_height(b);
	}
}

static inline int lh__delta_outer_cross(
		const struct box *flex,
		const struct box *b)
{
	if (lh__flex_main_is_horizontal(flex) == false) {
		return lh__delta_outer_width(b);
	} else {
		return lh__delta_outer_height(b);
	}
}

static inline int *lh__box_size_main_ptr(
		bool horizontal,
		struct box *b)
{
	return horizontal ? &b->width : &b->height;
}

static inline int *lh__box_size_cross_ptr(
		bool horizontal,
		struct box *b)
{
	return horizontal ? &b->height : &b->width;
}

static inline int lh__box_size_main(
		bool horizontal,
		const struct box *b)
{
	return horizontal ? b->width : b->height;
}

static inline int lh__box_size_cross(
		bool horizontal,
		const struct box *b)
{
	return horizontal ? b->height : b->width;
}

static inline bool lh__box_size_cross_is_auto(
		bool horizontal,
		struct box *b)
{
	css_fixed length;
	css_unit unit;

	if (horizontal) {
		return css_computed_height(b->style,
				&length, &unit) == CSS_HEIGHT_AUTO;
	} else {
		return css_computed_width(b->style,
				&length, &unit) == CSS_WIDTH_AUTO;
	}
}

/**
 * Reduce a CSS Box Alignment value to one this layout implements.
 *
 * The spec gives each property a dozen keywords naming four or five distinct
 * behaviours. In a horizontal-tb, left-to-right box -- the only writing mode
 * laid out here -- `self-start` IS `start` and `self-end` IS `end`, and
 * `first baseline` is `baseline` by definition; those are equalities, not
 * approximations.
 *
 * `normal` is the initial value and behaves as `stretch` for a flex item.
 * `last baseline` is a genuinely different alignment that nothing here
 * computes, so it falls back to `start` rather than being dropped.
 *
 * `safe` is not a position and is masked off; ask for it separately with
 * lh__align_is_safe(), at a point where the free space is known.
 */
static inline enum css_align_self_e lh__align_self_position(uint8_t value)
{
	switch (value & CSS_ALIGN_POSITION_MASK) {
	case CSS_ALIGN_SELF_NORMAL:
		return CSS_ALIGN_SELF_STRETCH;
	case CSS_ALIGN_SELF_SELF_START:
		return CSS_ALIGN_SELF_FLEX_START;
	case CSS_ALIGN_SELF_SELF_END:
		return CSS_ALIGN_SELF_FLEX_END;
	case CSS_ALIGN_SELF_LAST_BASELINE:
		return CSS_ALIGN_SELF_FLEX_START;
	default:
		return (enum css_align_self_e)
				(value & CSS_ALIGN_POSITION_MASK);
	}
}

/**
 * Reduce a justify-content value to one this layout implements.
 *
 * Same equalities as lh__align_self_position(), on the inline axis: in a
 * left-to-right box `left` is `start` and `right` is `end`. `normal` and
 * `stretch` both behave as `flex-start` for a flex container (CSS Box
 * Alignment 3 s8.1), and a baseline has no meaning between lines, so it
 * takes the start edge too.
 */
static inline enum css_justify_content_e lh__justify_content_position(
		uint8_t value)
{
	switch (value & CSS_ALIGN_POSITION_MASK) {
	case CSS_JUSTIFY_CONTENT_NORMAL:
	case CSS_JUSTIFY_CONTENT_STRETCH:
	case CSS_JUSTIFY_CONTENT_BASELINE:
	case CSS_JUSTIFY_CONTENT_LAST_BASELINE:
	case CSS_JUSTIFY_CONTENT_LEFT:
	case CSS_JUSTIFY_CONTENT_START:
		return CSS_JUSTIFY_CONTENT_FLEX_START;
	case CSS_JUSTIFY_CONTENT_RIGHT:
	case CSS_JUSTIFY_CONTENT_END:
		return CSS_JUSTIFY_CONTENT_FLEX_END;
	default:
		return (enum css_justify_content_e)
				(value & CSS_ALIGN_POSITION_MASK);
	}
}

/**
 * Reduce a justify-content value to a MAIN-AXIS one for a flex container.
 *
 * `start`/`end` and `left`/`right` name the writing-mode edges (CSS Box
 * Alignment 5.1): on a row-reverse container `end` is still the right
 * edge, which along the reversed main axis is flex-START. The plain
 * lh__justify_content_position() maps them to the flex-* pair as if the
 * axis were never reversed, which is right for grid and wrong here:
 * washingtonpost.com's header packs `justify-content: end` into a
 * `flex-direction: row-reverse` third, and the buttons landed against the
 * LEFT edge of it, on top of the centred logo.
 *
 * \param value          the computed justify-content
 * \param main_reversed  whether the main axis runs against the inline
 *                       direction (row-reverse / column-reverse)
 */
static inline enum css_justify_content_e lh__justify_content_main(
		uint8_t value, bool main_reversed)
{
	switch (value & CSS_ALIGN_POSITION_MASK) {
	case CSS_JUSTIFY_CONTENT_LEFT:
	case CSS_JUSTIFY_CONTENT_START:
		return main_reversed ? CSS_JUSTIFY_CONTENT_FLEX_END :
				CSS_JUSTIFY_CONTENT_FLEX_START;
	case CSS_JUSTIFY_CONTENT_RIGHT:
	case CSS_JUSTIFY_CONTENT_END:
		return main_reversed ? CSS_JUSTIFY_CONTENT_FLEX_START :
				CSS_JUSTIFY_CONTENT_FLEX_END;
	default:
		return lh__justify_content_position(value);
	}
}

/**
 * Reduce an align-content value to one this layout implements.
 */
static inline enum css_align_content_e lh__align_content_position(
		uint8_t value)
{
	switch (value & CSS_ALIGN_POSITION_MASK) {
	case CSS_ALIGN_CONTENT_NORMAL:
		return CSS_ALIGN_CONTENT_STRETCH;
	case CSS_ALIGN_CONTENT_BASELINE:
	case CSS_ALIGN_CONTENT_LAST_BASELINE:
		return CSS_ALIGN_CONTENT_FLEX_START;
	default:
		return (enum css_align_content_e)
				(value & CSS_ALIGN_POSITION_MASK);
	}
}

/** Did the author write `safe` on this alignment? */
static inline bool lh__align_is_safe(uint8_t value)
{
	return (value & CSS_ALIGN_SAFE) != 0;
}

/** align-self of a flex item, `auto` resolved against its container. */
static inline uint8_t lh__box_align_self_raw(
		const struct box *flex,
		const struct box *item)
{
	uint8_t align_self = css_computed_align_self(item->style);

	if ((align_self & CSS_ALIGN_POSITION_MASK) == CSS_ALIGN_SELF_AUTO) {
		align_self = css_computed_align_items(flex->style);
	}

	return align_self;
}

static inline enum css_align_self_e lh__box_align_self(
		const struct box *flex,
		const struct box *item)
{
	return lh__align_self_position(lh__box_align_self_raw(flex, item));
}

/**
 * Convert a border-width to device pixels.
 *
 * css_unit_len2device_px() rounds the pixels-per-unit to a whole number before
 * scaling by the length, so at the 90dpi default one rem is 15 device px and
 * the ubiquitous 0.0625rem hairline comes out as 0.9375, which truncates away
 * entirely. A border that was asked for must not vanish: browsers keep a
 * non-zero width at one device pixel, so do the same.
 *
 * \param unit_len_ctx  CSS length conversion context for document
 * \param style         style the width came from
 * \param value         specified border-width
 * \param unit          unit of value
 * \return border width in device pixels
 */
static inline int lh__border_width_px(
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style,
		css_fixed value,
		css_unit unit)
{
	int px = nscss_px_trunc(css_unit_len2device_px(style, unit_len_ctx,
			value, unit));

	if (px == 0 && value > 0) {
		px = 1;
	}

	return px;
}

/**
 * Determine width of margin, borders, and padding on one side of a box.
 *
 * \param unit_len_ctx  CSS length conversion context for document
 * \param style    style to measure
 * \param side     side of box to measure
 * \param margin   whether margin width is required
 * \param border   whether border width is required
 * \param padding  whether padding width is required
 * \param fixed    increased by sum of fixed margin, border, and padding
 * \param frac     increased by sum of fractional margin and padding
 */
static inline void calculate_mbp_width(
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style,
		unsigned int side,
		bool margin,
		bool border,
		bool padding,
		int *fixed,
		float *frac)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	assert(style);

	/* margin */
	if (margin) {
		enum css_margin_e type;

		type = margin_funcs[side](style, &value, &unit);
		if (type == CSS_MARGIN_SET) {
			if (unit == CSS_UNIT_CALC ||
					unit == CSS_UNIT_CALC_CQW) {
				css_fixed px = 0, pct = 0;

				if (css_unit_calc_parts(value, &px,
						&pct) == CSS_OK) {
					*fixed += nscss_px_trunc(
						css_unit_len2device_px(style,
							unit_len_ctx, px,
							CSS_UNIT_PX));
					*frac += FIXTOFLT(FDIV(pct, F_100));
				}
			} else if (unit == CSS_UNIT_PCT ||
					unit == CSS_UNIT_CQW) {
				*frac += FIXTOFLT(FDIV(value, F_100));
			} else {
				*fixed += nscss_px_trunc(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));
			}
		}
	}

	/* border */
	if (border) {
		if (lh__have_border(side, style)) {
			border_width_funcs[side](style, &value, &unit);

			*fixed += lh__border_width_px(unit_len_ctx, style,
					value, unit);
		}
	}

	/* padding */
	if (padding) {
		padding_funcs[side](style, &value, &unit);
		if (unit == CSS_UNIT_CALC || unit == CSS_UNIT_CALC_CQW) {
			css_fixed px = 0, pct = 0;

			if (css_unit_calc_parts(value, &px, &pct) == CSS_OK) {
				*fixed += nscss_px_trunc(css_unit_len2device_px(
						style, unit_len_ctx, px,
						CSS_UNIT_PX));
				*frac += FIXTOFLT(FDIV(pct, F_100));
			}
		} else if (unit == CSS_UNIT_PCT || unit == CSS_UNIT_CQW) {
			*frac += FIXTOFLT(FDIV(value, F_100));
		} else {
			*fixed += nscss_px_trunc(css_unit_len2device_px(
					style, unit_len_ctx,
					value, unit));
		}
	}
}

/**
 * Used border + padding on one side of a box, as a css_fixed in device px.
 *
 * The same inputs calculate_mbp_width() takes for (border, padding), but the
 * percentage is resolved against BASIS at full fixed-point precision instead
 * of being folded into a float fraction -- so a caller summing both sides
 * rounds the pair once, exactly as layout_find_dimensions() rounds the two
 * used paddings.
 *
 * @param unit_len_ctx  CSS length conversion context for document
 * @param style         style to measure
 * @param side          side of box to measure
 * @param basis         what a percentage is of, in device pixels
 * @return border + padding for that side
 */
static inline css_fixed lh__border_padding_fx(
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style,
		unsigned int side,
		int basis)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	css_fixed total = 0;

	assert(style);

	if (lh__have_border(side, style)) {
		border_width_funcs[side](style, &value, &unit);
		total += INTTOFIX(lh__border_width_px(unit_len_ctx, style,
				value, unit));
	}

	value = 0;
	unit = CSS_UNIT_PX;
	padding_funcs[side](style, &value, &unit);
	total += nscss_len2fx_pct(style, unit_len_ctx, value, unit, basis);

	return total;
}

/**
 * Border + padding across one axis, in device px, rounded EXACTLY as
 * layout_find_dimensions() rounds the box's own border[] and padding[].
 *
 * The box-sizing conversion has to take off the border and padding the box
 * will actually use. It used to sum the two sides in ONE fixed-point value,
 * which is right for the fraction-capable units the padding array pairs too
 * (`padding: 0 8%` on neocities.org: 79 + 80, not 79 + 79) and wrong for
 * absolute ones, which that array floors per side and leaves unpaired.
 *
 * One pixel of difference, and it lands where it hurts: `max-width: 100%` is
 * in every CSS reset, so converting it with the larger sum makes it clamp the
 * box one pixel BELOW the content width the very same available width just
 * produced. airbnb.com's "Guest favorite" badge is `padding: 0 9.5px` inside
 * a 96px area: the used width resolves to 96 - (1+9+9+1) = 76, which is
 * exactly what the text needs, and the max-width clamp cut it to 96 - 21 =
 * 75. The two words wrapped and the badge doubled in height on every card.
 */
static inline int lh__border_padding_axis_px(
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style,
		bool horizontal,
		int basis)
{
	unsigned int side_a = horizontal ? LEFT : TOP;
	unsigned int side_b = horizontal ? RIGHT : BOTTOM;
	css_fixed va = 0, vb = 0;
	css_unit ua = CSS_UNIT_PX, ub = CSS_UNIT_PX;
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	int pa, pb, total;

	assert(style);

	padding_funcs[side_a](style, &va, &ua);
	padding_funcs[side_b](style, &vb, &ub);

	pa = nscss_len_is_relative_to_box(ua) ?
			nscss_len2px_pct(style, unit_len_ctx, va, ua, basis) :
			nscss_px_trunc(css_unit_len2device_px(style, unit_len_ctx,
					va, ua));
	pb = nscss_len_is_relative_to_box(ub) ?
			nscss_len2px_pct(style, unit_len_ctx, vb, ub, basis) :
			nscss_px_trunc(css_unit_len2device_px(style, unit_len_ctx,
					vb, ub));

	/* The same pairing layout_find_dimensions() applies, and only where
	 * it applies it: across the horizontal axis, and only when a side can
	 * carry a fraction. */
	if (horizontal && (nscss_len_is_relative_to_box(ua) ||
			nscss_len_is_relative_to_box(ub))) {
		int paired = FIXTOINT(
			nscss_len2fx_pct(style, unit_len_ctx, va, ua, basis) +
			nscss_len2fx_pct(style, unit_len_ctx, vb, ub, basis));

		if (paired - pa > pb) {
			pb = paired - pa;
		}
	}

	total = pa + pb;

	if (lh__have_border(side_a, style)) {
		border_width_funcs[side_a](style, &value, &unit);
		total += lh__border_width_px(unit_len_ctx, style, value, unit);
	}

	value = 0;
	unit = CSS_UNIT_PX;

	if (lh__have_border(side_b, style)) {
		border_width_funcs[side_b](style, &value, &unit);
		total += lh__border_width_px(unit_len_ctx, style, value, unit);
	}

	return total;
}

/**
 * Adjust a specified width or height for the box-sizing property.
 *
 * This turns the specified dimension into a content-box dimension.
 *
 * \param  unit_len_ctx          Length conversion context
 * \param  box		    gadget to adjust dimensions of
 * \param  available_width  width of containing block
 * \param  setwidth	    set true if the dimension to be tweaked is a width,
 *				else set false for a height
 * \param  dimension	    current value for given width/height dimension.
 *				updated to new value after consideration of
 *				gadget properties.
 */
static inline void layout_handle_box_sizing(
		const css_unit_ctx *unit_len_ctx,
		const struct box *box,
		int available_width,
		bool setwidth,
		int *dimension)
{
	enum css_box_sizing_e bs;

	assert(box && box->style);

	bs = css_computed_box_sizing(box->style);

	if (bs == CSS_BOX_SIZING_BORDER_BOX) {
		int orig = *dimension;

		orig -= lh__border_padding_axis_px(unit_len_ctx, box->style,
				setwidth, available_width);
		*dimension = orig > 0 ? orig : 0;
	}
}

/**
 * Calculate used line height in device px from a style.
 *
 * Shared by layout.c's line_height() and the textarea rows-hint rescale in
 * layout_find_dimensions() below.
 */
static inline int lh__line_height_px(
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style)
{
	enum css_line_height_e lhtype;
	css_fixed lhvalue = 0;
	css_unit lhunit = CSS_UNIT_PX;
	css_fixed lh;

	lhtype = css_computed_line_height(style, &lhvalue, &lhunit);
	if (lhtype == CSS_LINE_HEIGHT_NORMAL) {
		/* `normal` is the font's own content area wherever the
		 * frontend can measure it (what other engines do); the flat
		 * 1.3 * font-size stays as the fallback for a frontend with
		 * no metrics. */
		int metric = font_normal_line_height(unit_len_ctx, style);

		if (metric > 0)
			return metric;

		lhvalue = FLTTOFIX(1.3);
		lhtype = CSS_LINE_HEIGHT_NUMBER;
	}

	if (lhtype != CSS_LINE_HEIGHT_NUMBER && lhunit == CSS_UNIT_CALC) {
		/* A math expression. Its percentage resolves against the
		 * element's own font size, which is known here -- NOT the
		 * containing block, so nscss_len2px_pct() does not apply. */
		css_fixed em = css_unit_len2css_px(style, unit_len_ctx,
				F_1, CSS_UNIT_EM);
		css_fixed r = 0;

		if (css_unit_calc_resolve(lhvalue, em, &r) != CSS_OK) {
			/* Unknown expression: fall back to normal. */
			r = FMUL(FLTTOFIX(1.3), em);
		}

		lh = css_unit_len2device_px(style, unit_len_ctx,
				r, CSS_UNIT_PX);
	} else if (lhtype == CSS_LINE_HEIGHT_NUMBER ||
			lhunit == CSS_UNIT_PCT) {
		lh = css_unit_len2device_px(style, unit_len_ctx,
				lhvalue, CSS_UNIT_EM);

		if (lhtype != CSS_LINE_HEIGHT_NUMBER)
			lh = FDIV(lh, F_100);
	} else {
		lh = css_unit_len2device_px(style, unit_len_ctx,
				lhvalue, lhunit);
	}

	return FIXTOINT(lh);
}

/**
 * Is this box's height fixed by its own offsets rather than by its content?
 *
 * An absolutely positioned box with both `top` and `bottom` set has its used
 * height resolved from those (CSS 2.1 10.6.4), so it is a definite size and a
 * percentage height inside it resolves against it -- `height: auto` on such a
 * box does not mean "as tall as the content".
 *
 * nbcnews.com's SHORTS cards are the case in point: the whole card interior
 * lives in an `absolute; inset: 0` wrapper, and the caption block inside is
 * `height: 100%; justify-content: flex-end`. Treating the wrapper as
 * indeterminate left the caption at its 70px content height, so every
 * headline sat across the TOP of its thumbnail instead of along the bottom.
 *
 * \param  b  Box to test, may be NULL
 * 
eturn true if the box's height comes from its offsets
 */
static inline bool lh__box_height_is_offset_fixed(const struct box *b)
{
	css_fixed t = 0, bot = 0;
	css_unit tu = CSS_UNIT_PX, bu = CSS_UNIT_PX;
	enum css_position_e pos;

	if (b == NULL || b->style == NULL)
		return false;

	pos = css_computed_position(b->style);
	if (pos != CSS_POSITION_ABSOLUTE && pos != CSS_POSITION_FIXED)
		return false;

	return css_computed_top(b->style, &t, &tu) == CSS_TOP_SET &&
			css_computed_bottom(b->style, &bot, &bu) ==
					CSS_BOTTOM_SET;
}

/**
 * Definite content height a containing block gets from its own max-height.
 *
 * Used to resolve a percentage height whose containing block is `height:auto`:
 * CSS 2.1 10.5 calls that indeterminate, but a definite max-height does pin
 * the used height once the content reaches it, and that is what browsers
 * resolve against.
 *
 * \param  unit_len_ctx      Length conversion context
 * \param  containing_block  Containing block, may be NULL
 * \return content height in device px, or 0 if there is no usable one
 */
static inline int lh__containing_block_max_height(
		const css_unit_ctx *unit_len_ctx,
		const struct box *containing_block)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	int height;

	if (containing_block == NULL || containing_block->style == NULL) {
		return 0;
	}

	/* A percentage max-height is itself relative to the grandparent, so
	 * it is no more definite than the height we are trying to replace. */
	if (css_computed_max_height(containing_block->style, &value, &unit) !=
			CSS_MAX_HEIGHT_SET ||
			nscss_len_is_relative_to_box(unit)) {
		return 0;
	}

	height = nscss_px_trunc(css_unit_len2device_px(containing_block->style,
			unit_len_ctx, value, unit));

	/* Under border-box the max-height covers padding and border, so the
	 * content box a percentage resolves against is that much smaller.
	 * The containing block has been through layout_find_dimensions() by
	 * now, so its used padding and border widths are the real numbers --
	 * bailing out here instead (as this used to) means every page with the
	 * near-universal `*{box-sizing:border-box}` reset loses the fallback
	 * entirely. Gitea's repo file tree is that page: the panel is
	 * `height:100%; max-height:100vh` inside an auto-height flex row, and
	 * its `height:100%` scroller fell back to content height -- 1999px of
	 * tree in a 637px panel, no clipping and no scrollbar. */
	if (css_computed_box_sizing(containing_block->style) ==
			CSS_BOX_SIZING_BORDER_BOX) {
		height -= containing_block->padding[TOP] +
			  containing_block->padding[BOTTOM] +
			  containing_block->border[TOP].width +
			  containing_block->border[BOTTOM].width;
	}

	return height > 0 ? height : 0;
}

/**
 * Resolve a CSS Sizing intrinsic keyword to a definite content width.
 *
 * `min-content`, `max-content` and `fit-content` are answered from the box's
 * own intrinsic widths, which layout_minmax_*() has already measured on the
 * way up the tree, and `stretch` from the containing block. Resolving them
 * here rather than deeper down means the caller's ordinary machinery -- auto
 * margins, box-sizing, the min/max clamp -- applies to the result exactly as
 * it would to a declared length.
 *
 * box->min_width and box->max_width include margins, border and padding
 * (layout_minmax_block), and every caller wants a CONTENT width, so the same
 * subtraction ends each path.
 *
 * The four keywords are numbered identically by css_width_e, css_min_width_e
 * and css_max_width_e, so one function serves all three properties; the
 * CSS_WIDTH_* spellings are used for all of them.
 *
 * \param  type             Computed type of the property
 * \param  style            Style the property belongs to
 * \param  unit_len_ctx     Length conversion context
 * \param  box              Box being sized, or NULL
 * \param  available_width  Width of the containing block
 * \param  arg              fit-content() argument, when type is
 *                          CSS_WIDTH_FIT_CONTENT_LEN
 * \param  arg_unit         Unit of \a arg
 * \param  out              Updated with the resolved width
 * \return true if type named an intrinsic size and \a out was set
 */
static inline bool layout_intrinsic_width(
		uint8_t type,
		const css_computed_style *style,
		const css_unit_ctx *unit_len_ctx,
		const struct box *box,
		int available_width,
		css_fixed arg, css_unit arg_unit,
		int *out)
{
	int fixed = 0;
	float frac = 0;
	int size;

	if (type == CSS_WIDTH_FIT_CONTENT_LEN) {
		/* fit-content(<length-percentage>), CSS Sizing 3 section 4.4:
		 * the fit-content formula with the available space replaced
		 * by the argument -- min(max-content, max(min-content, arg)).
		 * The argument sizes the box the way a declared width would
		 * (so `box-sizing: border-box` takes its padding and border
		 * out of it), and the clamp is against CONTENT sizes. */
		int content;

		if (box == NULL || box->max_width == UNKNOWN_MAX_WIDTH ||
				box->style == NULL)
			return false;

		content = nscss_len2px_pct(style, unit_len_ctx, arg, arg_unit,
				available_width);
		layout_handle_box_sizing(unit_len_ctx, box, available_width,
				true, &content);

		calculate_mbp_width(unit_len_ctx, style, LEFT,
				true, true, true, &fixed, &frac);
		calculate_mbp_width(unit_len_ctx, style, RIGHT,
				true, true, true, &fixed, &frac);

		if (content > box->max_width - fixed)
			content = box->max_width - fixed;
		if (content < box->min_width - fixed)
			content = box->min_width - fixed;

		*out = content > 0 ? content : 0;

		return true;
	}

	if (type == CSS_WIDTH_STRETCH) {
		/* `stretch` fills the containing block. Unlike `auto` it does
		 * so for a float or an inline-block too, which is the whole
		 * reason to write it. */
		if (available_width < 0)
			return false;
		size = available_width;
	} else if (box == NULL || box->max_width == UNKNOWN_MAX_WIDTH) {
		/* Nothing measured yet: the caller's `auto` path is a better
		 * answer than a made-up number. */
		return false;
	} else if (type == CSS_WIDTH_MIN_CONTENT) {
		size = box->min_width;
	} else if (type == CSS_WIDTH_MAX_CONTENT) {
		size = box->max_width;
	} else if (type == CSS_WIDTH_FIT_CONTENT) {
		/* fit-content = min(max-content, max(min-content, available))
		 * -- the shrink-to-fit width of CSS 2.1 10.3.5. bing.com's
		 * search-box wrapper `width: fit-content; margin: auto`
		 * centres this way. */
		size = box->max_width;
		if (size > available_width)
			size = available_width;
		if (size < box->min_width)
			size = box->min_width;
	} else {
		return false;
	}

	if (type != CSS_WIDTH_STRETCH) {
		calculate_mbp_width(unit_len_ctx, style, LEFT,
				true, true, true, &fixed, &frac);
		calculate_mbp_width(unit_len_ctx, style, RIGHT,
				true, true, true, &fixed, &frac);
		if (fixed > 0)
			size -= fixed;
	}

	*out = size > 0 ? size : 0;

	return true;
}

/**
 * Find what a box-relative vertical length resolves against
 *
 * `height`, `max-height` and `min-height` all measure a percentage against the
 * containing block's height, and all three have the same question to answer
 * first: which box is the containing block, and is its height definite enough
 * to be a basis at all (CSS 2.1 10.5)? That answer lives here so the three
 * cannot drift apart -- `max-height` used to skip the hunt entirely and drop
 * the percentage, which is how hotline.ua's product images (210px slot,
 * `max-height: 100%`, 265px of intrinsic image) came to be drawn over the
 * caption below them and over the next row of cards.
 *
 * \param  unit_len_ctx     Length conversion context
 * \param  box              box the length belongs to
 * \param  viewport_height  height of viewport in pixels or -ve if unknown
 * \param  basis            updated to the length to resolve against
 * \return true if a percentage is permissible, false to treat it as auto
 */
static inline bool lh__box_relative_height_basis(
		const css_unit_ctx *unit_len_ctx,
		const struct box *box,
		int viewport_height,
		int *basis)
{
	struct box *containing_block = NULL;
	enum css_height_e cbhtype = CSS_HEIGHT_AUTO;
	css_fixed cbhval = 0;
	css_unit cbhunit = CSS_UNIT_PX;
	int cbdecl = -1;	/* containing block's DECLARED height, px */
	bool cb_positioned = false;
	bool cb_ratio = false;
	int cbmax;

	if (css_computed_position(box->style) == CSS_POSITION_ABSOLUTE &&
			box->parent && box->float_container != NULL) {
		/* Box is absolutely positioned */
		containing_block = box->float_container;
		cb_positioned = true;
	} else if (css_computed_position(box->style) == CSS_POSITION_FIXED &&
			box->float_container != NULL) {
		/* A `position: fixed` box is laid out by layout_absolute()
		 * exactly like an absolute one, and reaches here through the
		 * same float_container slot -- layout_position_absolute()
		 * hands it the ROOT box as its containing block, with the
		 * root's height lent the viewport's for the duration of the
		 * call. Without this branch the percentage was measured
		 * against the box's DOM parent instead, which for the
		 * near-universal `position: fixed; inset: 0 auto auto 0;
		 * width: 100%; height: 100%` overlay is an auto-height BODY:
		 * 10.5 calls that indeterminate, so the height fell back to
		 * `auto`, and a wrapper whose only child is itself absolutely
		 * positioned then measured ZERO tall.
		 *
		 * redhat.com's cookie banner is that shape. Clicking "more
		 * options" ran, built and laid out the whole TrustArc
		 * preference dialog -- 859px of content inside
		 * `.truste_box_overlay_inner` -- but its two fixed ancestors
		 * `.truste_overlay` and `.truste_cm_outerdiv` came out 997x0,
		 * and the latter is `overflow-y: auto`, so every pixel of the
		 * dialog was clipped away: the button appeared to do nothing.
		 *
		 * float_container is NULL outside layout_absolute(), where
		 * there is no viewport-sized block to point at; the DOM
		 * parent branches below are the right answer there.
		 *
		 * The same holds for an ABSOLUTE box, which is why the branch
		 * above tests float_container instead of asserting it:
		 * layout_absolute() lends the slot only for the duration of
		 * its own layout_find_dimensions() call, but a percentage
		 * height gets read on other paths too (a flex or grid item
		 * measuring itself, an inline-block on a line), and there the
		 * slot is legitimately NULL. The assert killed the browser
		 * outright on amazon.com (2026-08-27). Falling through to the
		 * DOM parent is the conservative answer: cb_positioned stays
		 * false, so the percentage resolves only against a containing
		 * block whose height is genuinely definite. */
		containing_block = box->float_container;
		cb_positioned = true;
	} else if (box->float_container &&
			css_computed_position(box->style) !=
				CSS_POSITION_ABSOLUTE &&
			(css_computed_float(box->style) == CSS_FLOAT_LEFT ||
			 css_computed_float(box->style) == CSS_FLOAT_RIGHT)) {
		/* Box is a float */
		assert(box->parent && box->parent->parent &&
				box->parent->parent->parent);

		containing_block = box->parent->parent->parent;
	} else if (box->parent && box->parent->type != BOX_INLINE_CONTAINER) {
		/* Box is a block level element */
		containing_block = box->parent;
	} else if (box->parent && box->parent->type == BOX_INLINE_CONTAINER) {
		/* Box is an inline block */
		assert(box->parent->parent);
		containing_block = box->parent->parent;
	}

	if (containing_block) {
		int ar_num = 0, ar_den = 0;

		cbhtype = css_computed_height(containing_block->style,
				&cbhval, &cbhunit);

		/* What the containing block DECLARES, which is knowable
		 * whether or not it has been laid out yet.
		 */
		if (cbhtype == CSS_HEIGHT_SET &&
				nscss_len_is_relative_to_box(cbhunit) == false) {
			cbdecl = nscss_px_trunc(css_unit_len2device_px(
					containing_block->style, unit_len_ctx,
					cbhval, cbhunit));

			/* Under border-box the declared height also covers
			 * padding and border, so the content box a percentage
			 * resolves against is that much smaller -- the same
			 * subtraction lh__containing_block_max_height() makes,
			 * on the same terms: the used values are the real ones
			 * once the block has been through
			 * layout_find_dimensions(), and zero -- what an unlaid
			 * box reads -- is the right answer for the ordinary
			 * padding-less case this rescue exists for.
			 *
			 * Refusing border-box outright, as this did, threw the
			 * rescue away on every page carrying the near-universal
			 * `*{box-sizing:border-box}` reset -- cnn.com among them,
			 * where the footer's app-badge <a> is exactly
			 * `height:24px` with no padding at all. The basis came
			 * out 0, the badge's `height:100%` collapsed with it,
			 * and each <a> was measured at its badge's INTRINSIC
			 * width again (tests/cnnfooter.html). */
			if (css_computed_box_sizing(containing_block->style) ==
					CSS_BOX_SIZING_BORDER_BOX) {
				cbdecl -= containing_block->padding[TOP] +
					  containing_block->padding[BOTTOM] +
					  containing_block->border[TOP].width +
					  containing_block->border[BOTTOM].width;
			}

			if (cbdecl < 0) {
				cbdecl = 0;
			}
		}

		/* A size computed from `aspect-ratio` is definite (CSS Sizing
		 * 4 4.1), so a percentage resolves against it exactly as
		 * against a declared height. brave.com's browser-comparison
		 * slider hangs its two logos in `position:absolute;
		 * aspect-ratio:1; display:flex` squares and sizes each icon
		 * `width:62.5%; height:62.5%`: the width came out 77px and the
		 * height 0, so both icons were white boxes with nothing in
		 * them. */
		cb_ratio = lh__box_declared_ratio(containing_block,
				&ar_num, &ar_den);
	}

	if (containing_block && containing_block->height != AUTO &&
			(cb_positioned ||
				cbhtype == CSS_HEIGHT_SET ||
				cb_ratio ||
				lh__box_height_is_offset_fixed(
					containing_block) ||
				lh__box_is_flex_item(containing_block) ||
				lh__box_is_grid_item(containing_block))) {
		/* Box is absolutely positioned or its containing block has a
		 * valid specified height (CSS 2.1 Section 10.5) -- or the
		 * containing block is a flex item whose used height has been
		 * resolved (e.g. stretched to the line: CSS Flexbox 9.8 makes
		 * that size definite, so percentages resolve against it;
		 * without this a height:100% panel beside a tall image kept
		 * its content height). */
		*basis = containing_block->height;

		/* An unlaid box reads 0, not AUTO -- calloc, not a sentinel --
		 * so an intrinsic pass over a subtree whose blocks have not
		 * been sized yet lands here and resolves the percentage
		 * against nothing. Prefer what the block DECLARES: a box
		 * cannot be 0 tall while declaring 24px of content, short of a
		 * `max-height: 0` nobody writes. See the cnn.com footer note
		 * below for what a zero basis costs. */
		if (*basis == 0 && cbdecl > 0) {
			*basis = cbdecl;
		}
		return true;
	}

	if ((!box->parent || !box->parent->parent) && viewport_height >= 0) {
		/* If root element or it's child (HTML or BODY) */
		*basis = viewport_height;
		return true;
	}

	if (containing_block == NULL) {
		return false;
	}

	/* The containing block may simply not have been laid out yet.
	 *
	 * Every intrinsic pass -- layout_minmax_line(), and the min/max
	 * measurement a flex or grid container makes of its items -- runs
	 * before anything in the subtree has a used height, so the test above
	 * sees `height == AUTO` and gives up even when the block DECLARES a
	 * height in absolute units. A declared height is definite whatever
	 * the layout order, and refusing it costs a box that transfers the
	 * height through an intrinsic ratio its whole width: cnn.com's footer
	 * sizes both app-store badges `a { height: 24px }` +
	 * `a svg { width: auto; height: 100% }`, and each <a> measured its
	 * badge's INTRINSIC 119 and 201 rather than the 71 and 81 they are
	 * drawn at. Those 168px of air went into .footer__right's min-content
	 * width, the flex row could no longer shrink into the footer, and the
	 * divider after "Live TV" was carried out past the window border
	 * (tests/cnnfooter.html).
	 *
	 * Only content-box: with `box-sizing: border-box` the declared height
	 * includes padding and border, which are not known here, and guessing
	 * is worse than falling through to the max-height rescue below. */
	if (containing_block->height == AUTO && cbdecl > 0) {
		*basis = cbdecl;
		return true;
	}

	/* CSS 2.1 says a percentage against an auto-height containing block is
	 * not permissible -- but when that block carries a definite max-height
	 * its used height is pinned to it as soon as the content is at least
	 * that tall, and browsers resolve against that. meta.com's product
	 * cards wrap each image in a `max-height:54px` box and give the <img>
	 * height:100%; treating that as auto took the image's intrinsic 148px,
	 * so it overflowed the card and covered the caption underneath.
	 *
	 * "as soon as the content is at least that tall" is the whole of it,
	 * and nothing here can tell: the content is what is being laid out.
	 * A FLEX ITEM can, though -- layout_flex.c lays the item out once with
	 * an auto height, sees whether the content overflowed the cap, and
	 * says so with FLEX_MAXH_BIT before laying it out again. Taking the
	 * cap on trust there was wrong whenever it did not bite: a
	 * `max-height:400px` item over a 111px image reported 400 and
	 * stretched the image to match (tests/flexmaxh.html). */
	if (lh__box_is_flex_item(containing_block) &&
			(containing_block->flags & FLEX_MAXH_BIT) == 0) {
		return false;
	}

	/* The same "nothing here can tell" applies to the box asking, when it
	 * is a FLEX ITEM of an auto-height container: the container's own
	 * algorithm (CSS Flexbox 9.2) sizes itself to its content and only
	 * then clamps to max-height, so handing the item the cap as its
	 * percentage basis makes the cap bite unconditionally -- the item
	 * fills it, the container measures the item, and the pair settle at
	 * the maximum whatever the content is.
	 *
	 * discuss.codemirror.net's hamburger menu is that: `.menu-panel` is an
	 * auto-height column flex with `max-height: calc(100dvh - ...)` (574px
	 * here) around a `.panel-body { height: 100% }`. Its 271px of links
	 * and categories was stretched to the full 558px content box, so the
	 * dropdown hung down most of the window with a slab of blank white
	 * under "All categories". Chrome draws it at content height. */
	if (lh__box_is_flex_item(box) && containing_block->height == AUTO) {
		return false;
	}

	cbmax = lh__containing_block_max_height(unit_len_ctx, containing_block);

	if (cbmax > 0) {
		*basis = cbmax;
		return true;
	}

	return false;
}

/**
 * Calculate width, height, and thickness of margins, paddings, and borders.
 *
 * \param  unit_len_ctx     Length conversion context
 * \param  available_width  width of containing block
 * \param  viewport_height  height of viewport in pixels or -ve if unknown
 * \param  box              current box
 * \param  style            style giving width, height, margins, paddings,
 *                          and borders
 * \param  width            updated to width, may be NULL
 * \param  height           updated to height, may be NULL
 * \param  max_width        updated to max-width, may be NULL
 * \param  min_width        updated to min-width, may be NULL
 * \param  max_height       updated to max-height, may be NULL
 * \param  min_height       updated to min-height, may be NULL
 * \param  margin           filled with margins, may be NULL
 * \param  padding          filled with paddings, may be NULL
 * \param  border           filled with border widths, may be NULL
 */
static inline void layout_find_dimensions(
		const css_unit_ctx *unit_len_ctx,
		int available_width,
		int viewport_height,
		const struct box *box,
		const css_computed_style *style,
		int *width,
		int *height,
		int *max_width,
		int *min_width,
		int *max_height,
		int *min_height,
		int margin[4],
		int padding[4],
		struct box_border border[4])
{
	unsigned int i;

	if (width) {
		enum css_width_e wtype;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;
		bool width_is_content = false;

		wtype = css_computed_width(style, &value, &unit);

		if (wtype == CSS_WIDTH_SET) {
			/* Hairline rule, as for the height below: a width the
			 * author declared non-zero must not truncate to nothing.
			 * ibm.com hangs its masthead divider on
			 * `width:.0625rem;height:1.5rem;background:#e0e0e0` --
			 * one pixel where 1rem is 16, but 0.92 and so NOTHING at
			 * this port's 14.666. */
			*width = nscss_len2px_pct_min1(style, unit_len_ctx,
					value, unit, available_width);
		} else if (layout_intrinsic_width(wtype, style, unit_len_ctx,
				box, available_width, value, unit, width)) {

			/* What came out is already a content width, so the
			 * box-sizing fixup below must not take the padding
			 * off a second time -- under `box-sizing: border-box`
			 * it did, and brave.com's "Get Brave" button came out
			 * one padding narrower than its own text and wrapped
			 * onto two lines. */
			width_is_content = true;
		} else {
			*width = AUTO;
		}

		if (*width != AUTO && width_is_content == false) {
			layout_handle_box_sizing(unit_len_ctx, box,
					available_width, true, width);
		}

		/* An inline <svg> with neither presentation attributes nor a
		 * CSS size is not sized by its intrinsic dimensions: SVG2
		 * makes `auto` compute to 100%, so it fills the containing
		 * block and takes its height from the viewBox ratio.
		 * slashdot.org's Mastodon and YouTube icons carry only a
		 * viewBox, and the 300x150 default object size drew them 300
		 * and 262 pixels wide, straight over the stories below,
		 * instead of filling the 20px <a> the stylesheet sizes.
		 *
		 * Only while the HEIGHT is auto too. `auto` resolves to 100%
		 * as the *default sizing algorithm*'s last resort -- when
		 * neither axis is given, so there is nothing for the intrinsic
		 * ratio to work from. A definite height plus a viewBox is
		 * exactly what the ratio is for, and 100% instead of
		 * height x ratio makes the box as wide as its container:
		 * weather.com's footer sizes its external-link icons
		 * `h-4 w-auto`, and each one claimed the whole `<a>` and
		 * squeezed the label beside it onto two lines ("News / Room").
		 */
		if (*width == AUTO && box != NULL &&
				(box->flags & SVG_AUTO_SIZE) &&
				available_width >= 0) {
			css_fixed hval = 0;
			css_unit hunit = CSS_UNIT_PX;

			if (css_computed_height(style, &hval, &hunit) !=
					CSS_HEIGHT_SET ||
			    nscss_len_is_relative_to_box(hunit)) {
				*width = available_width;
			}
		}
	}

	if (height) {
		enum css_height_e htype;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		htype = css_computed_height(style, &value, &unit);

		if (htype == CSS_HEIGHT_SET) {
			/* Percentages and the calc() shape libcss hands over
			 * as CSS_UNIT_CALC both need a basis, and both must go
			 * through nscss_len2px_pct(): treating a calc index as
			 * if it were a percentage yields ~0. google.com's
			 * masthead is `height: calc(...)` over a grid; it came
			 * out 0 tall and the search box was drawn on top of
			 * the logo. */
			if (nscss_len_basis_is_inline(unit)) {
				/* cqw/cqi is a slice of the query
				 * container's INLINE size even on a height,
				 * so none of the containing-block-height
				 * hunt below applies to it. */
				*height = (available_width >= 0) ?
					nscss_len2px_pct(style, unit_len_ctx,
						value, unit, available_width) :
					AUTO;
			} else if (nscss_len_is_relative_to_box(unit)) {
				int basis;

				if (lh__box_relative_height_basis(unit_len_ctx,
						box, viewport_height, &basis)) {
					*height = nscss_len2px_pct(style,
							unit_len_ctx, value, unit,
							basis);
				} else {
					/* percentage height not permissible:
					 * treat as auto */
					*height = AUTO;
				}
			} else {
				*height = nscss_px_trunc(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));

				/* Hairline rule: an absolute height that is
				 * declared non-zero must not truncate to
				 * nothing, or the box stops existing. This is
				 * the same guard lh__border_width_px() has
				 * made for borders all along, and the same
				 * idiom -- abcnews.com separates its Top
				 * Stories with `<hr>` at `height: .5px` and a
				 * background colour, so at 0 the whole list
				 * lost its dividers. Percentages are excluded
				 * above: resolving one to 0 means the basis
				 * was 0, which is a real answer. */
				if (*height == 0 && value > 0) {
					*height = 1;
				}
			}
		} else {
			*height = AUTO;
		}

		/* The rows= presentational hint (css/hints.c) can only be
		 * expressed as "N em", but a textarea row is a LINE-HEIGHT
		 * tall. With line-height > 1em (google.com's search box:
		 * 16px font, 22px lines, rows=1) the box was shorter than
		 * one line of its own text, so the widget permanently grew
		 * a vertical scrollbar. Recognise the hint by its exact
		 * shape -- height of exactly <rows>em on a textarea gadget
		 * -- and rescale it to line-heights. */
		if (*height != AUTO && htype == CSS_HEIGHT_SET &&
				unit == CSS_UNIT_EM &&
				box != NULL && box->gadget != NULL &&
				(box->gadget->type == GADGET_TEXTAREA ||
				 box->gadget->type == GADGET_SELECT) &&
				box->gadget->rows > 0 &&
				FIXTOINT(value) == box->gadget->rows) {
			*height = box->gadget->rows *
					lh__line_height_px(unit_len_ctx, style);
		}

		if (*height != AUTO) {
			layout_handle_box_sizing(unit_len_ctx, box,
					available_width, false, height);
		}
	}

	if (max_width) {
		enum css_max_width_e type;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;
		bool max_width_is_content = false;

		type = css_computed_max_width(style, &value, &unit);

		if (type == CSS_MAX_WIDTH_SET) {
			*max_width = nscss_len2px_pct(style, unit_len_ctx,
					value, unit, available_width);
		} else if (layout_intrinsic_width(type, style, unit_len_ctx,
				box, available_width, value, unit, max_width)) {
			/* Already a content width, so the box-sizing fixup
			 * below must not take the padding off a second time. */
			max_width_is_content = true;
		} else {
			/* Inadmissible */
			*max_width = -1;
		}

		if (*max_width != -1 && max_width_is_content == false) {
			layout_handle_box_sizing(unit_len_ctx, box,
					available_width, true, max_width);
		}
	}

	if (min_width) {
		enum css_min_width_e type;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		type = ns_computed_min_width(style, &value, &unit);

		if (type == CSS_MIN_WIDTH_SET) {
			*min_width = nscss_len2px_pct(style, unit_len_ctx,
					value, unit, available_width);

			layout_handle_box_sizing(unit_len_ctx, box,
					available_width, true, min_width);
		} else if (layout_intrinsic_width(type, style, unit_len_ctx,
				box, available_width, value, unit, min_width)) {
			/* An intrinsic minimum is applied after max-width (CSS 2.1
			 * 10.4), which is how bbc.com's cards keep their full width
			 * despite a smaller max-width at the same breakpoint;
			 * ignoring the declaration let the max-width win and inset
			 * the card from the rest of the page. */
		} else {
			/* Inadmissible */
			*min_width = 0;
		}
	}

	if (max_height) {
		enum css_max_height_e type;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		type = css_computed_max_height(style, &value, &unit);

		if (type == CSS_MAX_HEIGHT_SET) {
			if (nscss_len_is_relative_to_box(unit)) {
				int basis;

				if (lh__box_relative_height_basis(unit_len_ctx,
						box, viewport_height, &basis)) {
					*max_height = nscss_len2px_pct(style,
							unit_len_ctx, value,
							unit, basis);

					/* -1 is this function's "no limit"
					 * sentinel, so a percentage must never
					 * land on it. */
					if (*max_height < 0)
						*max_height = 0;
				} else {
					/* No basis: no limit. */
					*max_height = -1;
				}
			} else {
				*max_height = nscss_px_trunc(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));
			}
		} else {
			/* Inadmissible */
			*max_height = -1;
		}

		/* Like width/min-width/max-width above, a border-box
		 * max-height must be converted to a content-box limit. */
		if (*max_height != -1) {
			layout_handle_box_sizing(unit_len_ctx, box,
					available_width, false, max_height);
		}
	}

	if (min_height) {
		enum css_min_height_e type;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		type = ns_computed_min_height(style, &value, &unit);

		if (type == CSS_MIN_HEIGHT_SET) {
			if (nscss_len_is_relative_to_box(unit)) {
				/* TODO: handle percentage */
				*min_height = 0;
			} else {
				/* To the NEAREST pixel, not down. A minimum
				 * is a lower bound, and flooring it can only
				 * ever violate it -- by up to a whole pixel,
				 * every time the length lands on a fraction.
				 * Nothing is packed against a min-height, so
				 * the "columns that each round up overflow
				 * their row" argument for flooring sizes
				 * (see nscss_px_trunc) does not apply here.
				 *
				 * It shows up wherever a rem-sized control
				 * shares a flex line with a px-sized one:
				 * bbc.com/sport gives every nav link
				 * `min-height:2.375rem`, which at this port's
				 * 15px root is 35.625 and floored to 35,
				 * while the "More" toggle beside it is 20px
				 * of text plus 8px paddings = exactly 36.
				 * The line was therefore 36 tall and the list
				 * inside it 35, so the active item's 4px
				 * `bottom:0` underline stopped one pixel
				 * short of the black secondary bar below and
				 * left a yellow hairline across the whole nav
				 * -- visible under "Home", where the
				 * underline is black. Chrome's root is 16px,
				 * so 2.375rem is exactly 38 there and the
				 * seam never appears. */
				*min_height = nscss_px_round(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));
			}
		} else {
			/* Inadmissible */
			*min_height = 0;
		}

		/* box-sizing:border-box turns the specified minimum into a
		 * border-box size; the layout works on content heights, so
		 * subtract padding+border. Without this a Gitea button with
		 * min-height:30px + 5px paddings + 1px borders measured
		 * 30px of CONTENT and rendered 42px tall, inflating every
		 * toolbar row. Mirrors the min-width handling above. */
		if (*min_height != 0) {
			layout_handle_box_sizing(unit_len_ctx, box,
					available_width, false, min_height);
		}
	}

	for (i = 0; i != 4; i++) {
		if (margin) {
			enum css_margin_e type = CSS_MARGIN_AUTO;
			css_fixed value = 0;
			css_unit unit = CSS_UNIT_PX;

			type = margin_funcs[i](style, &value, &unit);

			if (type == CSS_MARGIN_SET) {
				margin[i] = nscss_len2px_pct(style,
						unit_len_ctx, value, unit,
						available_width);
			} else {
				margin[i] = AUTO;
			}
		}

		if (padding) {
			css_fixed value = 0;
			css_unit unit = CSS_UNIT_PX;

			padding_funcs[i](style, &value, &unit);

			if (nscss_len_is_relative_to_box(unit)) {
				padding[i] = nscss_len2px_pct(style,
						unit_len_ctx, value, unit,
						available_width);
			} else {
				padding[i] = nscss_px_trunc(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));
			}
		}

		/* Table cell borders are populated in table.c */
		if (border && box->type != BOX_TABLE_CELL) {
			enum css_border_style_e bstyle = CSS_BORDER_STYLE_NONE;
			css_color color = 0;
			css_fixed value = 0;
			css_unit unit = CSS_UNIT_PX;

			border_width_funcs[i](style, &value, &unit);
			bstyle = border_style_funcs[i](style);
			border_color_funcs[i](style, &color);

			border[i].style = bstyle;
			border[i].c = color;

			if (bstyle == CSS_BORDER_STYLE_HIDDEN ||
					bstyle == CSS_BORDER_STYLE_NONE)
				/* spec unclear: following Mozilla */
				border[i].width = 0;
			else
				border[i].width = lh__border_width_px(
						unit_len_ctx, style,
						value, unit);

			/* Special case for border-collapse: make all borders
			 * on table/table-row-group/table-row zero width. */
			if (css_computed_border_collapse(style) ==
					CSS_BORDER_COLLAPSE_COLLAPSE &&
					(box->type == BOX_TABLE ||
					 box->type == BOX_TABLE_ROW_GROUP ||
					 box->type == BOX_TABLE_ROW))
				border[i].width = 0;
		}
	}

	/* Pair the horizontal paddings' rounding. Each side floors on its
	 * own, so `padding: 0 calc((100% - 688px)/2)` on a 997px containing
	 * block -- 154.5 a side -- yields 154+154 and the box paints one
	 * pixel short of the width the two sides were computed to fill:
	 * abcnews.com's navy video band showed a 1px strip of page down its
	 * right edge. Give the RIGHT side whatever the floored SUM says is
	 * left after the floored LEFT, so fractions that cancel across the
	 * pair keep cancelling. Only fraction-capable units can differ, and
	 * confining it to them keeps px/em paddings exactly as before. */
	if (padding != NULL) {
		css_fixed vl = 0, vr = 0;
		css_unit ul = CSS_UNIT_PX, ur = CSS_UNIT_PX;

		padding_funcs[LEFT](style, &vl, &ul);
		padding_funcs[RIGHT](style, &vr, &ur);

		if (nscss_len_is_relative_to_box(ul) ||
				nscss_len_is_relative_to_box(ur)) {
			int total = FIXTOINT(
				nscss_len2fx_pct(style, unit_len_ctx, vl, ul,
						available_width) +
				nscss_len2fx_pct(style, unit_len_ctx, vr, ur,
						available_width));

			if (total - padding[LEFT] > padding[RIGHT])
				padding[RIGHT] = total - padding[LEFT];
		}
	}
}

#endif
