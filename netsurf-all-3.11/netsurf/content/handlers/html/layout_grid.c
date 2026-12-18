/*
 * Copyright 2026 KolibriOS port contributors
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
 * HTML layout implementation: display: grid.
 *
 * A real CSS Grid engine (CSS Grid Layout Module Level 1), sized down to
 * what the rest of this layout engine can express:
 *
 *  + track lists come from libcss as css_computed_grid_track arrays
 *    (each track already in its minmax() normal form);
 *  + placement implements the 8.5 auto-placement algorithm (sparse and
 *    dense) over explicit lines, spans and negative line numbers;
 *  + column sizing implements a practical subset of 11: fixed and
 *    percentage tracks resolve directly, intrinsic tracks (auto,
 *    min-content, max-content, and the minmax combinations) size from the
 *    items' min/max content widths, fr tracks share out the leftover, and
 *    `repeat(auto-fill|auto-fit, ...)` derives the repetition count from
 *    the available width;
 *  + rows size from the laid-out item heights (fixed rows resolve
 *    directly; against an indefinite grid height an fr row takes the
 *    content-derived flex fraction of 11.7.1 rather than a share of a
 *    free space that does not exist);
 *  + gaps come from column-gap/row-gap, distribution from
 *    justify-content/align-content, item alignment from
 *    align-items/align-self on the row axis and justify-items (also
 *    written as the second half of `place-items`) on the column axis;
 *    justify-SELF is not in libcss, so a single item cannot opt out of
 *    its container's justify-items.
 *
 * grid-template-areas is handled: an item whose grid-area/grid-row/
 * grid-column names an area is placed over that area's cells. Named lines
 * declared in a track list ([foo] 1fr) and subgrid are not represented in
 * libcss and therefore not handled here.
 */

#include <limits.h>
#include <string.h>

#include "utils/log.h"
#include "utils/utils.h"

#include "html/box.h"
#include "html/html.h"
#include "html/private.h"
#include "html/box_inspect.h"
#include "css/utils.h"
#include "html/layout_internal.h"
#include "kolibrios/kolibri_prof.h"

/** An unbounded track growth limit. */
#define GRID_INF INT_MAX

/** Cap on total tracks in either axis, mirroring the parser's own cap. */
#define GRID_MAX_TRACKS 512

/** Cap on implicit rows. Masonry layouts set `grid-auto-rows: 1px` and give
 * each item `grid-row-end: span <its height>`: theporndude.com's 156 category
 * blocks need ~18000 rows, and at 512 placement failed, the grid was never
 * laid out and its unsized children made the page two million pixels wide.
 * The board is n_rows x n_cols bytes, so this costs little. */
#define GRID_MAX_ROWS 32768

/** One sizing function breadth, resolved as far as statically possible. */
struct grid_breadth {
	uint8_t type;		/**< css_grid_track_type_e */
	int px;			/**< resolved length for LENGTH type */
	css_fixed fr;		/**< fraction for FR type */
};

/** One track (column or row) being sized. */
struct grid_track {
	struct grid_breadth min;
	struct grid_breadth max;

	int base;		/**< base size (px) */
	int limit;		/**< growth limit (px, GRID_INF if none) */
	int pos;		/**< running position (px), set late */
	int content;		/**< max item contribution (px), rows only */

	bool collapsed;		/**< auto-fit track with no items */
	bool inflexible;	/**< scratch for grid_expand_flexible() */
};

/** A grid item with its resolved placement. */
struct grid_item {
	struct box *box;

	/* 0-based track indices and spans, after placement */
	int col;
	int col_span;
	int row;
	int row_span;

	/* pre-placement request: 1-based line or 0 for auto (per axis) */
	int want_col;
	int want_col_span;
	int want_row;
	int want_row_span;

	int min_width;		/**< outer minimum contribution (min-width
				     capped, css-sizing-3 s5.2) */
	int fr_min_width;	/**< the same when the item crosses a FLEXIBLE
				     track, where its automatic minimum is
				     zero (css-grid-1 s6.6): only a declared
				     min-width or width is left */
	int mc_width;		/**< outer min-content contribution, uncapped
				     -- what a `min-content` track takes */
	int max_width;		/**< outer max content width */

	/* The item's own min-width/max-width, resolved against the grid's
	 * content width. -1 in lim_max means none; 0 in lim_min means none,
	 * matching layout_find_dimensions(). */
	int lim_min_width;
	int lim_max_width;

	/* A width whose used value depends on the grid area, so it cannot be
	 * resolved until the tracks are sized.  See grid_item_width_is_pct(). */
	bool pct_width;

	/* Likewise for the height, against the row axis. */
	bool pct_height;

	/* `margin: auto` as DECLARED, per side. The used margins are forced to
	 * zero for track sizing (they cannot contribute a size), so this is
	 * the only record left of which ones absorb free space in the area
	 * (CSS Grid 1 s10.2). */
	bool auto_margin[4];
};

struct grid_ctx {
	html_content *content;
	struct box *grid;
	const css_unit_ctx *unit_len_ctx;

	int content_width;	/**< grid content box width */
	int col_gap;
	int row_gap;

	/* column tracks */
	struct grid_track *col;
	int n_cols;
	int n_explicit_cols;

	/* row tracks (grown on demand) */
	struct grid_track *row;
	int n_rows;
	int n_explicit_rows;
	int row_alloc;

	/* items */
	struct grid_item *item;
	size_t n_items;

	/* occupancy board: n_rows x n_cols, grown with rows */
	unsigned char *occ;
	int occ_rows;

	/** grid-template-areas of the container, or NULL for `none`. */
	const css_computed_grid_areas *areas;

	/** grid-auto-columns list, for implicit columns grown during
	 * `grid-auto-flow: column` placement, or NULL for `auto`. */
	const css_computed_grid_track *auto_cols;
	/** percentage base for those implicit column tracks (-1: unresolved) */
	int col_pct_base;

	enum css_grid_auto_flow_e flow;

	/** Used `min-height` of the container, or 0. See grid_used_height(). */
	int min_height;

	/** Multicol layout pass: stack the items for grid_multicol_flow()
	 * instead of spreading them over the columns. */
	bool mc_stack;
};

/**
 * The container height the row tracks are distributed in.
 *
 * A grid whose `height` is auto but whose `min-height` is definite is still
 * as tall as that minimum, and CSS distributes the rows inside the whole
 * content box -- align-content stretches an auto row into the surplus, and
 * align-items then has room to centre the items in it. layout_grid_inner()
 * applies min-height only after the rows are placed, so the surplus used to
 * be dead space hanging below the last row and every alignment inside the
 * container looked ignored.
 *
 * chatgpt.com's buttons are all `{display:grid; align-items:center;
 * min-height:44px}` around a 17px label: the label sat at the top of a 44px
 * pill, 5px above where it belongs, on the sidebar "Log in" and on every
 * navigation row.
 *
 * `total` is the rows' own extent, so a grid taller than its minimum keeps
 * the height it earned.
 */
static int grid_used_height(const struct grid_ctx *ctx, int total)
{
	if (ctx->grid->height != AUTO)
		return ctx->grid->height;
	if (ctx->min_height > 0 && ctx->min_height > total)
		return ctx->min_height;
	return AUTO;
}

/* ------------------------------------------------------------------ */
/* Track construction                                                 */
/* ------------------------------------------------------------------ */

/**
 * Resolve one computed breadth against the container's content width.
 *
 * Percentages resolve against \a percent_base; a negative base means the
 * percentage cannot be resolved and behaves as auto (CSS Grid 1 7.2.1).
 */
static void grid_resolve_breadth_acc(const struct grid_ctx *ctx,
		const css_computed_grid_track *t, bool use_max,
		int percent_base, struct grid_breadth *out, css_fixed *acc)
{
	uint8_t type = use_max ? t->max_type : t->min_type;
	css_fixed value = use_max ? t->max_value : t->min_value;
	css_unit unit = use_max ? t->max_unit : t->min_unit;

	out->type = type;
	out->px = 0;
	out->fr = 0;

	switch (type) {
	case CSS_GRID_TRACK_LENGTH:
		/* A calc() that still carries a percentage is as indefinite
		 * as a bare percentage is, and resolves the same way. */
		if (nscss_len_is_relative_to_box(unit) && percent_base < 0) {
			out->type = CSS_GRID_TRACK_AUTO;
			break;
		}
		if (acc != NULL) {
			/* Truncating each track on its own loses the
			 * fractions: daily.bandcamp.com's article is
			 * nineteen percentage columns summing to 100%, and
			 * 55.33 + 110.67 + 15.95 ... floored one by one came
			 * to 985 of 997px, so the full-bleed hero (1 / -1)
			 * stopped 12px short. Carry the exact running total
			 * and hand each track the pixels the total crossed. */
			css_fixed fx = nscss_len2fx_pct(ctx->grid->style,
					ctx->unit_len_ctx, value, unit,
					percent_base);
			css_fixed before = *acc;

			if (fx < 0)
				fx = 0;
			*acc += fx;
			/* Round, not truncate: 5.55% is 5.5498 in css_fixed,
			 * so the nineteen tracks sum to 99.993% and a
			 * truncated total is a pixel short of the box. */
			out->px = FIXTOINT(*acc + F_0_5) -
					FIXTOINT(before + F_0_5);
			break;
		}
		out->px = nscss_len2px_pct(ctx->grid->style,
				ctx->unit_len_ctx, value, unit, percent_base);
		if (out->px < 0)
			out->px = 0;
		break;
	case CSS_GRID_TRACK_FR:
		out->fr = value;
		break;
	default:
		break;
	}
}

static void grid_resolve_breadth(const struct grid_ctx *ctx,
		const css_computed_grid_track *t, bool use_max,
		int percent_base, struct grid_breadth *out)
{
	grid_resolve_breadth_acc(ctx, t, use_max, percent_base, out, NULL);
}

/**
 * Fixed outer size one instance of a track definition contributes when
 * working out an auto-repeat count. Intrinsic tracks count as zero, which
 * matches treating them as their smallest size (the spec requires definite
 * track sizes inside an auto repeat anyway).
 */
static int grid_track_fixed_size(const struct grid_ctx *ctx,
		const css_computed_grid_track *t, int percent_base)
{
	struct grid_breadth b;

	/* Prefer the max breadth: repeat(auto-fill, minmax(200px, 1fr))
	 * repeats by the 200px minimum, which lives in the MIN slot. */
	grid_resolve_breadth(ctx, t, false, percent_base, &b);
	if (b.type == CSS_GRID_TRACK_LENGTH)
		return b.px;

	grid_resolve_breadth(ctx, t, true, percent_base, &b);
	if (b.type == CSS_GRID_TRACK_LENGTH)
		return b.px;

	return 0;
}

/* ------------------------------------------------------------------ */
/* CSS multi-column, proxied onto this engine (box.h IS_MULTICOL)      */
/* ------------------------------------------------------------------ */

/**
 * The column count of a multi-column container, or 0 when \a grid is a plain
 * grid container.
 *
 * A multicol container has no grid properties of its own: everything below
 * synthesises what CSS Multi-column 1 asks for -- N equal columns, filled
 * column-first -- from `column-count` and `column-gap` alone.
 */
/**
 * Track list a `grid-template-columns/rows: subgrid` container borrows.
 *
 * A subgrid has no track list of its own: it adopts the tracks its parent
 * grid gave it, so that its children line up with the parent's other rows.
 * libcss has no `subgrid` value -- css.c's rewrite pass leaves the carrier
 * custom property `--ns-subgrid-cols: 1` / `--ns-subgrid-rows: 1` behind
 * instead -- and this engine has no shared tracks, so the parent's TEMPLATE
 * is copied and re-sized against the same width. That is exact whenever the
 * parent's tracks are definite or all its rows have the same intrinsic
 * content, which is the shape the pattern is used in: samsung.com's review
 * page spans every `.pdd44-review__detail-item` across
 * `max-content minmax(0,232px) auto` so the score, the bar and the count
 * line up down the column.
 *
 * Only a DIRECT child of the parent grid is treated as a subgrid: custom
 * properties inherit, so the carrier is visible to every descendant, and a
 * plain nested grid deeper down must not pick it up.
 *
 * The row axis was minted by the rewrite pass but never read until now, so
 * `grid-template-rows: subgrid` was a declaration this engine dropped on the
 * floor -- and `CSS.supports()` said so, which is how discuss.codemirror.net
 * (Discourse gates its whole boot on that one probe) ended up serving its
 * crawler HTML instead of hydrating.
 *
 * \param grid  Grid container to inspect
 * \param rows  Row axis rather than the column axis
 * \return the parent's template for that axis, owned by the parent's style,
 *         or NULL if this box is not a subgrid on it
 */
static const css_computed_grid_track *grid_subgrid_tracks(
		const struct box *grid, bool rows)
{
	/* Both carrier names are 17 characters; interned once each. */
	static const char *const carrier[2] = {
		"--ns-subgrid-cols", "--ns-subgrid-rows"
	};
	static lwc_string *name[2] = { NULL, NULL };
	const css_computed_grid_track *tracks = NULL;
	const struct box *parent;
	char *value = NULL;
	int axis = rows ? 1 : 0;
	bool set;

	if (grid == NULL || grid->style == NULL)
		return NULL;

	parent = grid->parent;
	if (parent == NULL || parent->style == NULL ||
			(parent->type != BOX_GRID &&
			 parent->type != BOX_INLINE_GRID))
		return NULL;

	if (name[axis] == NULL &&
			lwc_intern_string(carrier[axis], 17, &name[axis]) !=
					lwc_error_ok)
		return NULL;

	if (css_computed_custom_property(grid->style, name[axis],
			&value) != CSS_OK)
		return NULL;

	set = (value != NULL && value[0] == '1');
	free(value);
	if (!set)
		return NULL;

	if (rows)
		css_computed_grid_template_rows(parent->style, &tracks);
	else
		css_computed_grid_template_columns(parent->style, &tracks);

	return tracks;
}

static const css_computed_grid_track *grid_subgrid_columns(
		const struct box *grid)
{
	return grid_subgrid_tracks(grid, false);
}

static const css_computed_grid_track *grid_subgrid_rows(
		const struct box *grid)
{
	return grid_subgrid_tracks(grid, true);
}

/**
 * How many of the parent's tracks a subgrid actually covers.
 *
 * A subgrid adopts the tracks it SPANS, not its parent's whole template
 * (CSS Grid 2 s9). Copying the whole thing gave a span-1 subgrid as many
 * tracks as its parent had, and its content then sized against the first of
 * them: every card in ibm.com's "Save big on top products" row is a
 * `grid-template-columns: subgrid` tile in a two-column group, so each card
 * laid its contents out in 231px of the 461px it had been given and the text
 * ran down the left half of an empty box.
 *
 * A span that covers the whole parent -- `grid-row: 1 / -1`, which is the
 * shape the pattern is normally used in and the one tests/subgrid.html
 * measures -- comes back as the full count and nothing is cut, so this only
 * ever narrows a subgrid that really is narrower than its parent.
 *
 * Named lines are not consulted: a subgrid placed by name is rare, and the
 * fallback (1, the initial span) is what auto-placement gives it anyway.
 *
 * \param grid     the subgrid container
 * \param rows     the row axis rather than the column axis
 * \param ntracks  how many tracks the parent's template has, which is what
 *                 a negative line number counts back from
 * \return the span, at least 1 and at most \a ntracks
 */
static int grid_subgrid_span(const struct box *grid, bool rows, int ntracks)
{
	const css_computed_style *style;
	int32_t sv = 0, ev = 0;
	int start_line = 0, end_line = 0, span = 0;
	uint8_t st, et;

	if (grid == NULL || grid->style == NULL || ntracks < 1)
		return 1;

	style = grid->style;

	if (rows) {
		st = css_computed_grid_row_start(style, &sv);
		et = css_computed_grid_row_end(style, &ev);
		if (st == CSS_GRID_ROW_START_SET)
			start_line = FIXTOINT(sv);
		else if (st == CSS_GRID_ROW_START_SPAN)
			span = FIXTOINT(sv);
		if (et == CSS_GRID_ROW_END_SET)
			end_line = FIXTOINT(ev);
		else if (et == CSS_GRID_ROW_END_SPAN && FIXTOINT(ev) > span)
			span = FIXTOINT(ev);
	} else {
		st = css_computed_grid_column_start(style, &sv);
		et = css_computed_grid_column_end(style, &ev);
		if (st == CSS_GRID_COLUMN_START_SET)
			start_line = FIXTOINT(sv);
		else if (st == CSS_GRID_COLUMN_START_SPAN)
			span = FIXTOINT(sv);
		if (et == CSS_GRID_COLUMN_END_SET)
			end_line = FIXTOINT(ev);
		else if (et == CSS_GRID_COLUMN_END_SPAN && FIXTOINT(ev) > span)
			span = FIXTOINT(ev);
	}

	/* Line -1 is the far edge of the explicit grid, i.e. line ntracks+1;
	 * -2 the one before it, and so on. */
	if (start_line < 0)
		start_line = ntracks + 2 + start_line;
	if (end_line < 0)
		end_line = ntracks + 2 + end_line;

	if (start_line > 0 && end_line > 0) {
		int n = end_line - start_line;

		if (n < 0)
			n = -n;
		if (n >= 1)
			span = n;
	}

	if (span < 1)
		span = 1;
	if (span > ntracks)
		span = ntracks;

	return span;
}

/** Number of entries in a computed track template. */
static int grid_track_count(const css_computed_grid_track *tmpl)
{
	const css_computed_grid_track *t;
	int n = 0;

	if (tmpl == NULL)
		return 0;

	for (t = tmpl; t->min_type != CSS_GRID_TRACK_END; t++)
		n++;

	return n;
}


/**
 * Widen an item's track contributions to cover the sibling subgrid rows.
 *
 * Real subgrid tracks are the PARENT's, sized once from every subgrid row at
 * once, which is what makes the rows line up. Here each row sizes its own
 * copy of the template, so a row whose n-th cell holds "0% (0)" gets a
 * narrower last column than the row holding "100% (1)" -- and the bars
 * between them start and end at different x. Take each column's contribution
 * from the widest n-th cell across all sibling subgrids, so every row sizes
 * to the same numbers.
 *
 * Only the min/max content contributions are shared; the cells themselves are
 * laid out per row as usual.
 *
 * \param grid  The subgrid container being laid out
 * \param nth   Index of the cell within \a grid, in box order
 * \param min   Updated with the widest min-content contribution, if wider
 * \param max   Updated with the widest max-content contribution, if wider
 */
static void grid_subgrid_share_contribution(const struct box *grid, size_t nth,
		int *min, int *max)
{
	const struct box *sibling;

	if (grid->parent == NULL)
		return;

	for (sibling = grid->parent->children; sibling != NULL;
			sibling = sibling->next) {
		const struct box *cell;
		size_t k = 0;

		if (sibling == grid || (sibling->type != BOX_GRID &&
				sibling->type != BOX_INLINE_GRID))
			continue;
		if (grid_subgrid_columns(sibling) == NULL)
			continue;

		for (cell = sibling->children; cell != NULL;
				cell = cell->next) {
			if (lh__box_is_absolute(cell))
				continue;
			if (k++ != nth)
				continue;

			/* UNKNOWN_MAX_WIDTH is INT_MAX: a box the minmax pass
			 * has not reached yet. Letting it through propagates a
			 * bogus width into the container's own max, tripping
			 * the `max < min` assertion in
			 * layout_minmax_block_inner(). */
			if (cell->max_width == UNKNOWN_MAX_WIDTH)
				break;

			/* min_width/max_width are OUTER already --
			 * layout_minmax_block() folds the cell's own
			 * margin/border/padding in. Adding
			 * lh__delta_outer_width() here counted them twice, and
			 * because the minmax pass runs in tree order the first
			 * subgrid row saw only unreached siblings and skipped
			 * the sharing entirely: on samsung.com's review
			 * histogram the "5.0" column came out 29px in row one
			 * and 41px in rows two to five, so the orange filled
			 * bar sat 12px left of the grey ones. */
			if (cell->min_width > *min)
				*min = cell->min_width;
			if (cell->max_width > *max)
				*max = cell->max_width;
			break;
		}
	}
}


/**
 * Synthesise the track list of a multicol container: \a ncols columns of
 * equal width, i.e. `repeat(N, 1fr)`.
 *
 * Multicol column widths are all exactly (available - (N-1) * gap) / N (CSS
 * Multi-column 1 3.4), which is what N equal fr tracks share out.
 *
 * \return the template, owned by the caller, or NULL on allocation failure
 */
