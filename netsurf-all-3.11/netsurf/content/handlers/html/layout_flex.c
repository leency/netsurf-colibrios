/*
 * Copyright 2022 Michael Drake <tlsa@netsurf-browser.org>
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
 * HTML layout implementation: display: flex.
 *
 * Layout is carried out in two stages:
 *
 * 1. + calculation of minimum / maximum box widths, and
 *    + determination of whether block level boxes will have >zero height
 *
 * 2. + layout (position and dimensions)
 *
 * In most cases the functions for the two stages are a corresponding pair
 * layout_minmax_X() and layout_X().
 */

#include <string.h>

#include <dom/dom.h>

#include "utils/log.h"
#include "utils/utils.h"
#include "utils/corestrings.h"
#include "netsurf/content.h"

#include "html/box.h"
#include "html/html.h"
#include "html/private.h"
#include "html/box_inspect.h"
#include "html/box_normalise.h"
#include "css/utils.h"
#include "html/layout_internal.h"
#include "kolibrios/kolibri_prof.h"

/**
 * Flex item data
 */
struct flex_item_data {
	enum css_flex_basis_e basis;
	css_fixed basis_length;
	css_unit basis_unit;
	struct box *box;

	css_fixed shrink;
	css_fixed grow;

	int min_main;
	int max_main;
	int min_cross;
	int max_cross;

	int target_main_size;
	int base_size;
	int main_size;
	/** Automatic minimum main size (css-flexbox-1 4.5) for a COLUMN
	 * container, as an OUTER size; 0 when it does not apply. In a row
	 * container the equivalent is box->min_width, which layout.c already
	 * maintains as a min-content width. There is no such thing for the
	 * block axis, so it is captured here from the item's own layout. */
	int min_content_main;
	/** Automatic minimum main size for a ROW container, as an OUTER size;
	 * 0 when the item has none. Worked out once in
	 * layout_flex__base_and_main_sizes(), where the item's *specified*
	 * main size is still the one the stylesheet gave it, and reused when
	 * the resolver checks for min violations -- which used to take the
	 * raw min-content width and so undid the clamps applied here. */
	int auto_min_main;
	size_t line;

	bool freeze;
	bool min_violation;
	bool max_violation;
};

/**
 * Flex line data
 */
struct flex_line_data {
	int main_size;
	int cross_size;

	int used_main_size;
	int main_auto_margin_count;

	int pos;

	size_t first;
	size_t count;
	size_t frozen;
};

/**
 * Flex layout context
 */
struct flex_ctx {
	html_content *content;
	const struct box *flex;
	const css_unit_ctx *unit_len_ctx;

	int main_size;
	int cross_size;

	int available_main;
	int available_cross;

	int main_gap;
	int cross_gap;

	bool horizontal;
	bool main_reversed;
	enum css_flex_wrap_e wrap;

	struct flex_items {
		size_t count;
		struct flex_item_data *data;
	} item;

	struct flex_lines {
		size_t count;
		size_t alloc;
		struct flex_line_data *data;
	} line;
};

/**
 * Destroy a flex layout context
 *
 * \param[in] ctx  Flex layout context
 */
static void layout_flex_ctx__destroy(struct flex_ctx *ctx)
{
	if (ctx != NULL) {
		free(ctx->item.data);
		free(ctx->line.data);
		free(ctx);
	}
}

/**
 * Create a flex layout context
 *
 * \param[in] content  HTML content containing flex box
 * \param[in] flex     Box to create layout context for
 * \return flex layout context or NULL on error
 */
static struct flex_ctx *layout_flex_ctx__create(
		html_content *content,
		const struct box *flex)
{
	struct flex_ctx *ctx;

	ctx = calloc(1, sizeof(*ctx));
	if (ctx == NULL) {
		return NULL;
	}
	ctx->line.alloc = 1;

	ctx->item.count = box_count_children(flex);
	ctx->item.data = calloc(ctx->item.count, sizeof(*ctx->item.data));
	if (ctx->item.data == NULL) {
		layout_flex_ctx__destroy(ctx);
		return NULL;
	}

	ctx->line.alloc = 1;
	ctx->line.data = calloc(ctx->line.alloc, sizeof(*ctx->line.data));
	if (ctx->line.data == NULL) {
		layout_flex_ctx__destroy(ctx);
		return NULL;
	}

	ctx->flex = flex;
	ctx->content = content;
	ctx->unit_len_ctx = &content->unit_len_ctx;

	ctx->wrap = css_computed_flex_wrap(flex->style);
	ctx->horizontal = lh__flex_main_is_horizontal(flex);
	ctx->main_reversed = lh__flex_direction_reversed(flex);

	/* Flex gap. `column-gap` spaces items along the inline axis and
	 * `row-gap` along the block axis, so which one is the MAIN gap depends
	 * on flex-direction. `normal` (the initial value) computes to zero for
	 * flex. */
	{
		int col_gap = lh__gap_px(flex, false, ctx->unit_len_ctx);
		int row_gap = lh__gap_px(flex, true, ctx->unit_len_ctx);

		ctx->main_gap = ctx->horizontal ? col_gap : row_gap;
		ctx->cross_gap = ctx->horizontal ? row_gap : col_gap;
	}

	return ctx;
}

/**
 * Find box side representing the start of flex container in main direction.
 *
 * \param[in] ctx   Flex layout context.
 * \return the start side.
 */
static enum box_side layout_flex__main_start_side(
		const struct flex_ctx *ctx)
{
	if (ctx->horizontal) {
		return (ctx->main_reversed) ? RIGHT : LEFT;
	} else {
		return (ctx->main_reversed) ? BOTTOM : TOP;
	}
}

/**
 * Find box side representing the end of flex container in main direction.
 *
 * \param[in] ctx   Flex layout context.
 * \return the end side.
 */
static enum box_side layout_flex__main_end_side(
		const struct flex_ctx *ctx)
{
	if (ctx->horizontal) {
		return (ctx->main_reversed) ? LEFT : RIGHT;
	} else {
		return (ctx->main_reversed) ? TOP : BOTTOM;
	}
}

/**
 * Perform layout on a flex item
 *
 * \param[in] ctx              Flex layout context
 * \param[in] item             Item to lay out
 * \param[in] available_width  Available width for item in pixels
 * \return true on success false on failure
 */
static bool layout_flex_item_inner(
		const struct flex_ctx *ctx,
		const struct flex_item_data *item,
		int available_width);

/* Exported to layout.c; documented in layout_internal.h. */
unsigned layout_flex__memo_gen = 1;

void layout_flex_new_pass(void)
{
	if (++layout_flex__memo_gen == 0) {
		/* 0 means "box never laid out", keep it unreachable. */
		layout_flex__memo_gen = 1;
	}
}

/* Wrapper so the descendants of a flex box can be taken off the flex zone;
 * see NSK_PROF_LAY_FLEXITEM. "once" because a nested flex container reaches
 * here again through its own layout_flex(), and its cost is already inside
 * the outermost item's.
 *
 * Also the flex layout memo. The flex algorithm lays every item out several
 * times per container pass (base size, resolved main size, cross stretch),
 * and the parent container does the same to this container, so the layouts
 * per box multiply at every nesting level: facebook.com's ~8-deep flex tree
 * ran layout_flex() 1.27 million times for one page -- ~500 full layouts per
 * box, 75 of 103 seconds. Most of those runs repeat inputs an earlier run
 * already had, and layout is deterministic on its inputs (the argument the
 * stretch-skip in layout_flex__place_line_items_cross() already rests on),
 * so a repeat can only reproduce the geometry the subtree already holds.
 *
 * The memo therefore records the INPUTS OF THE LAST LAYOUT ACTUALLY APPLIED
 * to this subtree -- available width, and the box's assigned w/h on entry,
 * which between them carry every outside influence the subtree can see
 * (a forced main size, a stretched cross size, a max-main clamp, the
 * given_height a parent stretch handed down) -- plus the w/h that layout
 * produced. A call whose inputs match is answered by restoring the outputs
 * and skipping the walk; any intervening layout at different inputs updates
 * the memo and a later repeat of the OLD inputs misses and re-runs. That
 * ordering is what the past hand-rolled skips got wrong one site at a time
 * (git.kolibrios.org's column heights, meta.com's max-height clamp): here a
 * pass that changed the subtree state can never be mistaken for one that
 * did not, because recording happens at the only place the subtree is
 * entered from.
 *
 * The generation guard scopes all of this to a single reflow pass; across
 * passes styles and content change and every memo drops dead. */
static bool layout_flex_item(
		const struct flex_ctx *ctx,
		const struct flex_item_data *item,
		int available_width)
{
	struct box *b = item->box;
	int w_in = b->width;
	int h_in = b->height;
	uint64_t nsk_t0;
	bool nsk_r;

	if (b->flex_memo_gen == layout_flex__memo_gen &&
			b->flex_memo_avail == available_width &&
			b->flex_memo_w_in == w_in &&
			b->flex_memo_h_in == h_in) {
		b->width = b->flex_memo_w_out;
		b->height = b->flex_memo_h_out;
		nsk_prof_count(NSK_PROF_FLEX_MEMO);
		return true;
	}

	nsk_t0 = nsk_prof_begin_once(NSK_PROF_LAY_FLEXITEM);
	nsk_r = layout_flex_item_inner(ctx, item, available_width);
	nsk_prof_end_once(NSK_PROF_LAY_FLEXITEM, nsk_t0);

	if (nsk_r) {
		b->flex_memo_gen = layout_flex__memo_gen;
		b->flex_memo_avail = available_width;
		b->flex_memo_w_in = w_in;
		b->flex_memo_h_in = h_in;
		b->flex_memo_w_out = b->width;
		b->flex_memo_h_out = b->height;
	} else {
		b->flex_memo_gen = 0;
	}
	return nsk_r;
}

/**
 * Lay out a flex item whose box type is not one a flex item may have.
 *
 * Every in-flow child of a flex container is blockified by
 * box_construct_element() and anything left over is wrapped by
 * box_normalise_flex(), so by the time layout runs an item is a BLOCK, a
 * TABLE, a FLEX or a GRID -- and upstream asserts on anything else. An
 * assert kills the browser on a page the user is reading: brave.com with
 * scripting on reached this after a script-driven re-box ("Bad flex item
 * back type", layout_flex.c:381), and there is nothing about a stray child
 * that layout cannot survive.
 *
 * The inline-level container types are laid out through the block-level
 * equivalent they should have been blockified into, which is the geometry
 * CSS Flexbox 1 4 asks for anyway. Anything else has no sound flex layout
 * at all (a bare text or inline box belongs in a line, and there is no line
 * here), so it is left at zero and skipped rather than being fed to a
 * routine that would read its children as blocks.
 *
 * Counted as NSK_PROF_FLEX_STRAY: this should never fire at all -- the
 * repair in layout_flex__repair_items() runs first and covers what it
 * can, so anything reaching here is a construction bug worth chasing.
 */
bool layout_flex__item_stray_box(
		struct box *b,
		html_content *content,
		int available_width)
{
	bool success;

	nsk_prof_count(NSK_PROF_FLEX_STRAY);

	switch (b->type) {
	case BOX_INLINE_BLOCK:
		success = layout_block_context(b, -1, content);
		break;
	case BOX_INLINE_FLEX:
		b->float_container = b->parent;
		success = layout_flex(b, available_width, content);
		b->float_container = NULL;
		break;
	case BOX_INLINE_GRID:
		b->float_container = b->parent;
		success = layout_grid(b, available_width, content);
		b->float_container = NULL;
		break;
	default:
		if (b->width == UNKNOWN_WIDTH) {
			b->width = 0;
		}
		if (b->height == AUTO) {
			b->height = 0;
		}
		success = true;
		break;
	}

	return success;
}

static bool layout_flex_item_inner(
		const struct flex_ctx *ctx,
		const struct flex_item_data *item,
		int available_width)
{
	bool success;
	struct box *b = item->box;

	switch (b->type) {
	case BOX_BLOCK:
		success = layout_block_context(b, -1, ctx->content);
		break;
	case BOX_TABLE:
		b->float_container = b->parent;
		success = layout_table(b, available_width, ctx->content);
		b->float_container = NULL;
		break;
	/* A nested flex or grid container re-reads its OWN box model from CSS
	 * (layout_flex_inner()/layout_grid_inner() both start with a
	 * layout_find_dimensions() on themselves), and a percentage there is a
	 * percentage of the CONTAINING BLOCK -- this container -- not of the
	 * item's own used width, which is what the item is laid out at and what
	 * `available_width` carries. Handing over the item width made every
	 * relative padding and margin on a nested container resolve against
	 * itself.
	 *
	 * abcnews.com's page gutter is exactly that:
	 * `padding: 2.5rem calc((100% - 704px)/2)` on bands that are 704px
	 * wide, so the gutter resolved to (704 - 704)/2 = 0 and every band --
	 * the footer columns, the section headings, the story text -- sat hard
	 * against the left edge of the window with the right-hand third of the
	 * page empty.
	 *
	 * The items are unaffected: layout_flex_inner() narrows what it hands
	 * them with `min(available_width, flex->width)`, and layout_grid_inner()
	 * sizes its tracks from the container's own width. BOX_TABLE keeps the
	 * item width -- layout_table() uses it to size the table itself, not
	 * just to resolve percentages against. */
	case BOX_FLEX:
		b->float_container = b->parent;
		success = layout_flex(b, ctx->flex->width, ctx->content);
		b->float_container = NULL;
		break;
	case BOX_GRID:
		b->float_container = b->parent;
		success = layout_grid(b, ctx->flex->width, ctx->content);
		b->float_container = NULL;
		break;
	default:
		success = layout_flex__item_stray_box(b, ctx->content,
						      ctx->flex->width);
		break;
	}

	if (!success) {
		NSLOG(flex, ERROR, "box %p: layout failed", b);
	}

	/* Room for the item's OWN horizontal scrollbar, if it is a scrolling
	 * container. Everywhere else that lays a flex or grid container out
	 * directly does this -- layout_block_context()'s walk, grid_layout_
	 * item(), layout_float() -- because the block walk that normally
	 * reserves it never sees a box reached this way. A flex ITEM was the
	 * one dispatcher missing it, so a scrolling rail nested one flex deep
	 * had its bar painted over the content: nbcnews.com's SHORTS is an
	 * `overflow-x` flex row inside a flex wrapper, and the bar covered the
	 * bottom of every card.
	 *
	 * Only the containers: layout_flex()/layout_grid() both re-read the
	 * box's padding from CSS on entry, so a repeat run of this item (the
	 * flex algorithm lays each one out several times) starts from the
	 * declared padding and the reservation cannot accumulate.
	 * layout_block_context() does not, which is why BOX_BLOCK is left to
	 * reserve its own inside that call. */
	if (success && (b->type == BOX_FLEX || b->type == BOX_GRID)) {
		layout_block_add_scrollbar(b, BOTTOM);
	}

	/* Room for the item's own VERTICAL scrollbar. The block walk reserves
	 * it before laying the children out, from the previous run's overflow;
	 * a flex item has no such walk above it, so do it here -- after the
	 * layout that answers whether the box overflows at all -- and lay the
	 * item out once more at the narrower content width.
	 *
	 * Without this the bar is painted over the last 16px of the item's own
	 * content: YouTube's cookie dialog is a column flex whose body is
	 * `overflow-y: auto` with an auto height, and every line of it ended
	 * under the scrollbar.
	 *
	 * Once per layout_flex() run, hence the flag: this function runs
	 * several times per item (base size, then the resolved main size) and
	 * nothing resets the padding in between, so the reservation would
	 * otherwise accumulate 16px at a time. */
	if (success && b->type == BOX_BLOCK && !(b->flags & IFRAME) &&
			!(b->flags & VSCROLL_RESERVED)) {
		int padding_before = b->padding[RIGHT];

		layout_block_add_scrollbar(b, RIGHT);

		if (b->padding[RIGHT] != padding_before) {
			b->flags |= VSCROLL_RESERVED;
			success = layout_block_context(b, -1, ctx->content);
		}
	}

	return success;
}

