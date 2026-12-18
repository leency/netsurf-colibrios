/*
 * Copyright 2005 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2005 Richard Wilson <info@tinct.net>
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
 * implementation of HTML table processing and layout.
 */

#include <assert.h>
#include <dom/dom.h>

#include "utils/log.h"
#include "utils/talloc.h"
#include "css/utils.h"

#include "html/box.h"
#include "html/table.h"

/* Define to enable verbose table debug */
#undef TABLE_DEBUG

/**
 * Container for border values during table border calculations
 */
struct border {
	enum css_border_style_e style;	/**< border-style */
	enum css_border_color_e color;	/**< border-color type */
	css_color c;			/**< border-color value */
	css_fixed width;		/**< border-width length */
	css_unit unit;			/**< border-width units */
};


/**
 * Convert a border-width to device pixels, keeping hairlines visible.
 *
 * Mirrors lh__border_width_px() in layout_internal.h: at the 90dpi default a
 * 0.0625rem border works out at 0.9375 device px and would truncate to
 * nothing, so a border that was asked for is held at one device pixel.
 *
 * \param unit_len_ctx  Length conversion context
 * \param style         Style the width came from
 * \param width         Specified border-width
 * \param unit          Unit of \a width
 * \return border width in device pixels
 */
static int table_border_width_px(const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style,
		css_fixed width, css_unit unit)
{
	int px = nscss_px_trunc(css_unit_len2device_px(style, unit_len_ctx,
			width, unit));

	if (px == 0 && width > 0) {
		px = 1;
	}

	return px;
}


/**
 * Horizontal border + padding of a table cell, in device pixels.
 *
 * A column's width is the cell's BORDER-BOX width: layout_table() derives the
 * content width by subtracting border and padding from it. A `width` in the
 * content-box model specifies the CONTENT width, so the two edges have to be
 * added back before the value can be used as a column width -- otherwise the
 * cell lays out that much narrower than it asked for.
 *
 * The vetka game grid is the case that exposed it: `td { width: 60px; border:
 * solid 3px }` gave 60px columns holding 54px cells, so its five columns came
 * to 300px while its two absolutely positioned overlay bodies (no borders,
 * width:66px) came to 330. The grid drifted out from under its own pieces, the
 * last column was clipped, and the 30px overhang raised a horizontal scrollbar
 * on a table that fitted.
 *
 * Percentages resolve against a containing block that does not exist yet, so
 * only the absolute part is added; that matches what the caller can use.
 */
static int table_cell_h_extra(const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style)
{
	static const enum css_border_style_e none = CSS_BORDER_STYLE_NONE;
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	int extra = 0;

	if (css_computed_box_sizing(style) == CSS_BOX_SIZING_BORDER_BOX) {
		/* the specified width already covers both edges */
		return 0;
	}

	if (css_computed_border_left_style(style) != none) {
		css_computed_border_left_width(style, &value, &unit);
		extra += table_border_width_px(unit_len_ctx, style, value, unit);
	}
	if (css_computed_border_right_style(style) != none) {
		css_computed_border_right_width(style, &value, &unit);
		extra += table_border_width_px(unit_len_ctx, style, value, unit);
	}

	if (css_computed_padding_left(style, &value, &unit) == CSS_PADDING_SET &&
	    unit != CSS_UNIT_PCT) {
		extra += nscss_px_trunc(css_unit_len2device_px(style, unit_len_ctx,
				value, unit));
	}
	if (css_computed_padding_right(style, &value, &unit) == CSS_PADDING_SET &&
	    unit != CSS_UNIT_PCT) {
		extra += nscss_px_trunc(css_unit_len2device_px(style, unit_len_ctx,
				value, unit));
	}

	return extra > 0 ? extra : 0;
}


/**
 * Determine if a border style is more eyecatching than another
 *
 * \param unit_len_ctx  Length conversion context
 * \param a        Reference border style
 * \param a_src    Source of \a a
 * \param b        Candidate border style
 * \param b_src    Source of \a b
 * \return True if \a b is more eyecatching than \a a
 */