static css_computed_grid_track *grid_multicol_template(int ncols)
{
	css_computed_grid_track *tmpl = calloc(ncols + 1, sizeof(*tmpl));
	int i;

	if (tmpl == NULL)
		return NULL;

	for (i = 0; i < ncols; i++) {
		tmpl[i].min_type = CSS_GRID_TRACK_AUTO;
		tmpl[i].max_type = CSS_GRID_TRACK_FR;
		tmpl[i].max_value = INTTOFIX(1);
		tmpl[i].max_unit = CSS_UNIT_FR;
		tmpl[i].repeat = CSS_GRID_TRACK_REPEAT_NONE;
	}
	tmpl[ncols].min_type = CSS_GRID_TRACK_END;

	return tmpl;
}


/**
 * The gap between multicol columns: `column-gap`, whose initial value
 * `normal` is 1em for a multi-column container (CSS Box Alignment 3 8.1),
 * not the 0 that lh__gap_px() reports for a grid.
 */
/**
 * The box whose style carries a multicol container's column-* properties:
 * the grid itself, or -- when box_construct.c moved the proxy down onto the
 * container's sole block child (Wikipedia's `.mw-references-columns > ol`) --
 * its parent, which is left a BLOCK still flagged IS_MULTICOL.
 */
static const struct box *grid_multicol_style(const struct box *grid)
{
	const struct box *p = grid->parent;

	if (p != NULL && (p->flags & IS_MULTICOL) != 0 &&
			p->type != BOX_GRID && p->style != NULL)
		return p;
	return grid;
}


/**
 * The inline-start indent a moved-down multicol list repeats in every column.
 *
 * Real multicol fragments the `<ol>` itself, so each column's piece keeps the
 * list's margin-left and the markers hang inside it. Here the `<ol>` IS the
 * grid and its margin is paid once, on the left: column 2's "7." sat in the
 * 1em gap and ran into column 1's text. Widening the gap by the indent puts
 * it back.
 */
static int grid_multicol_indent(const struct grid_ctx *ctx)
{
	const struct box *g = ctx->grid;
	int m;

	if (grid_multicol_style(g) == g)
		return 0;
	m = (g->margin[LEFT] == AUTO) ? 0 : g->margin[LEFT];
	return m + g->padding[LEFT] + g->border[LEFT].width;
}


static int grid_multicol_gap(const struct grid_ctx *ctx)
{
	const struct box *src = grid_multicol_style(ctx->grid);
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	int gap;

	if (css_computed_column_gap(src->style, &len, &unit) ==
			CSS_COLUMN_GAP_SET)
		gap = lh__gap_px(src, false, ctx->unit_len_ctx);
	else
		gap = nscss_px_trunc(css_unit_len2device_px(src->style,
				ctx->unit_len_ctx, INTTOFIX(1), CSS_UNIT_EM));

	return gap + grid_multicol_indent(ctx);
}


/**
 * The used column count of a multicol container (CSS Multi-column 1 3.4).
 *
 * `column-count: N` gives N outright.  `column-width: W` (e.g. BBC's footer
 * nav, `columns: 8rem` at NetSurf's viewport tier) means "as many W-wide
 * columns as fit": floor((avail + gap) / (W + gap)), never less than one.
 * With both set, the width acts as a cap on the count.
 *
 * \param avail  content width the columns must fit in, or -1 during the
 *               intrinsic (min/max) pass, where a width-derived count is
 *               unknowable and only an explicit count is honoured
 * \return the used count, or 0 when the box gets no multicol treatment
 */
static int grid_multicol_columns(const struct grid_ctx *ctx, int avail)
{
	const struct box *grid;
	int32_t n = 0;
	css_fixed w = 0;
	css_unit unit = CSS_UNIT_PX;
	int count = 0;

	if ((ctx->grid->flags & IS_MULTICOL) == 0 || ctx->grid->style == NULL)
		return 0;
	grid = grid_multicol_style(ctx->grid);

	if (css_computed_column_count(grid->style, &n) ==
			CSS_COLUMN_COUNT_SET)
		count = FIXTOINT(n);

	if (avail >= 0 && css_computed_column_width(grid->style, &w, &unit) ==
			CSS_COLUMN_WIDTH_SET) {
		int wpx = nscss_px_trunc(css_unit_len2device_px(grid->style,
				ctx->unit_len_ctx, w, unit));
		int gap = grid_multicol_gap(ctx);
		int indent = grid_multicol_indent(ctx);
		int fit;

		if (wpx < 1)
			wpx = 1;
		/* Counted as the multicol container would: its width is
		 * ours plus the indent, and its gap is ours minus it. */
		fit = (avail + gap) / (wpx + gap - indent);
		if (fit < 1)
			fit = 1;

		if (count < 1 || fit < count)
			count = fit;
	}

	if (count < 2)
		return 0;

	return count > GRID_MAX_TRACKS ? GRID_MAX_TRACKS : count;
}


/**
 * Place a multicol container's items COLUMN-FIRST.
 *
 * Multicol fills each column top-to-bottom before moving to the next, and
 * balances them: with `rows` = ceil(items / columns) items per column, item k
 * belongs at row k % rows of column k / rows (not k % columns, as row-flow
 * auto-placement would have it). e.g. BBC's footer nav: 13 links, 5 columns ->
 * Home/News/Sport, Business/Technology/Health, ...
 *
 * This is a distribution of ITEMS, where multicol really fragments the content
 * flow and breaks it between line boxes: an item taller than its neighbours
 * makes its whole row taller instead of pushing the flow along. Reproducing
 * that needs a fragmentation pass the layout engine does not have.
 */
/** `column-span: all`: the item lies across every column. */
static bool grid_multicol_spanner(const struct box *b)
{
	return b->style != NULL &&
			css_computed_column_span(b->style) == CSS_COLUMN_SPAN_ALL;
}

static void grid_multicol_place(struct grid_ctx *ctx, int ncols)
{
	int rows = ((int) ctx->n_items + ncols - 1) / ncols;
	int below = 0;
	size_t i;

	if (rows < 1)
		rows = 1;

	for (i = 0; i < ctx->n_items; i++) {
		struct grid_item *it = &ctx->item[i];
		bool spanner = grid_multicol_spanner(it->box);

		it->want_col_span = spanner ? ncols : 1;
		it->want_row_span = 1;

		if (ctx->mc_stack) {
			/* Layout pass: one row per item, so each row is
			 * exactly its item's height; grid_multicol_flow()
			 * deals them out into the columns afterwards. A
			 * spanner takes the whole row, so it is laid out at
			 * the container's width. */
			it->want_col = 1;
			it->want_row = (int) i + 1;
		} else if (spanner) {
			/* measuring: a row of its own, clear of the rest */
			it->want_col = 1;
			it->want_row = rows + (++below);
		} else {
			it->want_col = (int) (i / (size_t) rows) + 1;
			it->want_row = (int) (i % (size_t) rows) + 1;
		}
	}
}


/**
 * Deal a multicol container's items, laid out one per row in the first
 * column (grid_multicol_place() with mc_stack), out into balanced columns.
 *
 * Spread over a grid the columns shared their rows: Wikipedia's note 7 sat
 * level with note 1 and every short note left a hole beside a long one. Real
 * columns stack independently, and are balanced by HEIGHT, not by count
 * (CSS Multi-column 1 7.1): the column height is the smallest one at which
 * filling the columns in order fits every item. All columns are equally wide,
 * so an item is as tall in any of them as in the first.
 *
 * \return the container's content height
 */
static int grid_multicol_flow(struct grid_ctx *ctx, int ncols)
{
	size_t i = 0;
	int y = 0;

	if (ctx->n_items == 0 || ctx->n_rows == 0)
		return 0;
	if (ncols > ctx->n_cols)
		ncols = ctx->n_cols;

	/* A `column-span: all` item cuts the flow in two (CSS Multi-column 1
	 * 6.1): what precedes it is balanced above it, what follows starts
	 * again below. tests/macsurf/multicolumn.html MC5. */
	while (i < ctx->n_items) {
		size_t k, end = i;
		int lo = 0, hi = 0, acc, c = 0, total = 0;

		if (grid_multicol_spanner(ctx->item[i].box)) {
			struct grid_item *it = &ctx->item[i];

			it->box->y += ctx->row[0].pos + y -
					ctx->row[it->row].pos;
			y += ctx->row[it->row].base;
			i++;
			continue;
		}

		while (end < ctx->n_items &&
				!grid_multicol_spanner(ctx->item[end].box))
			end++;

		for (k = i; k < end; k++) {
			int h = ctx->row[ctx->item[k].row].base;

			if (h > lo)
				lo = h;
			hi += h;
		}

		while (lo < hi) {
			int mid = lo + (hi - lo) / 2, used = 1;

			acc = 0;
			for (k = i; k < end; k++) {
				int h = ctx->row[ctx->item[k].row].base;

				if (acc > 0 && acc + h > mid) {
					used++;
					acc = 0;
				}
				acc += h;
			}
			if (used <= ncols)
				hi = mid;
			else
				lo = mid + 1;
		}

		acc = 0;
		for (k = i; k < end; k++) {
			struct grid_item *it = &ctx->item[k];
			int h = ctx->row[it->row].base;

			if (acc > 0 && acc + h > lo && c + 1 < ncols) {
				c++;
				acc = 0;
			}
			it->box->x += ctx->col[c].pos - ctx->col[it->col].pos;
			it->box->y += ctx->row[0].pos + y + acc -
					ctx->row[it->row].pos;
			it->col = c;
			acc += h;
			if (acc > total)
				total = acc;
		}

		y += total;
		i = end;
	}

	return ctx->row[0].pos + y;
}


/**
 * Build the column track array from the computed template, expanding an
 * auto-repeat group against the available content width.
 *
 * \param limit  take at most this many entries of \a tmpl, or 0 for
 *               all of them. Only a subgrid passes one: it adopts the
 *               tracks it SPANS in its parent, not the parent's whole
 *               template.
 * \return number of explicit columns (>= 1 unless the template is none,
 *         which yields 0)
 */
static int grid_build_explicit_tracks(struct grid_ctx *ctx,
		const css_computed_grid_track *tmpl, int limit,
		int content_size, int gap,
		struct grid_track **tracks_out, int *n_out)
{
	struct grid_track *tracks = NULL;
	int n = 0;
	size_t n_tmpl = 0, n_repeat = 0;
	int repeat_count = 1;
	size_t seen;
	const css_computed_grid_track *t;

	*tracks_out = NULL;
	*n_out = 0;

	if (tmpl == NULL)
		return 0;

	for (t = tmpl; t->min_type != CSS_GRID_TRACK_END; t++) {
		if (limit > 0 && n_tmpl == (size_t) limit)
			break;
		n_tmpl++;
		if (t->repeat != CSS_GRID_TRACK_REPEAT_NONE)
			n_repeat++;
	}

	if (n_tmpl == 0)
		return 0;

	if (n_repeat > 0) {
		/* auto-fill/auto-fit: how many copies of the repeated group
		 * fit into the space left by the fixed tracks? */
		int fixed = 0, group = 0;

		for (t = tmpl, seen = 0; seen < n_tmpl; t++, seen++) {
			int sz = grid_track_fixed_size(ctx, t, content_size);

			if (t->repeat == CSS_GRID_TRACK_REPEAT_NONE)
				fixed += sz + gap;
			else
				group += sz + gap;
		}

		if (group > 0) {
			repeat_count = (content_size + gap - fixed) / group;
		}
		if (repeat_count < 1)
			repeat_count = 1;
		if ((n_tmpl - n_repeat) + repeat_count * n_repeat >
				GRID_MAX_TRACKS) {
			repeat_count = 1;
		}
	}

	n = (int) (n_tmpl - n_repeat) + repeat_count * (int) n_repeat;
	tracks = calloc(n, sizeof(*tracks));
	if (tracks == NULL)
		return 0;

	{
		int i = 0;
		css_fixed acc_min = 0, acc_max = 0;

		for (t = tmpl, seen = 0; seen < n_tmpl; t++, seen++) {
			int copies = (t->repeat == CSS_GRID_TRACK_REPEAT_NONE)
					? 1 : repeat_count;
			int k;

			/* The repeat group is stored contiguously; emitting
			 * each repeated track `repeat_count` times in place
			 * yields AAABBB rather than ABABAB. For track SIZING
			 * the order within the group repetition is
			 * immaterial (the sizes are identical), so keep it
			 * simple. */
			for (k = 0; k < copies; k++) {
				grid_resolve_breadth_acc(ctx, t, false,
						content_size,
						&tracks[i].min, &acc_min);
				grid_resolve_breadth_acc(ctx, t, true,
						content_size,
						&tracks[i].max, &acc_max);
				i++;
			}
		}
		n = i;
	}

	*tracks_out = tracks;
	*n_out = n;
	return n;
}

/**
 * Track definition for an implicit track: entry \a idx of the
 * grid-auto-columns/rows list (cycled), or auto/auto when there is none.
 */
static void grid_implicit_track(const struct grid_ctx *ctx,
		const css_computed_grid_track *auto_tmpl, int idx,
		int percent_base, struct grid_track *out)
{
	size_t n = 0;
	const css_computed_grid_track *t;

	memset(out, 0, sizeof(*out));
	out->min.type = CSS_GRID_TRACK_AUTO;
	out->max.type = CSS_GRID_TRACK_AUTO;

	if (auto_tmpl == NULL)
		return;

	for (t = auto_tmpl; t->min_type != CSS_GRID_TRACK_END; t++)
		n++;

	if (n == 0)
		return;

	t = &auto_tmpl[((size_t) idx) % n];
	grid_resolve_breadth(ctx, t, false, percent_base, &out->min);
	grid_resolve_breadth(ctx, t, true, percent_base, &out->max);
}

/* ------------------------------------------------------------------ */
/* Placement (CSS Grid 1, 8.5)                                        */
/* ------------------------------------------------------------------ */

/**
 * Ensure the occupancy board and row track array cover \a rows rows.
 */
static bool grid_ensure_rows(struct grid_ctx *ctx,
		const css_computed_grid_track *auto_rows, int rows)
{
	if (rows > GRID_MAX_ROWS)
		return false;

	if (rows > ctx->row_alloc) {
		int new_alloc = ctx->row_alloc ? ctx->row_alloc : 8;
		struct grid_track *nr;

		while (new_alloc < rows)
			new_alloc *= 2;
		if (new_alloc > GRID_MAX_ROWS)
			new_alloc = GRID_MAX_ROWS;

		nr = realloc(ctx->row, new_alloc * sizeof(*ctx->row));
		if (nr == NULL)
			return false;
		ctx->row = nr;
		ctx->row_alloc = new_alloc;
	}

	while (ctx->n_rows < rows) {
		if (ctx->n_rows < ctx->n_explicit_rows) {
			/* already filled in by caller */
			ctx->n_rows++;
			continue;
		}
		grid_implicit_track(ctx, auto_rows,
				ctx->n_rows - ctx->n_explicit_rows,
				-1, &ctx->row[ctx->n_rows]);
		ctx->n_rows++;
	}

	if (rows > ctx->occ_rows) {
		int new_rows = ctx->occ_rows ? ctx->occ_rows : 8;
		unsigned char *no;

		while (new_rows < rows)
			new_rows *= 2;
		if (new_rows > GRID_MAX_ROWS)
			new_rows = GRID_MAX_ROWS;

		no = realloc(ctx->occ, (size_t) new_rows * ctx->n_cols);
		if (no == NULL)
			return false;
		memset(no + (size_t) ctx->occ_rows * ctx->n_cols, 0,
			(size_t) (new_rows - ctx->occ_rows) * ctx->n_cols);
		ctx->occ = no;
		ctx->occ_rows = new_rows;
	}

	return true;
}

/**
 * Ensure the column track array and the occupancy board cover \a cols columns.
 *
 * Only `grid-auto-flow: column` needs this: row flow fixes the column count up
 * front and grows rows instead.  The occupancy board is row-major with an
 * n_cols stride, so widening it means re-striding every row.
 */
static bool grid_ensure_cols(struct grid_ctx *ctx, int cols)
{
	struct grid_track *nc;
	int c;

	if (cols > GRID_MAX_TRACKS)
		return false;
	if (cols <= ctx->n_cols)
		return true;

	nc = realloc(ctx->col, (size_t) cols * sizeof(*ctx->col));
	if (nc == NULL)
		return false;
	ctx->col = nc;
	for (c = ctx->n_cols; c < cols; c++)
		grid_implicit_track(ctx, ctx->auto_cols,
				c - ctx->n_explicit_cols,
				ctx->col_pct_base, &ctx->col[c]);

	if (ctx->occ != NULL && ctx->occ_rows > 0) {
		unsigned char *no = calloc((size_t) ctx->occ_rows,
				(size_t) cols);
		int r;

		if (no == NULL)
			return false;
		for (r = 0; r < ctx->occ_rows; r++)
			memcpy(no + (size_t) r * cols,
				ctx->occ + (size_t) r * ctx->n_cols,
				(size_t) ctx->n_cols);
		free(ctx->occ);
		ctx->occ = no;
	}

	ctx->n_cols = cols;

	return true;
}

static bool grid_area_free(const struct grid_ctx *ctx,
		int row, int col, int row_span, int col_span)
{
	int r, c;

	if (col < 0 || col + col_span > ctx->n_cols)
		return false;

	for (r = row; r < row + row_span; r++) {
		if (r >= ctx->occ_rows)
			continue;	/* beyond board: free */
		for (c = col; c < col + col_span; c++) {
			if (ctx->occ[(size_t) r * ctx->n_cols + c])
				return false;
		}
	}

	return true;
}

static void grid_area_mark(struct grid_ctx *ctx,
		int row, int col, int row_span, int col_span)
{
	int r, c;

	for (r = row; r < row + row_span; r++)
		for (c = col; c < col + col_span; c++)
			ctx->occ[(size_t) r * ctx->n_cols + c] = 1;
}

/**
 * Read one axis of an item's placement from its computed style.
 *
 * \param n_explicit  explicit track count on the axis (for negative lines)
 * \param pos   updated with the 1-based start line, or 0 for auto
 * \param span  updated with the span (>= 1)
 */
/**
 * Grow one axis's explicit tracks to cover grid-template-areas.
 *
 * The areas define the explicit grid too (CSS Grid 1 7.3): with fewer track
 * sizes than the areas have cells -- `grid-template-areas: 'a b'` and no
 * grid-template-columns at all -- the missing tracks exist all the same, and
 * take their size from grid-auto-columns/rows.
 *
 * \param ctx        grid context, with \a areas already read
 * \param auto_tmpl  grid-auto-columns/rows list for this axis, or NULL
 * \param column     true for the column axis, false for the row axis
 * \param pct_base   base for percentages, or -1 if not yet known
 * \return false on allocation failure
 */
static bool grid_areas_extend_tracks(struct grid_ctx *ctx,
		const css_computed_grid_track *auto_tmpl, bool column,
		int pct_base)
{
	struct grid_track **tracks = column ? &ctx->col : &ctx->row;
	int *n = column ? &ctx->n_cols : &ctx->n_rows;
	int *n_explicit = column ?
			&ctx->n_explicit_cols : &ctx->n_explicit_rows;
	int needed;
	int i;

	if (ctx->areas == NULL)
		return true;

	needed = (int) (column ? ctx->areas->n_cols : ctx->areas->n_rows);
	if (needed > GRID_MAX_TRACKS)
		needed = GRID_MAX_TRACKS;
	if (needed <= *n)
		return true;

	{
		struct grid_track *nt = realloc(*tracks,
				needed * sizeof(**tracks));

		if (nt == NULL)
			return false;
		*tracks = nt;
	}

	for (i = *n; i < needed; i++)
		grid_implicit_track(ctx, auto_tmpl, i - *n, pct_base,
				&(*tracks)[i]);

	*n = needed;
	if (*n_explicit < needed)
		*n_explicit = needed;
	if (column == false)
		ctx->row_alloc = needed;

	return true;
}


/**
 * The 0-based track span an area covers on one axis.
 *
 * The named area's cells are scanned for their bounding box; a
 * non-rectangular area (which is invalid CSS) therefore covers everything the
 * name touches rather than being dropped. The name is passed as raw bytes so
 * that a caller can look up the stem of `<area>-start` without interning it.
 *
 * \param areas   the container's grid-template-areas, or NULL
 * \param name    area name to find
 * \param len     its length in bytes
 * \param column  true for the column axis, false for the row axis
 * \param lo      updated to the first track the area covers
 * \param hi      updated to the last track the area covers
 * \return true if \a name matches an area
 */