/**
 * Clamp a flex item's cross size to its own min/max cross size.
 *
 * layout_find_dimensions() reports the used min/max for the cross axis but
 * leaves applying them to the caller. -1 means "none" for max, and min is
 * always at least 0.
 *
 * \param[in]     item  Flex item whose min_cross/max_cross to apply
 * \param[in,out] size  Cross size to clamp, in pixels (AUTO is left alone)
 */
static inline void layout_flex__clamp_cross(
		const struct flex_item_data *item,
		int *size)
{
	if (*size == AUTO) {
		return;
	}

	if (item->max_cross >= 0 && *size > item->max_cross) {
		*size = item->max_cross;
	}

	if (*size < item->min_cross) {
		*size = item->min_cross;
	}
}

/**
 * Does a flex item have a definite max main size?
 *
 * -1 is layout_find_dimensions()' "none". A max of 0 is a real clamp on the
 * height (udemy.com's "Skip to content" button is `max-block-size:0;
 * overflow:hidden` in a column flex nav, and drew its 31px over the logo).
 * On the width it stays "none": a `max-width:100%` resolved against a zero
 * available width while measuring would otherwise collapse the item.
 */
static inline bool layout_flex__has_max_main(
		const struct flex_ctx *ctx,
		const struct flex_item_data *item)
{
	return item->max_main > 0 ||
			(item->max_main == 0 && ctx->horizontal == false);
}

/**
 * Is a flex item a scroll container along the given axis?
 *
 * css-flexbox-1 §4.5: the automatic minimum size of a scroll container is
 * zero -- its content scrolls (or is clipped) rather than forcing a floor.
 * This is the ONLY place that rule applies: the item's min-content width
 * itself stays content-derived, so intrinsic widths still propagate through
 * clipping boxes (see the note in layout_minmax_block()).
 *
 * Used, not computed, overflow: a box with only overflow-y set scrolls on x
 * too (CSS Overflow 3), which is exactly the shape a carousel row has.
 *
 * \param[in] b           Flex item box
 * \param[in] horizontal  Whether the container's main axis is the width
 * \return true if the automatic minimum size is zero
 */
static inline bool layout_flex__min_main_is_scroll(const struct box *b,
		bool horizontal)
{
	enum css_overflow_e o = horizontal ?
			box_used_overflow_x(b) : box_used_overflow_y(b);

	return o == CSS_OVERFLOW_SCROLL || o == CSS_OVERFLOW_AUTO ||
	       o == CSS_OVERFLOW_HIDDEN || o == CSS_OVERFLOW_CLIP;
}

static inline bool layout_flex__min_main_is_auto(const struct box *b);
static inline int layout_flex__content_size_suggestion(const struct box *b);

/**
 * Calculate an item's base and target main sizes.
 *
 * \param[in] ctx              Flex layout context
 * \param[in] item             Item to get sizes of
 * \param[in] available_width  Available width in pixels
 * \return true on success false on failure
 */