static bool
table_border_is_more_eyecatching(const css_unit_ctx *unit_len_ctx,
				 const struct border *a,
				 box_type a_src,
				 const struct border *b,
				 box_type b_src)
{
	css_fixed awidth, bwidth;
	int impact = 0;

	/* See CSS 2.1 $17.6.2.1 */

	/* 1 + 2 -- hidden beats everything, none beats nothing */
	if (a->style == CSS_BORDER_STYLE_HIDDEN ||
	    b->style == CSS_BORDER_STYLE_NONE)
		return false;

	if (b->style == CSS_BORDER_STYLE_HIDDEN ||
	    a->style == CSS_BORDER_STYLE_NONE)
		return true;

	/* 3a -- wider borders beat narrow ones */
	/* The widths must be absolute, which will be the case
	 * if they've come from a computed style. */
	assert(a->unit != CSS_UNIT_EM && a->unit != CSS_UNIT_EX);
	assert(b->unit != CSS_UNIT_EM && b->unit != CSS_UNIT_EX);
	awidth = css_unit_len2device_px(NULL, unit_len_ctx, a->width, a->unit);
	bwidth = css_unit_len2device_px(NULL, unit_len_ctx, b->width, b->unit);

	if (awidth < bwidth)
		return true;
	else if (bwidth < awidth)
		return false;

	/* 3b -- sort by style */
	switch (a->style) {
	case CSS_BORDER_STYLE_DOUBLE: impact++; /* Fall through */
	case CSS_BORDER_STYLE_SOLID:  impact++; /* Fall through */
	case CSS_BORDER_STYLE_DASHED: impact++; /* Fall through */
	case CSS_BORDER_STYLE_DOTTED: impact++; /* Fall through */
	case CSS_BORDER_STYLE_RIDGE:  impact++; /* Fall through */
	case CSS_BORDER_STYLE_OUTSET: impact++; /* Fall through */
	case CSS_BORDER_STYLE_GROOVE: impact++; /* Fall through */
	case CSS_BORDER_STYLE_INSET:  impact++; /* Fall through */
	default:
		break;
	}

	switch (b->style) {
	case CSS_BORDER_STYLE_DOUBLE: impact--; /* Fall through */
	case CSS_BORDER_STYLE_SOLID:  impact--; /* Fall through */
	case CSS_BORDER_STYLE_DASHED: impact--; /* Fall through */
	case CSS_BORDER_STYLE_DOTTED: impact--; /* Fall through */
	case CSS_BORDER_STYLE_RIDGE:  impact--; /* Fall through */
	case CSS_BORDER_STYLE_OUTSET: impact--; /* Fall through */
	case CSS_BORDER_STYLE_GROOVE: impact--; /* Fall through */
	case CSS_BORDER_STYLE_INSET:  impact--; /* Fall through */
	default:
		break;
	}

	if (impact < 0)
		return true;
	else if (impact > 0)
		return false;

	/* 4a -- sort by origin */
	impact = 0;

	/** \todo COL/COL_GROUP */
	switch (a_src) {
	case BOX_TABLE_CELL:       impact++; /* Fall through */
	case BOX_TABLE_ROW:        impact++; /* Fall through */
	case BOX_TABLE_ROW_GROUP:  impact++; /* Fall through */
	case BOX_TABLE:            impact++; /* Fall through */
	default:
		break;
	}

	/** \todo COL/COL_GROUP */
	switch (b_src) {
	case BOX_TABLE_CELL:       impact--; /* Fall through */
	case BOX_TABLE_ROW:        impact--; /* Fall through */
	case BOX_TABLE_ROW_GROUP:  impact--; /* Fall through */
	case BOX_TABLE:            impact--; /* Fall through */
	default:
		break;
	}

	if (impact < 0)
		return true;
	else if (impact > 0)
		return false;

	/* 4b -- furthest left (if direction: ltr) and towards top wins */
	/** \todo Currently assumes b satisifies this */
	return true;
}


/**
 * Process a table
 *
 * \param unit_len_ctx  Length conversion context
 * \param table    Table to process
 * \param a        Current border style for cell
 * \param a_src    Source of \a a
 *
 * \post \a a will be updated with most eyecatching style
 * \post \a a_src will be updated also
 */
static void
table_cell_top_process_table(const css_unit_ctx *unit_len_ctx,
			     struct box *table,
			     struct border *a,
			     box_type *a_src)
{
	struct border b;
	box_type b_src;

	/* Top border of table */
	b.style = css_computed_border_top_style(table->style);
	b.color = css_computed_border_top_color(table->style, &b.c);
	css_computed_border_top_width(table->style, &b.width, &b.unit);
	b.width = css_unit_len2device_px(table->style, unit_len_ctx,
			b.width, b.unit);
	b.unit = CSS_UNIT_PX;
	b_src = BOX_TABLE;

	if (table_border_is_more_eyecatching(unit_len_ctx, a, *a_src, &b, b_src)) {
		*a = b;
		*a_src = b_src;
	}
}


/**
 * Process a row
 *
 * \param unit_len_ctx  Length conversion context
 * \param cell     Cell being considered
 * \param row      Row to process
 * \param a        Current border style for cell
 * \param a_src    Source of \a a
 * \return true if row has cells, false otherwise
 *
 * \post \a a will be updated with most eyecatching style
 * \post \a a_src will be updated also
 */
static bool
table_cell_top_process_row(const css_unit_ctx *unit_len_ctx,
			   struct box *cell,
			   struct box *row,
			   struct border *a,
			   box_type *a_src)
{
	struct border b;
	box_type b_src;

	/* Bottom border of row */
	b.style = css_computed_border_bottom_style(row->style);
	b.color = css_computed_border_bottom_color(row->style, &b.c);
	css_computed_border_bottom_width(row->style, &b.width, &b.unit);
	b.width = css_unit_len2device_px(row->style, unit_len_ctx,
			b.width, b.unit);
	b.unit = CSS_UNIT_PX;
	b_src = BOX_TABLE_ROW;

	if (table_border_is_more_eyecatching(unit_len_ctx, a, *a_src, &b, b_src)) {
		*a = b;
		*a_src = b_src;
	}

	if (row->children == NULL) {
		/* Row is empty, so consider its top border */
		b.style = css_computed_border_top_style(row->style);
		b.color = css_computed_border_top_color(row->style, &b.c);
		css_computed_border_top_width(row->style, &b.width, &b.unit);
		b.width = css_unit_len2device_px(row->style, unit_len_ctx,
				b.width, b.unit);
		b.unit = CSS_UNIT_PX;
		b_src = BOX_TABLE_ROW;

		if (table_border_is_more_eyecatching(unit_len_ctx,
						     a, *a_src, &b, b_src)) {
			*a = b;
			*a_src = b_src;
		}

		return false;
	} else {
		/* Process cells that are directly above the cell being
		 * considered. They may not be in this row, but in one of the
		 * rows above it in the case where rowspan > 1. */
		struct box *c;
		bool processed = false;

		while (processed == false) {
			for (c = row->children; c != NULL; c = c->next) {
				/* Ignore cells to the left */
				if (c->start_column + c->columns - 1 <
				    cell->start_column)
					continue;
				/* Ignore cells to the right */
				if (c->start_column > cell->start_column +
				    cell->columns - 1)
					continue;

				/* Flag that we've processed a cell */
				processed = true;

				/* Consider bottom border */
				b.style = css_computed_border_bottom_style(
							c->style);
				b.color = css_computed_border_bottom_color(
							c->style, &b.c);
				css_computed_border_bottom_width(c->style,
							&b.width, &b.unit);
				b.width = css_unit_len2device_px(
						c->style, unit_len_ctx,
						b.width, b.unit);
				b.unit = CSS_UNIT_PX;
				b_src = BOX_TABLE_CELL;

				if (table_border_is_more_eyecatching(unit_len_ctx,
								     a,
								     *a_src,
								     &b,
								     b_src)) {
					*a = b;
					*a_src = b_src;
				}
			}

			if (processed == false) {
				/* There must be a preceding row */
				assert(row->prev != NULL);

				row = row->prev;
			}
		}
	}

	return true;
}