static bool grid_area_bounds(const css_computed_grid_areas *areas,
		const char *name, size_t len, bool column, int *lo, int *hi)
{
	uint32_t r, c;

	*lo = -1;
	*hi = -1;

	if (areas == NULL || name == NULL || len == 0)
		return false;

	for (r = 0; r < areas->n_rows; r++) {
		for (c = 0; c < areas->n_cols; c++) {
			lwc_string *cell = areas->names[r * areas->n_cols + c];
			int at = (int) (column ? c : r);

			if (cell == NULL)
				continue;
			if (lwc_string_length(cell) != len ||
					memcmp(lwc_string_data(cell), name,
						len) != 0)
				continue;

			if (*lo < 0 || at < *lo)
				*lo = at;
			if (at > *hi)
				*hi = at;
		}
	}

	return *lo >= 0;
}


/**
 * The lines an item naming \a name occupies on one axis.
 *
 * \param areas   the container's grid-template-areas, or NULL
 * \param name    the name the item asks for
 * \param column  true for the column axis, false for the row axis
 * \param start   updated to the 1-based start line
 * \param end     updated to the 1-based end line
 * \return true if \a name matches an area
 */
static bool grid_area_lines(const css_computed_grid_areas *areas,
		lwc_string *name, bool column, int *start, int *end)
{
	int lo, hi;

	if (name == NULL)
		return false;

	if (grid_area_bounds(areas, lwc_string_data(name),
			lwc_string_length(name), column, &lo, &hi) == false)
		return false;

	*start = lo + 1;
	*end = hi + 2;

	return true;
}


/**
 * The line one of grid-template-areas' IMPLICIT names resolves to, 1-based.
 *
 * CSS Grid 1 s8.3: naming an area `foo` also names the four lines round it,
 * `foo-start` and `foo-end` on each axis. Those names are what a component
 * library writes on the items, because they place each side independently --
 * hotels.com's search form is a one-row `grid-template-areas:
 * "EGDSSearchFormLocationField ... EGDSSearchFormButton"` whose fields each
 * carry `grid-column-start: EGDSSearchFormLocationField-start` and the
 * matching `-end`, and the white card behind them names the same area again
 * so that it sits UNDER the fields rather than above them.
 *
 * grid_area_lines() only ever matched the bare area name, so every one of
 * those items fell through to auto-placement: the card took row 1, the field
 * row took row 2, and the search box was drawn as an empty white panel with
 * the destination/date/traveller fields stacked below it.
 *
 * \param areas   the container's grid-template-areas, or NULL
 * \param name    the name the item asks for, suffix included
 * \param column  true for the column axis, false for the row axis
 * \return the 1-based line, or 0 if \a name is not an implicit area line
 */
static int grid_area_implicit_line(const css_computed_grid_areas *areas,
		lwc_string *name, bool column)
{
	static const char start_sfx[] = "-start";
	static const char end_sfx[] = "-end";
	const size_t start_len = sizeof(start_sfx) - 1;
	const size_t end_len = sizeof(end_sfx) - 1;
	const char *data;
	size_t len;
	int lo, hi;

	if (areas == NULL || name == NULL)
		return 0;

	data = lwc_string_data(name);
	len = lwc_string_length(name);

	if (len > start_len && memcmp(data + len - start_len, start_sfx,
			start_len) == 0 &&
			grid_area_bounds(areas, data, len - start_len,
				column, &lo, &hi))
		return lo + 1;

	if (len > end_len && memcmp(data + len - end_len, end_sfx,
			end_len) == 0 &&
			grid_area_bounds(areas, data, len - end_len,
				column, &lo, &hi))
		return hi + 2;

	return 0;
}


/**
 * Does the line name \a line read as \a want followed by \a suffix?
 *
 * One line may carry several names -- `[content-start main-column-start]` is
 * how theguardian.com writes every line of its front grid -- and libcss
 * stores the whole group in one string, names separated by spaces. So each
 * token is tested in turn rather than the string as a whole.
 *
 * \param line    name group declared in the track list, or NULL
 * \param want    name the item asked for
 * \param suffix  "" for an exact match, else "-start" / "-end"
 */
static bool grid_name_matches(lwc_string *line, lwc_string *want,
		const char *suffix)
{
	size_t line_len, want_len, suffix_len, i = 0;
	const char *line_data, *want_data;

	if (line == NULL || want == NULL)
		return false;

	line_data = lwc_string_data(line);
	line_len = lwc_string_length(line);
	want_data = lwc_string_data(want);
	want_len = lwc_string_length(want);
	suffix_len = strlen(suffix);

	while (i < line_len) {
		size_t tok = i;

		while (tok < line_len && line_data[tok] != ' ')
			tok++;

		if (tok - i == want_len + suffix_len &&
				memcmp(line_data + i, want_data,
					want_len) == 0 &&
				memcmp(line_data + i + want_len, suffix,
					suffix_len) == 0)
			return true;

		i = tok + 1;
	}

	return false;
}


/**
 * The line a track list names \a name (+ \a suffix), 1-based, or 0.
 *
 * CSS Grid 1 8.3: a pair of lines named `foo-start` and `foo-end` defines an
 * implicit area `foo`, so `grid-column: foo` resolves against them. That is
 * how brave.com's page gutters work -- three tracks with
 * `[main-content-start]` and `[main-content-end]` between them, and
 * `.layout > * { grid-column: main-content }` on every child. Without this
 * the name resolved to nothing, every child auto-placed into the first
 * (zero-width) gutter track, and the page collapsed into a column.
 *
 * Lines are counted over the declared template, before any auto-repeat is
 * expanded: a named line inside repeat() is not represented anyway.
 */
static int grid_named_line(const css_computed_grid_track *tracks,
		lwc_string *name, const char *suffix)
{
	int line;

	if (tracks == NULL || name == NULL)
		return 0;

	for (line = 1; ; line++) {
		if (grid_name_matches(tracks[line - 1].name, name, suffix))
			return line;

		/* The terminator carries the last line's name, so it is
		 * tested before the walk stops. */
		if (tracks[line - 1].min_type == CSS_GRID_TRACK_END)
			break;
	}

	return 0;
}


/**
 * Resolve an item's named placement against the container's line names.
 *
 * \return true if either side matched a line
 */
static bool grid_named_lines(const struct grid_ctx *ctx,
		const css_computed_style *style, bool column,
		int *start, int *end)
{
	const css_computed_grid_track *tracks = NULL;
	lwc_string *start_name, *end_name;

	if (ctx->grid == NULL || ctx->grid->style == NULL)
		return false;

	if (column)
		css_computed_grid_template_columns(ctx->grid->style, &tracks);
	else
		css_computed_grid_template_rows(ctx->grid->style, &tracks);

	if (tracks == NULL)
		return false;

	start_name = css_computed_grid_line_name(style, column ?
			CSS_GRID_LINE_COLUMN_START : CSS_GRID_LINE_ROW_START);
	end_name = css_computed_grid_line_name(style, column ?
			CSS_GRID_LINE_COLUMN_END : CSS_GRID_LINE_ROW_END);

	*start = grid_named_line(tracks, start_name, "");
	if (*start == 0)
		*start = grid_named_line(tracks, start_name, "-start");

	*end = grid_named_line(tracks, end_name, "");
	if (*end == 0)
		*end = grid_named_line(tracks, end_name, "-end");

	if (*start == 0 && *end == 0)
		return false;

	/* One side alone spans a single track from the line it names. */
	if (*start == 0)
		*start = *end - 1;
	if (*end == 0)
		*end = *start + 1;

	if (*start < 1)
		*start = 1;
	if (*end <= *start)
		*end = *start + 1;

	return true;
}


static void grid_read_placement(const struct grid_ctx *ctx,
		const css_computed_style *style, bool column,
		int n_explicit, int *pos, int *span)
{
	int32_t sv = 0, ev = 0;
	uint8_t st, et;
	int start_line = 0, end_line = 0;
	int start_span = 0, end_span = 0;
	int named_start = 0, named_end = 0;
	bool named;

	*pos = 0;
	*span = 1;

	if (style == NULL)
		return;

	/* A named placement wins over the numeric value, which libcss leaves
	 * at `auto` when a name is present. Both lines come from the one
	 * area: an item may name it on the start side, the end side or --
	 * via `grid-area: foo` -- both, and either way it covers the area. */
	named = grid_area_lines(ctx->areas,
			css_computed_grid_line_name(style, column ?
				CSS_GRID_LINE_COLUMN_START :
				CSS_GRID_LINE_ROW_START),
			column, &named_start, &named_end);
	if (named == false) {
		named = grid_area_lines(ctx->areas,
				css_computed_grid_line_name(style, column ?
					CSS_GRID_LINE_COLUMN_END :
					CSS_GRID_LINE_ROW_END),
				column, &named_start, &named_end);
	}

	/* Then the implicit `<area>-start` / `<area>-end` lines the areas
	 * themselves declare. Unlike the whole-area case above these are
	 * resolved per SIDE: `grid-column-start: foo-start` says only where
	 * the item begins, and an item is free to start at one area's line
	 * and end at another's. */
	if (named == false && ctx->areas != NULL) {
		int s = grid_area_implicit_line(ctx->areas,
				css_computed_grid_line_name(style, column ?
					CSS_GRID_LINE_COLUMN_START :
					CSS_GRID_LINE_ROW_START), column);
		int e = grid_area_implicit_line(ctx->areas,
				css_computed_grid_line_name(style, column ?
					CSS_GRID_LINE_COLUMN_END :
					CSS_GRID_LINE_ROW_END), column);

		if (s != 0 || e != 0) {
			/* One side alone spans a single track from the line
			 * it names. */
			if (s == 0)
				s = e - 1;
			if (e == 0)
				e = s + 1;
			if (s < 1)
				s = 1;
			if (e <= s)
				e = s + 1;

			named_start = s;
			named_end = e;
			named = true;
		}
	}

	/* An explicit area wins; failing that, the container's own line
	 * names. */
	if (named == false) {
		named = grid_named_lines(ctx, style, column,
				&named_start, &named_end);
	}

	if (named) {
		*pos = named_start;
		*span = named_end - named_start;
		if (*span < 1)
			*span = 1;
		return;
	}

	if (column) {
		st = css_computed_grid_column_start(style, &sv);
		et = css_computed_grid_column_end(style, &ev);
		if (st == CSS_GRID_COLUMN_START_SET)
			start_line = FIXTOINT(sv);
		else if (st == CSS_GRID_COLUMN_START_SPAN)
			start_span = FIXTOINT(sv);
		if (et == CSS_GRID_COLUMN_END_SET)
			end_line = FIXTOINT(ev);
		else if (et == CSS_GRID_COLUMN_END_SPAN)
			end_span = FIXTOINT(ev);
	} else {
		st = css_computed_grid_row_start(style, &sv);
		et = css_computed_grid_row_end(style, &ev);
		if (st == CSS_GRID_ROW_START_SET)
			start_line = FIXTOINT(sv);
		else if (st == CSS_GRID_ROW_START_SPAN)
			start_span = FIXTOINT(sv);
		if (et == CSS_GRID_ROW_END_SET)
			end_line = FIXTOINT(ev);
		else if (et == CSS_GRID_ROW_END_SPAN)
			end_span = FIXTOINT(ev);
	}

	/* Negative lines count from the end of the explicit grid:
	 * line -1 is the last explicit line (n_explicit + 1). */
	if (start_line < 0)
		start_line = n_explicit + 2 + start_line;
	if (end_line < 0)
		end_line = n_explicit + 2 + end_line;

	if (start_line > 0 && end_line > 0) {
		if (end_line < start_line) {
			int tmp = start_line;
			start_line = end_line;
			end_line = tmp;
		}
		if (end_line == start_line)
			end_line = start_line + 1;
		*pos = start_line;
		*span = end_line - start_line;
	} else if (start_line > 0) {
		*pos = start_line;
		*span = (end_span > 0) ? end_span : 1;
	} else if (end_line > 0) {
		int sp = (start_span > 0) ? start_span : 1;

		*pos = end_line - sp;
		*span = sp;
		if (*pos < 1) {
			/* runs off the start: clamp */
			*pos = 1;
		}
	} else {
		*pos = 0;
		*span = (start_span > 0) ? start_span :
			(end_span > 0) ? end_span : 1;
	}

	if (*span < 1)
		*span = 1;
	if (*span > GRID_MAX_ROWS)
		*span = GRID_MAX_ROWS;
}

/**
 * Sort the items into order-modified document order (CSS Grid 1 6).
 *
 * Auto-placement walks the items in this order, not document order, so an
 * item with a larger `order` is placed after its siblings whatever the markup
 * says. wired.com's footer relies on it: the legal text carries `order: 3`,
 * which is what puts the social icons above it rather than below.
 *
 * Insertion sort, stable so that equal orders keep document order -- the same
 * shape as layout_flex()'s, and item counts here are small.
 *
 * Not for a multi-column container (box.h IS_MULTICOL): `order` applies to
 * flex and grid items, and the children of a multicol container are neither.
 */
static void grid_sort_items(struct grid_ctx *ctx)
{
	size_t a;

	if ((ctx->grid->flags & IS_MULTICOL) != 0)
		return;

	for (a = 1; a < ctx->n_items; a++) {
		struct grid_item key = ctx->item[a];
		int32_t key_order = 0;
		size_t b = a;

		if (key.box->style != NULL)
			css_computed_order(key.box->style, &key_order);

		while (b > 0) {
			int32_t prev_order = 0;

			if (ctx->item[b - 1].box->style != NULL)
				css_computed_order(ctx->item[b - 1].box->style,
						&prev_order);
			if (prev_order <= key_order)
				break;	/* stable: move only when > */
			ctx->item[b] = ctx->item[b - 1];
			b--;
		}
		ctx->item[b] = key;
	}
}


/**
 * Place all items in column flow (`grid-auto-flow: column [dense]`).
 *
 * The mirror of grid_place_items(): the row count is fixed and columns grow.
 * The row count comes from grid-template-rows, or is a single row when there
 * is none -- which is the carousel case.  notebookcheck.com's front-page
 * slider is `display: grid; grid-auto-flow: column; overflow-x: auto` with no
 * template at all: flowed in rows it became one full-width column of stacked
 * slides, each 947px wide, instead of a scrolling strip of thumbnails.
 */
static bool grid_place_items_column(struct grid_ctx *ctx,
		const css_computed_grid_track *auto_rows)
{
	size_t i;
	int cursor_row = 0, cursor_col = 0;
	int rows;
	bool dense = (ctx->flow == CSS_GRID_AUTO_FLOW_COLUMN_DENSE);

	rows = ctx->n_explicit_rows > 0 ? ctx->n_explicit_rows : 1;
	for (i = 0; i < ctx->n_items; i++) {
		const struct grid_item *it = &ctx->item[i];
		int end = it->want_row > 0 ?
			it->want_row - 1 + it->want_row_span :
			it->want_row_span;

		if (end > rows)
			rows = end;
	}
	if (rows > GRID_MAX_ROWS)
		rows = GRID_MAX_ROWS;
	if (!grid_ensure_rows(ctx, auto_rows, rows))
		return false;

	/* Pass 1: items with definite positions on both axes. */
	for (i = 0; i < ctx->n_items; i++) {
		struct grid_item *it = &ctx->item[i];

		if (it->want_col <= 0 || it->want_row <= 0)
			continue;

		it->col = it->want_col - 1;
		it->col_span = it->want_col_span;
		it->row = it->want_row - 1;
		it->row_span = it->want_row_span;

		if (it->row >= rows)
			it->row = rows - 1;
		if (it->row + it->row_span > rows)
			it->row_span = rows - it->row;

		if (!grid_ensure_cols(ctx, it->col + it->col_span))
			return false;
		grid_area_mark(ctx, it->row, it->col,
				it->row_span, it->col_span);
	}

	/* Pass 2: items locked to a column, walking rows. */
	for (i = 0; i < ctx->n_items; i++) {
		struct grid_item *it = &ctx->item[i];
		int r;
		bool placed = false;

		if (it->want_col <= 0 || it->want_row > 0)
			continue;

		it->col = it->want_col - 1;
		it->col_span = it->want_col_span;
		it->row_span = it->want_row_span;
		if (it->row_span > rows)
			it->row_span = rows;

		if (!grid_ensure_cols(ctx, it->col + it->col_span))
			return false;

		for (r = 0; r + it->row_span <= rows; r++) {
			if (grid_area_free(ctx, r, it->col,
					it->row_span, it->col_span)) {
				placed = true;
				break;
			}
		}
		if (!placed)
			r = 0;	/* overflow: overlap at the start edge */

		it->row = r;
		grid_area_mark(ctx, it->row, it->col,
				it->row_span, it->col_span);
	}

	/* Pass 3: the rest -- auto-placed, or row-locked with an auto column --
	 * in document order sharing one column-major cursor. */
	for (i = 0; i < ctx->n_items; i++) {
		struct grid_item *it = &ctx->item[i];
		int r, c;
		bool placed = false;

		if (it->want_col > 0)
			continue;

		it->col_span = it->want_col_span;
		it->row_span = it->want_row_span;
		if (it->col_span > GRID_MAX_TRACKS)
			it->col_span = GRID_MAX_TRACKS;
		if (it->row_span > rows)
			it->row_span = rows;

		if (it->want_row > 0) {
			/* definite row: from the cursor column, the first
			 * column where the area is free */
			it->row = it->want_row - 1;
			if (it->row >= rows)
				it->row = rows - 1;
			if (it->row + it->row_span > rows)
				it->row_span = rows - it->row;

			c = dense ? 0 : cursor_col;
			if (!dense && it->row < cursor_row)
				c++;

			for (; c + it->col_span <= GRID_MAX_TRACKS; c++) {
				if (!grid_ensure_cols(ctx, c + it->col_span))
					return false;
				if (grid_area_free(ctx, it->row, c,
						it->row_span, it->col_span)) {
					placed = true;
					break;
				}
			}
			if (!placed)
				return false;

			it->col = c;
			grid_area_mark(ctx, it->row, it->col,
					it->row_span, it->col_span);

			if (!dense) {
				cursor_col = c;
				cursor_row = it->row + it->row_span;
				if (cursor_row >= rows)
					cursor_row = 0;
			}
			continue;
		}

		/* auto on both axes: scan column-major from the cursor */
		c = dense ? 0 : cursor_col;
		r = dense ? 0 : cursor_row;

		for (; c + it->col_span <= GRID_MAX_TRACKS && !placed; c++) {
			if (!grid_ensure_cols(ctx, c + it->col_span))
				return false;

			for (; r + it->row_span <= rows; r++) {
				if (grid_area_free(ctx, r, c, it->row_span,
						it->col_span)) {
					placed = true;
					break;
				}
			}
			if (!placed)
				r = 0;
		}
		if (!placed)
			return false;
		c--;	/* undo loop increment */

		it->col = c;
		it->row = r;
		grid_area_mark(ctx, r, c, it->row_span, it->col_span);

		if (!dense) {
			cursor_col = c;
			cursor_row = r + it->row_span;
			if (cursor_row >= rows) {
				cursor_row = 0;
				cursor_col = c + it->col_span;
			}
		}
	}

	if (ctx->n_rows == 0) {
		if (!grid_ensure_rows(ctx, auto_rows, 1))
			return false;
	}

	return true;
}

/**
 * Place all items (CSS Grid 1, 8.5), filling in item col/row/spans.
 */