static inline bool layout_flex__base_and_main_sizes(
		const struct flex_ctx *ctx,
		struct flex_item_data *item,
		int available_width)
{
	struct box *b = item->box;
	int content_min_width = layout_flex__content_size_suggestion(b);
	int content_max_width = b->max_width;
	int delta_outer_main = lh__delta_outer_main(ctx->flex, b);
	/* Automatic minimum main size, as an outer size; 0 when the item has
	 * none (a declared min-width, or a scroll container). */
	int auto_min_main = 0;
	int transferred_main = 0;	/* replaced item's ratio-derived main size */
	/* Does the item's main size come from the stylesheet rather than from
	 * its content? A definite `flex-basis`, or `flex-basis: auto` with a
	 * width to fall back on. */
	bool definite_main = ctx->horizontal &&
			(item->basis == CSS_FLEX_BASIS_SET ||
			 (item->basis == CSS_FLEX_BASIS_AUTO &&
			  b->width != AUTO));

	nsk_prof_count(NSK_PROF_FLEX_ITEMS);

	NSLOG(flex, DEEPDEBUG, "box %p: delta_outer_main: %i",
			b, delta_outer_main);

	/* In a COLUMN container the main size is the height, and the previous
	 * pass wrote its used height back to the box. Measuring again with
	 * that still in place returns it unchanged -- layout_block_context()
	 * computes a height only while the box holds AUTO -- so the base size
	 * below, and the content height captured from the layout after it,
	 * are both last pass's answer rather than the content's. Any shrink
	 * applied once then becomes a fixed point: git.kolibrios.org's
	 * `.full.height` measured 536px of "content" because that is what the
	 * pass before had shrunk it to.
	 *
	 * Only where the stylesheet says auto -- a declared height is the
	 * used height and must survive -- and never for an absolute, which
	 * is not an item at all. Nothing else can have assigned this box a
	 * height: the cross axis here is the WIDTH, so a stretch cannot have
	 * done it. */
	if (ctx->horizontal == false && lh__box_is_absolute(b) == false) {
		css_fixed len;
		css_unit unit;

		if (css_computed_height(b->style, &len, &unit) ==
				CSS_HEIGHT_AUTO) {
			b->height = AUTO;
		}
	}

	if (item->basis == CSS_FLEX_BASIS_SET) {
		/* A percentage `flex-basis` is a percentage of the flex
		 * container's inner MAIN size (css-flexbox-1 7.2.3), which in a
		 * COLUMN container is its height -- not the width the row case
		 * measures against. And when that main size is indefinite the
		 * percentage cannot resolve at all, which the spec treats as
		 * `flex-basis: content`.
		 *
		 * theguardian.com's "More culture" cards are
		 * `flex: 0 1 100%` inside a `flex-direction: column-reverse`
		 * card: each froze at 220px -- the card's WIDTH -- around 304px
		 * of image and headline. Reversed, the 84px of overflow ran off
		 * the TOP of the card, printing the headlines over the section
		 * above them. (Only the tallest card in the row escaped: its
		 * content already matched the row height, so the stretch that
		 * re-runs the column against a definite height never fired.) */
		int basis_ref = ctx->horizontal ?
				available_width : ctx->available_main;

		if (nscss_len_is_relative_to_box(item->basis_unit) &&
		    (basis_ref == AUTO || basis_ref == UNKNOWN_WIDTH ||
		     basis_ref < 0)) {
			item->base_size = AUTO;
		} else {
			item->base_size = nscss_len2px_pct(b->style,
					ctx->unit_len_ctx, item->basis_length,
					item->basis_unit, basis_ref);

			/* `flex-basis` is a size in the box-sizing box, and
			 * `delta_outer_main` is added to base_size further
			 * down, so it has to come back to the content box
			 * first. Only the SET case: the AUTO one reads
			 * b->width, which layout_find_dimensions() has already
			 * converted.
			 *
			 * old.reddit.com's footer is four
			 * `flex:0 0 25%; padding:0 15px; box-sizing:border-box`
			 * columns in a 600px flex: each came out 150 + 31 wide,
			 * so the row measured 724 and the fourth column
			 * ("<3 / reddit premium") hung outside the footer's
			 * border. */
			layout_handle_box_sizing(ctx->unit_len_ctx, b,
					available_width, ctx->horizontal,
					&item->base_size);
		}

	} else if (item->basis == CSS_FLEX_BASIS_AUTO) {
		item->base_size = ctx->horizontal ? b->width : b->height;
	} else if (ctx->horizontal &&
			(item->basis == CSS_FLEX_BASIS_MIN_CONTENT ||
			 item->basis == CSS_FLEX_BASIS_MAX_CONTENT ||
			 item->basis == CSS_FLEX_BASIS_FIT_CONTENT ||
			 item->basis == CSS_FLEX_BASIS_FIT_CONTENT_LEN ||
			 item->basis == CSS_FLEX_BASIS_STRETCH)) {
		/* The intrinsic sizing keywords (CSS Sizing 3 section 4.1)
		 * as a flex-basis: min-content and max-content are the
		 * item's own; fit-content clamps the available space, or its
		 * argument, between the two; stretch fills the line. All are
		 * content-box sizes, like the widths they stand in for. */
		/* the min/max content widths are OUTER widths (margins,
		 * borders and padding in, as layout_minmax_block() reports
		 * them); the basis is a content-box size */
		int minc = content_min_width > delta_outer_main ?
				content_min_width - delta_outer_main : 0;
		int maxc = content_max_width > delta_outer_main ?
				content_max_width - delta_outer_main : minc;
		int avail = available_width - delta_outer_main;

		if (maxc < minc)
			maxc = minc;
		if (avail < 0)
			avail = 0;
		switch (item->basis) {
		case CSS_FLEX_BASIS_MIN_CONTENT:
			item->base_size = minc;
			break;
		case CSS_FLEX_BASIS_MAX_CONTENT:
			item->base_size = maxc;
			break;
		case CSS_FLEX_BASIS_FIT_CONTENT:
			item->base_size = avail < minc ? minc :
					avail > maxc ? maxc : avail;
			break;
		case CSS_FLEX_BASIS_FIT_CONTENT_LEN: {
			int len = nscss_len2px_pct(b->style,
					ctx->unit_len_ctx, item->basis_length,
					item->basis_unit, available_width);

			item->base_size = len < minc ? minc :
					len > maxc ? maxc : len;
			break;
		}
		default:
			item->base_size = avail;
			break;
		}
	} else {
		/* content, or an intrinsic keyword in a column container,
		 * whose main axis has no intrinsic height to measure: the
		 * content size, measured below. */
		item->base_size = AUTO;
	}

	if (ctx->horizontal == false) {
		if (b->width == AUTO) {
			/* An `align-self: stretch` item with an auto cross size
			 * uses the LINE's cross size, not shrink-to-fit (CSS
			 * Flexbox 9.4). Doing shrink-to-fit here and leaving
			 * the stretch to fix the width later is too late: this
			 * layout is what the item's height -- the MAIN size --
			 * is measured from, and the main sizes are resolved
			 * before any cross placement happens.
			 *
			 * It only shows up when the two widths give different
			 * heights, which is exactly a box whose height comes
			 * from a percentage. bbc.com/sport wraps every promo
			 * image in the padding-top aspect-ratio hack
			 * (`height:0; padding-top:calc(100% * 0.5625)` with the
			 * <img> absolutely positioned over it), so the image
			 * column's max-content width is 0: it was laid out at
			 * width 0, its padding resolved to 0, and the item
			 * froze at height 0. The stretch pass then widened it
			 * to the full column, but the flex algorithm had
			 * already placed it as zero-height, so the image
			 * painted on top of the headline underneath it.
			 *
			 * Only for nowrap, where the single line's cross size
			 * is the container's and is known before the items are
			 * measured. */
			int stretch_cross = AUTO;

			if (ctx->wrap == CSS_FLEX_WRAP_NOWRAP &&
			    ctx->available_cross != AUTO &&
			    ctx->available_cross != UNKNOWN_WIDTH &&
			    b->margin[LEFT] != AUTO &&
			    b->margin[RIGHT] != AUTO &&
			    !lh__box_is_absolute(b)) {
				switch (lh__box_align_self(ctx->flex, b)) {
				case CSS_ALIGN_SELF_FLEX_START:
				case CSS_ALIGN_SELF_FLEX_END:
				case CSS_ALIGN_SELF_CENTER:
				case CSS_ALIGN_SELF_BASELINE:
					break;
				default:
					/* Resolves to stretch. */
					stretch_cross = ctx->available_cross -
						lh__delta_outer_cross(
							ctx->flex, b);
					break;
				}
			}

			if (stretch_cross > 0) {
				b->width = stretch_cross;
			} else {
				b->width = min(max(content_min_width,
						available_width),
						content_max_width);
				b->width -= lh__delta_outer_width(b);
			}
		}

		/* The cross size is clamped by the item's own min/max
		 * (CSS Flexbox 9.4). Block layout does this in
		 * layout_find_dimensions' callers; a flex item has no such
		 * caller, so a column-flex child with `width:100%;
		 * max-width:31.75rem` was left at the full container width.
		 * On netflix.com that is the hero column: the headline ran
		 * one 682px line instead of wrapping inside 508px, and the
		 * `margin:0 auto` never centred it because there was no
		 * free space left to absorb. */
		layout_flex__clamp_cross(item, &b->width);

		/* Measure the content with the cap OUT of the picture, so
		 * what comes back is the content's own height and the test
		 * below is honest. Leaving the flag up from the previous
		 * layout pass made it oscillate: the clamped pass measures
		 * exactly the cap, `content > cap` is then false, the flag
		 * comes down, and the pass after that measures the content
		 * again. Which of the two the last pass landed on decided
		 * what the page showed. */
		b->flags &= ~FLEX_MAXH_BIT;

		nsk_prof_count(NSK_PROF_FLEX_L_BASE);
		if (!layout_flex_item(ctx, item, b->width)) {
			return false;
		}

		/* CSS Flexbox 9.8: once an item's main size is resolved it is
		 * DEFINITE, and percentages inside it resolve against it. In a
		 * column container the main size is the height, and the layout
		 * above ran with height AUTO to find the content size -- so an
		 * item whose max-height bites ends up SHORTER than the content
		 * just laid out inside it, and that content keeps the size it
		 * had before the clamp. Lay it out once more against the
		 * clamped height so the percentages see the real number.
		 *
		 * meta.com's product cards are exactly this: a
		 * `max-height: 54px` box holding an `<img>` with
		 * `width: 100%; height: 100%`. The percentage height could not
		 * resolve, the image fell back to its intrinsic ratio at 148px
		 * and painted straight over the card's caption.
		 *
		 * `>=`, not `>`: layout_apply_minmax_height() has already
		 * trimmed the BOX to the cap by the time this runs, so the
		 * height that comes back is never above it and a strict test
		 * made the whole block dead code -- the cbmax guess in
		 * lh__box_relative_height_basis() was carrying meta.com on
		 * its own. Equality is what "the cap decided this height"
		 * looks like from here. */
		if (b->height != AUTO && item->max_main >= 0 &&
				b->height >= item->max_main) {
			b->height = item->max_main;

			/* The cap really bit, which is the one thing
			 * lh__box_relative_height_basis() cannot work out for
			 * itself: it is asked while the content that decides
			 * it is still being laid out. Set before the second
			 * pass, so the `height: <pct>` children in it resolve
			 * against the clamped height -- b->height is back to
			 * AUTO by then, layout_find_dimensions() having read
			 * it from the style again. */
			b->flags |= FLEX_MAXH_BIT;

			nsk_prof_count(NSK_PROF_FLEX_L_CLAMP);
			if (!layout_flex_item(ctx, item, b->width)) {
				return false;
			}

			/* layout_block_context() recomputes an AUTO height
			 * from its content; the clamp is what the flex
			 * algorithm is about to apply anyway, so keep it. */
			b->height = item->max_main;
		}
	}

	if (item->base_size == AUTO) {
		if (ctx->horizontal == false) {
			item->base_size = b->height;
		} else {
			item->base_size = content_max_width - delta_outer_main;
		}
	}

	/* A REPLACED item with a definite cross size takes its main size from
	 * its aspect ratio -- the "transferred size suggestion" of
	 * css-flexbox-1 4.5 and 9.2.3.C. The ratio is the declared
	 * `aspect-ratio` if there is one, otherwise the image's own.
	 *
	 * Without it the item measured its INTRINSIC width, which for a photo
	 * scaled down by its height is enormous. sport.rbc.ua's bookmaker
	 * list draws the VBET logo as
	 *
	 *     .bm-logo--vbet     { width:72px; height:24px; overflow:hidden }
	 *     .bm-logo--vbet img { height:170%; width:auto; max-width:none }
	 *
	 * -- a 2880px-wide Wikimedia PNG. Its height resolved to 40 correctly,
	 * but the flex base size stayed 2880, so `justify-content:center` put
	 * it at x-1404 and the 72px window showed a slice of the logo's middle
	 * instead of the logo.
	 *
	 * `transferred_main` is remembered because the automatic minimum main
	 * size below has to be clamped by it too: box->min_width for a
	 * replaced box is that same intrinsic width, and left alone it would
	 * put the 2880 straight back as a min violation.
	 */
	if (ctx->horizontal && lh__box_is_object(b) &&
			b->height != AUTO && b->height > 0) {
		css_fixed wl = 0;
		css_unit wu = CSS_UNIT_PX;

		/* Only an item that did not ask for a width of its own: a
		 * declared one is the size, and the ratio has nothing to
		 * transfer. */
		if (b->style != NULL &&
		    css_computed_width(b->style, &wl, &wu) == CSS_WIDTH_AUTO) {
			int ar_num = 0, ar_den = 0;

			if (lh__box_declared_ratio(b, &ar_num, &ar_den) ==
					false && b->object != NULL) {
				ar_num = content_get_width(b->object);
				ar_den = content_get_height(b->object);
			}

			if (ar_num > 0 && ar_den > 0) {
				transferred_main = (int) (((int64_t)
						b->height * ar_num) / ar_den);
				item->base_size = transferred_main;
			}
		}
	}

	/* An item with a definite CROSS size and a declared `aspect-ratio`
	 * takes its main size from the ratio rather than from its content
	 * (css-sizing-4 4.1: the ratio supplies the size the box would
	 * otherwise get from what is inside it).
	 *
	 * The icon idiom depends on it: a `<span>` that draws itself with a
	 * background colour and a mask-image, sized `height: 30px;
	 * aspect-ratio: 1`. Empty, its content width is 0, so it measured 0
	 * wide -- nytimes' video carousel drew its round play button as a
	 * 32x62 dark rectangle with no triangle in it, because the 16px
	 * padding around a 0x30 icon is all there was. */
	if (ctx->horizontal && b->height != AUTO && b->height > 0 &&
			lh__box_is_object(b) == false) {
		int ar_num = 0, ar_den = 0;

		if (lh__box_declared_ratio(b, &ar_num, &ar_den)) {
			item->base_size = (int) (((int64_t) b->height *
					ar_num) / ar_den);
		}
	} else if (ctx->horizontal == false && b->width != AUTO &&
			b->width > 0 && lh__box_is_object(b) == false) {
		/* The COLUMN mirror of the branch above: cross is the width,
		 * so the ratio supplies the height. This is the video
		 * placeholder idiom -- an EMPTY div whose only height is its
		 * ratio: shopify.com's "Sell more in more places" hero is
		 * `<div style="aspect-ratio:2291/1080"></div>` in a column
		 * flex card, waiting for a JS widget. Its content height is
		 * zero, so the whole card collapsed to a hairline. Only an
		 * auto height is filled in: a declared height already won. */
		int ar_num = 0, ar_den = 0;
		css_fixed hl = 0;
		css_unit hu = CSS_UNIT_PX;

		/* By now b->height is the CONTENT height the layout above
		 * produced (0 for the empty placeholder), not AUTO -- so ask
		 * the style, not the box, whether a height was declared. */
		if (css_computed_height(b->style, &hl, &hu) ==
					CSS_HEIGHT_AUTO &&
				item->base_size <= 0 &&
				lh__box_declared_ratio(b, &ar_num, &ar_den)) {
			item->base_size = (int) (((int64_t) b->width *
					ar_den) / ar_num);
			b->height = item->base_size;
		}
	}

	item->base_size += delta_outer_main;

	/* Automatic minimum main size for a COLUMN container
	 * (css-flexbox-1 4.5). The row case is handled in
	 * layout_flex__get_min_max_violations() from box->min_width, a
	 * min-content WIDTH that layout.c maintains; nothing maintains a
	 * min-content HEIGHT, so there was no automatic minimum in a column
	 * at all and items shrank straight through their content.
	 *
	 * git.kolibrios.org is `html,body{height:100%}` with body a column
	 * flex, so its main size is definite at the viewport height while its
	 * content is 1748px. Both items shrank: the page body to 556px and
	 * the footer to zero, which put "Powered by Gitea" across the middle
	 * of the file list.
	 *
	 * The item was just laid out at its used width with an AUTO height,
	 * so b->height IS its content height, which for a block box in the
	 * block axis is its min-content size. Only then: an explicit height
	 * means the measurement is that height rather than the content's, and
	 * an explicit min-height (including the `min-height:0` idiom that
	 * exists precisely to allow shrinking past content) is applied from
	 * min_main already and must not be second-guessed. */
	if (ctx->horizontal == false && lh__box_is_absolute(b) == false) {
		css_fixed len;
		css_unit unit;

		if (css_computed_height(b->style, &len, &unit) ==
					CSS_HEIGHT_AUTO &&
		    css_computed_min_height(b->style, &len, &unit) !=
					CSS_MIN_HEIGHT_SET) {
			item->min_content_main = b->height + delta_outer_main;

			/* ...but b->height is the MAX-content height, and the
			 * automatic minimum wants the MIN-content one. The
			 * two differ exactly when something inside can
			 * scroll: css-flexbox-1 4.5 gives a scroll container
			 * an automatic minimum of zero, and the min-content
			 * main size of a nowrap column flex container is the
			 * sum of its items' contributions -- so a scrolling
			 * item contributes nothing to its PARENT's floor
			 * either, however tall its content measured.
			 *
			 * youtube's guide drawer is two levels of that:
			 * `#guide-content{flex:1}`, overflow visible, holding
			 * a 56px header and
			 * `#guide-inner-content{flex:1; overflow-y:auto}`.
			 * The inner one was already exempt in its own
			 * container (see layout_flex__get_min_max_violations),
			 * but the outer one was floored at the pair's full
			 * 1239px inside a 637px drawer, so the menu ran off
			 * the bottom of the window with no scrollbar to reach
			 * the rest of it.
			 *
			 * Only when a scrolling item is actually there: with
			 * none, this sum is b->height by another route and
			 * the rounding is not worth the risk. */
			if ((b->type == BOX_FLEX ||
			     b->type == BOX_INLINE_FLEX) &&
			    lh__flex_main_is_horizontal(b) == false &&
			    css_computed_flex_wrap(b->style) ==
					CSS_FLEX_WRAP_NOWRAP) {
				struct box *c;
				int sum = delta_outer_main;
				bool scroller = false;

				for (c = b->children; c != NULL; c = c->next) {
					if (lh__box_is_absolute(c)) {
						continue;
					}
					if (layout_flex__min_main_is_scroll(c,
							false)) {
						scroller = true;
						continue;
					}
					sum += c->height +
						lh__delta_outer_main(b, c);
				}

				if (scroller && sum < item->min_content_main) {
					item->min_content_main = sum;
				}
			}
		}
	}

	if (ctx->horizontal) {
		int min_main = content_min_width;

		auto_min_main = 0;

		/* CSS Flexbox 4.5: the automatic minimum size is the SMALLER
		 * of the content size suggestion and the *specified* size
		 * suggestion, so an item that asks for a definite width is
		 * never widened past it just because its own content does not
		 * fit. ebay.com's "Today's Deals" strip sizes every card with
		 * an inline `width:calc(18.5% - 9.8px)` (~163px); each card
		 * was instead blown up to its min-content width -- 323 to 498
		 * px, so its picture came out two to three times too big and
		 * under three cards filled the strip instead of five. */
		if (b->width != AUTO && b->width + delta_outer_main < min_main)
			min_main = b->width + delta_outer_main;

		/* ...and by the MAX main size when that is definite (same
		 * section: "the content-based minimum size is further clamped
		 * by the maximum main size"). An item that says how wide it is
		 * allowed to get never exceeds that just because its content
		 * does not fit -- what the content does instead is overflow,
		 * and clip or scroll if an ancestor says so.
		 *
		 * abcnews.com's homepage is a column of
		 * `flex-basis:100%; max-width:100%` rows, and one of them holds
		 * a video carousel whose rail (`overflow-x:clip`) is 3884px of
		 * cards. That min-content width propagates up to the row -- it
		 * does in Chrome too -- and the row was widened to it, so the
		 * whole 997px page reformatted 3884px wide and every section
		 * grew a horizontal scrollbar. */
		if (item->max_main > 0 &&
				item->max_main + delta_outer_main < min_main)
			min_main = item->max_main + delta_outer_main;

		/* ...and, for a replaced item sized off its ratio, by the
		 * transferred size suggestion (css-flexbox-1 4.5): with no
		 * specified width it is that, not the image's intrinsic
		 * width, that the content-based minimum is taken from. */
		if (transferred_main > 0 &&
				transferred_main + delta_outer_main < min_main)
			min_main = transferred_main + delta_outer_main;

		/* An item that asks for a definite size and cannot shrink keeps
		 * it and overflows the line: CSS Flexbox 1, section 9.7 step 3
		 * freezes an item whose shrink factor is 0 at its base size,
		 * and layout_flex__resolve_line() below does exactly that --
		 * but only if the base size ever reaches it. Clamping to the
		 * row first is how a 400px card in a 300px carousel came back
		 * 300, taking with it every scroll-snap position computed from
		 * the card's width.
		 *
		 * Deliberately narrow. An item that CAN shrink stays clamped:
		 * for it the clamp is only an early application of the
		 * shrinking the resolver would do anyway. So does an item
		 * whose base size comes from its CONTENT (`flex: 0 0 auto`,
		 * which is everywhere) -- the spec would let that overflow
		 * too, but this port has leant on the clamp for a long time to
		 * stop a long-worded nav item from claiming the whole row, and
		 * carousel cards are not sized that way.
		 *
		 * ...except when the row is narrower than the item's own
		 * MIN-content width. Then the clamp buys nothing -- the min
		 * violation below floors the item at min-content anyway, so
		 * it overflows the row either way -- and what it costs is the
		 * item's text, which now wraps at every word. daily.bandcamp.com
		 * centres its nav with `position:absolute; left:50%; right:50%;
		 * display:flex; justify-content:center` and `flex-shrink:0`
		 * children: a 0px-wide container whose items are meant to
		 * spill out symmetrically at their full width. Clamped, the
		 * four links came back 22 to 43px wide and printed "fet /
		 * ures", "al / bum / of the / day" down the middle of the
		 * header. An unshrinkable item that cannot fit keeps its
		 * max-content base, as the spec has it. */
		if (item->shrink != 0 ||
		    (definite_main == false && available_width >= min_main)) {
			item->base_size = min(item->base_size, available_width);
		}
		/* ...unless the item is a scroll container: css-flexbox-1 4.5
		 * gives it an automatic minimum of zero, its content being
		 * scrollable rather than a floor. This is what stops a
		 * `display:flex; overflow-x:auto` carousel rail (ten 180px
		 * cards = 1944px of min-content) from claiming that width in a
		 * narrower row and overflowing the page. */
		if (layout_flex__min_main_is_auto(b) &&
		    !layout_flex__min_main_is_scroll(b, true)) {
			auto_min_main = min_main;
		}
	}

	item->auto_min_main = auto_min_main;

	item->target_main_size = item->base_size;
	item->main_size = item->base_size;

	if (layout_flex__has_max_main(ctx, item) &&
	    item->main_size > item->max_main + delta_outer_main) {
		item->main_size = item->max_main + delta_outer_main;
	}

	if (item->main_size < item->min_main + delta_outer_main) {
		item->main_size = item->min_main + delta_outer_main;
	}

	/* The automatic minimum size belongs to the HYPOTHETICAL main size,
	 * not to the flex base size. Raising the base size instead spent the
	 * item's min-content width before the flex factors were ever applied:
	 * the free space the resolver shares out is the container minus the
	 * BASE sizes (css-flexbox-1 9.7 step 4), so a `flex: 1` beside a
	 * `flex: 3` got its 1/4 of what was left over ON TOP of its own
	 * min-content width, and the ratio moved with the content.
	 *
	 * premium-park is exactly two items, `header { flex: 1 }` and
	 * `article { flex: 3 }`: the sidebar came out 383px on one section
	 * and 403px on another (Chrome: 301px on both, since 1/4 of 1205
	 * clears its 204px minimum with room to spare) and shifted every
	 * time the reader switched sections.
	 *
	 * The floor is not lost -- layout_flex__get_min_max_violations()
	 * applies the same box->min_width as a min violation after the free
	 * space is distributed, which is where the spec puts it. */
	if (auto_min_main > item->main_size) {
		item->main_size = auto_min_main;
	}

	NSLOG(flex, DEEPDEBUG, "flex-item box: %p: base_size: %i, main_size %i",
			b, item->base_size, item->main_size);

	return true;
}