/**
 * Process a group
 *
 * \param unit_len_ctx  Length conversion context
 * \param cell     Cell being considered
 * \param group    Group to process
 * \param a        Current border style for cell
 * \param a_src    Source of \a a
 * \return true if group has non-empty rows, false otherwise
 *
 * \post \a a will be updated with most eyecatching style
 * \post \a a_src will be updated also
 */
static bool
table_cell_top_process_group(const css_unit_ctx *unit_len_ctx,
			     struct box *cell,
			     struct box *group,
			     struct border *a,
			     box_type *a_src)
{
	struct border b;
	box_type b_src;

	/* Bottom border of group */
	b.style = css_computed_border_bottom_style(group->style);
	b.color = css_computed_border_bottom_color(group->style, &b.c);
	css_computed_border_bottom_width(group->style, &b.width, &b.unit);
	b.width = css_unit_len2device_px(group->style, unit_len_ctx,
			b.width, b.unit);
	b.unit = CSS_UNIT_PX;
	b_src = BOX_TABLE_ROW_GROUP;

	if (table_border_is_more_eyecatching(unit_len_ctx, a, *a_src, &b, b_src)) {
		*a = b;
		*a_src = b_src;
	}

	if (group->last != NULL) {
		/* Process rows in group, starting with last */
		struct box *row = group->last;

		while (table_cell_top_process_row(unit_len_ctx, cell, row,
						  a, a_src) == false) {
			if (row->prev == NULL) {
				return false;
			} else {
				row = row->prev;
			}
		}
	} else {
		/* Group is empty, so consider its top border */
		b.style = css_computed_border_top_style(group->style);
		b.color = css_computed_border_top_color(group->style, &b.c);
		css_computed_border_top_width(group->style, &b.width, &b.unit);
		b.width = css_unit_len2device_px(group->style, unit_len_ctx,
				b.width, b.unit);
		b.unit = CSS_UNIT_PX;
		b_src = BOX_TABLE_ROW_GROUP;

		if (table_border_is_more_eyecatching(unit_len_ctx,
						     a, *a_src, &b, b_src)) {
			*a = b;
			*a_src = b_src;
		}

		return false;
	}

	return true;
}


/**
 * Calculate used values of border-left-{style,color,width}
 *
 * \param unit_len_ctx  Length conversion context
 * \param cell     Table cell to consider
 */
static void
table_used_left_border_for_cell(const css_unit_ctx *unit_len_ctx, struct box *cell)
{
	struct border a, b;
	box_type a_src, b_src;

	/** \todo Need column and column_group, too */

	/* Initialise to computed left border for cell */
	a.style = css_computed_border_left_style(cell->style);
	a.color = css_computed_border_left_color(cell->style, &a.c);
	css_computed_border_left_width(cell->style, &a.width, &a.unit);
	a.width = css_unit_len2device_px(cell->style, unit_len_ctx,
			a.width, a.unit);
	a.unit = CSS_UNIT_PX;
	a_src = BOX_TABLE_CELL;

	if (cell->prev != NULL || cell->start_column != 0) {
		/* Cell to the left -- consider its right border */
		struct box *prev = NULL;

		if (cell->prev == NULL) {
			struct box *row;

			/* Spanned from a previous row in current row group */
			for (row = cell->parent; row != NULL; row = row->prev) {
				for (prev = row->children; prev != NULL;
				     prev = prev->next) {
					if (prev->start_column +
					    prev->columns ==
					    cell->start_column)
						break;
				}

				if (prev != NULL)
					break;
			}

			assert(prev != NULL);
		} else {
			prev = cell->prev;
		}

		b.style = css_computed_border_right_style(prev->style);
		b.color = css_computed_border_right_color(prev->style, &b.c);
		css_computed_border_right_width(prev->style, &b.width, &b.unit);
		b.width = css_unit_len2device_px(prev->style, unit_len_ctx,
				b.width, b.unit);
		b.unit = CSS_UNIT_PX;
		b_src = BOX_TABLE_CELL;

		if (table_border_is_more_eyecatching(unit_len_ctx,
						     &a, a_src, &b, b_src)) {
			a = b;
			a_src = b_src;
		}
	} else {
		/* First cell in row, so consider rows and row group */
		struct box *row = cell->parent;
		struct box *group = row->parent;
		struct box *table = group->parent;
		unsigned int rows = cell->rows;

		while (rows-- > 0 && row != NULL) {
			/* Spanned rows -- consider their left border */
			b.style = css_computed_border_left_style(row->style);
			b.color = css_computed_border_left_color(
								 row->style, &b.c);
			css_computed_border_left_width(
						       row->style, &b.width, &b.unit);
			b.width = css_unit_len2device_px(
					row->style, unit_len_ctx,
					b.width, b.unit);
			b.unit = CSS_UNIT_PX;
			b_src = BOX_TABLE_ROW;

			if (table_border_is_more_eyecatching(unit_len_ctx,
							     &a, a_src, &b, b_src)) {
				a = b;
				a_src = b_src;
			}

			row = row->next;
		}

		/** \todo can cells span row groups? */

		/* Row group -- consider its left border */
		b.style = css_computed_border_left_style(group->style);
		b.color = css_computed_border_left_color(group->style, &b.c);
		css_computed_border_left_width(group->style, &b.width, &b.unit);
		b.width = css_unit_len2device_px(group->style, unit_len_ctx,
				b.width, b.unit);
		b.unit = CSS_UNIT_PX;
		b_src = BOX_TABLE_ROW_GROUP;

		if (table_border_is_more_eyecatching(unit_len_ctx,
						     &a, a_src, &b, b_src)) {
			a = b;
			a_src = b_src;
		}

		/* The table itself -- consider its left border */
		b.style = css_computed_border_left_style(table->style);
		b.color = css_computed_border_left_color(table->style, &b.c);
		css_computed_border_left_width(table->style, &b.width, &b.unit);
		b.width = css_unit_len2device_px(table->style, unit_len_ctx,
				b.width, b.unit);
		b.unit = CSS_UNIT_PX;
		b_src = BOX_TABLE;

		if (table_border_is_more_eyecatching(unit_len_ctx,
						     &a, a_src, &b, b_src)) {
			a = b;
			a_src = b_src;
		}
	}

	/* a now contains the used left border for the cell */
	cell->border[LEFT].style = a.style;
	cell->border[LEFT].c = a.c;
	cell->border[LEFT].width = table_border_width_px(unit_len_ctx,
			cell->style, a.width, a.unit);
}