static bool grid_place_items(struct grid_ctx *ctx,
		const css_computed_grid_track *auto_rows)
{
	size_t i;
	int cursor_row = 0, cursor_col = 0;
	bool dense = (ctx->flow == CSS_GRID_AUTO_FLOW_ROW_DENSE);

	if (ctx->flow == CSS_GRID_AUTO_FLOW_COLUMN ||
			ctx->flow == CSS_GRID_AUTO_FLOW_COLUMN_DENSE)
		return grid_place_items_column(ctx, auto_rows);

	/* Pass 1: items with definite positions on both axes. */
	for (i = 0; i < ctx->n_items; i++) {
		struct grid_item *it = &ctx->item[i];

		if (it->want_col <= 0 || it->want_row <= 0)
			continue;

		it->col = it->want_col - 1;
		it->col_span = it->want_col_span;
		it->row = it->want_row - 1;
		it->row_span = it->want_row_span;

		if (it->col >= ctx->n_cols)
			it->col = ctx->n_cols - 1;
		if (it->col + it->col_span > ctx->n_cols)
			it->col_span = ctx->n_cols - it->col;

		if (!grid_ensure_rows(ctx, auto_rows,
				it->row + it->row_span))
			return false;
		grid_area_mark(ctx, it->row, it->col,
				it->row_span, it->col_span);
	}

	/* Pass 2: items locked to a row, walking columns. */
	for (i = 0; i < ctx->n_items; i++) {
		struct grid_item *it = &ctx->item[i];
		int c;
		bool placed = false;

		if (it->want_row <= 0 || it->want_col > 0)
			continue;

		it->row = it->want_row - 1;
		it->row_span = it->want_row_span;
		it->col_span = it->want_col_span;
		if (it->col_span > ctx->n_cols)
			it->col_span = ctx->n_cols;

		if (!grid_ensure_rows(ctx, auto_rows,
				it->row + it->row_span))
			return false;

		for (c = 0; c + it->col_span <= ctx->n_cols; c++) {
			if (grid_area_free(ctx, it->row, c,
					it->row_span, it->col_span)) {
				placed = true;
				break;
			}
		}
		if (!placed)
			c = 0;	/* overflow: overlap at the start edge */

		it->col = c;
		grid_area_mark(ctx, it->row, it->col,
				it->row_span, it->col_span);
	}

	/* Pass 3: remaining items -- auto-placed, or column-locked with an
	 * auto row -- in document order sharing one placement cursor
	 * (CSS Grid 1 8.5 steps 3-4). A column-locked item placed out of
	 * band would jump ABOVE later auto items; hellomagazine's footer
	 * separator is a `grid-column: 1 / span 2` ::after that must land
	 * BELOW the auto-placed nav columns, not above them. */
	for (i = 0; i < ctx->n_items; i++) {
		struct grid_item *it = &ctx->item[i];
		int r, c;
		bool placed = false;
		int scan_row, scan_col;

		if (it->want_row > 0)
			continue;

		it->col_span = it->want_col_span;
		it->row_span = it->want_row_span;
		if (it->col_span > ctx->n_cols)
			it->col_span = ctx->n_cols;

		if (it->want_col > 0) {
			/* definite column: from the cursor row, first row
			 * where the area is free (advance a row if the
			 * cursor has already passed the column) */
			it->col = it->want_col - 1;
			if (it->col >= ctx->n_cols)
				it->col = ctx->n_cols - 1;
			if (it->col + it->col_span > ctx->n_cols)
				it->col_span = ctx->n_cols - it->col;

			scan_row = dense ? 0 : cursor_row;
			if (!dense && it->col < cursor_col)
				scan_row++;

			for (r = scan_row;
					r + it->row_span <= GRID_MAX_ROWS;
					r++) {
				if (!grid_ensure_rows(ctx, auto_rows,
						r + it->row_span))
					return false;
				if (grid_area_free(ctx, r, it->col,
						it->row_span, it->col_span))
					break;
			}
			if (r + it->row_span > GRID_MAX_ROWS)
				return false;

			it->row = r;
			grid_area_mark(ctx, r, it->col,
					it->row_span, it->col_span);

			if (!dense) {
				cursor_row = r;
				cursor_col = it->col + it->col_span;
				if (cursor_col >= ctx->n_cols)
					cursor_col = 0;
			}
			continue;
		}

		scan_row = dense ? 0 : cursor_row;
		scan_col = dense ? 0 : cursor_col;

		for (r = scan_row; r + it->row_span <= GRID_MAX_ROWS &&
				!placed; r++) {
			int c0 = (r == scan_row) ? scan_col : 0;

			if (!grid_ensure_rows(ctx, auto_rows,
					r + it->row_span))
				return false;

			for (c = c0; c + it->col_span <= ctx->n_cols; c++) {
				if (grid_area_free(ctx, r, c,
						it->row_span, it->col_span)) {
					placed = true;
					break;
				}
			}
		}
		if (!placed)
			return false;
		r--;	/* undo loop increment */

		it->row = r;
		it->col = c;
		grid_area_mark(ctx, r, c, it->row_span, it->col_span);

		if (!dense) {
			cursor_row = r;
			cursor_col = c + it->col_span;
			if (cursor_col >= ctx->n_cols) {
				cursor_col = 0;
				cursor_row = r;	/* next item rescans row */
			}
		}
	}

	if (ctx->n_rows == 0) {
		/* no items: still one row so the maths below hold */
		if (!grid_ensure_rows(ctx, auto_rows, 1))
			return false;
	}

	return true;
}

/* ------------------------------------------------------------------ */
/* Track sizing (CSS Grid 1, 11, simplified)                          */
/* ------------------------------------------------------------------ */

/**
 * Initialise base and limit of every track from its breadths.
 */
static void grid_tracks_init(struct grid_track *tracks, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		struct grid_track *t = &tracks[i];

		switch (t->min.type) {
		case CSS_GRID_TRACK_LENGTH:
			t->base = t->min.px;
			break;
		default:
			/* auto / min-content / max-content / (fr as min is
			 * impossible): intrinsic, filled from items */
			t->base = 0;
			break;
		}

		switch (t->max.type) {
		case CSS_GRID_TRACK_LENGTH:
			t->limit = t->max.px;
			break;
		case CSS_GRID_TRACK_MIN_CONTENT:
			t->limit = 0;	/* grown by min-content contributions */
			break;
		case CSS_GRID_TRACK_FR:
		case CSS_GRID_TRACK_AUTO:
		case CSS_GRID_TRACK_MAX_CONTENT:
		default:
			t->limit = GRID_INF;
			break;
		}

		if (t->limit != GRID_INF && t->limit < t->base)
			t->limit = t->base;

		t->content = 0;
	}
}

static bool grid_track_min_is_intrinsic(const struct grid_track *t)
{
	return t->min.type != CSS_GRID_TRACK_LENGTH;
}

/**
 * Does this track's growth limit rise with its content?
 *
 * A `min-content` growth limit starts at zero and is raised by the items'
 * contributions (CSS Grid 1 12.4); it is not a fixed ceiling. Clamping a
 * base against the un-grown limit collapses the track -- which is what
 * flattened bbc.com's `grid-template-rows: min-content minmax(0, 1fr)`
 * blocks to nothing.
 */
static bool grid_track_limit_is_intrinsic(const struct grid_track *t)
{
	return t->max.type == CSS_GRID_TRACK_MIN_CONTENT ||
			t->max.type == CSS_GRID_TRACK_MAX_CONTENT ||
			t->max.type == CSS_GRID_TRACK_AUTO;
}

/**
 * How much more a row may take before it hits its growth limit.
 *
 * `content` holds the largest outer height of the items that sit in this row
 * ALONE, which for an `auto` row is its growth limit. A row with no such item
 * has no limit yet, and GRID_INF says so -- it can absorb a spanning item's
 * whole excess. A row with a fixed maximum is not a taker at all.
 */
static int grid_row_headroom(const struct grid_track *t)
{
	if (grid_track_limit_is_intrinsic(t) == false)
		return (t->limit != GRID_INF && t->limit > t->base) ?
				t->limit - t->base : 0;

	if (t->content <= 0)
		return GRID_INF;

	return (t->content > t->base) ? t->content - t->base : 0;
}

/**
 * How much a row may still grow towards its growth limit (CSS Grid 1 12.6).
 *
 * Unlike grid_row_headroom(), which answers "how much of a SPANNING item's
 * excess may this row take" and so reports no limit for a row holding nothing,
 * this is the maximize step's question: a row grows to its growth limit and no
 * further. An `auto`/`max-content` maximum has no finite `limit` -- the largest
 * item contribution, kept in `content`, is that limit.
 *
 * An `fr` maximum belongs to 12.7 and is not grown here.
 */
static int grid_row_growth_room(const struct grid_track *t)
{
	int limit;

	if (t->max.type == CSS_GRID_TRACK_FR)
		return 0;

	limit = grid_track_limit_is_intrinsic(t) ? t->content : t->limit;
	if (limit == GRID_INF)
		return 0;

	return (limit > t->base) ? limit - t->base : 0;
}

/**
 * Expand the flexible (fr) tracks to fill \a space (CSS Grid 1 11.7).
 *
 * An fr track's used size REPLACES its base size; it is not the base plus a
 * share of what is left over. The difference is the whole layout when a
 * flexible track has picked up an intrinsic contribution -- `1fr` is
 * `minmax(auto, 1fr)`, so any track holding content starts with a non-zero
 * base. Topping those bases up with an equal slice of the leftover keeps
 * the intrinsic differences between the tracks, and equal tracks come out
 * unequal: bbc.com's cards are `repeat(24, 1fr)` with the image at
 * `span 16` and the text at `span 8`, and over 1008px the text's
 * min-content bled into its 8 tracks and gave 591/417 instead of 672/336.
 *
 * So: freeze the inflexible tracks, divide the space they leave by the
 * flex factors, and hand each flexible track that much -- unless the result
 * is under its base, in which case the track is frozen at its base and the
 * rest re-share what remains (the spec's restart).
 *
 * Each track's slice is differenced from a RUNNING total rather than
 * computed on its own. Sizing every track independently as
 * `space * fr / total_fr` truncates once per track, and those truncations
 * are simply lost: `repeat(3, 1fr)` across 570px handed out 189px three
 * times and dropped the remaining 3px off the right-hand edge. Accumulating
 * the fraction and taking the difference of the rounded running totals
 * spends the space exactly, and rounding to nearest (rather than truncating)
 * keeps equal tracks equal -- 190/190/190, as other engines produce.
 *
 * When the fractions sum to less than one, only that share of the space is
 * used and the rest stays free (11.7.1).
 *
 * \param tracks  track array to size
 * \param n       number of tracks
 * \param space   space the track bases have to fill, gaps already deducted
 * \return total of every track's base afterwards
 */
static int grid_expand_flexible(struct grid_track *tracks, int n, int space)
{
	bool restart = true;
	int total = 0;
	int i;

	for (i = 0; i < n; i++)
		tracks[i].inflexible =
				(tracks[i].max.type != CSS_GRID_TRACK_FR);

	while (restart) {
		css_fixed total_fr = 0;
		css_fixed seen_fr = 0;
		css_fixed divisor;
		int leftover = space;
		int given = 0;

		restart = false;

		for (i = 0; i < n; i++) {
			if (tracks[i].inflexible)
				leftover -= tracks[i].base;
			else
				total_fr += tracks[i].max.fr;
		}

		if (total_fr <= 0 || leftover <= 0)
			break;

		divisor = (total_fr > F_1) ? total_fr : F_1;

		/* Freeze any track the fr size would shrink (11.7.1). */
		for (i = 0; i < n; i++) {
			struct grid_track *t = &tracks[i];
			int share;

			if (t->inflexible)
				continue;

			share = FIXTOINT(FMUL(INTTOFIX(leftover),
					FDIV(t->max.fr, divisor)) + (F_1 >> 1));
			if (share < t->base) {
				t->inflexible = true;
				restart = true;
			}
		}
		if (restart)
			continue;

		for (i = 0; i < n; i++) {
			struct grid_track *t = &tracks[i];
			int target;

			if (t->inflexible)
				continue;

			seen_fr += t->max.fr;

			/* + half a unit: round to nearest, not toward zero */
			target = FIXTOINT(FMUL(INTTOFIX(leftover),
					FDIV(seen_fr, divisor)) + (F_1 >> 1));
			if (target > leftover)
				target = leftover;
			if (target < given)
				target = given;

			t->base = target - given;
			given = target;
		}
	}

	for (i = 0; i < n; i++)
		total += tracks[i].base;

	return total;
}

/**
 * Column sizing: resolve intrinsic contributions, then distribute free
 * space to fr tracks and stretch auto tracks.
 */
static void grid_size_columns(struct grid_ctx *ctx)
{
	size_t i;
	int n = ctx->n_cols;
	int free_space, used = 0, gaps;
	int c;

	grid_tracks_init(ctx->col, n);

	/* auto-fit: a track from an auto-repeat that ends up holding no item
	 * collapses to a zero-sized fixed track (CSS Grid 1 7.2.3.2), and it
	 * has to happen BEFORE sizing, not after. Collapsing afterwards --
	 * which is what this did -- meant `repeat(auto-fit, minmax(60px,1fr))`
	 * over a 240px container sized four 1fr tracks at 60px each, then zeroed
	 * the two empty ones and left 120px of the container unclaimed: the two
	 * real columns stayed 60px wide instead of growing to 120px, so
	 * auto-fit behaved exactly like auto-fill. */
	for (c = 0; c < n; c++) {
		struct grid_track *t = &ctx->col[c];
		bool occupied = false;

		if (!t->collapsed)
			continue;

		for (i = 0; i < ctx->n_items; i++) {
			const struct grid_item *it = &ctx->item[i];

			if (it->col <= c && c < it->col + it->col_span) {
				occupied = true;
				break;
			}
		}
		if (occupied)
			continue;

		t->min.type = CSS_GRID_TRACK_LENGTH;
		t->min.px = 0;
		t->max.type = CSS_GRID_TRACK_LENGTH;
		t->max.px = 0;
		t->base = 0;
		t->limit = 0;
		t->content = 0;
	}

	/* Intrinsic contributions from single-track items. */
	for (i = 0; i < ctx->n_items; i++) {
		const struct grid_item *it = &ctx->item[i];
		struct grid_track *t;

		if (it->col_span != 1)
			continue;
		t = &ctx->col[it->col];

		if (grid_track_min_is_intrinsic(t)) {
			/* An `auto` minimum takes the item's minimum
			 * contribution (specified min-width caps it), but a
			 * `min-content` minimum takes the min-content
			 * contribution itself (CSS Grid 1 11.5) -- apple.com's
			 * `.tile-ctas` is `repeat(2, min-content)` over
			 * nowrap buttons whose `min-width: 26px` is far
			 * below the label. */
			int contrib;

			switch (t->min.type) {
			case CSS_GRID_TRACK_MAX_CONTENT:
				contrib = it->max_width;
				break;
			case CSS_GRID_TRACK_MIN_CONTENT:
				contrib = it->mc_width;
				break;
			default:
				contrib = it->min_width;
				break;
			}
			if (t->base < contrib)
				t->base = contrib;
		}
		if (t->max.type == CSS_GRID_TRACK_AUTO ||
				t->max.type == CSS_GRID_TRACK_MAX_CONTENT) {
			/* growth limit tracks the max-content size (kept in
			 * `limit` only when finite; AUTO/MAX_CONTENT limits
			 * are infinite, so remember the size the maximize
			 * step below grows the track to) */
			if (t->content < it->max_width)
				t->content = it->max_width;
		} else if (t->max.type == CSS_GRID_TRACK_MIN_CONTENT) {
			if (t->limit < it->mc_width)
				t->limit = it->mc_width;
		}
	}

	/* Spanning items: distribute the shortfall over the spanned
	 * intrinsic tracks equally (11.5.1, flattened).
	 *
	 * An item spanning a FLEXIBLE track is excluded from that and handled
	 * separately below (11.5 steps 3 and 4): its space belongs to the fr
	 * tracks, not to whatever inflexible track happens to sit beside
	 * them. bbc.com's `grid-template-columns: minmax(0, 1fr) auto` with
	 * a `promos` row spanning both is exactly this case -- the fr track's
	 * min sizing function is a fixed 0, so it is not intrinsic, and the
	 * whole min-content of the promo row landed in the `auto` track
	 * beside it. That froze the auto track at ~890px, left the fr track
	 * with the crumbs, and wrapped the section heading one word per
	 * line. */
	for (i = 0; i < ctx->n_items; i++) {
		const struct grid_item *it = &ctx->item[i];
		int have = 0, intrinsic = 0, shortfall, share;
		bool flexible = false;

		if (it->col_span <= 1)
			continue;

		for (c = it->col; c < it->col + it->col_span; c++) {
			have += ctx->col[c].base;
			if (grid_track_min_is_intrinsic(&ctx->col[c]))
				intrinsic++;
			if (ctx->col[c].max.type == CSS_GRID_TRACK_FR)
				flexible = true;
		}
		have += (it->col_span - 1) * ctx->col_gap;

		/* Crossing a flexible track, the item's automatic minimum
		 * is zero (css-grid-1 s6.6) -- only a declared min-width or
		 * width is left to raise the fr tracks, see
		 * grid_item_cap_min_contribution(). */
		shortfall = (flexible ? it->fr_min_width : it->min_width) -
				have;
		if (shortfall <= 0)
			continue;

		if (flexible) {
			/* 11.5 step 4: raise only the flexible tracks, in
			 * proportion to their flex factors. */
			css_fixed total_fr = 0;

			for (c = it->col; c < it->col + it->col_span; c++) {
				if (ctx->col[c].max.type == CSS_GRID_TRACK_FR)
					total_fr += ctx->col[c].max.fr;
			}
			if (total_fr <= 0)
				continue;

			for (c = it->col; c < it->col + it->col_span; c++) {
				struct grid_track *t = &ctx->col[c];
				int grow;

				if (t->max.type != CSS_GRID_TRACK_FR)
					continue;

				grow = FIXTOINT(FMUL(INTTOFIX(shortfall),
						FDIV(t->max.fr, total_fr)) +
						(F_1 >> 1));
				/* ADDED to the base: the shortfall is what the
				 * item still needs beyond the tracks' current
				 * sizes. Setting the base TO the share left a
				 * `min-width: 500px` item spanning `1fr 1fr`
				 * (20px cells) at 230/230 instead of Chrome's
				 * 250/250. */
				t->base += grow;
				if (t->limit != GRID_INF && t->limit < t->base)
					t->limit = t->base;
			}
			continue;
		}

		if (intrinsic == 0)
			continue;

		share = (shortfall + intrinsic - 1) / intrinsic;
		for (c = it->col; c < it->col + it->col_span; c++) {
			struct grid_track *t = &ctx->col[c];

			if (grid_track_min_is_intrinsic(t)) {
				t->base += share;
				if (t->limit != GRID_INF &&
						t->limit < t->base)
					t->limit = t->base;
			}
		}
	}

	/* Spanning items also contribute to the max-content sizes the
	 * maximize step aims at, on the same flattened equal-share basis --
	 * and with the same exclusion for items that cross a flexible track
	 * (11.5 step 3 covers the max-content contribution too).
	 *
	 * Without the exclusion the maximize step below, which runs first,
	 * hands the item's whole max-content to the `auto` track beside the
	 * fr one and leaves nothing for 11.7 to distribute. On bbc.com's
	 * `minmax(0, 1fr) auto` that put 662 of the 945px into an EMPTY `cta`
	 * column and left the section heading in a 283px one, wrapping
	 * "Things you need to know" over three lines. */
	for (i = 0; i < ctx->n_items; i++) {
		const struct grid_item *it = &ctx->item[i];
		int have = 0, growable = 0, shortfall, share;
		bool flexible = false;

		if (it->col_span <= 1)
			continue;

		for (c = it->col; c < it->col + it->col_span; c++) {
			struct grid_track *t = &ctx->col[c];
			int size = (t->content > t->base) ? t->content :
					t->base;

			have += size;
			if (t->max.type == CSS_GRID_TRACK_AUTO ||
					t->max.type ==
						CSS_GRID_TRACK_MAX_CONTENT)
				growable++;
			if (t->max.type == CSS_GRID_TRACK_FR)
				flexible = true;
		}

		if (flexible)
			continue;
		have += (it->col_span - 1) * ctx->col_gap;

		shortfall = it->max_width - have;
		if (shortfall <= 0 || growable == 0)
			continue;

		share = (shortfall + growable - 1) / growable;
		for (c = it->col; c < it->col + it->col_span; c++) {
			struct grid_track *t = &ctx->col[c];

			if (t->max.type == CSS_GRID_TRACK_AUTO ||
					t->max.type ==
						CSS_GRID_TRACK_MAX_CONTENT) {
				int size = (t->content > t->base) ?
						t->content : t->base;

				t->content = size + share;
			}
		}
	}

	/* Clamp bases to limits; count used space. */
	for (c = 0; c < n; c++) {
		struct grid_track *t = &ctx->col[c];

		if (t->limit != GRID_INF && t->base > t->limit)
			t->base = t->limit;
		used += t->base;
	}
	gaps = (n - 1) * ctx->col_gap;

	/* Maximize tracks (11.6) BEFORE the flexible tracks take the rest
	 * (11.7). An `auto` track's growth limit is its max-content size, and
	 * the spec grows it there while free space is still on the table; only
	 * what survives that goes to the `fr` tracks. Running the two in the
	 * other order let a single `1fr` track swallow everything and left
	 * every `auto` sibling at its min-content base: tomshardware's
	 * masthead is `minmax(25px, 1fr)` for the logo plus four autos, and
	 * the social-icon column came out at its 140px min-content instead of
	 * 167px, so the RSS link was squeezed to zero width, wrapped over
	 * three lines and made the whole row 63px tall inside a 60px bar --
	 * the icons then sat at the top of the bar while the centred `Sign in`
	 * and `Search` sat 21px lower. The `US Edition` selector collapsed to
	 * zero the same way.
	 *
	 * Equal shares, freezing each track as it reaches its max-content
	 * size, and never spending more than the free space there is. */
	free_space = ctx->content_width - gaps - used;
	while (free_space > 0) {
		int growable = 0;
		int share;

		for (c = 0; c < n; c++) {
			struct grid_track *t = &ctx->col[c];

			if ((t->max.type == CSS_GRID_TRACK_AUTO ||
					t->max.type ==
						CSS_GRID_TRACK_MAX_CONTENT) &&
					t->base < t->content)
				growable++;
		}
		if (growable == 0)
			break;

		share = free_space / growable;
		if (share == 0)
			share = 1;

		for (c = 0; c < n && free_space > 0; c++) {
			struct grid_track *t = &ctx->col[c];
			int grow;

			if (t->max.type != CSS_GRID_TRACK_AUTO &&
					t->max.type !=
						CSS_GRID_TRACK_MAX_CONTENT)
				continue;
			if (t->base >= t->content)
				continue;

			grow = t->content - t->base;
			if (grow > share)
				grow = share;
			if (grow > free_space)
				grow = free_space;

			t->base += grow;
			used += grow;
			free_space -= grow;
		}
	}

	/* Maximize tracks with a definite growth limit (11.6). A
	 * `minmax(0, 232px)` bar column sits at base 0 after the intrinsic
	 * pass above -- nothing about its content asks for width -- and it is
	 * this step that grows it, up to 232px or whatever free space there
	 * is.
	 *
	 * BEFORE 11.7, which is the order the spec gives and which only
	 * matters when a flexible track shares the grid: `fr` takes ALL the
	 * space the inflexible bases leave, so with the expansion first there
	 * was no free space left for this step and a bounded track never got
	 * off its base. weather.com's page grid is
	 * `minmax(0, 1fr) minmax(0, 340px)` -- the news sidebar came out
	 * 0px wide, its content spilling off the right edge of an 866px grid
	 * whose first column had taken 845 of it.
	 *
	 * The AUTO/MAX_CONTENT loop above stays ahead of both: its growth
	 * limits are max-content sizes rather than declared lengths, and the
	 * reason it must beat 11.7 is in the comment there. */
	while (free_space > 0) {
		int growable = 0;
		int share;

		for (c = 0; c < n; c++) {
			struct grid_track *t = &ctx->col[c];

			if (t->limit != GRID_INF && t->base < t->limit)
				growable++;
		}
		if (growable == 0)
			break;

		share = free_space / growable;
		if (share == 0)
			share = 1;

		for (c = 0; c < n && free_space > 0; c++) {
			struct grid_track *t = &ctx->col[c];
			int grow = share;

			if (t->limit == GRID_INF || t->base >= t->limit)
				continue;
			if (grow > t->limit - t->base)
				grow = t->limit - t->base;
			if (grow > free_space)
				grow = free_space;

			t->base += grow;
			used += grow;
			free_space -= grow;
		}
	}

	/* Expand flexible tracks (11.7) over the space the gaps leave. */
	if (ctx->content_width - gaps > 0)
		used = grid_expand_flexible(ctx->col, n,
				ctx->content_width - gaps);

	free_space = ctx->content_width - gaps - used;

	/* Stretch what is still free over the `auto`-max tracks (11.8).
	 *
	 * Only `auto` stretches. A `max-content` track's growth limit is its
	 * max-content size and 11.6 has already taken it there; growing it
	 * further -- which this step used to do, sharing the free space
	 * equally between every intrinsic track and every track with room
	 * below its limit -- widens a column past its content and starves the
	 * bounded ones. samsung.com's review rows are
	 * `max-content minmax(0,232px) auto`: the score column came out 78px
	 * wide for a 17px "5.0" while the bar it stole the space from was
	 * left at 61px of its 232. */
	if (free_space > 0) {
		int growable = 0;
		int share;

		for (c = 0; c < n; c++) {
			if (ctx->col[c].max.type == CSS_GRID_TRACK_AUTO)
				growable++;
		}

		if (growable > 0) {
			share = free_space / growable;

			for (c = 0; c < n && free_space > 0; c++) {
				struct grid_track *t = &ctx->col[c];
				int grow = share;

				if (t->max.type != CSS_GRID_TRACK_AUTO)
					continue;
				if (grow > free_space)
					grow = free_space;

				t->base += grow;
				free_space -= grow;
			}
		}
	}

	/* (auto-fit collapsing happens at the top of this function, before any
	 * sizing: see the comment there.) */

	/* Final positions. */
	{
		int x = 0;

		for (c = 0; c < n; c++) {
			ctx->col[c].pos = x;
			x += ctx->col[c].base;
			if (ctx->col[c].base > 0 || !ctx->col[c].collapsed)
				x += ctx->col_gap;
		}
	}
}