/**
 * Fill out all item's data in a flex container.
 *
 * \param[in] ctx              Flex layout context
 * \param[in] flex             Flex box
 * \param[in] available_width  Available width in pixels
 */
static void layout_flex_ctx__populate_item_data(
		struct flex_ctx *ctx,
		const struct box *flex,
		int available_width)
{
	size_t i = 0;
	bool horizontal = ctx->horizontal;

	for (struct box *b = flex->children; b != NULL; b = b->next) {
		struct flex_item_data *item;

		/* Absolutely-positioned children are not flex items (CSS Flexbox
		 * 4.1): they are taken out of flow and placed by the absolute
		 * pass. Leaving them in would consume a slot, shove real items
		 * aside, and give the abs box a wrong static position -- e.g. an
		 * inset:0 overlay ending up beside the content instead of
		 * covering the container. Seed a static origin at the flex
		 * content box (for top/left:auto) and skip. */
		if (lh__box_is_absolute(b)) {
			b->x = flex->padding[LEFT];
			b->y = flex->padding[TOP];
			continue;
		}

		item = &ctx->item.data[i++];

		b->float_container = b->parent;
		layout_find_dimensions(ctx->unit_len_ctx, available_width, -1,
				b, b->style, &b->width, &b->height,
				horizontal ? &item->max_main : &item->max_cross,
				horizontal ? &item->min_main : &item->min_cross,
				horizontal ? &item->max_cross : &item->max_main,
				horizontal ? &item->min_cross : &item->min_main,
				b->margin, b->padding, b->border);
		b->float_container = NULL;

		/* The padding is back to what CSS declares, so any room this
		 * item took for its own vertical scrollbar last time is gone
		 * with it -- see layout_flex_item_inner(). */
		b->flags &= ~VSCROLL_RESERVED;

		NSLOG(flex, DEEPDEBUG, "flex-item box: %p: width: %i",
				b, b->width);

		item->box = b;
		item->basis = css_computed_flex_basis(b->style,
				&item->basis_length, &item->basis_unit);

		css_computed_flex_shrink(b->style, &item->shrink);
		css_computed_flex_grow(b->style, &item->grow);

		layout_flex__base_and_main_sizes(ctx, item, available_width);
	}

	/* Absolute children were skipped, so the real item count may be less
	 * than the allocated (box_count_children) size. */
	ctx->item.count = i;

	/* CSS Flexbox 5.4: lay items out in `order` order, not document order
	 * (a stable sort -- equal orders keep document order). Line collection
	 * and main-axis placement below both consume ctx->item.data in array
	 * order, so reordering it here is all that flex `order` needs. Without
	 * it, cards that put the image before the text via `order` (e.g. BBC's
	 * promo cards: image order:0, text order:2, flex-direction:column)
	 * render with the image *below* the text. */
	{
		size_t a;
		for (a = 1; a < ctx->item.count; a++) {
			struct flex_item_data key = ctx->item.data[a];
			int32_t key_order = 0;
			size_t b = a;

			css_computed_order(key.box->style, &key_order);
			while (b > 0) {
				int32_t prev_order = 0;
				css_computed_order(
					ctx->item.data[b - 1].box->style,
					&prev_order);
				if (prev_order <= key_order)
					break;	/* stable: move only when > */
				ctx->item.data[b] = ctx->item.data[b - 1];
				b--;
			}
			ctx->item.data[b] = key;
		}
	}
}

/**
 * Ensure context's lines array has a free space
 *
 * \param[in] ctx  Flex layout context
 * \return true on success false on out of memory
 */
static bool layout_flex_ctx__ensure_line(struct flex_ctx *ctx)
{
	struct flex_line_data *temp;
	size_t line_alloc = ctx->line.alloc * 2;

	if (ctx->line.alloc > ctx->line.count) {
		return true;
	}

	temp = realloc(ctx->line.data, sizeof(*ctx->line.data) * line_alloc);
	if (temp == NULL) {
		return false;
	}
	ctx->line.data = temp;

	memset(ctx->line.data + ctx->line.alloc, 0,
	       sizeof(*ctx->line.data) * (line_alloc - ctx->line.alloc));
	ctx->line.alloc = line_alloc;

	return true;
}

/**
 * Assigns flex items to the line and returns the line
 *
 * \param[in] ctx         Flex layout context
 * \param[in] item_index  Index to first item to assign to this line
 * \return Pointer to the new line, or NULL on error.
 */
static struct flex_line_data *layout_flex__build_line(struct flex_ctx *ctx,
		size_t item_index)
{
	enum box_side start_side = layout_flex__main_start_side(ctx);
	enum box_side end_side = layout_flex__main_end_side(ctx);
	struct flex_line_data *line;
	int used_main = 0;

	if (!layout_flex_ctx__ensure_line(ctx)) {
		return NULL;
	}

	line = &ctx->line.data[ctx->line.count];
	line->first = item_index;

	NSLOG(flex, DEEPDEBUG, "flex container %p: available main: %i",
			ctx->flex, ctx->available_main);

	while (item_index < ctx->item.count) {
		struct flex_item_data *item = &ctx->item.data[item_index];
		struct box *b = item->box;
		int pos_main;

		pos_main = ctx->horizontal ?
				item->main_size :
				b->height + lh__delta_outer_main(ctx->flex, b);

		/* Gap precedes every item after the first on the line. */
		int gap = (line->count > 0 && !lh__box_is_absolute(item->box)) ?
				ctx->main_gap : 0;

		if (ctx->wrap == CSS_FLEX_WRAP_NOWRAP ||
		    pos_main + gap + used_main <= ctx->available_main ||
		    lh__box_is_absolute(item->box) ||
		    ctx->available_main == AUTO ||
		    line->count == 0 ||
		    pos_main == 0) {
			if (lh__box_is_absolute(item->box) == false) {
				line->main_size += item->main_size;
				used_main += pos_main + gap;

				if (b->margin[start_side] == AUTO) {
					line->main_auto_margin_count++;
				}
				if (b->margin[end_side] == AUTO) {
					line->main_auto_margin_count++;
				}
			}
			item->line = ctx->line.count;
			line->count++;
			item_index++;
		} else {
			break;
		}
	}

	if (line->count > 0) {
		ctx->line.count++;
	} else {
		NSLOG(layout, ERROR, "Failed to fit any flex items");
	}

	return line;
}

/**
 * Freeze an item on a line
 *
 * \param[in] line  Line to containing item
 * \param[in] item  Item to freeze
 */
static inline void layout_flex__item_freeze(
		struct flex_line_data *line,
		struct flex_item_data *item)
{
	item->freeze = true;
	line->frozen++;

	if (!lh__box_is_absolute(item->box)){
		line->used_main_size += item->target_main_size;
	}

	NSLOG(flex, DEEPDEBUG, "flex-item box: %p: "
			"Frozen at target_main_size: %i",
			item->box, item->target_main_size);
}

/**
 * Calculate remaining free space and unfrozen item factor sum
 *
 * \param[in]  ctx                  Flex layout context
 * \param[in]  line                 Line to calculate free space on
 * \param[out] unfrozen_factor_sum  Returns sum of unfrozen item's flex factors
 * \param[in]  initial_free_main    Initial free space in main direction
 * \param[in]  available_main       Available space in main direction
 * \param[in]  grow                 Whether to grow or shrink
 * return remaining free space on line
 */
static inline int layout_flex__remaining_free_main(
		struct flex_ctx *ctx,
		struct flex_line_data *line,
		css_fixed *unfrozen_factor_sum,
		int initial_free_main,
		int available_main,
		bool grow)
{
	int remaining_free_main = available_main;
	size_t item_count = line->first + line->count;

	*unfrozen_factor_sum = 0;

	for (size_t i = line->first; i < item_count; i++) {
		struct flex_item_data *item = &ctx->item.data[i];

		if (item->freeze) {
			remaining_free_main -= item->target_main_size;
		} else {
			remaining_free_main -= item->base_size;

			*unfrozen_factor_sum += grow ?
					item->grow : item->shrink;
		}
	}

	if (*unfrozen_factor_sum < F_1) {
		int free_space = FIXTOINT(FMUL(INTTOFIX(initial_free_main),
				*unfrozen_factor_sum));

		if (free_space < remaining_free_main) {
			remaining_free_main = free_space;
		}
	}

	NSLOG(flex, DEEPDEBUG, "Remaining free space: %i",
			remaining_free_main);

	return remaining_free_main;
}

/**
 * Does a flex item's `min-width` compute to auto?
 *
 * Only then is the content-derived minimum (box->min_width) the item's
 * automatic minimum size.
 *
 * \param[in] b  Flex item box
 * \return true if min-width is auto (or unknown)
 */
static inline bool layout_flex__min_main_is_auto(const struct box *b)
{
	css_unit unit = CSS_UNIT_PX;
	css_fixed value = 0;

	if (b->style == NULL) {
		return true;
	}

	/* A percentage min-width is not resolvable at min/max-width time, so
	 * layout.c leaves the automatic minimum in place for it; match that. */
	if (css_computed_min_width(b->style, &value, &unit) !=
			CSS_MIN_WIDTH_SET) {
		return true;
	}

	return nscss_len_is_relative_to_box(unit);
}


/**
 * A flex item's CONTENT SIZE SUGGESTION (css-flexbox-1 4.5).
 *
 * Its min-content size in the main axis, which for almost everything is
 * box->min_width -- and zero for an inline `<svg>`. An `<svg>` ELEMENT is not
 * an image: it is a viewport with a `preserveAspectRatio`, so the drawing
 * scales to whatever box it is given and there is no size below which its
 * content stops fitting. Chrome draws that line in the same place -- in a 37px
 * flex line, an `<img>` whose intrinsic width is 58 stays 58 and overflows,
 * while an `<svg width="58">` is shrunk to 37 (tests/flex-svg-shrink.html).
 *
 * ibm.com's masthead is why it matters. Its logo link is
 * `width:73px; padding:0 1rem; border:2px solid transparent; display:flex`, so
 * the content box is narrower than the 58px logo it holds on purpose: the
 * `<svg>` is meant to be squeezed and letterboxed down to it. Taking 58 as the
 * automatic minimum left the logo drawn at full size, a third wider than
 * Chrome's, spilling over the divider rule beside it.
 *
 * \param[in] b  Flex item box
 * \return the min-content contribution the automatic minimum may use
 */
static inline int layout_flex__content_size_suggestion(const struct box *b)
{
	if (b->flags & INLINE_SVG) {
		return 0;
	}

	/* The item's own content minimum, which a declared `width` caps but
	 * does not become: css-flexbox-1 4.5 takes the SMALLER of the
	 * specified and content size suggestions. min_width carries the
	 * declared width instead (it has to -- that is what the item
	 * contributes to an ancestor's intrinsic width), and reading it here
	 * handed the shrink straight back as a min violation, so a
	 * `width:400px; flex:0 1 400px` item stayed 400px wide in a 300px
	 * row. -1 means nothing measured a content minimum for this box. */
	if (b->content_min_width >= 0) {
		return b->content_min_width;
	}

	return b->min_width;
}


/**
 * Clamp flex item target main size and get min/max violations
 *
 * \param[in] ctx   Flex layout context
 * \param[in] line  Line to align items on
 * return total violation in pixels
 */
static inline int layout_flex__get_min_max_violations(
		struct flex_ctx *ctx,
		struct flex_line_data *line)
{

	int total_violation = 0;
	size_t item_count = line->first + line->count;