/**
 * Calculate used values of border-top-{style,color,width}
 *
 * \param unit_len_ctx  Length conversion context
 * \param cell     Table cell to consider
 */
static void
table_used_top_border_for_cell(const css_unit_ctx *unit_len_ctx, struct box *cell)
{
	struct border a, b;
	box_type a_src, b_src;
	struct box *row = cell->parent;
	bool process_group = false;

	/* Initialise to computed top border for cell */
	a.style = css_computed_border_top_style(cell->style);
	css_computed_border_top_color(cell->style, &a.c);
	css_computed_border_top_width(cell->style, &a.width, &a.unit);
	a.width = css_unit_len2device_px(cell->style, unit_len_ctx,
			a.width, a.unit);
	a.unit = CSS_UNIT_PX;
	a_src = BOX_TABLE_CELL;

	/* Top border of row */
	b.style = css_computed_border_top_style(row->style);
	css_computed_border_top_color(row->style, &b.c);
	css_computed_border_top_width(row->style, &b.width, &b.unit);
	b.width = css_unit_len2device_px(row->style, unit_len_ctx,
			b.width, b.unit);
	b.unit = CSS_UNIT_PX;
	b_src = BOX_TABLE_ROW;

	if (table_border_is_more_eyecatching(unit_len_ctx, &a, a_src, &b, b_src)) {
		a = b;
		a_src = b_src;
	}

	if (row->prev != NULL) {
		/* Consider row(s) above */
		while (table_cell_top_process_row(unit_len_ctx, cell, row->prev,
						  &a, &a_src) == false) {
			if (row->prev->prev == NULL) {
				/* Consider row group */
				process_group = true;
				break;
			} else {
				row = row->prev;
			}
		}
	} else {
		process_group = true;
	}

	if (process_group) {
		struct box *group = row->parent;

		/* Top border of row group */
		b.style = css_computed_border_top_style(group->style);
		b.color = css_computed_border_top_color(group->style, &b.c);
		css_computed_border_top_width(group->style, &b.width, &b.unit);
		b.width = css_unit_len2device_px(group->style, unit_len_ctx,
				b.width, b.unit);
		b.unit = CSS_UNIT_PX;
		b_src = BOX_TABLE_ROW_GROUP;

		if (table_border_is_more_eyecatching(unit_len_ctx,
						     &a, a_src, &b, b_src)) {
			a = b;
			a_src = b_src;
		}

		if (group->prev == NULL) {
			/* Top border of table */
			table_cell_top_process_table(unit_len_ctx,
						     group->parent, &a, &a_src);
		} else {
			/* Process previous group(s) */
			while (table_cell_top_process_group(unit_len_ctx,
							    cell, group->prev,
							    &a, &a_src) == false) {
				if (group->prev->prev == NULL) {
					/* Top border of table */
					table_cell_top_process_table(unit_len_ctx,
								     group->parent,
								     &a, &a_src);
					break;
				} else {
					group = group->prev;
				}
			}
		}
	}

	/* a now contains the used top border for the cell */
	cell->border[TOP].style = a.style;
	cell->border[TOP].c = a.c;
	cell->border[TOP].width = table_border_width_px(unit_len_ctx,
			cell->style, a.width, a.unit);
}

/**
 * Calculate used values of border-right-{style,color,width}
 *
 * \param unit_len_ctx  Length conversion context
 * \param cell     Table cell to consider
 */