/**
 * Apply justify-content to the finished column positions.
 */
static void grid_justify_columns(struct grid_ctx *ctx)
{
	int n = ctx->n_cols;
	int total = 0, free_space, c;
	enum css_justify_content_e jc =
			lh__justify_content_position(
				css_computed_justify_content(ctx->grid->style));

	if (n == 0)
		return;

	total = ctx->col[n - 1].pos + ctx->col[n - 1].base;
	free_space = ctx->content_width - total;
	if (free_space <= 0)
		return;

	switch (jc) {
	case CSS_JUSTIFY_CONTENT_FLEX_END:
		for (c = 0; c < n; c++)
			ctx->col[c].pos += free_space;
		break;
	case CSS_JUSTIFY_CONTENT_CENTER:
		for (c = 0; c < n; c++)
			ctx->col[c].pos += free_space / 2;
		break;
	case CSS_JUSTIFY_CONTENT_SPACE_BETWEEN:
		if (n > 1) {
			for (c = 1; c < n; c++)
				ctx->col[c].pos +=
					free_space * c / (n - 1);
		}
		break;
	case CSS_JUSTIFY_CONTENT_SPACE_AROUND:
		for (c = 0; c < n; c++)
			ctx->col[c].pos += free_space * (2 * c + 1) / (2 * n);
		break;
	case CSS_JUSTIFY_CONTENT_SPACE_EVENLY:
		for (c = 0; c < n; c++)
			ctx->col[c].pos += free_space * (c + 1) / (n + 1);
		break;
	default:
		/* flex-start / normal / stretch: nothing */
		break;
	}
}

/* ------------------------------------------------------------------ */
/* Item layout and row sizing                                         */
/* ------------------------------------------------------------------ */

/**
 * Lay out one grid item's contents at its final width.
 */
/**
 * The column-axis alignment for one grid item.
 *
 * The item's own `justify-self` wins; `auto` -- its initial value -- defers
 * to the container's `justify-items`. `normal` behaves as `stretch` for grid
 * items (CSS Box Alignment 3 s4.2), which is also the initial behaviour.
 *
 * theguardian.com's masthead is what needs the per-item value: the logo and
 * the hamburger both span the full content columns and rely on
 * `justify-self: end` to sit at the right of that area. Taken from the
 * container (which says nothing) they stretched across all twelve columns
 * instead, and the hamburger's `position: relative; right: 354px` then
 * dragged it from the left edge to x=-325, off the page and over the nav.
 *
 * \param b  the item's box, or NULL to ask the container only
 */
static enum css_justify_items_e grid_justify_items_for(
		const struct grid_ctx *ctx, const struct box *b)
{
	uint8_t v;

	if (b != NULL && b->style != NULL) {
		/* In a left-to-right box `self-start` and `left` ARE `start`,
		 * and `self-end` and `right` ARE `end`; a baseline between
		 * grid items is not computed here and takes the start edge.
		 * The `safe` qualifier is masked off -- see
		 * lh__align_is_safe() -- and applied below where the item's
		 * free space in the area is known. */
		switch (css_computed_justify_self(b->style) &
				CSS_ALIGN_POSITION_MASK) {
		case CSS_JUSTIFY_SELF_CENTER:
			return CSS_JUSTIFY_ITEMS_CENTER;
		case CSS_JUSTIFY_SELF_START:
		case CSS_JUSTIFY_SELF_SELF_START:
		case CSS_JUSTIFY_SELF_LEFT:
		case CSS_JUSTIFY_SELF_BASELINE:
		case CSS_JUSTIFY_SELF_LAST_BASELINE:
			return CSS_JUSTIFY_ITEMS_START;
		case CSS_JUSTIFY_SELF_END:
		case CSS_JUSTIFY_SELF_SELF_END:
		case CSS_JUSTIFY_SELF_RIGHT:
			return CSS_JUSTIFY_ITEMS_END;
		case CSS_JUSTIFY_SELF_FLEX_START:
			return CSS_JUSTIFY_ITEMS_FLEX_START;
		case CSS_JUSTIFY_SELF_FLEX_END:
			return CSS_JUSTIFY_ITEMS_FLEX_END;
		case CSS_JUSTIFY_SELF_STRETCH:
			return CSS_JUSTIFY_ITEMS_STRETCH;
		default:
			/* auto / normal / inherit: ask the container. */
			break;
		}
	}

	if (ctx->grid->style == NULL)
		return CSS_JUSTIFY_ITEMS_STRETCH;

	v = css_computed_justify_items(ctx->grid->style);

	switch (v & CSS_ALIGN_POSITION_MASK) {
	case CSS_JUSTIFY_ITEMS_CENTER:
	case CSS_JUSTIFY_ITEMS_LEGACY_CENTER:
		return CSS_JUSTIFY_ITEMS_CENTER;
	case CSS_JUSTIFY_ITEMS_START:
	case CSS_JUSTIFY_ITEMS_SELF_START:
	case CSS_JUSTIFY_ITEMS_LEFT:
	case CSS_JUSTIFY_ITEMS_LEGACY_LEFT:
	case CSS_JUSTIFY_ITEMS_BASELINE:
	case CSS_JUSTIFY_ITEMS_LAST_BASELINE:
		return CSS_JUSTIFY_ITEMS_START;
	case CSS_JUSTIFY_ITEMS_END:
	case CSS_JUSTIFY_ITEMS_SELF_END:
	case CSS_JUSTIFY_ITEMS_RIGHT:
	case CSS_JUSTIFY_ITEMS_LEGACY_RIGHT:
		return CSS_JUSTIFY_ITEMS_END;
	case CSS_JUSTIFY_ITEMS_FLEX_START:
		return CSS_JUSTIFY_ITEMS_FLEX_START;
	case CSS_JUSTIFY_ITEMS_FLEX_END:
		return CSS_JUSTIFY_ITEMS_FLEX_END;
	default:
		/* normal, stretch and a bare `legacy` all stretch the item to
		 * fill its area, which is the initial behaviour. */
		return CSS_JUSTIFY_ITEMS_STRETCH;
	}
}

static bool grid_layout_item_inner(struct grid_ctx *ctx, struct grid_item *it,
		int available_width);

/* The same subtree-layout memo layout_flex_item() carries, for the same
 * disease: a grid item is laid out up to three times per container pass
 * (measure, percentage-height resolve, stretch), the parent does the same
 * to this container, and the layouts per box multiply at every nesting
 * level. The memo records the inputs of the LAST layout actually applied
 * to the subtree plus the w/h it produced; a repeat request with identical
 * inputs restores the outputs and skips the walk, and any layout at
 * different inputs updates the memo so an older key can never false-hit.
 * The box fields and the pass generation are shared with the flex memo --
 * a box has one parent, so one memo: whichever container lays it out owns
 * the entry. */
static bool grid_layout_item(struct grid_ctx *ctx, struct grid_item *it,
		int available_width)
{
	struct box *b = it->box;
	int w_in = b->width;
	int h_in = b->height;
	bool success;

	if (b->flex_memo_gen == layout_flex__memo_gen &&
			b->flex_memo_avail == available_width &&
			b->flex_memo_w_in == w_in &&
			b->flex_memo_h_in == h_in) {
		b->width = b->flex_memo_w_out;
		b->height = b->flex_memo_h_out;
		nsk_prof_count(NSK_PROF_GRID_MEMO);
		return true;
	}

	success = grid_layout_item_inner(ctx, it, available_width);

	/* Laying the subtree out runs layout_find_dimensions() over the item
	 * again, which puts back the AUTO its margins were declared with --
	 * and grid_position_items() then adds AUTO (INT_MIN) to a coordinate.
	 * xe.com's "Historical currency rates" mock-up is `m-auto` and landed
	 * at x=-2147483616, y=-2147483423: the card painted, the picture in it
	 * did not. Re-zero here so no caller can ever see one; the sides that
	 * were auto are remembered in it->auto_margin. */
	{
		int j;

		for (j = 0; j < 4; j++)
			if (b->margin[j] == AUTO)
				b->margin[j] = 0;
	}

	if (success) {
		b->flex_memo_gen = layout_flex__memo_gen;
		b->flex_memo_avail = available_width;
		b->flex_memo_w_in = w_in;
		b->flex_memo_h_in = h_in;
		b->flex_memo_w_out = b->width;
		b->flex_memo_h_out = b->height;
	} else {
		b->flex_memo_gen = 0;
	}
	return success;
}

static bool grid_layout_item_inner(struct grid_ctx *ctx, struct grid_item *it,
		int available_width)
{
	struct box *b = it->box;
	bool success;

	switch (b->type) {
	case BOX_BLOCK:
		success = layout_block_context(b, -1, ctx->content);
		break;
	case BOX_TABLE:
		b->float_container = b->parent;
		success = layout_table(b, available_width, ctx->content);
		b->float_container = NULL;
		break;
	case BOX_FLEX:
		b->float_container = b->parent;
		success = layout_flex(b, available_width, ctx->content);
		b->float_container = NULL;
		break;
	case BOX_GRID:
		b->float_container = b->parent;
		success = layout_grid(b, available_width, ctx->content);
		b->float_container = NULL;
		break;
	default:
		/* Not a box type a grid item may have. box_construct_element()
		 * blockifies every in-flow child of a grid container and
		 * box_normalise_flex() wraps whatever is left, so this is a
		 * construction bug -- but killing the browser on the page the
		 * user is reading is not the way to report one. Same recovery
		 * and same FLEXSTRAY line as the flex side (layout_flex.c):
		 * lay the inline-level containers out through the block-level
		 * equivalent blockification would have produced, and leave
		 * anything with no sound grid layout at zero. */
		success = layout_flex__item_stray_box(b, ctx->content,
						      available_width);
		break;
	}

	return success;
}

/**
 * Clamp an item's used width to its own min-width/max-width.
 *
 * Both limits come from layout_find_dimensions(), already resolved against
 * the grid's content width and already adjusted for box-sizing, so this is
 * the plain min/max clamp CSS 2.1 10.4 describes -- max first, then min.
 */
static void grid_clamp_width(struct box *b, const struct grid_item *it)
{
	if (b->width == AUTO)
		return;

	if (it->lim_max_width >= 0 && b->width > it->lim_max_width)
		b->width = it->lim_max_width;

	if (b->width < it->lim_min_width)
		b->width = it->lim_min_width;
}

/**
 * Does the item's width depend on the size of its grid area?
 *
 * A percentage width on a grid item resolves against the item's grid area,
 * which is not known until the tracks have been sized (CSS Grid 1 s7.1).
 * calc() counts too when it carries a percentage part.
 */
static bool grid_item_width_is_pct(const struct box *b)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	if (css_computed_width(b->style, &value, &unit) != CSS_WIDTH_SET)
		return false;

	if (unit == CSS_UNIT_PCT || unit == CSS_UNIT_CQW)
		return true;

	if (unit == CSS_UNIT_CALC || unit == CSS_UNIT_CALC_CQW) {
		css_fixed px = 0, pct = 0;

		if (css_unit_calc_parts(value, &px, &pct) == CSS_OK)
			return pct != 0;
	}

	return false;
}

/**
 * As grid_item_width_is_pct(), for the item's height.
 */
static bool grid_item_height_is_pct(const struct box *b)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	if (b->style == NULL ||
	    css_computed_height(b->style, &value, &unit) != CSS_HEIGHT_SET)
		return false;

	if (unit == CSS_UNIT_PCT)
		return true;

	if (unit == CSS_UNIT_CALC) {
		css_fixed px = 0, pct = 0;

		if (css_unit_calc_parts(value, &px, &pct) == CSS_OK)
			return pct != 0;
	}

	return false;
}

/**
 * Cap an item's minimum track contribution per css-sizing-3 s5.2.
 *
 * The content-derived minimum (box->min_width) is the item's AUTOMATIC
 * minimum size, and that only applies while `min-width` computes to auto
 * on a box whose overflow is visible:
 *
 * - A definite `min-width` IS the item's minimum contribution --
 *   including the `min-width: 0` idiom that exists precisely to let a
 *   grid item shrink below its content.  gitea's repo home is the case:
 *   `grid-template-columns: auto 280px` with
 *   `.repo-home-filelist { min-width: 0 }`.  The file list's min-content
 *   is 985px (a `white-space: nowrap` commit summary), so the auto track
 *   could not shrink and the page reported a 1280px minimum in a 997px
 *   viewport -- the sidebar hung 300px off the right edge.
 *
 * - A scroll container's automatic minimum is ZERO, its content being
 *   clipped or scrolled rather than a floor.  The same gitea page again:
 *   the file table is `grid-template-columns: 2fr 3fr auto` and its name
 *   and commit-message cells are `white-space: nowrap; overflow: hidden`,
 *   so without this the fr tracks were floored at the full text width and
 *   the table ran 300px past its own grid area, under the sidebar.  The
 *   overflow set matches layout_flex__min_main_is_scroll().
 *
 * - An item that SPANS a flexible track has an automatic minimum of ZERO
 *   too, whatever its overflow (css-grid-1 s6.6: the content-based minimum
 *   applies only when "if it spans more than one track in that axis, none
 *   of those tracks are flexible").  That is `span_fr`.  gitea's "Latest
 *   commit" bar is a `display: flex` row spanning the file table's
 *   `2fr 3fr auto`, and its clipping nowrap commit summary made the bar's
 *   min-content 832px; the flex container used to hide that by zeroing a
 *   scroll container's contribution (layout_minmax_flex_contribution()),
 *   which broke consent.google.com's language menu -- the rule belongs
 *   here.  Chrome: `grid-template-columns: 1fr 1fr; width: min-content`
 *   around an item spanning both with 435px of nowrap text is 14px wide
 *   (the "x"/"y" cells), and a definite 300px grid keeps 150/150; only a
 *   declared `min-width: 500px` on the spanning item widens the tracks to
 *   250/250.
 *
 * A percentage minimum resolves against the grid area, which is exactly
 * what is being sized here, so it is left as auto.
 *
 * layout.c deliberately keeps these rules out of box->min_width itself
 * (see the notes in layout_minmax_block(): the value doubles as the
 * min-content contribution to non-grid/flex ancestors), so each grid
 * item applies them here, as layout_flex.c does for flex items.
 *
 * \param b        the item
 * \param ulc      unit length context
 * \param delta    the item's margin/border/padding, to make the capped
 *                 contribution an OUTER one (0 in the min/max-width pass,
 *                 where the box's own mbp has not been resolved yet)
 * \param span_fr  cap for the case where the item crosses a flexible
 *                 track: the automatic minimum is zero regardless of
 *                 overflow
 * \param min      the item's outer minimum contribution, lowered in place
 */
static void grid_item_cap_min_contribution(const struct box *b,
		const css_unit_ctx *ulc, int delta, bool span_fr, int *min)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t min_type;
	int val;

	if (b->style == NULL)
		return;

	min_type = css_computed_min_width(b->style, &value, &unit);

	if (min_type == CSS_MIN_WIDTH_SET) {
		if (nscss_len_is_relative_to_box(unit))
			return;

		val = nscss_px_trunc(css_unit_len2device_px(b->style, ulc,
				value, unit));
	} else {
		enum css_overflow_e ox = box_used_overflow_x(b);

		if (ox == CSS_OVERFLOW_VISIBLE && !span_fr)
			return;

		val = 0;
	}

	val += delta;
	if (val < 0)
		val = 0;

	if (*min > val)
		*min = val;
}


/**
 * The item's minimum contribution on the ROW axis, per css-sizing-3 s5.2.
 *
 * The height half of grid_item_cap_min_contribution(): the content height is
 * the item's AUTOMATIC minimum size, and that only applies while `min-height`
 * computes to auto on a box whose overflow is visible. A definite
 * `min-height` IS the minimum contribution, and a scroll container's is zero
 * -- its content is clipped or scrolled, not a floor.
 *
 * This is what the collapse-by-`0fr` idiom is built on: an element animated
 * open with `grid-template-rows: 0fr -> 1fr` puts `overflow: hidden` on the
 * single item precisely so the flexible row may size to nothing. Without the
 * rule the row was floored at the item's full height and the panel was always
 * open -- kolibrios.org's download page showed both "Which to choose?" and
 * "Flagged by antivirus?" expanded.
 *
 * \param b      the item
 * \param ulc    unit length context
 * \param delta  the item's margin/border/padding, to make the contribution
 *               an outer one
 * \param min    the item's outer minimum contribution, lowered in place
 */