	for (size_t i = line->first; i < item_count; i++) {
		struct flex_item_data *item = &ctx->item.data[i];
		int target_main_size = item->target_main_size;
		/* target_main_size is an OUTER size (base_size has the item's
		 * padding/border/margin folded in), but min_main/max_main come
		 * straight from layout_find_dimensions() and are CONTENT
		 * sizes. Clamping one against the other lost exactly the
		 * item's outer delta: Gitea's sidebar code-search field is
		 * `max-width:100%` in a 118px wrapper, which resolves to a
		 * 92px content max, and the field then froze at 92px OUTER --
		 * 26px (its own padding+border) short of the wrapper, leaving
		 * a gap before the search button. layout_flex__base_and_main_
		 * sizes() already adds the delta at the equivalent clamp. */
		int delta_outer = lh__delta_outer_main(ctx->flex, item->box);

		NSLOG(flex, DEEPDEBUG, "item %p: target_main_size: %i",
					item->box, target_main_size);

		if (item->freeze) {
			continue;
		}

		if (layout_flex__has_max_main(ctx, item) &&
		    target_main_size > item->max_main + delta_outer) {
			target_main_size = item->max_main + delta_outer;
			item->max_violation = true;
			NSLOG(flex, DEEPDEBUG, "Violation: max_main: %i",
					item->max_main);
		}

		if (target_main_size < item->min_main + delta_outer) {
			target_main_size = item->min_main + delta_outer;
			item->min_violation = true;
			NSLOG(flex, DEEPDEBUG, "Violation: min_main: %i",
					item->min_main);
		}

		/* box->min_width is the item's min-content width, which is the
		 * AUTOMATIC minimum size (css-flexbox-1 §4.5) and so applies
		 * only while `min-width` computes to auto. An explicit
		 * min-width -- including the `min-width:0` idiom that exists
		 * precisely to let an item shrink below its content -- is
		 * already applied above from min_main, and must not be
		 * second-guessed by the content minimum. (Before min_width
		 * became a true min-content contribution this clamp was merely
		 * redundant for explicit min-widths, since layout.c stored the
		 * declared value in both places.)
		 *
		 * Only in a ROW container, where the main axis is the width.
		 * In a COLUMN container the main size is a HEIGHT, and
		 * clamping it against a min-content WIDTH is meaningless: a
		 * `flex: 1 1 0` card whose text is 320px wide was forced 320px
		 * tall, so a column of `flex: 1` cards could never share a
		 * fixed container height between them. */
		if (ctx->horizontal &&
		    layout_flex__min_main_is_auto(item->box) &&
		    !layout_flex__min_main_is_scroll(item->box, true)) {
			/* The automatic minimum size, worked out in
			 * layout_flex__base_and_main_sizes(): the SMALLER of
			 * the content size suggestion and the specified size
			 * suggestion, capped by a definite max main size.
			 *
			 * It used to be recomputed here as the bare
			 * min-content width, which silently reversed both
			 * clamps: an item narrower than its own content was
			 * blown back out to that content's width. That is
			 * web.telegram.org/k's QR code -- a 240x240 <canvas>
			 * sized `width:100%; height:100%` inside a 208px
			 * square flex box. The height obeyed, the width came
			 * back 240 from the bitmap, and the code was drawn
			 * 240x208: a QR stretched out of square, which is a
			 * QR a phone will not read. */
			int content_min = item->auto_min_main;

			if (target_main_size < content_min) {
				target_main_size = content_min;
				item->min_violation = true;
				NSLOG(flex, DEEPDEBUG,
						"Violation: box min_width: %i",
						content_min);
			}
		}

		/* The same automatic minimum for a COLUMN container, where the
		 * main axis is the height. Captured in
		 * layout_flex__base_and_main_sizes(), which is the only place
		 * the item's content height is known; it is left at 0 unless
		 * both height and min-height compute to auto, so an item that
		 * asked to be shrinkable still is. */
		if (ctx->horizontal == false &&
		    !layout_flex__min_main_is_scroll(item->box, false)) {
			int content_min = item->min_content_main;

			/* Clamped by a definite max-height for the same reason
			 * the row case is clamped by max-width. */
			if (item->max_main >= 0 &&
					content_min > item->max_main +
							delta_outer) {
				content_min = item->max_main + delta_outer;
			}

			if (target_main_size < content_min) {
				target_main_size = content_min;
				item->min_violation = true;
				NSLOG(flex, DEEPDEBUG,
						"Violation: min-content main: %i",
						content_min);
			}
		}

		if (target_main_size < 0) {
			target_main_size = 0;
			item->min_violation = true;
			NSLOG(flex, DEEPDEBUG, "Violation: less than 0");
		}

		total_violation += target_main_size - item->target_main_size;
		item->target_main_size = target_main_size;
	}

	NSLOG(flex, DEEPDEBUG, "Total violation: %i", total_violation);

	return total_violation;
}

/**
 * Distribute remaining free space proportional to the flex factors.
 *
 * Remaining free space may be negative.
 *
 * \param[in] ctx                  Flex layout context
 * \param[in] line                 Line to distribute free space on
 * \param[in] unfrozen_factor_sum  Sum of unfrozen item's flex factors
 * \param[in] remaining_free_main  Remaining free space in main direction
 * \param[in] grow                 Whether to grow or shrink
 */
static inline void layout_flex__distribute_free_main(
		struct flex_ctx *ctx,
		struct flex_line_data *line,
		css_fixed unfrozen_factor_sum,
		int remaining_free_main,
		bool grow)
{
	size_t item_count = line->first + line->count;

	if (grow) {
		css_fixed remainder = 0;
		for (size_t i = line->first; i < item_count; i++) {
			struct flex_item_data *item = &ctx->item.data[i];
			css_fixed result;
			css_fixed ratio;

			if (item->freeze) {
				continue;
			}

			ratio = FDIV(item->grow, unfrozen_factor_sum);
			result = FMUL(INTTOFIX(remaining_free_main), ratio) +
					remainder;

			item->target_main_size = item->base_size +
					FIXTOINT(result);
			remainder = FIXFRAC(result);
		}
	} else {
		css_fixed scaled_shrink_factor_sum = 0;
		css_fixed remainder = 0;

		for (size_t i = line->first; i < item_count; i++) {
			struct flex_item_data *item = &ctx->item.data[i];
			css_fixed scaled_shrink_factor;

			if (item->freeze) {
				continue;
			}

			scaled_shrink_factor = FMUL(
					item->shrink,
					INTTOFIX(item->base_size));
			scaled_shrink_factor_sum += scaled_shrink_factor;
		}

		for (size_t i = line->first; i < item_count; i++) {
			struct flex_item_data *item = &ctx->item.data[i];
			css_fixed scaled_shrink_factor;
			css_fixed result;
			css_fixed ratio;

			if (item->freeze) {
				continue;
			} else if (scaled_shrink_factor_sum == 0) {
				item->target_main_size = item->main_size;
				layout_flex__item_freeze(line, item);
				continue;
			}

			scaled_shrink_factor = FMUL(
					item->shrink,
					INTTOFIX(item->base_size));
			ratio = FDIV(scaled_shrink_factor,
			             scaled_shrink_factor_sum);
			result = FMUL(INTTOFIX(abs(remaining_free_main)),
			              ratio) + remainder;

			item->target_main_size = item->base_size -
					FIXTOINT(result);
			remainder = FIXFRAC(result);
		}
	}
}

/**
 * Resolve flexible item lengths along a line.
 *
 * See 9.7 of Tests CSS Flexible Box Layout Module Level 1.
 *
 * \param[in] ctx   Flex layout context
 * \param[in] line  Line to resolve
 * \return true on success, false on failure.
 */
/**
 * Count the number of main-axis gaps on a line.
 *
 * A gap sits between each pair of adjacent in-flow items, so the count is
 * one less than the number of in-flow (non-absolute) items on the line.
 *
 * \param[in] ctx   Flex layout context
 * \param[in] line  Line to count gaps on
 * \return number of gaps on the line (0 if fewer than two in-flow items)
 */
static inline size_t layout_flex__line_gap_count(
		const struct flex_ctx *ctx,
		const struct flex_line_data *line)
{
	size_t item_count = line->first + line->count;
	size_t in_flow = 0;

	for (size_t i = line->first; i < item_count; i++) {
		if (!lh__box_is_absolute(ctx->item.data[i].box)) {
			in_flow++;
		}
	}

	return (in_flow > 1) ? in_flow - 1 : 0;
}

static bool layout_flex__resolve_line(
		struct flex_ctx *ctx,
		struct flex_line_data *line)
{
	size_t item_count = line->first + line->count;
	int available_main = ctx->available_main;
	int initial_free_main;
	int total_gap;
	bool grow;

	if (available_main == AUTO) {
		available_main = INT_MAX;
	} else {
		/* Gaps consume main-axis space that is not available to the
		 * flex items when they grow or shrink. */
		total_gap = ctx->main_gap *
				(int)layout_flex__line_gap_count(ctx, line);
		available_main -= total_gap;
		if (available_main < 0) {
			available_main = 0;
		}
	}

	grow = (line->main_size < available_main);
	initial_free_main = available_main;

	NSLOG(flex, DEEPDEBUG, "box %p: line %zu: first: %zu, count: %zu",
			ctx->flex, line - ctx->line.data,
			line->first, line->count);
	NSLOG(flex, DEEPDEBUG, "Line main_size: %i, available_main: %i",
			line->main_size, available_main);

	for (size_t i = line->first; i < item_count; i++) {
		struct flex_item_data *item = &ctx->item.data[i];

		/* 3. Size inflexible items */
		if (grow) {
			if (item->grow == 0 ||
			    item->base_size > item->main_size) {
				item->target_main_size = item->main_size;
				layout_flex__item_freeze(line, item);
			}
		} else {
			if (item->shrink == 0 ||
			    item->base_size < item->main_size) {
				item->target_main_size = item->main_size;
				layout_flex__item_freeze(line, item);
			}
		}

		/* 4. Calculate initial free space */
		if (item->freeze) {
			initial_free_main -= item->target_main_size;
		} else {
			initial_free_main -= item->base_size;
		}
	}

	/* 5. Loop */
	while (line->frozen < line->count) {
		css_fixed unfrozen_factor_sum;
		int remaining_free_main;
		int total_violation;

		NSLOG(flex, DEEPDEBUG, "flex-container: %p: Resolver pass",
				ctx->flex);

		/* b */
		remaining_free_main = layout_flex__remaining_free_main(ctx,
				line, &unfrozen_factor_sum, initial_free_main,
				available_main, grow);

		/* c */
		if (remaining_free_main != 0) {
			layout_flex__distribute_free_main(ctx,
					line, unfrozen_factor_sum,
					remaining_free_main, grow);
		}

		/* d */
		total_violation = layout_flex__get_min_max_violations(
				ctx, line);

		/* e */
		for (size_t i = line->first; i < item_count; i++) {
			struct flex_item_data *item = &ctx->item.data[i];

			if (item->freeze) {
				continue;
			}

			if (total_violation == 0 ||
			    (total_violation > 0 && item->min_violation) ||
			    (total_violation < 0 && item->max_violation)) {
				layout_flex__item_freeze(line, item);
			}
		}
	}

	return true;
}

/**
 * Position items along a line
 *
 * \param[in] ctx   Flex layout context
 * \param[in] line  Line to resolve
 * \return true on success, false on failure.
 */
static bool layout_flex__place_line_items_main(
		struct flex_ctx *ctx,
		struct flex_line_data *line)
{
	int main_pos = ctx->flex->padding[layout_flex__main_start_side(ctx)];
	int post_multiplier = ctx->main_reversed ? 0 : 1;
	int pre_multiplier = ctx->main_reversed ? -1 : 0;
	size_t item_count = line->first + line->count;
	int extra_remainder = 0;
	int extra = 0;

	int total_gap = ctx->main_gap *
			(int)layout_flex__line_gap_count(ctx, line);

	if (ctx->main_reversed) {
		/* Item positions are stored relative to the container's
		 * border-box origin, so the non-reversed cursor starts at the
		 * leading padding.  A reversed cursor must therefore start at
		 * the far end of the *content* box: leading padding + content
		 * size -- not `size - trailing padding`, which is short by both
		 * paddings and pushed rozetka.ua's row-reverse sidebar
		 * (`.layout_with_sidebar`) 48px left, clipping its category
		 * icons off the left edge of the page. */
		int main_size = lh__box_size_main(ctx->horizontal, ctx->flex);

		/* A COLUMN container sized by its content does not have that
		 * size yet: layout_flex() assigns the height from
		 * ctx->main_size only once every line is placed, so the box
		 * still holds AUTO here. Starting the cursor at AUTO
		 * (== INT_MIN) made the first item's own size underflow the
		 * int and land the whole line at +2^31: at a narrow width
		 * discord.com's hero is a `column-reverse` and its headline,
		 * copy, buttons and artwork all vanished off the page. The
		 * line is exactly as long as the content, which is what the
		 * container's main size is about to become. */
		if (main_size == AUTO || main_size == UNKNOWN_WIDTH) {
			main_size = line->used_main_size + total_gap;
		}

		main_pos = ctx->flex->padding[ctx->horizontal ? LEFT : TOP] +
				main_size;
	}

	/* justify-content: distribute leftover main-axis free space. Auto
	 * margins take precedence (CSS 9.5), so only apply when there are none.
	 * justify_lead is inserted before the first item; justify_gap is
	 * inserted between adjacent items. Both are measured along the flow of
	 * the main axis, so a reversed direction subtracts them from the cursor
	 * instead of adding: the placement loop below already advances that way
	 * for the gap, and the lead has to follow the same sign.
	 *
	 * Free space may be NEGATIVE -- an overflowing line -- and the sign
	 * decides which edge the overflow escapes from. Per css-align the
	 * fallback alignment for an overflowing line is flex-start for
	 * space-between and centre for space-around/space-evenly, while
	 * flex-end and centre keep applying: an over-long `justify-content:
	 * flex-end` item hangs off the START of the container, which is not
	 * scrollable, so it never raises a scrollbar. Skipping the whole block
	 * when free < 0 (as this used to) made every such item hang off the END
	 * instead, and that overflow *is* scrollable. board.kolibrios.org's
	 * header is the case in point: `.col-...justify-content-end` is a hard
	 * 150px wide, the nav inside it has a 171px min-content width and
	 * `flex-nowrap`, so the line overflows by 21px; placed from the start
	 * the nav reached x=1006 in a 997px viewport and the page grew a
	 * horizontal scrollbar for 9px it should never have had. */
	int justify_lead = 0;
	int justify_gap = 0;
	size_t justify_placed = 0;

	if (ctx->available_main != AUTO &&
	    ctx->available_main != UNKNOWN_WIDTH) {
		int free = ctx->available_main - total_gap -
				line->used_main_size;

		if (line->main_auto_margin_count > 0 && free > 0) {
			/* Auto margins only ever absorb POSITIVE free space;
			 * with none to absorb they resolve to zero and
			 * justify-content takes over below. */
			extra = free;

			extra_remainder = extra % line->main_auto_margin_count;
			extra /= line->main_auto_margin_count;
		} else if (line->main_auto_margin_count == 0) {
			size_t n = 0;
			for (size_t i = line->first; i < item_count; i++) {
				if (!lh__box_is_absolute(ctx->item.data[i].box))
					n++;
			}
			switch (lh__justify_content_main(
				css_computed_justify_content(
						ctx->flex->style),
				ctx->main_reversed)) {
			case CSS_JUSTIFY_CONTENT_FLEX_END:
				justify_lead = free;
				break;
			case CSS_JUSTIFY_CONTENT_CENTER:
				justify_lead = free / 2;
				break;
			case CSS_JUSTIFY_CONTENT_SPACE_BETWEEN:
				/* Fallback alignment when overflowing:
				 * flex-start, i.e. no lead and no extra gap. */
				if (n > 1 && free > 0)
					justify_gap = free / (int)(n - 1);
				break;
			case CSS_JUSTIFY_CONTENT_SPACE_AROUND:
				/* Fallback alignment when overflowing: centre,
				 * so the excess splits between both edges and
				 * only half of it lands on the scrollable one. */
				if (free <= 0) {
					justify_lead = free / 2;
				} else if (n > 0) {
					justify_gap = free / (int)n;
					justify_lead = justify_gap / 2;
				}
				break;
			case CSS_JUSTIFY_CONTENT_SPACE_EVENLY:
				if (free <= 0) {
					justify_lead = free / 2;
				} else if (n > 0) {
					justify_gap = free / (int)(n + 1);
					justify_lead = justify_gap;
				}
				break;
			default: /* flex-start / normal */
				break;
			}
			main_pos += ctx->main_reversed ?
					-justify_lead : justify_lead;
		}
	}