static void
table_used_right_border_for_cell(const css_unit_ctx *unit_len_ctx, struct box *cell)
{
	struct border a, b;
	box_type a_src, b_src;

	/** \todo Need column and column_group, too */

	/* Initialise to computed right border for cell */
	a.style = css_computed_border_right_style(cell->style);
	css_computed_border_right_color(cell->style, &a.c);
	css_computed_border_right_width(cell->style, &a.width, &a.unit);
	a.width = css_unit_len2device_px(cell->style, unit_len_ctx,
			a.width, a.unit);
	a.unit = CSS_UNIT_PX;
	a_src = BOX_TABLE_CELL;

	if (cell->next != NULL || cell->start_column + cell->columns !=
	    cell->parent->parent->parent->columns) {
		/* Cell is not at right edge of table -- no right border */
		a.style = CSS_BORDER_STYLE_NONE;
		a.width = 0;
		a.unit = CSS_UNIT_PX;
	} else {
		/* Last cell in row, so consider rows and row group */
		struct box *row = cell->parent;
		struct box *group = row->parent;
		struct box *table = group->parent;
		unsigned int rows = cell->rows;

		while (rows-- > 0 && row != NULL) {
			/* Spanned rows -- consider their right border */
			b.style = css_computed_border_right_style(row->style);
			b.color = css_computed_border_right_color(row->style,
								  &b.c);
			css_computed_border_right_width(row->style,
							&b.width,
							&b.unit);
			b.width = css_unit_len2device_px(
					row->style, unit_len_ctx,
					b.width, b.unit);
			b.unit = CSS_UNIT_PX;
			b_src = BOX_TABLE_ROW;

			if (table_border_is_more_eyecatching(unit_len_ctx,
							     &a, a_src,
							     &b, b_src)) {
				a = b;
				a_src = b_src;
			}

			row = row->next;
		}

		/** \todo can cells span row groups? */

		/* Row group -- consider its right border */
		b.style = css_computed_border_right_style(group->style);
		b.color = css_computed_border_right_color(group->style, &b.c);
		css_computed_border_right_width(group->style,
						&b.width, &b.unit);
		b.width = css_unit_len2device_px(group->style, unit_len_ctx,
				b.width, b.unit);
		b.unit = CSS_UNIT_PX;
		b_src = BOX_TABLE_ROW_GROUP;

		if (table_border_is_more_eyecatching(unit_len_ctx,
						     &a, a_src, &b, b_src)) {
			a = b;
			a_src = b_src;
		}

		/* The table itself -- consider its right border */
		b.style = css_computed_border_right_style(table->style);
		b.color = css_computed_border_right_color(table->style, &b.c);
		css_computed_border_right_width(table->style,
						&b.width, &b.unit);
		b.width = css_unit_len2device_px(table->style, unit_len_ctx,
				b.width, b.unit);
		b.unit = CSS_UNIT_PX;
		b_src = BOX_TABLE;

		if (table_border_is_more_eyecatching(unit_len_ctx,
						     &a, a_src,
						     &b, b_src)) {
			a = b;
			a_src = b_src;
		}
	}

	/* a now contains the used right border for the cell */
	cell->border[RIGHT].style = a.style;
	cell->border[RIGHT].c = a.c;
	cell->border[RIGHT].width = table_border_width_px(unit_len_ctx,
			cell->style, a.width, a.unit);
}


/**
 * Calculate used values of border-bottom-{style,color,width}
 *
 * \param unit_len_ctx  Length conversion context
 * \param cell     Table cell to consider
 */
static void
table_used_bottom_border_for_cell(const css_unit_ctx *unit_len_ctx,
				  struct box *cell)
{
	struct border a, b;
	box_type a_src, b_src;
	struct box *row = cell->parent;
	unsigned int rows = cell->rows;

	/* Initialise to computed bottom border for cell */
	a.style = css_computed_border_bottom_style(cell->style);
	css_computed_border_bottom_color(cell->style, &a.c);
	css_computed_border_bottom_width(cell->style, &a.width, &a.unit);
	a.width = css_unit_len2device_px(cell->style, unit_len_ctx,
			a.width, a.unit);
	a.unit = CSS_UNIT_PX;
	a_src = BOX_TABLE_CELL;

	while (rows-- > 0 && row != NULL)
		row = row->next;

	/** \todo Can cells span row groups? */

	if (row != NULL) {
		/* Cell is not at bottom edge of table -- no bottom border */
		a.style = CSS_BORDER_STYLE_NONE;
		a.width = 0;
		a.unit = CSS_UNIT_PX;
	} else {
		/* Cell at bottom of table, so consider row and row group */
		struct box *row = cell->parent;
		struct box *group = row->parent;
		struct box *table = group->parent;

		/* Bottom border of row */
		b.style = css_computed_border_bottom_style(row->style);
		b.color = css_computed_border_bottom_color(row->style, &b.c);
		css_computed_border_bottom_width(row->style, &b.width, &b.unit);
		b.width = css_unit_len2device_px(row->style, unit_len_ctx,
				b.width, b.unit);
		b.unit = CSS_UNIT_PX;
		b_src = BOX_TABLE_ROW;

		if (table_border_is_more_eyecatching(unit_len_ctx,
						     &a, a_src, &b, b_src)) {
			a = b;
			a_src = b_src;
		}

		/* Row group -- consider its bottom border */
		b.style = css_computed_border_bottom_style(group->style);
		b.color = css_computed_border_bottom_color(group->style, &b.c);
		css_computed_border_bottom_width(group->style,
						 &b.width, &b.unit);
		b.width = css_unit_len2device_px(group->style, unit_len_ctx,
				b.width, b.unit);
		b.unit = CSS_UNIT_PX;
		b_src = BOX_TABLE_ROW_GROUP;

		if (table_border_is_more_eyecatching(unit_len_ctx,
						     &a, a_src, &b, b_src)) {
			a = b;
			a_src = b_src;
		}

		/* The table itself -- consider its bottom border */
		b.style = css_computed_border_bottom_style(table->style);
		b.color = css_computed_border_bottom_color(table->style, &b.c);
		css_computed_border_bottom_width(table->style,
						 &b.width, &b.unit);
		b.width = css_unit_len2device_px(table->style, unit_len_ctx,
				b.width, b.unit);
		b.unit = CSS_UNIT_PX;
		b_src = BOX_TABLE;

		if (table_border_is_more_eyecatching(unit_len_ctx,
						     &a, a_src, &b, b_src)) {
			a = b;
		}
	}