static void grid_item_cap_min_contribution_h(const struct box *b,
		const css_unit_ctx *ulc, int delta, int *min)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	int val;

	if (b->style == NULL)
		return;

	if (css_computed_min_height(b->style, &value, &unit) ==
			CSS_MIN_HEIGHT_SET) {
		if (nscss_len_is_relative_to_box(unit))
			return;

		val = nscss_px_trunc(css_unit_len2device_px(b->style, ulc,
				value, unit));
	} else {
		if (box_used_overflow_y(b) == CSS_OVERFLOW_VISIBLE)
			return;

		val = 0;
	}

	val += delta;
	if (val < 0)
		val = 0;

	if (*min > val)
		*min = val;
}


/**
 * Clamp a grid item's resolved height by its own min/max-height.
 *
 * The item's height is resolved against its grid area (and its contents are
 * then laid out against it), but layout_find_dimensions() was not asked for
 * the height limits at that point -- layout_apply_minmax_height() only gets
 * to them once the item's descendants have already been laid out against the
 * unclamped height.  bing.com's search box is the case in point: the
 * magnifier's <label> is `height: 100%; max-height: 24px` in the search
 * form's grid row, so every SVG inside it took `height: 100%` of the
 * unclamped height and came out 637px tall, scattered down the page.
 *
 * \param b       the item
 * \param area_w  the item's area width, the basis for box-sizing
 * \param area_h  the item's area height, the basis for percentages
 */
static void grid_clamp_height(struct grid_ctx *ctx, struct box *b,
		int area_w, int area_h)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	int lim;

	if (b->height == AUTO || b->style == NULL)
		return;

	if (css_computed_max_height(b->style, &value, &unit) ==
			CSS_MAX_HEIGHT_SET) {
		lim = nscss_len2px_pct(b->style, ctx->unit_len_ctx, value,
				unit, nscss_len_basis_is_inline(unit) ?
					area_w : area_h);
		layout_handle_box_sizing(ctx->unit_len_ctx, b, area_w, false,
				&lim);
		if (lim >= 0 && b->height > lim)
			b->height = lim;
	}

	value = 0;
	unit = CSS_UNIT_PX;

	if (ns_computed_min_height(b->style, &value, &unit) ==
			CSS_MIN_HEIGHT_SET) {
		lim = nscss_len2px_pct(b->style, ctx->unit_len_ctx, value,
				unit, nscss_len_basis_is_inline(unit) ?
					area_w : area_h);
		layout_handle_box_sizing(ctx->unit_len_ctx, b, area_w, false,
				&lim);
		if (lim > 0 && b->height < lim)
			b->height = lim;
	}

	if (b->height < 0)
		b->height = 0;
}

/**
 * Does every row this item spans have a sizing function fixed in advance?
 *
 * A percentage height resolves against the grid area only when that area is
 * definite; against a content-sized row it would be circular, and CSS says to
 * treat it as auto (CSS Grid 1 s7.1).
 */
static bool grid_item_rows_are_definite(const struct grid_ctx *ctx,
		const struct grid_item *it)
{
	int r;

	for (r = it->row; r < it->row + it->row_span; r++) {
		if (r >= ctx->n_rows)
			return false;
		if (ctx->row[r].min.type != CSS_GRID_TRACK_LENGTH ||
		    ctx->row[r].max.type != CSS_GRID_TRACK_LENGTH)
			return false;
	}

	return it->row_span > 0;
}

/**
 * Resolve an area-relative width now that the item's area width is known.
 */
static void grid_resolve_pct_width(const struct grid_ctx *ctx,
		struct box *b, int area_w)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	if (css_computed_width(b->style, &value, &unit) != CSS_WIDTH_SET)
		return;

	b->width = nscss_len2px_pct(b->style, ctx->unit_len_ctx,
			value, unit, area_w);

	layout_handle_box_sizing(ctx->unit_len_ctx, b, area_w, true, &b->width);

	if (b->width < 0)
		b->width = 0;
}

/**
 * The horizontal space an item's area spans, gaps included.
 */
static int grid_area_width(const struct grid_ctx *ctx,
		const struct grid_item *it)
{
	int w = 0, c;

	for (c = it->col; c < it->col + it->col_span; c++)
		w += ctx->col[c].base;
	w += (it->col_span - 1) * ctx->col_gap;

	return w;
}

/**
 * Size and lay out every item, then resolve row heights from the results.
 */
static bool grid_layout_items_and_rows(struct grid_ctx *ctx)
{
	size_t i;
	int r;

	grid_tracks_init(ctx->row, ctx->n_rows);

	for (i = 0; i < ctx->n_items; i++) {
		struct grid_item *it = &ctx->item[i];
		struct box *b = it->box;
		int area_w = grid_area_width(ctx, it);
		int inner_w;

		/* An area-relative width could only be resolved once the
		 * tracks were sized; do it now, before the stretch below
		 * sees an AUTO that isn't one. */
		if (it->pct_width) {
			grid_resolve_pct_width(ctx, b, area_w);
			grid_clamp_width(b, it);
		}

		/* Stretch (the initial justify-items) fills the area unless
		 * the item declares its own width. Any other alignment sizes
		 * the item to its max-content instead -- there has to be
		 * slack in the area for the alignment to move it into. */
		if (b->width == AUTO) {
			inner_w = area_w - lh__delta_outer_width(b);
			if (inner_w < 0)
				inner_w = 0;

			if (grid_justify_items_for(ctx, b) !=
					CSS_JUSTIFY_ITEMS_STRETCH) {
				int fit = it->max_width -
						lh__delta_outer_width(b);

				if (fit >= 0 && fit < inner_w)
					inner_w = fit;
			}

			b->width = inner_w;

			/* Stretching is still subject to the item's own
			 * limits. */
			grid_clamp_width(b, it);
		}

		/* A declared `aspect-ratio` gives an auto height from the width
		 * the columns have just settled (css-sizing-4 4.1). The block
		 * path does this in layout_block_find_dimensions() and a flex
		 * item has its own copy; a grid item goes through neither, and
		 * layout_find_dimensions() above ran while the width was still
		 * auto. tests/macsurf/layout_survival.html S3: 16/9 cards one
		 * text line tall.
		 *
		 * The ratio is a preferred size, not a cap: with visible
		 * overflow the automatic minimum keeps the content height. */
		if (b->height == AUTO && b->width > 0 &&
				lh__box_is_object(b) == false) {
			int ar_num = 0, ar_den = 0;

			if (lh__box_declared_ratio(b, &ar_num, &ar_den)) {
				int want = (int) (((int64_t) b->width * ar_den) /
						ar_num);

				if (box_used_overflow_y(b) ==
						CSS_OVERFLOW_VISIBLE) {
					if (!grid_layout_item(ctx, it, b->width))
						return false;
					if (b->height < want)
						b->height = want;
				} else {
					b->height = want;
				}
			}
		}

		if (!grid_layout_item(ctx, it, b->width))
			return false;

		/* A scrolling item needs room for its own scrollbar, and this
		 * is the only place it can get it: the reservation normally
		 * happens in layout_block_context()'s walk, which never sees a
		 * grid item -- grid_layout_item() lays it out directly.  Do it
		 * before the row contribution below so the row is sized with
		 * the bar included.  bbc.com's "Recommended today" rail is an
		 * `overflow-x: scroll` flex row sitting in a grid section;
		 * without this its bar was painted over the bottom of the
		 * cards. */
		switch (b->type) {
		case BOX_BLOCK:
		case BOX_FLEX:
		case BOX_GRID:
			layout_block_add_scrollbar(b, BOTTOM);
			break;
		default:
			break;
		}

		/* Row contributions. */
		{
			int outer_h = b->height + lh__delta_outer_height(b);

			if (it->row_span == 1) {
				struct grid_track *t = &ctx->row[it->row];
				int min_h = outer_h;

				/* An intrinsic minimum takes the item's MINIMUM
				 * contribution, which is not its height when the
				 * item clips its own overflow.
				 *
				 * Against an indefinite grid height the base is
				 * irrelevant either way -- the maximize step has
				 * infinite free space and takes every `auto` row
				 * back up to `content` -- so only a flexible row,
				 * whose base 11.7 sizes from and never grows,
				 * used to ask for the cap.
				 *
				 * Against a DEFINITE one it decides the whole
				 * layout: the maximize step may only share out
				 * `height - bases`, so a base pinned to the
				 * item's full content height leaves no free
				 * space and the row overflows its container by
				 * exactly the amount that should have become a
				 * scrollbar. chatgpt.com's answer is the case in
				 * point: `<main>` and `.wm-desktop-layout` are
				 * both `height: 100vb; overflow: hidden`, the
				 * single implicit row held a 943px conversation
				 * in a 637px viewport, and `.wm-app-threadViewport`
				 * -- `height: 100%; overflow-y: auto` -- resolved
				 * its 100% against 943 and so never had anything
				 * to scroll. Chrome sizes the same row at 637:
				 * both items clip, so their minimum contribution
				 * is zero and the track stops at the container.
				 *
				 * Kept to items that CLIP: one whose overflow
				 * is visible has to keep its content height in
				 * the base, or a short definite grid squashes
				 * it -- the row is the only thing holding it up.
				 */
				if (t->max.type == CSS_GRID_TRACK_FR ||
						(ctx->grid->height != AUTO &&
						 ctx->grid->height > 0 &&
						 box_used_overflow_y(b) !=
							CSS_OVERFLOW_VISIBLE))
					grid_item_cap_min_contribution_h(b,
						ctx->unit_len_ctx,
						lh__delta_outer_height(b),
						&min_h);

				if (t->content < outer_h)
					t->content = outer_h;
				if (grid_track_min_is_intrinsic(t) &&
						t->base < min_h)
					t->base = min_h;
				if (grid_track_limit_is_intrinsic(t) &&
						t->limit != GRID_INF &&
						t->limit < outer_h)
					t->limit = outer_h;
			}
		}
	}

	/* Spanning items: widen the spanned intrinsic rows, growth limits
	 * first (see the comment on the distribution below). */
	for (i = 0; i < ctx->n_items; i++) {
		const struct grid_item *it = &ctx->item[i];
		struct box *b = it->box;
		int have = 0, intrinsic = 0, flexible = 0, shortfall, share;
		int outer_h = b->height + lh__delta_outer_height(b);

		if (it->row_span <= 1)
			continue;

		for (r = it->row; r < it->row + it->row_span; r++) {
			have += ctx->row[r].base;
			if (ctx->row[r].max.type == CSS_GRID_TRACK_FR)
				flexible++;
			else if (grid_track_min_is_intrinsic(&ctx->row[r]))
				intrinsic++;
		}
		have += (it->row_span - 1) * ctx->row_gap;

		/* An item spanning a flexible row is not this step's business
		 * (CSS Grid 1 12.5): the flexible rows absorb its excess, and
		 * they are sized from it below. Sharing the excess out over the
		 * plain `auto` rows as well left git.kolibrios.org's repo
		 * sidebar with 408px of blank space between the description
		 * card and the "Languages" heading -- the `auto` row holding
		 * the card had been stretched to four times its content. */
		if (flexible > 0)
			continue;

		shortfall = outer_h - have;
		if (shortfall <= 0 || intrinsic == 0)
			continue;

		/* Growth limits come first (CSS Grid 1 12.5, "distribute
		 * extra space"): a row is filled only up to the max-content of
		 * the items that sit in it alone, and only once every spanned
		 * row is frozen does the leftover get shared out equally
		 * ("distribute space beyond growth limits"). A row with no
		 * items of its own has no such limit and takes the lot.
		 *
		 * Sharing equally from the start is what put 225px into
		 * redhat.com's footer heading row: `About Red Hat` and its
		 * paragraph span the heading row and the link-list row below
		 * it, and half of that 535px block landed on a row holding
		 * nothing but a 16px <h3>. Chrome gives the same grid
		 * `16.8px 221.9px`; we gave `225px 262px`, and the headings
		 * floated a row-height above their lists. */
		{
			int pass, left = shortfall;

			for (pass = 0; pass < 2 && left > 0; pass++) {
				int takers = 0;

				/* pass 0: rows that may still grow towards
				 * their growth limit; pass 1: all of them */
				for (r = it->row;
						r < it->row + it->row_span;
						r++) {
					struct grid_track *t = &ctx->row[r];

					if (grid_track_min_is_intrinsic(t) ==
							false)
						continue;
					if (pass == 0 &&
							grid_row_headroom(t) <= 0)
						continue;
					takers++;
				}
				if (takers == 0)
					continue;

				share = (left + takers - 1) / takers;

				for (r = it->row;
						r < it->row + it->row_span &&
						left > 0; r++) {
					struct grid_track *t = &ctx->row[r];
					int grow = share;
					int room;

					if (grid_track_min_is_intrinsic(t) ==
							false)
						continue;

					room = grid_row_headroom(t);
					if (pass == 0) {
						if (room <= 0)
							continue;
						if (room != GRID_INF &&
								grow > room)
							grow = room;
					}
					if (grow > left)
						grow = left;

					t->base += grow;
					left -= grow;

					if (grid_track_limit_is_intrinsic(t) &&
							t->limit != GRID_INF &&
							t->limit < t->base)
						t->limit = t->base;
				}
			}
		}
	}

	/* Maximize tracks (CSS Grid 1 12.6) -- the row-axis counterpart of the
	 * pass grid_size_columns() already runs on the column axis.
	 *
	 * A row whose MINIMUM is a fixed length takes no content contribution
	 * into its base above (only an intrinsic minimum does), so without this
	 * step `minmax(50px, auto)` stays 50px however tall its items are. Every
	 * section of paypal.com is `grid-template-rows: minmax(50px, auto);
	 * grid-auto-rows: minmax(50px, auto)`, and the whole page came out at
	 * 50px per row: a 1278px parallax image and the text beside it overlapped
	 * the next two sections, and the document was 4194px instead of ~14000.
	 *
	 * With an indefinite grid height the free space is infinite, so each row
	 * goes straight to its growth limit; with a definite one only what is
	 * actually free is shared out, equally and freezing each row as it
	 * reaches its limit -- the same shape as the column pass.
	 */
	{
		int free_space = GRID_INF;

		if (ctx->grid->height != AUTO && ctx->grid->height > 0) {
			int used = 0;
			int gaps = (ctx->n_rows - 1) * ctx->row_gap;

			for (r = 0; r < ctx->n_rows; r++)
				used += ctx->row[r].base;
			free_space = ctx->grid->height - gaps - used;
		}

		while (free_space > 0) {
			int growable = 0;
			int share;

			for (r = 0; r < ctx->n_rows; r++)
				if (grid_row_growth_room(&ctx->row[r]) > 0)
					growable++;
			if (growable == 0)
				break;

			share = (free_space == GRID_INF) ? GRID_INF :
					free_space / growable;
			if (share == 0)
				share = 1;

			for (r = 0; r < ctx->n_rows &&
					(free_space == GRID_INF || free_space > 0);
					r++) {
				struct grid_track *t = &ctx->row[r];
				int room = grid_row_growth_room(t);
				int grow = share;

				if (room <= 0)
					continue;
				if (grow > room)
					grow = room;
				if (free_space != GRID_INF && grow > free_space)
					grow = free_space;

				t->base += grow;
				if (free_space != GRID_INF)
					free_space -= grow;
			}

			/* Infinite free space: one pass takes every row to its
			 * growth limit, so there is nothing left to share. */
			if (free_space == GRID_INF)
				break;
		}
	}

	/* An `fr` row against an indefinite grid height (CSS Grid 1 11.7.1):
	 * there is no free space to divide, so the used flex fraction comes
	 * from the content instead -- the largest of each flexible row's own
	 * size over its factor, and of each spanning item's contribution over
	 * the factors it spans. Each fr row is then `fraction * factor`.
	 * Without this a `minmax(0, 1fr)` row stays at its 0px minimum, since
	 * a length minimum takes no content contributions. */
	if (ctx->grid->height == AUTO || ctx->grid->height <= 0) {
		css_fixed fraction = 0;
		bool have_fr = false;

		for (r = 0; r < ctx->n_rows; r++) {
			const struct grid_track *t = &ctx->row[r];
			css_fixed cand;
			int want;

			if (t->max.type != CSS_GRID_TRACK_FR)
				continue;

			have_fr = true;
			want = (t->content > t->base) ? t->content : t->base;
			/* A factor below 1 is not divided by (11.7.1). */
			cand = (t->max.fr > F_1) ?
					FDIV(INTTOFIX(want), t->max.fr) :
					INTTOFIX(want);
			if (cand > fraction)
				fraction = cand;
		}

		if (have_fr) {
			for (i = 0; i < ctx->n_items; i++) {
				const struct grid_item *it = &ctx->item[i];
				css_fixed sum = 0;
				int outer_h, spanned = 0, inflexible = 0;
				css_fixed cand;

				if (it->row_span <= 1)
					continue;

				for (r = it->row;
						r < it->row + it->row_span; r++) {
					if (ctx->row[r].max.type !=
							CSS_GRID_TRACK_FR) {
						inflexible += ctx->row[r].base;
						continue;
					}
					sum += ctx->row[r].max.fr;
					spanned++;
				}
				if (spanned == 0)
					continue;

				/* Only the space the inflexible rows leave over
				 * is the flexible rows' to share (11.7.1 step
				 * 2): the item's whole height is not theirs.
				 * git.kolibrios.org's repo page is
				 * `grid-template-rows: auto auto 1fr` with the
				 * file list spanning all three; charging the
				 * list's full height to the empty `1fr` row on
				 * top of the two sidebar rows left ~1.1k px of
				 * blank page above the footer. */
				outer_h = it->box->height +
						lh__delta_outer_height(it->box);
				outer_h -= (it->row_span - 1) * ctx->row_gap;
				outer_h -= inflexible;
				if (outer_h < 0)
					outer_h = 0;

				cand = (sum > F_1) ?
					FDIV(INTTOFIX(outer_h), sum) :
					INTTOFIX(outer_h);
				if (cand > fraction)
					fraction = cand;
			}

			for (r = 0; r < ctx->n_rows; r++) {
				struct grid_track *t = &ctx->row[r];
				int size;

				if (t->max.type != CSS_GRID_TRACK_FR)
					continue;

				size = FIXTOINT(FMUL(fraction, t->max.fr));
				if (size > t->base)
					t->base = size;
			}
		}
	}

	/* Clamp to limits. */
	for (r = 0; r < ctx->n_rows; r++) {
		struct grid_track *t = &ctx->row[r];

		if (t->limit != GRID_INF && t->base > t->limit)
			t->base = t->limit;
	}

	if (ctx->grid->height != AUTO && ctx->grid->height > 0) {
		/* Definite height: give fr rows their share of the surplus,
		 * and honour align-content stretch for auto rows. */
		int gaps = (ctx->n_rows - 1) * ctx->row_gap;

		if (ctx->grid->height - gaps > 0)
			grid_expand_flexible(ctx->row, ctx->n_rows,
					ctx->grid->height - gaps);
	}

	/* Row positions (align-content distribution). */
	{
		int y = 0;
		int total, free_space, used_height;
		enum css_align_content_e ac =
			lh__align_content_position(
				css_computed_align_content(ctx->grid->style));

		for (r = 0; r < ctx->n_rows; r++) {
			ctx->row[r].pos = y;
			y += ctx->row[r].base + ctx->row_gap;
		}
		total = (ctx->n_rows > 0) ?
			ctx->row[ctx->n_rows - 1].pos +
			ctx->row[ctx->n_rows - 1].base : 0;

		used_height = grid_used_height(ctx, total);

		if (used_height != AUTO) {
			free_space = used_height - total;

			if (free_space > 0) {
				int n = ctx->n_rows;

				switch (ac) {
				case CSS_ALIGN_CONTENT_FLEX_END:
					for (r = 0; r < n; r++)
						ctx->row[r].pos += free_space;
					break;
				case CSS_ALIGN_CONTENT_CENTER:
					for (r = 0; r < n; r++)
						ctx->row[r].pos +=
							free_space / 2;
					break;
				case CSS_ALIGN_CONTENT_SPACE_BETWEEN:
					if (n > 1)
						for (r = 1; r < n; r++)
							ctx->row[r].pos +=
							free_space * r /
								(n - 1);
					break;
				case CSS_ALIGN_CONTENT_SPACE_AROUND:
					for (r = 0; r < n; r++)
						ctx->row[r].pos += free_space *
							(2 * r + 1) / (2 * n);
					break;
				case CSS_ALIGN_CONTENT_SPACE_EVENLY:
					for (r = 0; r < n; r++)
						ctx->row[r].pos += free_space *
							(r + 1) / (n + 1);
					break;
				case CSS_ALIGN_CONTENT_STRETCH:
				default:
					/* stretch auto rows equally */
					{
						int stretchable = 0, share;

						for (r = 0; r < n; r++)
							if (ctx->row[r].max.type
								== CSS_GRID_TRACK_AUTO)
								stretchable++;
						if (stretchable == 0)
							break;
						share = free_space /
								stretchable;
						if (share <= 0)
							break;
						{
							int shift = 0;

							for (r = 0; r < n;
									r++) {
								ctx->row[r].pos
									+= shift;
								if (ctx->row[r]
									.max.type ==
									CSS_GRID_TRACK_AUTO) {
									ctx->row[r].base += share;
									shift += share;
								}
							}
						}
					}
					break;
				}
			}
		}
	}

	return true;
}