	for (size_t i = line->first; i < item_count; i++) {
		enum box_side main_end = ctx->horizontal ? RIGHT : BOTTOM;
		enum box_side main_start = ctx->horizontal ? LEFT : TOP;
		struct flex_item_data *item = &ctx->item.data[i];
		struct box *b = item->box;
		int extra_total = 0;
		int extra_post = 0;
		int extra_pre = 0;
		int box_size_main;
		int *box_pos_main;

		if (ctx->horizontal) {
			b->width = item->target_main_size -
					lh__delta_outer_width(b);

			/* In a ROW container the cross size is the HEIGHT, and
			 * it is clamped by the item's own min/max (CSS Flexbox
			 * 9.4). That clamped height is what a `height: <pct>`
			 * descendant resolves against (CSS 2.1 10.5), so it has
			 * to bite BEFORE the item's subtree is laid out --
			 * layout_apply_minmax_height() only trims the box once
			 * its children are already placed, and
			 * layout_block_find_dimensions() (which does clamp
			 * early, for exactly this reason) is not on the path a
			 * flex item takes.
			 *
			 * bing.com's search box is the case in point: the
			 * magnifier is a `height:100%; max-height:23px` <label>
			 * item of a 52px-tall row, holding an <svg> at
			 * `height:100%`. The label ended up correct at 23px but
			 * the icon inside it resolved its percentage against
			 * the unclamped 52, so the glyph was drawn more than
			 * twice its size and its handle hung out of the bottom
			 * of the white search field. */

			/* A declared `aspect-ratio` supplies the cross size
			 * the box would otherwise take from its content
			 * (css-sizing-4 4.1). The main size is definite by
			 * now, so the ratio makes the cross size definite
			 * too, and it has to be in place before the subtree
			 * is laid out -- everything inside that resolves a
			 * percentage against the item, and every absolutely
			 * positioned child, reads this height.
			 *
			 * The base-size pass above has the mirror of this for
			 * a column container; a row item had nothing at all,
			 * because a block box picks its ratio up in
			 * layout_block_find_dimensions(), which is not on the
			 * path a flex item takes.
			 *
			 * youtube's search results are the case in point:
			 * each row is a flex whose `<ytd-thumbnail>` is
			 * `flex: 1 1 0` with the 16:9 ratio and holds nothing
			 * but an `position:absolute; height:100%;
			 * overflow:hidden` <a>. With no ratio height the
			 * thumbnail box measured 0 tall, so the <a> was 0
			 * tall as well and clipped the video image away
			 * entirely -- twenty results with no pictures. */
			if (b->height == AUTO && b->width > 0 &&
					lh__box_is_object(b) == false) {
				int ar_num = 0, ar_den = 0;

				if (lh__box_declared_ratio(b, &ar_num,
						&ar_den)) {
					b->height = (int) (((int64_t)
							b->width * ar_den) /
							ar_num);
				}
			}

			layout_flex__clamp_cross(item, &b->height);

			nsk_prof_count(NSK_PROF_FLEX_L_MAIN);
			if (!layout_flex_item(ctx, item, b->width)) {
				return false;
			}
		} else if (ctx->available_main != AUTO &&
			   ctx->available_main != UNKNOWN_WIDTH &&
			   !lh__box_is_absolute(b)) {
			/* Column container: the resolved main size is the
			 * item's HEIGHT, and nothing else wrote it back, so
			 * `flex-grow`/`flex-shrink` had no effect at all along
			 * the main axis -- every item just kept its content
			 * height. pcworld.com's hero is the case in point: a
			 * 560px-tall grid whose secondary column holds two
			 * `flex: 1 1 0` cards, which stayed at the height of
			 * their own headline instead of taking half the
			 * column each.
			 *
			 * Only against a DEFINITE container main size: with an
			 * auto height layout_flex__resolve_line() stands in
			 * INT_MAX for the available space, and the growth that
			 * falls out of that is not a real size.
			 *
			 * The height is definite once resolved (CSS Flexbox
			 * 9.8), so lay the item out again to let `height:100%`
			 * descendants see it -- and restore it afterwards,
			 * since block layout recomputes an AUTO height from
			 * the content it just placed. */
			int main_h = item->target_main_size -
					lh__delta_outer_main(ctx->flex, b);

			if (main_h < 0) {
				main_h = 0;
			}

			if (main_h != b->height) {
				b->height = main_h;

				/* The resolved main size is definite, so an
				 * item that is itself a flex container must
				 * lay its own line out against THIS height and
				 * not re-derive it from CSS -- which for a
				 * `height: 100%` item hands back the whole
				 * container again, i.e. the size before the
				 * shrink that just happened.
				 *
				 * hotline.ua's category links are the case: a
				 * column link 87 tall holding a 50px icon and
				 * a `height: 100%` label row. The label
				 * shrinks to 32, but its own layout ran at 87,
				 * so `align-items: center` centred the one-line
				 * labels against 87 and dropped them 35px --
				 * below their own box, and out of line with
				 * the two-line ones beside them. */
				b->flags |= FLEX_MAINSET;

				nsk_prof_count(NSK_PROF_FLEX_L_MAIN);
				if (!layout_flex_item(ctx, item, b->width)) {
					b->flags &= ~FLEX_MAINSET;
					return false;
				}
				b->flags &= ~FLEX_MAINSET;

				b->height = main_h;
			}
		}

		box_size_main = lh__box_size_main(ctx->horizontal, b);
		box_pos_main = ctx->horizontal ? &b->x : &b->y;

		if (!lh__box_is_absolute(b)) {
			/* gap and justify-content spacing between adjacent items;
			 * for reversed main axis the cursor advances backwards. */
			if (justify_placed > 0) {
				int between = justify_gap + ctx->main_gap;
				main_pos += ctx->main_reversed ?
						-between : between;
			}
			justify_placed++;

			if (b->margin[main_start] == AUTO) {
				extra_pre = extra + extra_remainder;
			}
			if (b->margin[main_end] == AUTO) {
				extra_post = extra + extra_remainder;
			}
			extra_total = extra_pre + extra_post;

			main_pos += pre_multiplier *
					(extra_total + box_size_main +
					 lh__delta_outer_main(ctx->flex, b));
		}

		*box_pos_main = main_pos + lh__non_auto_margin(b, main_start) +
				extra_pre + b->border[main_start].width;

		if (!lh__box_is_absolute(b)) {
			int cross_size;
			int box_size_cross = lh__box_size_cross(
					ctx->horizontal, b);

			main_pos += post_multiplier *
					(extra_total + box_size_main +
					 lh__delta_outer_main(ctx->flex, b));

			cross_size = box_size_cross + lh__delta_outer_cross(
					ctx->flex, b);
			if (line->cross_size < cross_size) {
				line->cross_size = cross_size;
			}
		}
	}

	return true;
}

/**
 * Collect items onto lines and place items along the lines
 *
 * \param[in] ctx   Flex layout context
 * \return true on success, false on failure.
 */
static bool layout_flex__collect_items_into_lines(
		struct flex_ctx *ctx)
{
	size_t pos = 0;

	while (pos < ctx->item.count) {
		struct flex_line_data *line;

		line = layout_flex__build_line(ctx, pos);
		if (line == NULL) {
			return false;
		}

		pos += line->count;

		NSLOG(flex, DEEPDEBUG, "flex-container: %p: "
				"fitted: %zu (total: %zu/%zu)",
				ctx->flex, line->count,
				pos, ctx->item.count);

		if (!layout_flex__resolve_line(ctx, line)) {
			return false;
		}

		if (!layout_flex__place_line_items_main(ctx, line)) {
			return false;
		}

		/* Add the cross-axis gap that precedes every line but the first
		 * so the container's cross size accounts for inter-line gaps. */
		if (ctx->line.count > 1) {
			ctx->cross_size += ctx->cross_gap;
		}
		ctx->cross_size += line->cross_size;

		int line_main = line->main_size + ctx->main_gap *
				(int)layout_flex__line_gap_count(ctx, line);
		if (ctx->main_size < line_main) {
			ctx->main_size = line_main;
		}
	}

	return true;
}

/**
 * Align items on a line.
 *
 * \param[in] ctx    Flex layout context
 * \param[in] line   Line to align items on
 * \param[in] extra  Extra line width in pixels
 */
/**
 * Distance from a flex item's outer (margin box) cross-start edge down to the
 * first baseline it aligns on.
 *
 * Only meaningful in a row container, where the cross axis is the block one.
 * An item with no line box of its own has no baseline: CSS Flexbox 8.5 then
 * uses its cross-end margin edge, which is what the `false` return asks the
 * caller to fall back to.
 */
static bool layout_flex__item_ascent(const struct flex_ctx *ctx,
		const struct box *b, int *ascent, bool *synthesised)
{
	int baseline;

	if (synthesised != NULL) {
		*synthesised = false;
	}

	if (!ctx->horizontal || b->style == NULL) {
		return false;
	}

	if (!layout_first_line_baseline(ctx->unit_len_ctx, b, &baseline)) {
		/* CSS Flexbox 8.5: an item with no baseline of its own
		 * synthesises one from its cross-end margin edge, so it hangs
		 * BELOW the line's baseline rather than sitting at the top of
		 * the line. Discourse draws a category bullet as an empty
		 * ::before square in a `display:flex; align-items:baseline`
		 * badge: with no baseline at all it was pinned to the top and
		 * floated above the "v6" label instead of resting on it. */
		if (synthesised == NULL) {
			return false;
		}

		*ascent = lh__box_size_cross(ctx->horizontal, b) +
				lh__delta_outer_cross(ctx->flex, b);
		*synthesised = true;
		return true;
	}

	/* The baseline comes back measured from b's own PADDING edge -- a
	 * child's `y` is relative to its parent's padding edge and inline
	 * layout starts it at padding[TOP] (see layout_block_context()), so the
	 * padding is already inside it. Adding it again put the taller item's
	 * ascent 10px too low and pushed its neighbour down by that much. */
	*ascent = lh__non_auto_margin(b, TOP) + b->border[TOP].width +
			baseline;

	return true;
}


static void layout_flex__place_line_items_cross(struct flex_ctx *ctx,
		struct flex_line_data *line, int extra)
{
	enum box_side cross_start = ctx->horizontal ? TOP : LEFT;
	size_t item_count = line->first + line->count;
	int max_ascent = 0;
	bool have_baseline = false;
	bool seen_item = false;
	bool synth;

	/* Baseline alignment is a property of the LINE, not of one item: every
	 * baseline-aligned item on it shifts down by the difference between
	 * its own ascent and the tallest one. That needs a pass before any
	 * position is written, which is why it is here and not in the switch
	 * below -- where `baseline` used to just fall through to `center`. */
	for (size_t i = line->first; i < item_count; i++) {
		const struct box *b = ctx->item.data[i].box;
		int ascent;

		if (lh__box_align_self(ctx->flex, b) !=
				CSS_ALIGN_SELF_BASELINE) {
			continue;
		}
		if (layout_flex__item_ascent(ctx, b, &ascent, &synth)) {
			if (!seen_item || ascent > max_ascent) {
				max_ascent = ascent;
			}
			seen_item = true;
			/* Only a REAL baseline makes the line a baseline
			 * line: a run of items that all lack one keeps the
			 * old centring fallback rather than all hanging from
			 * the tallest one's bottom edge. */
			if (!synth) {
				have_baseline = true;
			}
		}
	}

	/* A single flex line in a container with a definite cross size fills
	 * that cross size (CSS Flexbox 9.4). NetSurf otherwise sizes the line
	 * to the widest child's max-content, so a fixed-width column-flex card
	 * (e.g. a BBC audio-carousel card: width 180, but a long title measures
	 * ~480 at max-content) never constrains its stretch children, and the
	 * title overflows the card instead of wrapping. Clamp the line to the
	 * container's cross size so stretch relayouts the child at that width.
	 *
	 * "Single-line" is `flex-wrap: nowrap`, not "one line happened": a
	 * wrapping container keeps its lines at content size however many it
	 * ends up with (9.4 step 8 is explicit about it). Clamping a wrap
	 * container's lone line too meant a 48px-tall <li> in a 32px-high
	 * `height:48px; padding:8px 0; flex-wrap:wrap` <ul> was centred in a
	 * 32px line and hung 8px above the one in its three-line twin --
	 * washingtonpost.com's top nav, where "WP Intelligence / Ripple /
	 * Games" sat a line-height above "Politics / Opinions". */
	if (ctx->wrap == CSS_FLEX_WRAP_NOWRAP && ctx->line.count == 1 &&
			ctx->available_cross != AUTO &&
			line->cross_size > ctx->available_cross) {
		line->cross_size = ctx->available_cross;
	}