	/* a now contains the used bottom border for the cell */
	cell->border[BOTTOM].style = a.style;
	cell->border[BOTTOM].c = a.c;
	cell->border[BOTTOM].width = table_border_width_px(unit_len_ctx,
			cell->style, a.width, a.unit);
}


/* exported interface documented in html/table.h */
bool
table_calculate_column_types(const css_unit_ctx *unit_len_ctx, struct box *table)
{
	unsigned int i, j;
	struct column *col;
	struct box *row_group, *row, *cell;
	struct box *first_row = NULL;
	bool first_row_only = false;

	if (table->col)
		/* table->col already constructed, for example frameset table */
		return true;

	/* Fixed layout (CSS 2.1 17.5.2.1) reads a column's width from its
	 * column element, failing that from the cell in the FIRST row, and
	 * from nowhere else. Every row used to be read, as in auto layout, so
	 * a width on a later row's cell took its column away from the rest:
	 * tests/macsurf/table_layout.html TL4 gave the first column 130px
	 * where the first row says 60. A table with `width: auto` is laid out
	 * by the automatic algorithm whatever table-layout says. */
	if (table->style != NULL &&
	    css_computed_table_layout(table->style) ==
			CSS_TABLE_LAYOUT_FIXED) {
		css_fixed tw = 0;
		css_unit twu = CSS_UNIT_PX;

		if (css_computed_width(table->style, &tw, &twu) ==
				CSS_WIDTH_SET)
			first_row_only = true;
	}
	if (first_row_only) {
		for (row_group = table->children;
		     row_group != NULL && first_row == NULL;
		     row_group = row_group->next)
			first_row = row_group->children;
	}

	table->col = col = talloc_array(table, struct column, table->columns);
	if (!col)
		return false;

	for (i = 0; i != table->columns; i++) {
		col[i].type = COLUMN_WIDTH_UNKNOWN;
		col[i].width = 0;
		col[i].positioned = true;
	}

	/* The column elements come first and outrank the cells. */
	if (first_row_only && table->table_cols != NULL) {
		const struct box_table_cols *tc = table->table_cols;

		for (i = 0; i < tc->n && i < table->columns; i++) {
			css_fixed value = 0;
			css_unit unit = CSS_UNIT_PX;

			if (tc->col[i] == NULL ||
			    css_computed_width(tc->col[i], &value, &unit) !=
					CSS_WIDTH_SET)
				continue;

			if (unit == CSS_UNIT_PCT) {
				col[i].type = COLUMN_WIDTH_PERCENT;
				col[i].width = FIXTOINT(value);
			} else if (nscss_len_is_relative_to_box(unit) == false) {
				col[i].type = COLUMN_WIDTH_FIXED;
				col[i].width = nscss_px_trunc(
						css_unit_len2device_px(tc->col[i],
						unit_len_ctx, value, unit));
			}
			if (col[i].width < 0)
				col[i].width = 0;
		}
	}

	/* 1st pass: cells with colspan 1 only */
	for (row_group = table->children; row_group; row_group =row_group->next)
		for (row = row_group->children; row; row = row->next)
			for (cell = row->children; cell; cell = cell->next) {
				enum css_width_e type;
				css_fixed value = 0;
				css_unit unit = CSS_UNIT_PX;

				assert(cell->type == BOX_TABLE_CELL);
				assert(cell->style);

				if (cell->columns != 1)
					continue;
				i = cell->start_column;

				if (css_computed_position(cell->style) !=
				    CSS_POSITION_ABSOLUTE &&
				    css_computed_position(cell->style) !=
				    CSS_POSITION_FIXED) {
					col[i].positioned = false;
				}

				/* fixed layout: the first row only, and only
				 * where no column element has spoken */
				if (first_row_only && (row != first_row ||
				    col[i].type != COLUMN_WIDTH_UNKNOWN))
					continue;

				type = css_computed_width(cell->style, &value, &unit);

				/* CSS 2.1 17.5.2.2: a column takes the MAXIMUM of
				 * the widths its cells specify, not the first
				 * one seen. investing.com's quote tables put
				 * `width:20%` on the <th> and `width:100%` on
				 * every <td> below it; taking the header's 20%
				 * and ignoring the rest left the table at its
				 * min-content width -- half the card, with the
				 * page's white space beside it -- where Chrome
				 * fills the container. A fixed width still
				 * outranks a percentage whatever the order. */

				/* fixed width takes priority over any other width type */
				if (type == CSS_WIDTH_SET &&
				    nscss_len_is_relative_to_box(unit) == false) {
					int w = nscss_px_trunc(css_unit_len2device_px(
							cell->style,
							unit_len_ctx,
							value, unit));

					if (w < 0)
						w = 0;
					w += table_cell_h_extra(unit_len_ctx,
							cell->style);
					if (col[i].type != COLUMN_WIDTH_FIXED ||
					    col[i].width < w) {
						col[i].type = COLUMN_WIDTH_FIXED;
						col[i].width = w;
					}
					continue;
				}

				if (col[i].type == COLUMN_WIDTH_FIXED)
					continue;

				if (type == CSS_WIDTH_SET && unit == CSS_UNIT_PCT) {
					int w = FIXTOINT(value);

					if (w < 0)
						w = 0;
					if (col[i].type != COLUMN_WIDTH_PERCENT ||
					    col[i].width < w) {
						col[i].type = COLUMN_WIDTH_PERCENT;
						col[i].width = w;
					}
				} else if (type == CSS_WIDTH_AUTO &&
						col[i].type ==
						COLUMN_WIDTH_UNKNOWN) {
					col[i].type = COLUMN_WIDTH_AUTO;
				}
			}

	/* 2nd pass: cells which span multiple columns */
	for (row_group = table->children; row_group; row_group =row_group->next)
		for (row = row_group->children; row; row = row->next)
			for (cell = row->children; cell; cell = cell->next) {
				unsigned int fixed_columns = 0,
					percent_columns = 0,
					auto_columns = 0,
					unknown_columns = 0;
				int fixed_width = 0, percent_width = 0;
				enum css_width_e type;
				css_fixed value = 0;
				css_unit unit = CSS_UNIT_PX;

				if (cell->columns == 1)
					continue;
				i = cell->start_column;

				for (j = i; j < i + cell->columns; j++) {
					col[j].positioned = false;
				}

				if (first_row_only && row != first_row)
					continue;

				/* count column types in spanned cells */
				for (j = 0; j != cell->columns; j++) {
					if (col[i + j].type == COLUMN_WIDTH_FIXED) {
						fixed_width += col[i + j].width;
						fixed_columns++;
					} else if (col[i + j].type == COLUMN_WIDTH_PERCENT) {
						percent_width += col[i + j].width;
						percent_columns++;
					} else if (col[i + j].type == COLUMN_WIDTH_AUTO) {
						auto_columns++;
					} else {
						unknown_columns++;
					}
				}

				if (!unknown_columns)
					continue;

				type = css_computed_width(cell->style, &value, &unit);

				/* if cell is fixed width, and all spanned columns are fixed
				 * or unknown width, split extra width among unknown columns */
				if (type == CSS_WIDTH_SET &&
				    nscss_len_is_relative_to_box(unit) == false &&
				    fixed_columns + unknown_columns ==
				    cell->columns) {
					int width = (FIXTOFLT(css_unit_len2device_px(
							cell->style,
							unit_len_ctx,
							value, unit)) -
						fixed_width) / unknown_columns;
					if (width < 0)
						width = 0;
					for (j = 0; j != cell->columns; j++) {
						if (col[i + j].type == COLUMN_WIDTH_UNKNOWN) {
							col[i + j].type = COLUMN_WIDTH_FIXED;
							col[i + j].width = width;
						}
					}
				}

				/* as above for percentage width */
				if (type == CSS_WIDTH_SET && unit == CSS_UNIT_PCT &&
				    percent_columns + unknown_columns ==
				    cell->columns) {
					int width = (FIXTOFLT(value) -
						     percent_width) / unknown_columns;
					if (width < 0)
						width = 0;
					for (j = 0; j != cell->columns; j++) {
						if (col[i + j].type == COLUMN_WIDTH_UNKNOWN) {
							col[i + j].type = COLUMN_WIDTH_PERCENT;
							col[i + j].width = width;
						}
					}
				}
			}

	/* use AUTO if no width type was specified */
	for (i = 0; i != table->columns; i++) {
		if (col[i].type == COLUMN_WIDTH_UNKNOWN)
			col[i].type = COLUMN_WIDTH_AUTO;
	}

#ifdef TABLE_DEBUG
	for (i = 0; i != table->columns; i++)
		NSLOG(netsurf, INFO,
		      "table %p, column %u: type %s, width %i",
		      table,
		      i,
		      ((const char *[]){
					"UNKNOWN",
					"FIXED",
					"AUTO",
					"PERCENT",
					"RELATIVE",
				      })[col[i].type],
		      col[i].width);
#endif

	return true;
}