/**
 * Final positioning of items into their areas, with align-self on the row
 * axis.
 */
/**
 * Give each absolutely positioned child its grid area.
 *
 * CSS Grid 1 s9: an absolutely positioned child of a grid container is not a
 * grid item, but if the grid container is its containing block AND it names a
 * definite line on an axis, its containing block on that axis is the grid
 * AREA, not the container's padding box.  On an axis it leaves auto, the
 * padding box stands.
 *
 * The container has to be positioned for any of this to apply -- an unpositioned
 * grid is not the child's containing block at all, and s9.1 then puts the
 * static position at the container's content edge, which is what the fallback
 * in layout_grid() already writes.
 *
 * ebay.com's home banner is the case.  The slide is a 16-column `page-grid`
 * with the photo in columns 1-17 and the copy in an `absolute col-start-2
 * col-end-8` overlay.  Laid out against the whole 997px padding box the
 * overlay started at x=0 instead of x=62 and was 997px wide instead of ~374,
 * so the heading took one line instead of two and the white `Sign in` pill
 * landed on the white page margin to the left of the photo, invisible.
 *
 * \param ctx  grid layout context, with tracks sized and positioned
 */
static void grid_position_absolute_children(struct grid_ctx *ctx)
{
	struct box *grid = ctx->grid;
	struct box *b;

	if (grid->style == NULL ||
			css_computed_position(grid->style) ==
					CSS_POSITION_STATIC) {
		return;
	}

	for (b = grid->children; b != NULL; b = b->next) {
		int pos, span, i, end;

		if (b->style == NULL || !lh__box_is_absolute(b))
			continue;

		/* A fixed box is laid out against the viewport, whatever the
		 * grid says. */
		if (css_computed_position(b->style) != CSS_POSITION_ABSOLUTE)
			continue;

		grid_read_placement(ctx, b->style, true,
				ctx->n_explicit_cols, &pos, &span);
		if (pos > 0 && ctx->n_cols > 0) {
			int start = pos - 1;

			if (start >= ctx->n_cols)
				start = ctx->n_cols - 1;
			end = start + span;
			if (end > ctx->n_cols)
				end = ctx->n_cols;

			b->x = grid->padding[LEFT] + ctx->col[start].pos;
			b->grid_abs_w = (end - start - 1) * ctx->col_gap;
			for (i = start; i < end; i++)
				b->grid_abs_w += ctx->col[i].base;
			if (b->grid_abs_w < 0)
				b->grid_abs_w = 0;
		}

		grid_read_placement(ctx, b->style, false,
				ctx->n_explicit_rows, &pos, &span);
		if (pos > 0 && ctx->n_rows > 0) {
			int start = pos - 1;

			if (start >= ctx->n_rows)
				start = ctx->n_rows - 1;
			end = start + span;
			if (end > ctx->n_rows)
				end = ctx->n_rows;

			b->y = grid->padding[TOP] + ctx->row[start].pos;
			b->grid_abs_h = (end - start - 1) * ctx->row_gap;
			for (i = start; i < end; i++)
				b->grid_abs_h += ctx->row[i].base;
			if (b->grid_abs_h < 0)
				b->grid_abs_h = 0;
		}
	}
}


static bool grid_position_items(struct grid_ctx *ctx)
{
	size_t i;

	for (i = 0; i < ctx->n_items; i++) {
		struct grid_item *it = &ctx->item[i];
		struct box *b = it->box;
		int area_x = ctx->col[it->col].pos;
		int area_y = ctx->row[it->row].pos;
		int area_w = grid_area_width(ctx, it);
		int area_h;
		int outer_w = b->width + lh__delta_outer_width(b);
		int outer_h = b->height + lh__delta_outer_height(b);
		enum css_align_self_e align =
				lh__box_align_self(ctx->grid, b);
		int r;

		area_h = 0;
		for (r = it->row; r < it->row + it->row_span; r++)
			area_h += ctx->row[r].base;
		area_h += (it->row_span - 1) * ctx->row_gap;

		/* `normal` is `start`, not `stretch`, for an item with a
		 * preferred aspect ratio (CSS Grid 1 6.2): stretching it would
		 * throw the ratio away next to a taller neighbour. */
		if (align == CSS_ALIGN_SELF_STRETCH &&
				lh__box_is_object(b) == false &&
				(lh__box_align_self_raw(ctx->grid, b) &
				 CSS_ALIGN_POSITION_MASK) ==
					CSS_ALIGN_SELF_NORMAL) {
			int ar_num = 0, ar_den = 0;

			if (lh__box_declared_ratio(b, &ar_num, &ar_den))
				align = CSS_ALIGN_SELF_FLEX_START;
		}

		/* A percentage height resolves against the grid area, which
		 * only exists now.  layout_find_dimensions() was given an
		 * indefinite containing height and turned it into AUTO, and
		 * the stretch branch below then declined to touch it because
		 * the style DOES set a height -- so the item kept its content
		 * height and sat at the top of its row.  redhat.com's header
		 * is a 66px grid row whose hamburger and toolbar are
		 * `block-size: 100%` with the icons centred inside; both came
		 * out 50px tall and rode high above the logo. */
		if (it->pct_height && grid_item_rows_are_definite(ctx, it)) {
			css_fixed value = 0;
			css_unit unit = CSS_UNIT_PX;

			css_computed_height(b->style, &value, &unit);
			b->height = nscss_len2px_pct(b->style,
					ctx->unit_len_ctx, value, unit,
					area_h);
			/* box-sizing takes the WIDTH as its basis even on a
			 * height, since the margin/border/padding percentages
			 * it subtracts resolve against the inline axis. */
			layout_handle_box_sizing(ctx->unit_len_ctx, b, area_w,
					false, &b->height);
			if (b->height < 0)
				b->height = 0;

			grid_clamp_height(ctx, b, area_w, area_h);

			/* The height is definite now, so lay the contents out
			 * against it -- that is what carries `height: 100%`
			 * and `align-items: center` further down. */
			if (!grid_layout_item(ctx, it, b->width))
				return false;

			outer_h = b->height + lh__delta_outer_height(b);
		}

		/* Auto margins take the area's free space before any
		 * alignment does (CSS Grid 1 s10.2): both sides auto centres
		 * the item, one side auto pushes it the other way. The
		 * alignment switches below then find no slack left, which is
		 * what the spec asks for. */
		if (it->auto_margin[LEFT] || it->auto_margin[RIGHT]) {
			int slack = area_w - outer_w;

			if (slack > 0) {
				if (it->auto_margin[LEFT] &&
						it->auto_margin[RIGHT]) {
					b->margin[LEFT] += slack / 2;
					b->margin[RIGHT] += slack - slack / 2;
				} else if (it->auto_margin[LEFT]) {
					b->margin[LEFT] += slack;
				} else {
					b->margin[RIGHT] += slack;
				}
				outer_w = area_w;
			}
		}
		if (it->auto_margin[TOP] || it->auto_margin[BOTTOM]) {
			int slack = area_h - outer_h;

			if (slack > 0) {
				if (it->auto_margin[TOP] &&
						it->auto_margin[BOTTOM]) {
					b->margin[TOP] += slack / 2;
					b->margin[BOTTOM] += slack - slack / 2;
				} else if (it->auto_margin[TOP]) {
					b->margin[TOP] += slack;
				} else {
					b->margin[BOTTOM] += slack;
				}
				outer_h = area_h;
			}
		}

		/* Column axis: the item's justify-self, falling back to the
		 * container's justify-items. A stretched item already fills
		 * its area, so the offsets below are all zero for it. */
		b->x = ctx->grid->padding[LEFT] + area_x + b->margin[LEFT];

		switch (grid_justify_items_for(ctx, b)) {
		case CSS_JUSTIFY_ITEMS_CENTER:
			if (area_w > outer_w)
				b->x += (area_w - outer_w) / 2;
			break;
		case CSS_JUSTIFY_ITEMS_END:
		case CSS_JUSTIFY_ITEMS_FLEX_END:
			if (area_w > outer_w)
				b->x += area_w - outer_w;
			break;
		default:
			break;
		}

		/* Row axis. */
		switch (align) {
		case CSS_ALIGN_SELF_FLEX_END:
			b->y = ctx->grid->padding[TOP] + area_y +
				(area_h - outer_h) + b->margin[TOP];
			break;
		case CSS_ALIGN_SELF_CENTER:
			b->y = ctx->grid->padding[TOP] + area_y +
				(area_h - outer_h) / 2 + b->margin[TOP];
			break;
		case CSS_ALIGN_SELF_STRETCH: {
			css_fixed hv = 0;
			css_unit hu = CSS_UNIT_PX;
			bool height_is_auto;

			/* A percentage height the area could not resolve is
			 * `auto` (CSS Grid 1 s7.1, and the reason the block
			 * above skipped it), so stretch has to treat it as
			 * one. Reading only "does the style set a height"
			 * left such an item at its content height: xe.com's
			 * "money transfers made easy" panel is a two-column
			 * grid of auto rows whose picture is `lg:h-full`, so
			 * the photo stayed 367px tall in a 479px row and the
			 * navy block showed through beneath it. */
			height_is_auto = (b->style == NULL) ||
				css_computed_height(b->style, &hv, &hu) !=
					CSS_HEIGHT_SET ||
				(it->pct_height &&
				 grid_item_rows_are_definite(ctx, it) == false);

			/* Stretch SIZES the item to its area, which means
			 * shrinking it too -- but only as far as its own
			 * automatic minimum allows, so an item with visible
			 * overflow still keeps its content height and spills
			 * out of a short row rather than being squashed.
			 *
			 * An item that clips has no such floor, and that is
			 * the whole of the `grid-template-rows: 0fr` collapse:
			 * the row is zero, so the panel inside it is zero and
			 * its text is clipped away. */
			if (b->height + lh__delta_outer_height(b) > area_h &&
					height_is_auto) {
				int floor_h = b->height +
						lh__delta_outer_height(b);

				grid_item_cap_min_contribution_h(b,
						ctx->unit_len_ctx,
						lh__delta_outer_height(b),
						&floor_h);

				if (floor_h <= area_h) {
					bool ok;

					b->height = area_h -
						lh__delta_outer_height(b);
					if (b->height < 0)
						b->height = 0;
					grid_clamp_height(ctx, b, area_w,
							area_h);
					b->flags |= FLEX_HSTRETCH;
					ok = grid_layout_item(ctx, it,
							b->width);
					b->flags &= ~FLEX_HSTRETCH;
					if (ok == false)
						return false;

					outer_h = b->height +
						lh__delta_outer_height(b);
				}
			}

			/* stretch: fill the area when the height was auto */
			if (b->height + lh__delta_outer_height(b) < area_h &&
					height_is_auto) {
				bool ok;

				b->height = area_h -
						lh__delta_outer_height(b);
				grid_clamp_height(ctx, b, area_w, area_h);
				b->flags |= FLEX_HSTRETCH;

				/* The stretched height is definite (CSS Grid 1
				 * 6.6), so a `height: 100%` descendant resolves
				 * against it -- but only if the item's contents
				 * are laid out again now that the height is
				 * known.  bbc.com's hero puts a black
				 * `height:100%` panel in the column beside the
				 * image; without this relayout it kept its
				 * content height and the row background showed
				 * through below it. */
				ok = grid_layout_item(ctx, it, b->width);
				b->flags &= ~FLEX_HSTRETCH;
				if (ok == false)
					return false;

				outer_h = b->height + lh__delta_outer_height(b);
			}
		}
			/* fall through */
		default:
			b->y = ctx->grid->padding[TOP] + area_y +
				b->margin[TOP];
			break;
		}
	}

	return true;
}

/* ------------------------------------------------------------------ */
/* Entry point                                                     */
/* ------------------------------------------------------------------ */

static void grid_ctx_destroy(struct grid_ctx *ctx)
{
	free(ctx->col);
	free(ctx->row);
	free(ctx->item);
	free(ctx->occ);
}

/* exported function documented in html/layout_internal.h */
void layout_minmax_grid(struct box *grid, int *min_out, int *max_out,
		const html_content *content)
{
	struct grid_ctx ctx;
	const css_computed_grid_track *tmpl_cols = NULL;
	const css_computed_grid_track *tmpl_rows = NULL;
	int col_limit = 0, row_limit = 0;
	const css_computed_grid_track *auto_cols = NULL;
	const css_computed_grid_track *auto_rows = NULL;
	css_computed_grid_track *mc_tmpl = NULL;
	int *cmin = NULL, *cmax = NULL;
	struct box *b;
	size_t n_children = 0, i;
	int c, k, min = 0, max = 0, multicol;

	if (grid->style == NULL)
		return;

	/* Same stray-child repair the flex engine does, and for the same
	 * reason: a grid item that is not a block-level box has no sound
	 * layout here either. Before ctx.item is sized from the child
	 * count, which the wrap changes. */
	layout_flex__repair_items(grid, content);

	memset(&ctx, 0, sizeof(ctx));
	ctx.grid = grid;
	ctx.unit_len_ctx = &content->unit_len_ctx;
	/* The container's own width is exactly what is being worked out, so
	 * no percentage resolves here: -1 makes every percentage behave as
	 * auto, i.e. content sized. */
	ctx.content_width = -1;

	css_computed_grid_template_columns(grid->style, &tmpl_cols);
	if (tmpl_cols == NULL) {
		/* `grid-template-columns: subgrid`: take the parent's, cut
		 * down to the tracks this box spans there. */
		tmpl_cols = grid_subgrid_columns(grid);
		if (tmpl_cols != NULL)
			col_limit = grid_subgrid_span(grid, false,
					grid_track_count(tmpl_cols));
	}
	css_computed_grid_template_rows(grid->style, &tmpl_rows);
	if (tmpl_rows == NULL) {
		/* `grid-template-rows: subgrid`: take the parent's. */
		tmpl_rows = grid_subgrid_rows(grid);
		if (tmpl_rows != NULL)
			row_limit = grid_subgrid_span(grid, true,
					grid_track_count(tmpl_rows));
	}
	css_computed_grid_auto_columns(grid->style, &auto_cols);
	css_computed_grid_auto_rows(grid->style, &auto_rows);
	ctx.flow = css_computed_grid_auto_flow(grid->style);
	if (css_computed_grid_template_areas(grid->style, &ctx.areas) !=
			CSS_GRID_TEMPLATE_AREAS_SET)
		ctx.areas = NULL;

	ctx.col_gap = lh__gap_px(grid, false, ctx.unit_len_ctx);
	ctx.row_gap = lh__gap_px(grid, true, ctx.unit_len_ctx);

	multicol = grid_multicol_columns(&ctx, -1);
	if (multicol > 0) {
		mc_tmpl = grid_multicol_template(multicol);
		if (mc_tmpl == NULL)
			goto out;
		tmpl_cols = mc_tmpl;
		tmpl_rows = NULL;
		auto_cols = NULL;
		ctx.areas = NULL;
		ctx.flow = CSS_GRID_AUTO_FLOW_ROW;
		ctx.col_gap = grid_multicol_gap(&ctx);
		ctx.row_gap = 0;	/* multicol has no gap between rows */
	}

	ctx.auto_cols = auto_cols;
	ctx.col_pct_base = -1;

	ctx.n_explicit_cols = grid_build_explicit_tracks(&ctx, tmpl_cols,
			col_limit, -1, ctx.col_gap, &ctx.col, &ctx.n_cols);

	{
		struct grid_track *rt = NULL;
		int nrt = 0;

		ctx.n_explicit_rows = grid_build_explicit_tracks(&ctx,
				tmpl_rows, row_limit, -1, ctx.row_gap,
				&rt, &nrt);
		ctx.row = rt;
		ctx.n_rows = nrt;
		ctx.row_alloc = nrt;
	}

	if (!grid_areas_extend_tracks(&ctx, auto_cols, true, -1) ||
			!grid_areas_extend_tracks(&ctx, auto_rows, false, -1))
		goto out;

	for (b = grid->children; b != NULL; b = b->next)
		n_children++;

	ctx.item = calloc(n_children ? n_children : 1, sizeof(*ctx.item));
	if (ctx.item == NULL)
		goto out;

	for (b = grid->children; b != NULL; b = b->next) {
		struct grid_item *it;

		if (lh__box_is_absolute(b))
			continue;

		it = &ctx.item[ctx.n_items++];
		it->box = b;
		/* layout_minmax_block() has already folded the item's own
		 * width, min/max-width and margin/border/padding into these,
		 * so they are outer contributions ready for a track. */
		it->min_width = b->min_width;
		it->fr_min_width = b->min_width;
		it->mc_width = b->min_width;
		it->max_width = b->max_width;
		grid_item_cap_min_contribution(b, ctx.unit_len_ctx, 0,
				false, &it->min_width);
		grid_item_cap_min_contribution(b, ctx.unit_len_ctx, 0,
				true, &it->fr_min_width);

		grid_read_placement(&ctx, b->style, true,
				ctx.n_explicit_cols,
				&it->want_col, &it->want_col_span);
		grid_read_placement(&ctx, b->style, false,
				ctx.n_explicit_rows,
				&it->want_row, &it->want_row_span);
	}

	grid_sort_items(&ctx);
	if (multicol > 0)
		grid_multicol_place(&ctx, multicol);

	/* Same implicit/explicit column reconciliation as layout_grid(). */
	if (ctx.n_cols == 0) {
		int needed = 1;

		for (i = 0; i < ctx.n_items; i++) {
			int end = ctx.item[i].want_col > 0 ?
				ctx.item[i].want_col - 1 +
				ctx.item[i].want_col_span :
				ctx.item[i].want_col_span;

			if (end > needed)
				needed = end;
		}
		if (needed > GRID_MAX_TRACKS)
			needed = GRID_MAX_TRACKS;

		ctx.col = calloc(needed, sizeof(*ctx.col));
		if (ctx.col == NULL)
			goto out;
		ctx.n_cols = needed;
		for (c = 0; c < needed; c++)
			grid_implicit_track(&ctx, auto_cols, c, -1,
					&ctx.col[c]);
	} else {
		int needed = ctx.n_cols;

		for (i = 0; i < ctx.n_items; i++) {
			int end = ctx.item[i].want_col > 0 ?
				ctx.item[i].want_col - 1 +
				ctx.item[i].want_col_span : 0;

			if (end > needed)
				needed = end;
		}
		if (needed > GRID_MAX_TRACKS)
			needed = GRID_MAX_TRACKS;

		if (needed > ctx.n_cols) {
			struct grid_track *nc = realloc(ctx.col,
					needed * sizeof(*ctx.col));

			if (nc == NULL)
				goto out;
			ctx.col = nc;
			for (c = ctx.n_cols; c < needed; c++)
				grid_implicit_track(&ctx, auto_cols,
						c - ctx.n_cols, -1,
						&ctx.col[c]);
			ctx.n_cols = needed;
		}
	}

	if (!grid_place_items(&ctx, auto_rows))
		goto out;

	cmin = calloc(ctx.n_cols, sizeof(*cmin));
	cmax = calloc(ctx.n_cols, sizeof(*cmax));
	if (cmin == NULL || cmax == NULL)
		goto out;

	/* A track with a definite size contributes that size whatever it
	 * holds; an intrinsic one takes the largest contribution of the
	 * items that sit in it alone. */
	for (c = 0; c < ctx.n_cols; c++) {
		const struct grid_track *t = &ctx.col[c];

		if (t->max.type == CSS_GRID_TRACK_LENGTH) {
			cmin[c] = cmax[c] = t->max.px;
		} else if (t->min.type == CSS_GRID_TRACK_LENGTH) {
			cmin[c] = cmax[c] = t->min.px;
		}
	}

	for (i = 0; i < ctx.n_items; i++) {
		const struct grid_item *it = &ctx.item[i];
		const struct grid_track *t;

		if (it->col_span != 1 || it->col < 0 ||
				it->col >= ctx.n_cols)
			continue;

		t = &ctx.col[it->col];
		if (t->max.type == CSS_GRID_TRACK_LENGTH)
			continue;

		{
			/* A `min-content` minimum floors the track at the
			 * item's min-content contribution, cap or no cap --
			 * mirror grid_size_columns(). */
			int imin = (t->min.type == CSS_GRID_TRACK_MIN_CONTENT)
					? it->mc_width : it->min_width;

			if (cmin[it->col] < imin)
				cmin[it->col] = imin;
		}
		if (cmax[it->col] < it->max_width)
			cmax[it->col] = it->max_width;
	}

	/* Spanning items: spread whatever they still need evenly over the
	 * intrinsic tracks they cross (11.5.1, flattened -- the same
	 * approximation grid_size_columns() makes). */
	for (i = 0; i < ctx.n_items; i++) {
		const struct grid_item *it = &ctx.item[i];
		int have_min = 0, have_max = 0, intrinsic = 0;
		int gaps, k, imin;
		bool flexible = false;

		if (it->col_span <= 1 || it->col < 0 ||
				it->col + it->col_span > ctx.n_cols)
			continue;

		for (c = it->col; c < it->col + it->col_span; c++) {
			have_min += cmin[c];
			have_max += cmax[c];
			if (ctx.col[c].max.type != CSS_GRID_TRACK_LENGTH)
				intrinsic++;
			if (ctx.col[c].max.type == CSS_GRID_TRACK_FR)
				flexible = true;
		}
		if (intrinsic == 0)
			continue;

		gaps = (it->col_span - 1) * ctx.col_gap;

		/* Across a flexible track the automatic minimum is zero
		 * (css-grid-1 s6.6), so a `width: min-content` grid does not
		 * widen for a spanning item's content -- Chrome: 14px for
		 * `1fr 1fr` under 435px of spanning nowrap text. Its
		 * max-content still counts. */
		imin = flexible ? it->fr_min_width : it->min_width;

		for (k = 0; k < 2; k++) {
			int shortfall = (k == 0) ?
				imin - have_min - gaps :
				it->max_width - have_max - gaps;
			int share;

			if (shortfall <= 0)
				continue;

			share = (shortfall + intrinsic - 1) / intrinsic;
			for (c = it->col; c < it->col + it->col_span; c++) {
				if (ctx.col[c].max.type ==
						CSS_GRID_TRACK_LENGTH)
					continue;
				if (k == 0)
					cmin[c] += share;
				else
					cmax[c] += share;
			}
		}
	}

	/* Flexible columns all resolve against ONE flex fraction, so an
	 * intrinsic width cannot just add them up: `repeat(2, 1fr)` is two
	 * columns of the SAME width, and that width is set by whichever
	 * item needs most (Grid 12.7.1, "find the size of an fr" with no
	 * free space to divide). Summing instead gave ibm.com's two
	 * leadspace CTAs an inline-grid of 251+263+15 = 529px, then split
	 * it evenly into 257px columns -- six short of what the second
	 * button needed, so "Lead with quantum innovation" wrapped. The
	 * right answer is 263*2+15 = 541 and neither wraps.
	 *
	 * The same pass already exists for rows in an auto-height grid;
	 * this is its column half, done here rather than in
	 * grid_size_columns() because that one always has a definite width
	 * to divide. */
	for (k = 0; k < 2; k++) {
		int *want = (k == 0) ? cmin : cmax;
		css_fixed fraction = 0;
		bool have_fr = false;

		for (c = 0; c < ctx.n_cols; c++) {
			const struct grid_track *t = &ctx.col[c];
			css_fixed cand;

			if (t->max.type != CSS_GRID_TRACK_FR || t->collapsed)
				continue;
			have_fr = true;
			/* A factor below 1 is not divided by (12.7.1). */
			cand = (t->max.fr > F_1) ?
				FDIV(INTTOFIX(want[c]), t->max.fr) :
				INTTOFIX(want[c]);
			if (cand > fraction)
				fraction = cand;
		}
		if (have_fr == false)
			continue;

		for (c = 0; c < ctx.n_cols; c++) {
			const struct grid_track *t = &ctx.col[c];
			int size;

			if (t->max.type != CSS_GRID_TRACK_FR || t->collapsed)
				continue;
			size = FIXTOINT(FMUL(fraction, t->max.fr));
			if (size > want[c])
				want[c] = size;
		}
	}

	for (c = 0; c < ctx.n_cols; c++) {
		if (cmax[c] < cmin[c])
			cmax[c] = cmin[c];
		min += cmin[c];
		max += cmax[c];
	}
	if (ctx.n_cols > 1) {
		min += (ctx.n_cols - 1) * ctx.col_gap;
		max += (ctx.n_cols - 1) * ctx.col_gap;
	}

	*min_out = min;
	*max_out = max;

out:
	free(cmin);
	free(cmax);
	free(mc_tmpl);
	grid_ctx_destroy(&ctx);
}