	for (size_t i = line->first; i < item_count; i++) {
		struct flex_item_data *item = &ctx->item.data[i];
		struct box *b = item->box;
		int cross_free_space;
		int *box_size_cross;
		int *box_pos_cross;

		box_pos_cross = ctx->horizontal ? &b->y : &b->x;
		box_size_cross = lh__box_size_cross_ptr(ctx->horizontal, b);

		cross_free_space = line->cross_size + extra - *box_size_cross -
				lh__delta_outer_cross(ctx->flex, b);


		/* Cross-axis auto margins absorb the free space BEFORE
		 * align-self is considered (CSS Flexbox 9.5), and an item
		 * with an auto cross margin is not stretched. `margin:0 auto`
		 * on a column-flex child is the standard way to centre a
		 * card's content column (apple.com's no-js feature cards);
		 * without this the item was stretched/left at cross-start. */
		{
			enum box_side cross_end = ctx->horizontal ? BOTTOM :
					RIGHT;
			bool start_auto = b->margin[cross_start] == AUTO;
			bool end_auto = b->margin[cross_end] == AUTO;

			if ((start_auto || end_auto) && cross_free_space > 0) {
				int lead = 0;

				if (start_auto && end_auto)
					lead = cross_free_space / 2;
				else if (start_auto)
					lead = cross_free_space;

				*box_pos_cross = ctx->flex->padding[cross_start] +
						line->pos + lead +
						b->border[cross_start].width;
				continue;
			}
			if (start_auto || end_auto) {
				/* No free space: behave as flex-start. */
				*box_pos_cross = ctx->flex->padding[cross_start] +
						line->pos +
						b->border[cross_start].width;
				continue;
			}
		}

		{
		enum css_align_self_e align;

		/* `safe <position>` asks for the item to be aligned to the
		 * start edge instead whenever honouring the position would
		 * push it out of the line -- the author choosing a clipped
		 * top over a clipped bottom. The free space is the test, and
		 * this is the first point that knows it. */
		align = lh__box_align_self(ctx->flex, b);
		if (cross_free_space < 0 &&
				lh__align_is_safe(lh__box_align_self_raw(
						ctx->flex, b)))
			align = CSS_ALIGN_SELF_FLEX_START;

		switch (align) {
		default:
			/* Fall through. */
		case CSS_ALIGN_SELF_STRETCH:
			if (lh__box_size_cross_is_auto(ctx->horizontal, b)) {
				int cross_before = *box_size_cross;
				int main_restore = AUTO;

				*box_size_cross += cross_free_space;
				layout_flex__clamp_cross(item, box_size_cross);

				/* Stretch that changed nothing -- the item
				 * already fills the line, or the clamp took
				 * the growth straight back off -- still ran a
				 * full relayout of the item's subtree, and
				 * layout is deterministic on its inputs, so
				 * that relayout could only reproduce the
				 * geometry already there.
				 *
				 * It is not a rare case and it is not cheap.
				 * Every level of nested flex multiplies the
				 * levels below it: on redhat.com/en
				 * layout_flex_item() ran 56274 times for 2142
				 * elements, about 26 layouts per box. The
				 * tallest item on each line has zero free
				 * space by definition, so at minimum one item
				 * per line was being laid out twice for
				 * nothing.
				 *
				 * Skipping also skips FLEX_HSTRETCH, which is
				 * right: it exists to survive the relayout
				 * that is no longer happening.
				 *
				 * ROW CONTAINERS ONLY. In a column container
				 * the cross axis is the WIDTH, and the
				 * relayout below is not a no-op even when the
				 * width is unchanged -- which it usually is,
				 * since the item already fills the container.
				 * It also resets the height to AUTO so the
				 * MAIN axis is re-derived from content that
				 * main-axis distribution may have moved.
				 * Skipping it put git.kolibrios.org's
				 * `.full.height` back at 556px over content
				 * reaching 1748, so the footer after it was
				 * drawn across the middle of the page. */
				if (ctx->horizontal == false ||
						*box_size_cross != cross_before) {

					/* A stretched item that is itself a flex
					 * container must keep the stretched height
					 * through its relayout: layout_flex() rederives
					 * the height from CSS (auto) and would collapse
					 * back to content height (phpbb bootstrap
					 * theme: the white post body column stayed
					 * short of the post row, showing the row
					 * background below). Blocks already keep a
					 * preassigned height in layout_block_context.
					 */
					if (ctx->horizontal) {
						b->flags |= FLEX_HSTRETCH;
					} else {
						/* Here the cross axis is the WIDTH, so
						 * the relayout below re-flows the item
						 * at a new width and its HEIGHT -- the
						 * MAIN axis -- must be re-derived from
						 * the content. It would not be:
						 * layout_block_context() only computes
						 * a height when the box still holds
						 * AUTO, so the item kept the height it
						 * got from the pre-stretch pass while
						 * its children moved to their final,
						 * taller positions. On git.kolibrios.org
						 * the body is a column flex and its
						 * `.full.height` item stayed 1691 tall
						 * over content reaching 1854, so the
						 * footer placed after it was drawn
						 * across the end of the page. Only when
						 * the CSS height is auto -- an explicit
						 * height must survive.
						 *
						 * Not when the container's main
						 * size is DEFINITE. There the
						 * item's height is the resolved
						 * target_main_size that
						 * layout_flex__place_line_items_main()
						 * just wrote back, and the
						 * positions on the line were
						 * measured from it; re-deriving
						 * it from content throws the
						 * resolved size away and leaves
						 * every item taller than the slot
						 * it was placed in. vimeo.com's
						 * feature accordion is the case:
						 * `--container-height:0px` (JS
						 * raises it) around four
						 * `overflow:hidden` items, so
						 * shrunk-to-zero items should
						 * clip to nothing. Restored to
						 * 228/164px each they stacked at
						 * 20px apart, painting four
						 * headlines through one another
						 * and over the section below. */
						css_fixed len;
						css_unit unit;

						if (ctx->available_main != AUTO &&
								ctx->available_main !=
								UNKNOWN_WIDTH &&
								!lh__box_is_absolute(b)) {
							main_restore =
								item->target_main_size -
								lh__delta_outer_main(
									ctx->flex, b);
							if (main_restore < 0) {
								main_restore = 0;
							}
						} else if (css_computed_height(b->style,
								&len, &unit) ==
								CSS_HEIGHT_AUTO) {
							b->height = AUTO;
						}
					}

					/* Relayout children for stretch. */
					if (!layout_flex_item(ctx, item, b->width)) {
						b->flags &= ~FLEX_HSTRETCH;
						return;
					}
					b->flags &= ~FLEX_HSTRETCH;
					if (main_restore != AUTO) {
						b->height = main_restore;
					}
					nsk_prof_count(NSK_PROF_FLEX_STRETCH);
				} else {
					nsk_prof_count(
						NSK_PROF_FLEX_STRETCH_SKIP);
				}
			}
			/* Fall through. */
		case CSS_ALIGN_SELF_FLEX_START:
			*box_pos_cross = ctx->flex->padding[cross_start] +
					line->pos +
					lh__non_auto_margin(b, cross_start) +
					b->border[cross_start].width;
			break;

		case CSS_ALIGN_SELF_FLEX_END:
			*box_pos_cross = ctx->flex->padding[cross_start] +
					line->pos + cross_free_space +
					lh__non_auto_margin(b, cross_start) +
					b->border[cross_start].width;
			break;

		case CSS_ALIGN_SELF_BASELINE:
			if (have_baseline) {
				int ascent;
				int lead = 0;

				if (layout_flex__item_ascent(ctx, b, &ascent,
						&synth)) {
					lead = max_ascent - ascent;
				}

				/* The line was sized before the baselines were
				 * known, so a shift big enough to hang the item
				 * out of the bottom of its own line is clamped
				 * back: better a baseline that misses by a
				 * pixel than an item drawn outside the row it
				 * belongs to. */
				if (lead > cross_free_space) {
					lead = cross_free_space;
				}
				if (lead < 0) {
					lead = 0;
				}

				*box_pos_cross =
					ctx->flex->padding[cross_start] +
					line->pos + lead +
					lh__non_auto_margin(b, cross_start) +
					b->border[cross_start].width;
				break;
			}
			/* No baseline anywhere on the line: fall through and
			 * centre, which is what this did for every item
			 * before. */
			/* Fall through. */
		case CSS_ALIGN_SELF_CENTER:
			*box_pos_cross = ctx->flex->padding[cross_start] +
					line->pos + cross_free_space / 2 +
					lh__non_auto_margin(b, cross_start) +
					b->border[cross_start].width;
			break;
		}
		}

		/* A <select>'s label sits in the middle of the control at any
		 * height, and this is the point where a flex item's height is
		 * finally known: the stretch above is what gives it one. The
		 * block-flow call sites in layout.c never see a flex item, so
		 * ebay.com's "All Categories" -- a 15px line in a control
		 * stretched to 37px by its search-bar row -- was left against
		 * the top edge with 22px of blank below it. */
		if (ctx->horizontal) {
			layout_select_centre_content(b);
		}
	}
}

/**
 * Place the lines and align the items on the line.
 *
 * \param[in] ctx  Flex layout context
 */
static void layout_flex__place_lines(struct flex_ctx *ctx)
{
	bool reversed = ctx->wrap == CSS_FLEX_WRAP_WRAP_REVERSE;
	size_t n = ctx->line.count;
	int free_space = 0;
	int extra_remainder = 0;
	int extra = 0;
	int line_pos = 0;
	enum css_align_content_e align;

	/* align-content does nothing to a single-line container (CSS Flexbox
	 * 8.4): `nowrap` keeps the one line filling the cross size however the
	 * property is set. Only a multi-line container has lines to pack. */
	align = (ctx->wrap == CSS_FLEX_WRAP_NOWRAP) ?
			CSS_ALIGN_CONTENT_STRETCH :
			lh__align_content_position(
				css_computed_align_content(ctx->flex->style));

	if (ctx->available_cross != AUTO &&
	    ctx->available_cross > ctx->cross_size && n > 0) {
		free_space = ctx->available_cross - ctx->cross_size;
	}

	/* Only `stretch` grows the lines themselves; every other value leaves
	 * them at their content size and distributes the free space as
	 * spacing. This whole distribution used to be missing: the free space
	 * was always handed to the lines, so a container was permanently
	 * `align-content: stretch` and flex-start/end/center/space-* did
	 * nothing at all. */
	if (align == CSS_ALIGN_CONTENT_STRETCH && free_space > 0) {
		extra = free_space / (int)n;
		extra_remainder = free_space % (int)n;
		free_space = 0;
	}

	for (size_t i = 0; i < n; i++) {
		struct flex_line_data *line = &ctx->line.data[i];
		int line_extra = extra + (extra_remainder > 0 ? 1 : 0);
		int lead = 0;

		/* Cross-axis gap sits between adjacent flex lines. */
		if (i > 0) {
			line_pos += ctx->cross_gap;
		}

		switch (align) {
		case CSS_ALIGN_CONTENT_FLEX_END:
			lead = free_space;
			break;
		case CSS_ALIGN_CONTENT_CENTER:
			lead = free_space / 2;
			break;
		case CSS_ALIGN_CONTENT_SPACE_BETWEEN:
			if (n > 1) {
				lead = (int)((int64_t)free_space * (int64_t)i /
						(int64_t)(n - 1));
			}
			break;
		case CSS_ALIGN_CONTENT_SPACE_AROUND:
			lead = (int)((int64_t)free_space *
					(int64_t)(2 * i + 1) /
					(int64_t)(2 * n));
			break;
		case CSS_ALIGN_CONTENT_SPACE_EVENLY:
			lead = (int)((int64_t)free_space * (int64_t)(i + 1) /
					(int64_t)(n + 1));
			break;
		default:
			break;
		}

		/* `wrap-reverse` flips the cross axis: line 1 sits at the far
		 * edge and the stack grows back towards the near one. The
		 * packing above is done in logical order and mirrored here, so
		 * every value of align-content gets the flip for free. */
		if (reversed) {
			int container = (ctx->available_cross != AUTO &&
					ctx->available_cross > ctx->cross_size) ?
					ctx->available_cross : ctx->cross_size;

			line->pos = container - (line_pos + lead) -
					(line->cross_size + line_extra);
		} else {
			line->pos = line_pos + lead;
		}

		line_pos += line->cross_size + line_extra;

		layout_flex__place_line_items_cross(ctx, line, line_extra);

		if (extra_remainder > 0) {
			extra_remainder--;
		}
	}
}

/**
 * Layout a flex container.
 *
 * \param[in] flex             table to layout
 * \param[in] available_width  width of containing block
 * \param[in] content          memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
static bool layout_flex_inner(struct box *flex, int available_width,
		html_content *content);

bool layout_flex(struct box *flex, int available_width,
		html_content *content)
{
	uint64_t nsk_t0 = nsk_prof_begin_once(NSK_PROF_LAY_FLEX);
	/* Non-zero t0 means this entry is the outermost one, which is the
	 * only thing the FLEXTOP zone is counting. */
	uint64_t nsk_top = (nsk_t0 != 0) ? nsk_t0 : 0;
	bool nsk_r = layout_flex_inner(flex, available_width, content);
	nsk_prof_end_once(NSK_PROF_LAY_FLEX, nsk_t0);
	if (nsk_top != 0) {
		nsk_prof_end(NSK_PROF_LAY_FLEXTOP, nsk_top);
	}
	return nsk_r;
}

/**
 * Put the child list back in a shape a flex item may have, if it is not.
 *
 * Every in-flow child of a flex or grid container is blockified by
 * box_construct_element(), and box_normalise_flex() wraps whatever is left
 * (a text run, an inline element) in an anonymous item. Layout can still
 * be handed a container where neither has happened: a reflow that runs
 * from inside a box conversion sees the live tree half-built, and
 * box_normalise_block() is only called when that conversion ends. The
 * gate in html_reflow_held_by_conversion() closes the window this port
 * knows about (brave.com with scripting on); this is what makes the rest
 * survivable.
 *
 * Laying such a container out anyway is not just an assert waiting to fire
 * (that is handled in layout_flex__item_stray_box()): the item has no sound
 * flex layout, so it comes out zero-sized and the text inside it -- the
 * label of a `.leoButton` -- is simply not drawn. Restoring the invariant
 * is both cheaper and more honest than laying the wreckage out.
 *
 * Runs before layout_flex_ctx__create(), which sizes its item array from
 * box_count_children(): the wrap changes that count.
 *
 * Costs nothing on a sound container: NORMALISED_FLEX is set on every
 * container box_normalise_flex() visits, so this is one flag test per
 * layout_flex() on anything the normaliser has been through. Counted as
 * NSK_PROF_FLEX_REPAIR when it does fire.
 */
void layout_flex__repair_items(struct box *flex, html_content *content)
{
	struct box *child;
	bool stray = false;

	if ((flex->flags & NORMALISED_FLEX) != 0 ||
			content == NULL || content->layout == NULL) {
		return;
	}

	for (child = flex->children; child != NULL; child = child->next) {
		switch (child->type) {
		case BOX_BLOCK:
		case BOX_TABLE:
		case BOX_FLEX:
		case BOX_GRID:
			break;
		default:
			stray = true;
			break;
		}
		if (stray) {
			break;
		}
	}

	if (stray == false) {
		return;
	}

	nsk_prof_count(NSK_PROF_FLEX_REPAIR);

	(void) box_normalise_subtree(flex, content->layout, content);
}