/**
 * Let a column and its group compete for one side of a cell's collapsed
 * border (CSS 2.1 17.6.2.1). They rank below the cell, row and row group
 * and above the table, which is what passing the cell as the incumbent
 * source and the table as the candidate's gives: on a tie the border
 * already there keeps its place.
 */
static void table_cell_consider_side(const css_unit_ctx *unit_len_ctx,
		struct box *cell, int side, const css_computed_style *s,
		int from)
{
	struct border a, b;

	if (s == NULL)
		return;

	switch (from) {
	case LEFT:
		b.style = css_computed_border_left_style(s);
		b.color = css_computed_border_left_color(s, &b.c);
		css_computed_border_left_width(s, &b.width, &b.unit);
		break;
	case RIGHT:
		b.style = css_computed_border_right_style(s);
		b.color = css_computed_border_right_color(s, &b.c);
		css_computed_border_right_width(s, &b.width, &b.unit);
		break;
	case TOP:
		b.style = css_computed_border_top_style(s);
		b.color = css_computed_border_top_color(s, &b.c);
		css_computed_border_top_width(s, &b.width, &b.unit);
		break;
	default:
		b.style = css_computed_border_bottom_style(s);
		b.color = css_computed_border_bottom_color(s, &b.c);
		css_computed_border_bottom_width(s, &b.width, &b.unit);
		break;
	}
	b.width = css_unit_len2device_px(s, unit_len_ctx, b.width, b.unit);
	b.unit = CSS_UNIT_PX;

	a.style = cell->border[side].style;
	a.color = CSS_BORDER_COLOR_COLOR;
	a.c = cell->border[side].c;
	a.width = INTTOFIX(cell->border[side].width);
	a.unit = CSS_UNIT_PX;

	if (table_border_is_more_eyecatching(unit_len_ctx, &a, BOX_TABLE_CELL,
			&b, BOX_TABLE)) {
		cell->border[side].style = b.style;
		cell->border[side].c = b.c;
		cell->border[side].width = table_border_width_px(unit_len_ctx,
				cell->style, b.width, b.unit);
	}
}