static bool layout_grid_inner(struct box *grid, int available_width,
		html_content *content);

bool layout_grid(struct box *grid, int available_width,
		html_content *content)
{
	uint64_t nsk_t0 = nsk_prof_begin_once(NSK_PROF_LAY_GRID);
	bool nsk_r = layout_grid_inner(grid, available_width, content);
	nsk_prof_end_once(NSK_PROF_LAY_GRID, nsk_t0);
	return nsk_r;
}

static bool layout_grid_inner(struct box *grid, int available_width,
		html_content *content)
{
	struct grid_ctx ctx;
	const css_computed_grid_track *tmpl_cols = NULL;
	int col_limit = 0, row_limit = 0;
	bool is_subgrid = false;
	const css_computed_grid_track *tmpl_rows = NULL;
	const css_computed_grid_track *auto_cols = NULL;
	const css_computed_grid_track *auto_rows = NULL;
	css_computed_grid_track *mc_tmpl = NULL;
	int max_height, min_height;
	struct box *b;
	size_t n_children = 0;
	bool success = false;
	int r, multicol, mc_total = -1;

	memset(&ctx, 0, sizeof(ctx));
	ctx.content = content;
	ctx.grid = grid;
	ctx.unit_len_ctx = &content->unit_len_ctx;

	{
		int given_height = grid->height;

		layout_find_dimensions(ctx.unit_len_ctx, available_width, -1,
				grid, grid->style, NULL, &grid->height,
				NULL, NULL, &max_height, &min_height,
				grid->margin, grid->padding, grid->border);

		if (given_height != AUTO && grid->height == AUTO)
			grid->height = given_height;

		/* The clamp at the end of this function comes far too late to
		 * keep a declared height honest: the row tracks are sized
		 * against grid->height and the items are stretched (and their
		 * contents laid out) inside those rows.  bing.com's search
		 * form is `height: 100%; max-height: 52px` under a chain of
		 * `height: 100%` wrappers, so it sized its rows against the
		 * 637px viewport and every control in it landed hundreds of
		 * pixels below the box that was drawn. */
		if (grid->height != AUTO) {
			if (max_height >= 0 && grid->height > max_height)
				grid->height = max_height;
			if (min_height > 0 && grid->height < min_height)
				grid->height = min_height;
		}

		/* Kept for the row distribution, which needs to know how tall
		 * the container will end up even while its height is auto.
		 * See grid_used_height(). */
		ctx.min_height = (min_height > 0) ? min_height : 0;
	}

	if (grid->width != AUTO && grid->width != UNKNOWN_WIDTH) {
		available_width = min(available_width, grid->width);
		ctx.content_width = grid->width;
	} else {
		ctx.content_width = available_width -
				grid->padding[LEFT] - grid->padding[RIGHT] -
				grid->border[LEFT].width -
				grid->border[RIGHT].width;
		if (ctx.content_width < 0)
			ctx.content_width = 0;
		grid->width = ctx.content_width;
	}

	css_computed_grid_template_columns(grid->style, &tmpl_cols);
	if (tmpl_cols == NULL) {
		/* `grid-template-columns: subgrid`: take the parent's, cut
		 * down to the tracks this box spans there. */
		tmpl_cols = grid_subgrid_columns(grid);
		is_subgrid = (tmpl_cols != NULL);
		if (tmpl_cols != NULL)
			col_limit = grid_subgrid_span(grid, false,
					grid_track_count(tmpl_cols));
	}
	css_computed_grid_template_rows(grid->style, &tmpl_rows);
	if (tmpl_rows == NULL) {
		/* `grid-template-rows: subgrid`: take the parent's. */
		tmpl_rows = grid_subgrid_rows(grid);
		if (tmpl_rows != NULL)
			row_limit = grid_subgrid_span(grid, true,
					grid_track_count(tmpl_rows));
	}
	css_computed_grid_auto_columns(grid->style, &auto_cols);
	css_computed_grid_auto_rows(grid->style, &auto_rows);
	ctx.flow = css_computed_grid_auto_flow(grid->style);
	if (css_computed_grid_template_areas(grid->style, &ctx.areas) !=
			CSS_GRID_TEMPLATE_AREAS_SET)
		ctx.areas = NULL;

	ctx.col_gap = lh__gap_px(grid, false, ctx.unit_len_ctx);
	ctx.row_gap = lh__gap_px(grid, true, ctx.unit_len_ctx);

	/* A multi-column container brings no grid properties of its own:
	 * synthesise its N equal columns and its gap, then let the rest of
	 * the engine run unchanged. */
	multicol = grid_multicol_columns(&ctx, ctx.content_width);
	ctx.mc_stack = true;
	if (multicol > 0) {
		mc_tmpl = grid_multicol_template(multicol);
		if (mc_tmpl == NULL)
			goto out;
		tmpl_cols = mc_tmpl;
		tmpl_rows = NULL;
		auto_cols = NULL;
		ctx.areas = NULL;
		ctx.flow = CSS_GRID_AUTO_FLOW_ROW;
		ctx.col_gap = grid_multicol_gap(&ctx);
		ctx.row_gap = 0;	/* multicol has no gap between rows */
	}

	NSLOG(layout, DEBUG, "grid %p: content_width %i gap %i/%i",
			grid, ctx.content_width, ctx.col_gap, ctx.row_gap);

	ctx.auto_cols = auto_cols;
	ctx.col_pct_base = ctx.content_width;

	/* Explicit columns. */
	ctx.n_explicit_cols = grid_build_explicit_tracks(&ctx, tmpl_cols,
			col_limit, ctx.content_width, ctx.col_gap,
			&ctx.col, &ctx.n_cols);

	/* Explicit rows (count only; sizes are picked up below). */
	{
		struct grid_track *rt = NULL;
		int nrt = 0;

		ctx.n_explicit_rows = grid_build_explicit_tracks(&ctx,
				tmpl_rows, row_limit,
				(grid->height == AUTO) ? -1 : grid->height,
				ctx.row_gap, &rt, &nrt);
		ctx.row = rt;
		ctx.n_rows = nrt;
		ctx.row_alloc = nrt;
	}

	if (!grid_areas_extend_tracks(&ctx, auto_cols, true,
				ctx.content_width) ||
			!grid_areas_extend_tracks(&ctx, auto_rows, false,
				(grid->height == AUTO) ? -1 : grid->height))
		goto out;

	/* Items: in-flow children. */
	for (b = grid->children; b != NULL; b = b->next)
		n_children++;

	ctx.item = calloc(n_children ? n_children : 1, sizeof(*ctx.item));
	if (ctx.item == NULL)
		goto out;

	for (b = grid->children; b != NULL; b = b->next) {
		struct grid_item *it;

		if (lh__box_is_absolute(b)) {
			/* Fallback placement: the grid container's padding box
			 * corner.  grid_position_absolute_children() replaces
			 * it with the child's grid area once the tracks have
			 * been sized, when it has one. */
			b->x = grid->padding[LEFT];
			b->y = grid->padding[TOP];
			b->grid_abs_w = -1;
			b->grid_abs_h = -1;
			continue;
		}

		it = &ctx.item[ctx.n_items++];
		it->box = b;

		b->float_container = b->parent;
		it->lim_max_width = -1;
		it->lim_min_width = 0;
		{
			int lim_max_h = -1, lim_min_h = 0;

			layout_find_dimensions(ctx.unit_len_ctx,
					ctx.content_width,
					-1, b, b->style, &b->width, &b->height,
					&it->lim_max_width, &it->lim_min_width,
					&lim_max_h, &lim_min_h,
					b->margin, b->padding, b->border);

			/* Clamp a resolved height by the item's own
			 * min/max-height NOW, before the contents are laid out
			 * against it -- layout_apply_minmax_height() only gets
			 * to it after they already have been.  bing.com's
			 * search-icon <label> is `height: 100%;
			 * max-height: 24px` in the 52px search form: the label
			 * itself ended up clamped, but its `height: 100%` SVG
			 * had already been sized against 52px and stuck out of
			 * the bottom of the box. */
			if (b->height != AUTO) {
				if (lim_max_h >= 0 && b->height > lim_max_h)
					b->height = lim_max_h;
				if (lim_min_h > 0 && b->height < lim_min_h)
					b->height = lim_min_h;
			}
		}
		b->float_container = NULL;

		/* layout_find_dimensions() resolved any percentage against
		 * the grid's whole content width, but a grid item's
		 * percentage resolves against its own area, which does not
		 * exist yet.  Contribute min/max-content like an auto width
		 * and resolve it for real in
		 * grid_layout_items_and_rows().  Without this every
		 * `width: 100%` item claimed the full grid width as both its
		 * min and max contribution: cbsnews.com's four
		 * `.FooterLinks-group` columns each came out 957px wide in a
		 * 957px grid, and the header's `.site-nav__container` was
		 * placed at x=1076 in a 933px grid, dragging the document's
		 * descendant bbox out to 2041px against a 997px window. */
		it->pct_width = grid_item_width_is_pct(b);
		if (it->pct_width)
			b->width = AUTO;

		/* Resolved in grid_position_items(), once the row this lands
		 * in has been sized. */
		it->pct_height = grid_item_height_is_pct(b);

		/* A declared width is clamped here, before it becomes a
		 * track contribution. bbc.com's page grid is `width: 100%;
		 * max-width: calc(100% - 32px); margin: 0 16px` -- without
		 * the clamp the item is as wide as its area and the margins
		 * push it 32px past the viewport, taking the whole document
		 * with it. */
		grid_clamp_width(b, it);

		/* An item's margins never behave as auto for track sizing: an
		 * auto margin absorbs free space in the AREA, which does not
		 * exist yet. Zero them here and remember which they were, so
		 * grid_position_items() can give them the leftover space once
		 * the tracks are sized. */
		{
			int j;

			for (j = 0; j < 4; j++) {
				it->auto_margin[j] = (b->margin[j] == AUTO);
				if (b->margin[j] == AUTO)
					b->margin[j] = 0;
			}
		}

		it->min_width = b->min_width;
		it->fr_min_width = b->min_width;
		it->mc_width = b->min_width;
		it->max_width = b->max_width;
		grid_item_cap_min_contribution(b, ctx.unit_len_ctx,
				lh__delta_outer_width(b), false,
				&it->min_width);
		grid_item_cap_min_contribution(b, ctx.unit_len_ctx,
				lh__delta_outer_width(b), true,
				&it->fr_min_width);
		if (b->width != AUTO) {
			int outer = b->width + lh__delta_outer_width(b);

			it->min_width = outer;
			it->fr_min_width = outer;
			it->mc_width = outer;
			it->max_width = outer;
		} else if (it->lim_max_width >= 0) {
			/* An auto-width item still never contributes more
			 * than its max-width allows. */
			int outer = it->lim_max_width +
					lh__delta_outer_width(b);

			if (it->max_width > outer)
				it->max_width = outer;
			if (it->min_width > outer)
				it->min_width = outer;
			if (it->fr_min_width > outer)
				it->fr_min_width = outer;
			if (it->mc_width > outer)
				it->mc_width = outer;
		}
		if (is_subgrid) {
			grid_subgrid_share_contribution(grid,
					ctx.n_items - 1,
					&it->min_width, &it->max_width);
		}

		grid_read_placement(&ctx, b->style, true,
				ctx.n_explicit_cols,
				&it->want_col, &it->want_col_span);
		grid_read_placement(&ctx, b->style, false,
				ctx.n_explicit_rows,
				&it->want_row, &it->want_row_span);
	}

	grid_sort_items(&ctx);
	if (multicol > 0)
		grid_multicol_place(&ctx, multicol);

	/* An implicit column grid: no template means one auto column
	 * (plus any columns explicit placement asks for). */
	if (ctx.n_cols == 0) {
		int needed = 1;
		size_t i;
		int c0;

		for (i = 0; i < ctx.n_items; i++) {
			int end = ctx.item[i].want_col > 0 ?
				ctx.item[i].want_col - 1 +
				ctx.item[i].want_col_span :
				ctx.item[i].want_col_span;

			if (end > needed)
				needed = end;
		}
		if (needed > GRID_MAX_TRACKS)
			needed = GRID_MAX_TRACKS;

		ctx.col = calloc(needed, sizeof(*ctx.col));
		if (ctx.col == NULL)
			goto out;
		ctx.n_cols = needed;
		for (c0 = 0; c0 < needed; c0++)
			grid_implicit_track(&ctx, auto_cols, c0,
					ctx.content_width, &ctx.col[c0]);
	} else {
		/* Explicit placement may reach past the template: append
		 * implicit columns. */
		size_t i;
		int needed = ctx.n_cols;

		for (i = 0; i < ctx.n_items; i++) {
			int end = ctx.item[i].want_col > 0 ?
				ctx.item[i].want_col - 1 +
				ctx.item[i].want_col_span : 0;

			if (end > needed)
				needed = end;
		}
		if (needed > GRID_MAX_TRACKS)
			needed = GRID_MAX_TRACKS;

		if (needed > ctx.n_cols) {
			struct grid_track *nc = realloc(ctx.col,
					needed * sizeof(*ctx.col));
			int c0;

			if (nc == NULL)
				goto out;
			ctx.col = nc;
			for (c0 = ctx.n_cols; c0 < needed; c0++)
				grid_implicit_track(&ctx, auto_cols,
						c0 - ctx.n_cols,
						ctx.content_width,
						&ctx.col[c0]);
			ctx.n_cols = needed;
		}
	}

	/* auto-fit marker: tracks from an auto-fit repeat collapse when
	 * empty. The marker lives on the computed tracks; recover it. */
	if (tmpl_cols != NULL) {
		const css_computed_grid_track *t;
		int idx = 0;

		for (t = tmpl_cols; t->min_type != CSS_GRID_TRACK_END &&
				idx < ctx.n_cols; t++) {
			if (t->repeat == CSS_GRID_TRACK_REPEAT_AUTO_FIT) {
				/* every track expanded from the auto-repeat
				 * carries the flag; mark the matching span */
				int k;

				for (k = idx; k < ctx.n_cols; k++)
					ctx.col[k].collapsed = true;
				break;
			}
			idx++;
		}
	}

	if (!grid_place_items(&ctx, auto_rows))
		goto out;

	grid_size_columns(&ctx);
	grid_justify_columns(&ctx);

	if (!grid_layout_items_and_rows(&ctx))
		goto out;

	if (!grid_position_items(&ctx))
		goto out;

	if (multicol > 0)
		mc_total = grid_multicol_flow(&ctx, multicol);

	grid_position_absolute_children(&ctx);

	/* Container height. */
	{
		int total = 0;

		if (mc_total >= 0)
			total = mc_total;
		else if (ctx.n_rows > 0)
			total = ctx.row[ctx.n_rows - 1].pos +
				ctx.row[ctx.n_rows - 1].base;

		if (grid->height == AUTO)
			grid->height = total;

		/* min/max-height clamp a declared height too (CSS 2.1 10.7),
		 * not just a content-derived one. Skipping that let a grid
		 * with a bogus `height: 0` keep it despite `min-height`. */
		if (max_height >= 0 && grid->height > max_height)
			grid->height = max_height;
		if (min_height > 0 && grid->height < min_height)
			grid->height = min_height;
	}

	for (r = 0; r < ctx.n_rows; r++) {
		NSLOG(layout, DEBUG, "grid %p: row %i pos %i size %i",
				grid, r, ctx.row[r].pos, ctx.row[r].base);
	}

	success = true;

out:
	free(mc_tmpl);
	grid_ctx_destroy(&ctx);
	return success;
}