static bool layout_flex_inner(struct box *flex, int available_width,
		html_content *content)
{
	int max_height, min_height;
	int dbg_given_height;
	struct flex_ctx *ctx;
	bool success = false;

	layout_flex__repair_items(flex, content);

	ctx = layout_flex_ctx__create(content, flex);
	if (ctx == NULL) {
		return false;
	}

	NSLOG(flex, DEEPDEBUG, "box %p: %s, available_width %i, width: %i",
			flex, ctx->horizontal ? "horizontal" : "vertical",
			available_width, flex->width);

	{
		/* Keep a height assigned by the parent's cross-axis stretch:
		 * the CSS height is auto, so the lookup below would discard
		 * it and the container would collapse to content height. */
		int given_height = flex->height;

		dbg_given_height = given_height;

		layout_find_dimensions(
				ctx->unit_len_ctx, available_width, -1,
				flex, flex->style, NULL, &flex->height,
				NULL, NULL, &max_height, &min_height,
				flex->margin, flex->padding, flex->border);

		/* layout_find_dimensions() leaves a PERCENTAGE min-height at 0,
		 * but for an absolutely positioned box the containing block's
		 * height is always definite (CSS 2.1 10.5), and the column code
		 * below needs the value BEFORE free space is handed out. The
		 * abspos path clamps the box to it afterwards, which sizes the
		 * container and nothing inside it.
		 *
		 * ikea.com's region picker is `.holder{position:absolute;
		 * display:flex; flex-direction:column; min-height:100%}` in a
		 * 530px grid cell, around a `flex:1` picker whose `flex:1` "Go
		 * shopping" link is meant to take everything above the store
		 * toggle. The holder came out 530 tall with its items still at
		 * their 188px content height, so the link never grew and the
		 * yellow block was empty under the toggle. */
		if (min_height <= 0 && lh__box_is_absolute(flex) &&
				flex->float_container != NULL &&
				flex->float_container->height != AUTO &&
				flex->float_container->height > 0) {
			css_fixed value = 0;
			css_unit unit = CSS_UNIT_PX;

			if (ns_computed_min_height(flex->style, &value, &unit) ==
					CSS_MIN_HEIGHT_SET &&
			    nscss_len_is_relative_to_box(unit)) {
				int lim = nscss_len2px_pct(flex->style,
						ctx->unit_len_ctx, value, unit,
						flex->float_container->height);

				layout_handle_box_sizing(ctx->unit_len_ctx, flex,
						available_width, false, &lim);
				if (lim > 0)
					min_height = lim;
			}
		}

		/* A cross size handed down by the parent is definite for this
		 * container whatever route it arrived by, not just the
		 * FLEX_HSTRETCH relayout: a flex <button> stretched by the row
		 * it sits in (rozetka's "Каталог", height 38 from the header
		 * row) otherwise laid its own line out against an AUTO
		 * available_cross, sized the line to its 24px content and left
		 * both items at y=0 -- the label pinned to the top of the
		 * button with all 14 spare pixels below it. Keeping the height
		 * makes align-items/align-content see the real free space. */
		if (given_height != AUTO && flex->height == AUTO)
			flex->height = given_height;

		/* A main size the parent's flex algorithm resolved outranks
		 * whatever the CSS height re-derives, definite beating
		 * percentage (CSS Flexbox 9.8). See the FLEX_MAINSET comment
		 * in layout_flex__place_line_items_main(). */
		if ((flex->flags & FLEX_MAINSET) && given_height != AUTO)
			flex->height = given_height;

		/* Clamp a declared height here rather than leaving it to
		 * layout_apply_minmax_height(), which runs after the items
		 * have been laid out: the used height is what a `height: 100%`
		 * item resolves against (CSS 2.1 10.5). bing.com's microphone
		 * button is `height: 100%; max-height: 24px` in the 52px
		 * search form, and its `height: 100%` icon inside was sized
		 * against the unclamped 52px -- a 52px-tall glyph hanging out
		 * of the bottom of a 24px button. */
		if (flex->height != AUTO) {
			if (max_height >= 0 && flex->height > max_height)
				flex->height = max_height;
			if (min_height > 0 && flex->height < min_height)
				flex->height = min_height;
		}

		/* A declared `aspect-ratio` makes the cross size definite, so
		 * it has to be settled before the lines are placed -- and a
		 * flex container never passes through
		 * layout_block_find_dimensions(), which is where every other
		 * box picks its ratio up.
		 *
		 * ebay.com's item cards put the photo in a flex
		 * `.image-treatment` that is square by ratio and centres the
		 * image in it; without this each media box collapsed to its
		 * own photo's proportions and a row of cards had five
		 * different picture heights. */
		if (flex->height == AUTO && flex->width != AUTO) {
			int ar_num = 0, ar_den = 0;

			if (lh__box_declared_ratio(flex, &ar_num, &ar_den)) {
				flex->height = (int) (((int64_t) flex->width *
						ar_den) / ar_num);
				if (min_height > 0 && flex->height < min_height)
					flex->height = min_height;
				if (max_height >= 0 && flex->height > max_height)
					flex->height = max_height;
			}
		}
	}

	/* min-height/max-height clamp the container's used height, and CSS
	 * Flexbox 9.2 settles that BEFORE free space is handed to the items.
	 * The clamp at the end of this function is too late for a column
	 * container, where the height is the main axis: the items were already
	 * distributed against the unclamped size, so trimming the container
	 * just cuts them off.
	 *
	 * A height handed down by a parent's cross-axis stretch is what makes
	 * this reachable in practice. Gitea's file-tree panel
	 * (`height:100%; max-height:100vh`) sits in an auto-height flex row
	 * 1766px tall, so the stretch gave it 1766, its 683px of content had
	 * free space to spare and nothing shrank -- and then the 100vh clamp
	 * cut the container to 637, leaving the last 46px of the scroller (the
	 * end of the list and the bottom of its scrollbar) outside the box. */
	if (!ctx->horizontal && flex->height != AUTO) {
		if (max_height >= 0 && flex->height > max_height) {
			flex->height = max_height;
		}
		if (min_height > 0 && flex->height < min_height) {
			flex->height = min_height;
		}
	}

	/* The container's own used width IS the space its items are laid out
	 * in (CSS Flexbox 9.2: the inner main size of a row container), so it
	 * REPLACES the parent's available width rather than being clamped by
	 * it. A shrink-to-fit container inside a narrower block is wider than
	 * what its parent offers, and taking the smaller of the two laid its
	 * line out in a box that does not exist.
	 *
	 * ebay.com's masthead is where that shows: `.gh-categories` is
	 * `width: 1%` in a 217px flex row, so it resolves to 2px -- Chrome
	 * does the same -- and the `<button>` inside it shrink-to-fits to
	 * 65px, overflowing to the right as any block would. Its own flex
	 * line was then placed against 2px: 63px of negative free space that
	 * `justify-content: flex-end` handed to the lead, putting "Shop by
	 * category" at x=-63, straight across the eBay logo. */
	if (flex->width != AUTO && flex->width != UNKNOWN_WIDTH &&
			flex->width >= 0) {
		available_width = flex->width;
	} else {
		available_width = min(available_width, flex->width);
	}

	if (ctx->horizontal) {
		ctx->available_main = available_width;
		ctx->available_cross = ctx->flex->height;
	} else {
		ctx->available_main = ctx->flex->height;
		ctx->available_cross = available_width;
	}

	NSLOG(flex, DEEPDEBUG, "box %p: available_main: %i",
			flex, ctx->available_main);
	NSLOG(flex, DEEPDEBUG, "box %p: available_cross: %i",
			flex, ctx->available_cross);

	layout_flex_ctx__populate_item_data(ctx, flex, available_width);

	/* A column container with an auto height but a definite max-height has
	 * a definite main size as soon as its content is taller than the
	 * clamp: CSS Flexbox 9.2 sizes the container before free space is
	 * distributed, so the items must shrink into the CLAMPED height. The
	 * clamp at the end of this function only trims the container's own
	 * box, which leaves the items laid out against the unclamped size and
	 * hanging out of the bottom.
	 *
	 * That is the Gitea file-tree panel: `height:100%; max-height:100vh`
	 * around a 46px header row and a `height:100%` scroller. The scroller
	 * kept its full 637px next to the header inside a 637px panel, so its
	 * last 46px -- the end of the list and the bottom of its scrollbar --
	 * fell outside the panel and were clipped away.
	 *
	 * Only when the content really overflows, so a short container is not
	 * stretched to its max-height, and only for nowrap, where the value
	 * cannot change how items are distributed across lines. */
	if (!ctx->horizontal && ctx->available_main == AUTO &&
			max_height >= 0 &&
			ctx->wrap == CSS_FLEX_WRAP_NOWRAP) {
		int content_main = 0;
		size_t i;

		for (i = 0; i < ctx->item.count; i++) {
			struct box *b = ctx->item.data[i].box;

			if (lh__box_is_absolute(b)) {
				continue;
			}
			content_main += b->height +
					lh__delta_outer_main(ctx->flex, b);
		}

		if (content_main > max_height) {
			ctx->available_main = max_height;
		}
	}

	/* The mirror of that for min-height: a column container shorter than
	 * its min-height has a DEFINITE main size too, and the free space
	 * between the content and the clamp belongs to justify-content and to
	 * the items' auto margins (CSS Flexbox 9.2/9.5). The clamp at the end
	 * of this function stretches only the container's own box, so the
	 * items stay where an auto main size put them: hard against the
	 * start edge, with the whole difference left empty after them.
	 *
	 * hotels.com's masthead is `.global-navigation-row.primary`, a
	 * `flex-direction: column; justify-content: center` section with
	 * `min-block-size: 4.5rem` around a 45px row whose container is
	 * `margin: auto`. Neither the centring nor the auto margins had any
	 * free space to work with, so the logo and the whole nav sat at the
	 * very top of the navy bar with 22px of empty blue underneath them.
	 *
	 * Nowrap only, as above: a definite main size would otherwise change
	 * how many lines the items collect into. */
	if (!ctx->horizontal && ctx->available_main == AUTO &&
			min_height > 0 &&
			ctx->wrap == CSS_FLEX_WRAP_NOWRAP) {
		int content_main = 0;
		size_t i;

		for (i = 0; i < ctx->item.count; i++) {
			struct box *b = ctx->item.data[i].box;

			if (lh__box_is_absolute(b)) {
				continue;
			}
			content_main += b->height +
					lh__delta_outer_main(ctx->flex, b);
		}

		if (content_main < min_height) {
			ctx->available_main = min_height;
		}
	}

	/* Place items onto lines. */
	success = layout_flex__collect_items_into_lines(ctx);
	if (!success) {
		goto cleanup;
	}

	/* min-height/max-height make the cross size definite, so they must be
	 * resolved before the lines are placed: the clamp below runs after
	 * placement and only stretches the container's box, leaving the items
	 * where an auto cross size put them. Rozetka's "Каталог" button is a
	 * flex row with min-height:38px around 24px of content -- its label was
	 * placed against a 24px line and the 14px the clamp added all landed
	 * underneath, pinning the text to the top of the button. */
	if (ctx->horizontal && ctx->available_cross == AUTO) {
		int cross = ctx->cross_size;

		if (max_height >= 0 && cross > max_height) {
			cross = max_height;
		}
		if (min_height > 0 && cross < min_height) {
			cross = min_height;
		}
		if (cross != ctx->cross_size) {
			ctx->available_cross = cross;
		}
	}

	layout_flex__place_lines(ctx);

	/* CSS Flexbox 9.5/9.6 order the algorithm so that main-axis positions
	 * are assigned before cross-axis alignment. For a ROW container that
	 * holds: the stretch relayout in layout_flex__place_line_items_cross()
	 * only changes item HEIGHTS, which is the cross axis there. For a
	 * COLUMN container the cross axis is the WIDTH, so relaying an item
	 * out at its stretched width changes its HEIGHT -- the MAIN axis --
	 * after the positions were already fixed. Every item below it then
	 * keeps the old geometry: on git.kolibrios.org the body is a column
	 * flex, and its footer stayed at y=1756 over a `.full.height` sibling
	 * whose content had grown to 1854, so the footer was drawn across the
	 * tail of the page. Re-measure each line from the items' actual main
	 * sizes and place it again if anything moved.
	 *
	 * Only where the container's main size is INDEFINITE, which is what
	 * that case is: an item's grown height is then never written back, so
	 * the box really does carry the size to measure. Against a definite
	 * main size the placement loop restores every item to its resolved
	 * target_main_size, so re-measuring the boxes counts the growth twice
	 * over -- once as a shorter line, and then again when the item is
	 * restored -- and the difference surfaces as free space for
	 * justify-content. theguardian.com's lead cards are the case: a
	 * `justify-content: space-between` column holds a `flex-grow: 1`
	 * block (218px of content grown to 340) and a 156px sublinks block in
	 * 496px. Re-measured at 218+156 the placement found 122px of phantom
	 * free space, so the sublinks landed at y=462 in a 496px card and
	 * were drawn over the card below. */
	if (!ctx->horizontal &&
	    (ctx->available_main == AUTO ||
	     ctx->available_main == UNKNOWN_WIDTH)) {
		bool moved = false;
		size_t i;

		for (i = 0; i < ctx->line.count; i++) {
			struct flex_line_data *line = &ctx->line.data[i];
			size_t item_count = line->first + line->count;
			size_t j;
			int used = 0;

			for (j = line->first; j < item_count; j++) {
				struct box *b = ctx->item.data[j].box;

				if (lh__box_is_absolute(b)) {
					continue;
				}
				used += lh__box_size_main(ctx->horizontal, b) +
					lh__delta_outer_main(ctx->flex, b);
			}

			if (used == line->used_main_size) {
				continue;
			}

			line->used_main_size = used;
			line->main_size = used;
			moved = true;

			if (!layout_flex__place_line_items_main(ctx, line)) {
				success = false;
				goto cleanup;
			}
		}

		if (moved) {
			ctx->main_size = 0;
			for (i = 0; i < ctx->line.count; i++) {
				struct flex_line_data *line =
						&ctx->line.data[i];
				int line_main = line->main_size + ctx->main_gap *
					(int) layout_flex__line_gap_count(
							ctx, line);

				if (ctx->main_size < line_main) {
					ctx->main_size = line_main;
				}
			}
		}
	}

	if (flex->height == AUTO) {
		flex->height = ctx->horizontal ?
				ctx->cross_size :
				ctx->main_size;
	}

	if (flex->height != AUTO) {
		if (max_height >= 0 && flex->height > max_height) {
			flex->height = max_height;
		}
		if (min_height >  0 && flex->height < min_height) {
			flex->height = min_height;
		}
	}

	success = true;

cleanup:
	layout_flex_ctx__destroy(ctx);

	NSLOG(flex, DEEPDEBUG, "box %p: %s: w: %i, h: %i", flex,
			success ? "success" : "failure",
			flex->width, flex->height);
	return success;
}