#define table_cell_consider_style(u, cell, side, s) 	table_cell_consider_side(u, cell, side, s, side)

/** Fold the column and column-group borders into a cell's collapsed ones. */
static void table_cell_consider_columns(const css_unit_ctx *unit_len_ctx,
		struct box *cell)
{
	struct box *row = cell->parent;
	struct box *group = row != NULL ? row->parent : NULL;
	struct box *table = group != NULL ? group->parent : NULL;
	struct box_table_cols *tc;
	unsigned int first, last, c;

	if (table == NULL || table->type != BOX_TABLE ||
			table->table_cols == NULL || cell->columns == 0)
		return;
	tc = table->table_cols;
	first = cell->start_column;
	last = cell->start_column + cell->columns - 1;

	/* left edge: this column's left, the previous column's right */
	if (first < tc->n) {
		table_cell_consider_style(unit_len_ctx, cell, LEFT,
				tc->col[first]);
		if (tc->group_start[first])
			table_cell_consider_style(unit_len_ctx, cell, LEFT,
					tc->group[first]);
	}
	if (first > 0 && first - 1 < tc->n) {
		table_cell_consider_side(unit_len_ctx, cell, LEFT,
				tc->col[first - 1], RIGHT);
		if (tc->group_end[first - 1])
			table_cell_consider_side(unit_len_ctx, cell, LEFT,
					tc->group[first - 1], RIGHT);
	}

	/* right edge of the table: the last column's right */
	if (last < tc->n && last + 1 == table->columns) {
		table_cell_consider_style(unit_len_ctx, cell, RIGHT,
				tc->col[last]);
		if (tc->group_end[last])
			table_cell_consider_style(unit_len_ctx, cell, RIGHT,
					tc->group[last]);
	}

	/* top and bottom edges of the table */
	for (c = first; c <= last && c < tc->n; c++) {
		if (group->prev == NULL && row->prev == NULL) {
			table_cell_consider_style(unit_len_ctx, cell, TOP,
					tc->col[c]);
			table_cell_consider_style(unit_len_ctx, cell, TOP,
					tc->group[c]);
		}
		if (cell->border[BOTTOM].width != 0 || group->next == NULL) {
			struct box *r = row;
			unsigned int rows = cell->rows;

			while (rows-- > 0 && r != NULL)
				r = r->next;
			if (r == NULL && group->next == NULL) {
				table_cell_consider_style(unit_len_ctx, cell,
						BOTTOM, tc->col[c]);
				table_cell_consider_style(unit_len_ctx, cell,
						BOTTOM, tc->group[c]);
			}
		}
	}
}

/* exported interface documented in html/table.h */
void table_used_border_for_cell(const css_unit_ctx *unit_len_ctx, struct box *cell)
{
	int side;

	assert(cell->type == BOX_TABLE_CELL);

	if (css_computed_border_collapse(cell->style) ==
	    CSS_BORDER_COLLAPSE_SEPARATE) {
		css_fixed width = 0;
		css_unit unit = CSS_UNIT_PX;

		/* Left border */
		cell->border[LEFT].style =
			css_computed_border_left_style(cell->style);
		css_computed_border_left_color(cell->style,
					       &cell->border[LEFT].c);
		css_computed_border_left_width(cell->style, &width, &unit);
		cell->border[LEFT].width = table_border_width_px(
				unit_len_ctx, cell->style, width, unit);

		/* Top border */
		cell->border[TOP].style =
			css_computed_border_top_style(cell->style);
		css_computed_border_top_color(cell->style,
					      &cell->border[TOP].c);
		css_computed_border_top_width(cell->style, &width, &unit);
		cell->border[TOP].width = table_border_width_px(
				unit_len_ctx, cell->style, width, unit);

		/* Right border */
		cell->border[RIGHT].style =
			css_computed_border_right_style(cell->style);
		css_computed_border_right_color(cell->style,
						&cell->border[RIGHT].c);
		css_computed_border_right_width(cell->style, &width, &unit);
		cell->border[RIGHT].width = table_border_width_px(
				unit_len_ctx, cell->style, width, unit);

		/* Bottom border */
		cell->border[BOTTOM].style =
			css_computed_border_bottom_style(cell->style);
		css_computed_border_bottom_color(cell->style,
						 &cell->border[BOTTOM].c);
		css_computed_border_bottom_width(cell->style, &width, &unit);
		cell->border[BOTTOM].width = table_border_width_px(
				unit_len_ctx, cell->style, width, unit);
	} else {
		/* Left border */
		table_used_left_border_for_cell(unit_len_ctx, cell);

		/* Top border */
		table_used_top_border_for_cell(unit_len_ctx, cell);

		/* Right border */
		table_used_right_border_for_cell(unit_len_ctx, cell);

		/* Bottom border */
		table_used_bottom_border_for_cell(unit_len_ctx, cell);

		/* Columns and column groups, which the four above skip */
		table_cell_consider_columns(unit_len_ctx, cell);
	}

	/* Finally, ensure that any borders configured as
	 * hidden or none have zero width. (c.f. layout_find_dimensions) */
	for (side = 0; side != 4; side++) {
		if (cell->border[side].style == CSS_BORDER_STYLE_HIDDEN ||
		    cell->border[side].style ==
		    CSS_BORDER_STYLE_NONE)
			cell->border[side].width = 0;
	}
}
