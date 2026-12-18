/*
 * Copyright 2026 NetSurf Browser Project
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
 */

/**
 * \file
 * `:hover` state tracking and restyle (see hover.h).
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dom/dom.h>
#include <libcss/libcss.h>
#include <libcss/shadow.h>

#include "css/utils.h"
#include "utils/corestrings.h"
#include "utils/errors.h"
#include "utils/nsurl.h"
#include "netsurf/types.h"
#include "netsurf/content_type.h"
#include "content/content_protected.h"
#include "desktop/gui_internal.h"
#include "utils/nsoption.h"

#include "html/box.h"
#include "html/box_construct.h"
#include "html/box_inspect.h"
#include "html/dom_event.h"
#include "html/hover.h"
#include "html/layout.h"
#include "content/hlcache.h"
#include "netsurf/content.h"
#include "html/object.h"
#include "html/private.h"
#include "html/style_features.h"

/**
 * Boxes re-selected for one change of hover state before the fast path
 * gives up and hands the work to a re-box.
 *
 * Only reached when the sheets put `:hover` somewhere other than a
 * selector's subject, since that is what makes a whole subtree suspect. A
 * card or a menu is tens of boxes; a limit in the hundreds keeps those
 * comfortably on the fast path and stops a `body:hover .x` rule from
 * turning every pointer move into a full-document selection.
 */
#define HOVER_RESTYLE_BUDGET 400

/** How far the ancestor chain is walked. Deeper than any real document. */
#define HOVER_CHAIN_MAX 256

/** How far a WEAK carrier -- an element matching only an element-type
 * `:hover` atom, `div:hover a` against any `<div>` -- may be descended into.
 * A rule written that way means a widget, so a few dozen boxes cover what it
 * can reach; a container whose subtree does not fit was never its subject.
 * Running out stops the descent, and unlike the main budget it does NOT buy
 * a re-box: weak evidence must not be able to order a rebuild. */
#define HOVER_WEAK_BUDGET 48

/** Elements a walk may name as re-box scopes before it gives up and hands
 * the whole chain top over instead. */
#define HOVER_SCOPE_MAX 24

/**
 * What changed between two computed styles for the same element.
 *
 * The order matters: the walk keeps the worst verdict it has seen.
 */
enum hover_diff {
	HOVER_DIFF_NONE = 0,	/**< nothing at all */
	HOVER_DIFF_PAINT,	/**< paint only, and nothing inherited: the
				 *   element's descendants cannot care */
	HOVER_DIFF_PAINT_DEEP,	/**< paint only, but an inherited property
				 *   (or the custom-property environment)
				 *   moved, so descendants must be redone */
	HOVER_DIFF_LAYOUT	/**< something geometric: only a re-box can
				 *   apply this */
};

/* ------------------------------------------------------------------------ */
/* Computed style comparison                                                */
/* ------------------------------------------------------------------------ */

/*
 * The comparison is deliberately one-sided. Reporting a difference that is
 * not really there costs a re-box that was not needed; missing one leaves
 * the screen showing a stale layout. So everything is treated as
 * layout-affecting unless it is named below as paint-only, and any property
 * whose value cannot be compared exactly (a list behind a pointer that is
 * allocated per style) counts as different.
 */

extern const char *nsk_hover_diff_prop;
extern int nsk_hover_diff_pseudo;

#define DIFF_ENUM(getter)						\
	do {								\
		if (getter(a) != getter(b))				\
		{							\
			nsk_hover_diff_prop = #getter;			\
			return true;					\
		}					\
	} while (0)

#define DIFF_LEN(getter)						\
	do {								\
		css_fixed la = 0, lb = 0;				\
		css_unit ua = CSS_UNIT_PX, ub = CSS_UNIT_PX;		\
		if (getter(a, &la, &ua) != getter(b, &lb, &ub) ||	\
		    la != lb || ua != ub) {				\
			nsk_hover_diff_prop = #getter;			\
			return true;					\
		}							\
	} while (0)

#define DIFF_VAL(getter, type)						\
	do {								\
		type va = 0, vb = 0;					\
		if (getter(a, &va) != getter(b, &vb) || va != vb) {	\
			nsk_hover_diff_prop = #getter;			\
			return true;					\
		}							\
	} while (0)

#define DIFF_PTR(getter, type)						\
	do {								\
		type pa = NULL;						\
		type pb = NULL;						\
		if (getter(a, &pa) != getter(b, &pb) || pa != pb) {	\
			nsk_hover_diff_prop = #getter;			\
			return true;					\
		}							\
	} while (0)

/**
 * Do two styles generate the same content?
 *
 * Like font-family below, the item list is allocated per computed style, so
 * the pointers differ between any two distinct styles and a pointer compare
 * calls every `::before { content: "" }` a change of generated content. That
 * is what kept consent.google.com's language-menu hover on the re-box path
 * after the pseudo-element classification was added: the only rule the
 * hover class carries is `::before { opacity }`, but the new ::before style
 * is a new object with its own copy of `content: ""`. Strings are interned
 * (lwc), so the items themselves compare by pointer.
 */
static bool hover_content_differs(const css_computed_style *a,
		const css_computed_style *b)
{
	const css_computed_content_item *ia = NULL, *ib = NULL;
	uint8_t ta, tb;

	ta = css_computed_content(a, &ia);
	tb = css_computed_content(b, &ib);

	if (ta != tb)
		return true;
	if (ta != CSS_CONTENT_SET)
		return false;
	if (ia == NULL || ib == NULL)
		return (ia != ib);

	for (;; ia++, ib++) {
		if (ia->type != ib->type)
			return true;
		switch (ia->type) {
		case CSS_COMPUTED_CONTENT_NONE:
			return false;
		case CSS_COMPUTED_CONTENT_STRING:
			if (ia->data.string != ib->data.string)
				return true;
			break;
		case CSS_COMPUTED_CONTENT_URI:
			if (ia->data.uri != ib->data.uri)
				return true;
			break;
		case CSS_COMPUTED_CONTENT_ATTR:
			if (ia->data.attr != ib->data.attr)
				return true;
			break;
		case CSS_COMPUTED_CONTENT_COUNTER:
			if (ia->data.counter.name != ib->data.counter.name ||
			    ia->data.counter.style != ib->data.counter.style)
				return true;
			break;
		case CSS_COMPUTED_CONTENT_COUNTERS:
			if (ia->data.counters.name != ib->data.counters.name ||
			    ia->data.counters.sep != ib->data.counters.sep ||
			    ia->data.counters.style != ib->data.counters.style)
				return true;
			break;
		default:
			/* the quote keywords carry no data */
			break;
		}
	}
}

/**
 * Do two styles name the same font stack?
 *
 * The name list is allocated per style, so the pointers always differ and
 * the contents have to be walked. Every other list-valued property here can
 * be left to a pointer comparison, because a difference there only costs
 * pessimism -- but font-family differs between essentially every pair of
 * distinct styles, and pessimism on it would sink the fast path entirely.
 */
static bool hover_font_family_differs(const css_computed_style *a,
		const css_computed_style *b)
{
	lwc_string **na = NULL, **nb = NULL;
	uint8_t ta, tb;
	size_t i;

	ta = css_computed_font_family(a, &na);
	tb = css_computed_font_family(b, &nb);

	if (ta != tb)
		return true;
	if (na == NULL || nb == NULL)
		return (na != nb);

	for (i = 0; na[i] != NULL && nb[i] != NULL; i++) {
		if (na[i] != nb[i])
			return true;
	}

	return (na[i] != nb[i]);
}

/**
 * Do two computed styles carry the same grid track list?
 *
 * The list is an array allocated per computed style, so the pointer compare
 * DIFF_PTR does says "different" for every pair of distinct styles -- and a
 * :hover restyle produces a distinct style by definition. Any element with a
 * track list therefore reported a layout difference on every pointer move,
 * which set needs_rebox, which threw away the walk's own list of changed
 * elements and fell back to the chain top -- the root -- so the note landed
 * on <html>, the incremental climb ran dry (INCDRY HTML:noparent) and the
 * whole document was rebuilt.
 *
 * ibm.com is grid all the way down (every Carbon card is
 * `display:grid` with a template), so moving the pointer across the page
 * cost a 2.5-3.5 s full re-box per link crossed: 10 of one load's 22 full
 * re-boxes, ~30 s. Compare the arrays instead.
 *
 * Line names are interned, so a pointer compare on those IS exact. The
 * terminator carries the name of the line after the last track, which is why
 * it is compared rather than just stopping there.
 *
 * (`quotes` and the two counter lists below are the same defect and are left
 * alone: they only allocate when the property is actually set, which is rare,
 * and no page has been seen paying for them.)
 */
static bool hover_grid_tracks_differ(const css_computed_grid_track *ta,
		const css_computed_grid_track *tb)
{
	if (ta == tb)
		return false;
	if (ta == NULL || tb == NULL)
		return true;

	for (;; ta++, tb++) {
		if (ta->min_type != tb->min_type || ta->name != tb->name)
			return true;
		if (ta->min_type == CSS_GRID_TRACK_END)
			return false;
		if (ta->max_type != tb->max_type ||
		    ta->repeat != tb->repeat ||
		    ta->min_value != tb->min_value ||
		    ta->min_unit != tb->min_unit ||
		    ta->max_value != tb->max_value ||
		    ta->max_unit != tb->max_unit)
			return true;
	}
}

/** The same, for `grid-template-areas`. */
static bool hover_grid_areas_differ(const css_computed_grid_areas *ga,
		const css_computed_grid_areas *gb)
{
	uint32_t i, n;

	if (ga == gb)
		return false;
	if (ga == NULL || gb == NULL)
		return true;
	if (ga->n_rows != gb->n_rows || ga->n_cols != gb->n_cols)
		return true;
	if (ga->names == NULL || gb->names == NULL)
		return (ga->names != gb->names);

	n = ga->n_rows * ga->n_cols;
	for (i = 0; i < n; i++) {
		if (ga->names[i] != gb->names[i])
			return true;
	}

	return false;
}

#define DIFF_TRACKS(getter)						\
	do {								\
		const css_computed_grid_track *ta = NULL, *tb = NULL;	\
		if (getter(a, &ta) != getter(b, &tb) ||			\
		    hover_grid_tracks_differ(ta, tb)) {			\
			nsk_hover_diff_prop = #getter;			\
			return true;					\
		}							\
	} while (0)

/**
 * Does anything that affects geometry differ?
 */
static bool hover_layout_differs(const css_computed_style *a,
		const css_computed_style *b, bool offsets)
{
	/* Box generation and flow */
	DIFF_ENUM(css_computed_display_static);
	DIFF_ENUM(css_computed_position);
	DIFF_ENUM(css_computed_float);
	DIFF_ENUM(css_computed_clear);
	DIFF_ENUM(css_computed_box_sizing);
	DIFF_ENUM(css_computed_overflow_x);
	DIFF_ENUM(css_computed_overflow_y);
	/* visibility is NOT here: unlike display it generates the box either
	 * way and keeps its space in the flow, so nothing about the geometry
	 * moves. It is an inherited paint property -- see
	 * hover_inherited_paint_differs(). */

	/* Dimensions and offsets */
	DIFF_LEN(css_computed_width);
	DIFF_LEN(css_computed_height);
	DIFF_LEN(css_computed_min_width);
	DIFF_LEN(css_computed_min_height);
	DIFF_LEN(css_computed_max_width);
	DIFF_LEN(css_computed_max_height);
	if (offsets) {
		DIFF_LEN(css_computed_top);
		DIFF_LEN(css_computed_right);
		DIFF_LEN(css_computed_bottom);
		DIFF_LEN(css_computed_left);
	}
	DIFF_LEN(css_computed_margin_top);
	DIFF_LEN(css_computed_margin_right);
	DIFF_LEN(css_computed_margin_bottom);
	DIFF_LEN(css_computed_margin_left);
	DIFF_LEN(css_computed_padding_top);
	DIFF_LEN(css_computed_padding_right);
	DIFF_LEN(css_computed_padding_bottom);
	DIFF_LEN(css_computed_padding_left);

	/* Borders: the width is geometry, and so is the style, which zeroes
	 * the width when it is `none` or `hidden`. Only the colour is paint,
	 * and it is handled by the caller. */
	DIFF_LEN(css_computed_border_top_width);
	DIFF_LEN(css_computed_border_right_width);
	DIFF_LEN(css_computed_border_bottom_width);
	DIFF_LEN(css_computed_border_left_width);
	DIFF_ENUM(css_computed_border_top_style);
	DIFF_ENUM(css_computed_border_right_style);
	DIFF_ENUM(css_computed_border_bottom_style);
	DIFF_ENUM(css_computed_border_left_style);

	/* Text metrics */
	if (hover_font_family_differs(a, b)) {
		nsk_hover_diff_prop = "font-family";
		return true;
	}
	DIFF_ENUM(css_computed_font_style);
	DIFF_ENUM(css_computed_font_variant);
	DIFF_ENUM(css_computed_font_weight);
	DIFF_LEN(css_computed_font_size);
	DIFF_LEN(css_computed_line_height);
	DIFF_LEN(css_computed_letter_spacing);
	DIFF_LEN(css_computed_word_spacing);
	DIFF_LEN(css_computed_text_indent);
	DIFF_LEN(css_computed_vertical_align);
	DIFF_ENUM(css_computed_text_align);
	DIFF_ENUM(css_computed_text_transform);
	DIFF_ENUM(css_computed_white_space);
	DIFF_ENUM(css_computed_overflow_wrap);
	DIFF_ENUM(css_computed_word_break);
	DIFF_ENUM(css_computed_line_break);
	DIFF_ENUM(css_computed_direction);
	DIFF_ENUM(css_computed_writing_mode);
	DIFF_ENUM(css_computed_unicode_bidi);

	/* Generated content and markers */
	if (hover_content_differs(a, b)) {
		nsk_hover_diff_prop = "content";
		return true;
	}
	DIFF_PTR(css_computed_counter_increment, const css_computed_counter *);
	DIFF_PTR(css_computed_counter_reset, const css_computed_counter *);
	DIFF_PTR(css_computed_quotes, lwc_string **);
	DIFF_PTR(css_computed_list_style_image, lwc_string *);
	DIFF_ENUM(css_computed_list_style_type);
	DIFF_ENUM(css_computed_list_style_position);

	/* Flex */
	DIFF_ENUM(css_computed_flex_direction);
	DIFF_ENUM(css_computed_flex_wrap);
	DIFF_LEN(css_computed_flex_basis);
	DIFF_VAL(css_computed_flex_grow, css_fixed);
	DIFF_VAL(css_computed_flex_shrink, css_fixed);
	DIFF_ENUM(css_computed_align_content);
	DIFF_ENUM(css_computed_align_items);
	DIFF_ENUM(css_computed_align_self);
	DIFF_ENUM(css_computed_justify_content);
	DIFF_ENUM(css_computed_justify_items);
	DIFF_ENUM(css_computed_justify_self);
	DIFF_VAL(css_computed_order, int32_t);

	/* Grid */
	DIFF_ENUM(css_computed_grid_auto_flow);
	DIFF_TRACKS(css_computed_grid_template_columns);
	DIFF_TRACKS(css_computed_grid_template_rows);
	DIFF_TRACKS(css_computed_grid_auto_columns);
	DIFF_TRACKS(css_computed_grid_auto_rows);
	{
		const css_computed_grid_areas *ga = NULL, *gb = NULL;

		if (css_computed_grid_template_areas(a, &ga) !=
				css_computed_grid_template_areas(b, &gb) ||
		    hover_grid_areas_differ(ga, gb)) {
			nsk_hover_diff_prop = "grid-template-areas";
			return true;
		}
	}
	DIFF_VAL(css_computed_grid_column_start, int32_t);
	DIFF_VAL(css_computed_grid_column_end, int32_t);
	DIFF_VAL(css_computed_grid_row_start, int32_t);
	DIFF_VAL(css_computed_grid_row_end, int32_t);
	{
		int side;

		for (side = 0; side < CSS_GRID_LINE_N_SIDES; side++) {
			if (css_computed_grid_line_name(a, side) !=
			    css_computed_grid_line_name(b, side))
				return true;
		}
	}

	/* Gaps, columns, tables */
	DIFF_LEN(css_computed_column_gap);
	DIFF_LEN(css_computed_row_gap);
	DIFF_LEN(css_computed_column_width);
	DIFF_VAL(css_computed_column_count, int32_t);
	DIFF_ENUM(css_computed_column_fill);
	DIFF_ENUM(css_computed_column_span);
	DIFF_LEN(css_computed_column_rule_width);
	DIFF_ENUM(css_computed_column_rule_style);
	DIFF_ENUM(css_computed_table_layout);
	DIFF_ENUM(css_computed_border_collapse);
	DIFF_ENUM(css_computed_caption_side);
	DIFF_ENUM(css_computed_empty_cells);
	{
		css_fixed ha = 0, va = 0, hb = 0, vb = 0;
		css_unit hua = CSS_UNIT_PX, vua = CSS_UNIT_PX;
		css_unit hub = CSS_UNIT_PX, vub = CSS_UNIT_PX;

		if (css_computed_border_spacing(a, &ha, &hua, &va, &vua) !=
		    css_computed_border_spacing(b, &hb, &hub, &vb, &vub) ||
		    ha != hb || va != vb || hua != hub || vua != vub)
			return true;
	}

	/* Replaced content, and the port's own layout inputs */
	DIFF_ENUM(css_computed_object_fit);
	{
		css_fixed na = 0, da = 0, nb = 0, db = 0;

		if (css_computed_aspect_ratio(a, &na, &da) !=
		    css_computed_aspect_ratio(b, &nb, &db) ||
		    na != nb || da != db)
			return true;
	}
	DIFF_VAL(css_computed_line_clamp, int32_t);

	/* Not geometry, but not paint either: hit testing reads it, and the
	 * cheap path only repaints. */
	DIFF_ENUM(css_computed_pointer_events);

	/* Paging and orphan control: cheap to compare, and nothing here has
	 * any business being on the paint path. */
	DIFF_ENUM(css_computed_break_before);
	DIFF_ENUM(css_computed_break_after);
	DIFF_ENUM(css_computed_break_inside);
	DIFF_ENUM(css_computed_page_break_before);
	DIFF_ENUM(css_computed_page_break_after);
	DIFF_ENUM(css_computed_page_break_inside);
	DIFF_VAL(css_computed_widows, int32_t);
	DIFF_VAL(css_computed_orphans, int32_t);
	DIFF_VAL(css_computed_z_index, int32_t);

	{
		css_computed_clip_rect ra, rb;
		uint8_t ta, tb;

		memset(&ra, 0, sizeof(ra));
		memset(&rb, 0, sizeof(rb));
		ta = css_computed_clip(a, &ra);
		tb = css_computed_clip(b, &rb);
		if (ta != tb || memcmp(&ra, &rb, sizeof(ra)) != 0)
			return true;
	}

	return false;
}

/**
 * Does an *inherited* paint property differ, so that the element's
 * descendants have to be re-selected as well?
 *
 * The custom-property environment counts: a descendant's var() reads it.
 */
static bool hover_inherited_paint_differs(const css_computed_style *a,
		const css_computed_style *b)
{
	DIFF_VAL(css_computed_color, css_color);
	DIFF_VAL(css_computed_accent_color, css_color);
	DIFF_VAL(css_computed_fill, css_color);
	DIFF_VAL(css_computed_stroke, css_color);
	DIFF_VAL(css_computed_fill_opacity, css_fixed);
	DIFF_VAL(css_computed_stroke_opacity, css_fixed);

	/* Inherited, and paint-only: the box stays exactly where it was and
	 * only stops being drawn. Hit testing reads it live off box->style
	 * (box_inspect.c, interaction.c), so swapping the style in place is
	 * enough there too -- which is why this can be on the cheap side
	 * where pointer-events, read by the same tests, is not.
	 *
	 * It has to be cheap. A blinking caret is a `visibility` toggle
	 * twice a second on one element, and classifying that as geometry
	 * bought a full re-box each time: beautifier.io's CodeMirror ran 151
	 * re-boxes in the few seconds after a click, and since a re-box
	 * rebuilds the textarea widget, the editor lost focus faster than
	 * anything could be typed into it. */
	DIFF_ENUM(css_computed_visibility);

	/* The cursor URL list is per style; the keyword is what the port
	 * acts on, so compare that alone rather than always saying "deep". */
	{
		lwc_string **ua = NULL, **ub = NULL;

		if (css_computed_cursor(a, &ua) != css_computed_cursor(b, &ub)) {
			nsk_hover_diff_prop = "cursor";
			return true;
		}
	}

	if (css_computed_style_same_custom(a, b) == false) {
		nsk_hover_diff_prop = "custom-env";
		return true;
	}

	return false;
}

#undef DIFF_ENUM
#undef DIFF_LEN
#undef DIFF_VAL
#undef DIFF_PTR

/**
 * Classify the difference between an element's old and new computed style.
 */
static enum hover_diff hover_classify(const css_computed_style *old_style,
		const css_computed_style *new_style)
{
	/* Computed styles are interned, so equal ones are the same object. */
	if (old_style == new_style)
		return HOVER_DIFF_NONE;

	if (old_style == NULL || new_style == NULL) {
		nsk_hover_diff_prop = "null-style";
		return HOVER_DIFF_LAYOUT;
	}

	if (hover_layout_differs(old_style, new_style, true))
		return HOVER_DIFF_LAYOUT;

	if (hover_inherited_paint_differs(old_style, new_style))
		return HOVER_DIFF_PAINT_DEEP;

	return HOVER_DIFF_PAINT;
}

/* old -> new of one set offset, in device px; false if the unit needs the
 * containing block. */
static bool hover_offset_delta(const css_unit_ctx *ctx,
		const css_computed_style *a, css_fixed va, css_unit ua,
		const css_computed_style *b, css_fixed vb, css_unit ub,
		int *delta)
{
	if (nscss_len_is_relative_to_box(ua) ||
	    nscss_len_is_relative_to_box(ub))
		return false;
	*delta = nscss_px_trunc(css_unit_len2device_px(b, ctx, vb, ub)) -
		 nscss_px_trunc(css_unit_len2device_px(a, ctx, va, ua));
	return true;
}

/**
 * Is old -> new nothing but a move of an absolutely positioned box?
 *
 * Monaco moves its hidden <textarea> and its cursor with `style.top/left` on
 * every keystroke. Classified as layout, each write rebuilt the editor's
 * overflow-guard (the textarea climbs to it) and repainted all of it. An
 * absolute or fixed box with one offset per axis is placed by that offset
 * alone -- its size and everything around it do not depend on it, given an
 * explicit width -- so the move is a shift by the difference.
 */
static bool hover_offset_move(html_content *html, const css_computed_style *a,
		const css_computed_style *b, int *dx, int *dy)
{
	const css_unit_ctx *ctx = &html->unit_len_ctx;
	css_fixed v[8] = { 0 }, wv = 0;
	css_unit u[8] = { 0 }, wu = CSS_UNIT_PX;
	uint8_t t[8];
	uint8_t pos = css_computed_position(a);
	int i;

	*dx = *dy = 0;
	if ((pos != CSS_POSITION_ABSOLUTE && pos != CSS_POSITION_FIXED) ||
	    css_computed_position(b) != pos ||
	    hover_layout_differs(a, b, false)) {
		return false;
	}

	/* 0..3: left right top bottom of a; 4..7: the same of b. All four
	 * getters share the value 1 for SET. */
	t[0] = css_computed_left(a, &v[0], &u[0]);
	t[1] = css_computed_right(a, &v[1], &u[1]);
	t[2] = css_computed_top(a, &v[2], &u[2]);
	t[3] = css_computed_bottom(a, &v[3], &u[3]);
	t[4] = css_computed_left(b, &v[4], &u[4]);
	t[5] = css_computed_right(b, &v[5], &u[5]);
	t[6] = css_computed_top(b, &v[6], &u[6]);
	t[7] = css_computed_bottom(b, &v[7], &u[7]);

	for (i = 0; i < 4; i += 2) {
		int *d = (i == 0) ? dx : dy;
		int lo = i, hi = i + 1;		/* left/top, right/bottom */

		if (t[lo] == t[lo + 4] && v[lo] == v[lo + 4] &&
		    u[lo] == u[lo + 4] && t[hi] == t[hi + 4] &&
		    v[hi] == v[hi + 4] && u[hi] == u[hi + 4])
			continue;		/* this axis did not move */
		if (t[lo] == CSS_LEFT_SET && t[lo + 4] == CSS_LEFT_SET &&
		    t[hi] != CSS_RIGHT_SET && t[hi + 4] != CSS_RIGHT_SET) {
			if (!hover_offset_delta(ctx, a, v[lo], u[lo],
					b, v[lo + 4], u[lo + 4], d))
				return false;
		} else if (t[hi] == CSS_RIGHT_SET &&
			   t[hi + 4] == CSS_RIGHT_SET &&
			   t[lo] != CSS_LEFT_SET &&
			   t[lo + 4] != CSS_LEFT_SET) {
			if (!hover_offset_delta(ctx, a, v[hi], u[hi],
					b, v[hi + 4], u[hi + 4], d))
				return false;
			*d = -*d;
		} else {
			return false;
		}
	}

	/* Shrink-to-fit takes the space the offset leaves: needs a width. */
	if (*dx != 0 && css_computed_width(b, &wv, &wu) != CSS_WIDTH_SET)
		return false;

	return true;
}

/* ------------------------------------------------------------------------ */
/* Applying a new style to the boxes                                        */
/* ------------------------------------------------------------------------ */

/**
 * Re-read the border colours a box caches.
 *
 * Everything else redraw reads live from box->style, but the border colour
 * and style are copied into the box during layout -- and the fast path runs
 * no layout. The widths are not touched: a change to one is classified as
 * geometry and never reaches here.
 */
static void hover_refresh_border_colours(struct box *box)
{
	if (box->type == BOX_TABLE_CELL) {
		/* Collapsed borders are resolved across cells in table.c;
		 * leave them to the re-box. */
		return;
	}

	css_computed_border_top_color(box->style, &box->border[TOP].c);
	css_computed_border_right_color(box->style, &box->border[RIGHT].c);
	css_computed_border_bottom_color(box->style, &box->border[BOTTOM].c);
	css_computed_border_left_color(box->style, &box->border[LEFT].c);
}

/**
 * Repoint the boxes inside  box that borrowed  from.
 *
 * Text boxes, inline containers, the inline-end marker and a list marker do
 * not own a style: box_create() hands them the element's, so replacing it
 * has to reach them all. The old style is about to be freed, and a box left
 * pointing at it is not stale, it is dangling.
 *
 * A child with selection results of its own is a different element, restyled
 * (or not) on its own account, so it and its subtree are left alone.
 */
static void hover_repoint_subtree(struct box *box, struct box *self,
		const css_computed_style *from, css_computed_style *to)
{
	struct box *child;

	if (box->style == from && (box->flags & STYLE_OWNED) == 0) {
		box->style = to;
	} else if (box->style == from && box->node == NULL &&
		   box->styles == NULL && to != NULL) {
		/* A pseudo element's box holds its own reference
		 * (box_create_pseudo); it follows the restyle too, trading
		 * that reference over rather than dropping it. */
		box->style = css_computed_style_ref(to);
		css_computed_style_destroy((css_computed_style *) from);
	}

	/* A list marker hangs off its own field, not the child list. */
	if (box->list_marker != NULL)
		hover_repoint_subtree(box->list_marker, self, from, to);

	for (child = box->children; child != NULL; child = child->next) {
		if (child->styles != NULL && child != self)
			continue;
		hover_repoint_subtree(child, self, from, to);
	}
}

/**
 * Repoint every box that borrowed  self's style at  to.
 *
 * Where they live is not obvious. A block element's text sits in an inline
 * container inside its box, but an INLINE element's text is a SIBLING of it:
 * box_construct() appends the run to the enclosing block's inline container,
 * between the element's box and its inline-end. So an inline element's own
 * boxes are that half-open run, not its child list.
 *
 * The walk must not stray outside it. Computed styles are INTERNED, so two
 * elements that cascade to the same values hold the very same pointer -- and
 * `<a>СТАРТ</a><a>ТОП 20</a><a>АВТОРЫ</a>` in one inline container is three
 * elements sharing one style object and one box list. Starting the walk at
 * the enclosing block, as this used to, reached the other links' text boxes:
 * they carry no results of their own (the results sit on the <a> box, which
 * IS skipped), so the "different element" test never saw them, and hovering
 * one menu item repainted all three in the hover colour.
 */
/**
 * The box after \a last in an inline run.
 *
 * A run is not confined to one inline container. A block-level child of an
 * inline element (`<a><div>card</div>more</a>`, which is how every React
 * site builds a clickable card) goes to the containing block, and
 * box_construct_element_after() then opens a NEW inline container beside it
 * for the rest of the run -- the inline-end marker included
 * (box_construct.c, "props.inline_container == NULL" at the after phase).
 * So when a container ends before the marker was reached, the run resumes
 * in the next inline container among the enclosing block's children.
 *
 * Walking `->next` alone stopped at the first container's end, and every
 * box in the later ones kept the style the caller was about to release.
 * airbnb.com, 2026-09-10: a focus restyle up the chain of a listing card
 * released the card link's results; the link's BOX_INLINE_END in the next
 * container was found with `count=0` by the following layout (STYLEDEAD
 * ... type=12), and the paint after the next re-box faulted in
 * css_computed_clip_path_get() on whatever the allocator had put in the
 * freed style since.
 */
static struct box *hover_run_next(struct box *last)
{
	struct box *ic;

	if (last->next != NULL)
		return last->next;

	for (ic = last->parent != NULL ? last->parent->next : NULL;
	     ic != NULL; ic = ic->next) {
		if (ic->type == BOX_INLINE_CONTAINER && ic->children != NULL)
			return ic->children;
	}
	return NULL;
}

static void hover_repoint_borrowed(struct box *self,
		const css_computed_style *from, css_computed_style *to)
{
	struct box *b;
	bool reached = false;

	hover_repoint_subtree(self, self, from, to);

	if (self->type != BOX_INLINE || self->inline_end == NULL)
		return;

	for (b = hover_run_next(self); b != NULL; ) {
		struct box *next;

		/* A line-wrapped inline is continued by CLONE boxes that
		 * layout_text_box_split() memdup'd from it: same node, same
		 * `styles` pointer, same inline_end. Reading one as a nested
		 * element skipped "its" run -- which is the rest of THIS run,
		 * inline-end included -- so the marker kept the old style
		 * after the install below released it (nytimes.com,
		 * 2026-09-06: STYLEDEAD on a BOX_INLINE_END, then the walk
		 * destroyed the freed block through the clone). */
		if (b->styles != NULL && (b->flags & CLONE) == 0) {
			/* A nested element owns its own run; skip it whole,
			 * from its box to its inline-end marker -- which may
			 * itself sit in a later container. */
			if (b->type == BOX_INLINE && b->inline_end != NULL)
				next = hover_run_next(b->inline_end);
			else
				next = hover_run_next(b);
		} else {
			hover_repoint_subtree(b, self, from, to);
			next = hover_run_next(b);
		}

		if (b == self->inline_end) {
			reached = true;
			break;
		}
		b = next;
	}

	/* The marker is the one box of the run whose address is known, so
	 * it never stays behind, whatever shape the walk above met. */
	if (!reached && self->inline_end->style == from &&
	    (self->inline_end->flags & STYLE_OWNED) == 0) {
		{ extern void nsk_log(const char *); static int budget = 20;
		  if (budget > 0) { budget--; char lb[96];
			snprintf(lb, sizeof(lb),
				 "HOVER run unreached self=%p end=%p par=%p/%p\n",
				 (void *) self, (void *) self->inline_end,
				 (void *) self->parent,
				 (void *) self->inline_end->parent);
			nsk_log(lb); } }
		self->inline_end->style = to;
	}
}

/**
 * Install freshly selected results on an element's box.
 */
static void hover_install(struct box *box, css_select_results *styles)
{
	css_select_results *old = box->styles;
	unsigned int i;

	for (i = 0; i < CSS_PSEUDO_ELEMENT_COUNT; i++) {
		if (old->styles[i] == NULL || old->styles[i] == styles->styles[i])
			continue;
		hover_repoint_borrowed(box, old->styles[i],
				styles->styles[i]);
	}

	box->styles = styles;
	box->style = styles->styles[CSS_PSEUDO_ELEMENT_NONE];

	/* The clones that continue a wrapped inline hold the SAME results
	 * pointer (see hover_repoint_borrowed), and `old` is about to go.
	 * They are not owners -- talloc_memdup() gave them no destructor --
	 * so they simply follow the element's box to the new block. */
	if (box->type == BOX_INLINE && box->inline_end != NULL) {
		struct box *b;

		/* Across containers, like the repoint above: a clone that
		 * continues the run past a block-level child sits in the
		 * next inline container of the enclosing block. */
		for (b = hover_run_next(box); b != NULL; b = hover_run_next(b)) {
			if ((b->flags & CLONE) && b->styles == old)
				b->styles = styles;
			if (b == box->inline_end)
				break;
		}
	}

	hover_refresh_border_colours(box);

	css_select_results_destroy(old);
}

/** Boxes examined for a box-shadow when sizing a repaint. */
#define HOVER_SHADOW_SCAN 512

/**
 * How far outside its own border box a subtree paints its box-shadows.
 *
 * A shadow is cast from offsets nothing in the box geometry records: the
 * descendant bbox stops at the border box (layout_get_box_bbox()), and
 * `overflow` never clips a shadow. Returned as one scalar and applied on all
 * four sides -- a shadow is a decoration a handful of pixels wide, and paying
 * for a couple of those in over-repaint is cheaper than four running maxima.
 */
static int hover_shadow_outset(const html_content *html,
		const struct box *box, int *budget)
{
	const css_shadow_list *list = NULL;
	const struct box *child;
	uint32_t index;
	int max = 0;
	int n;

	if (*budget <= 0) {
		return 0;
	}
	(*budget)--;

	if (box->style != NULL &&
	    (index = css_computed_box_shadow(box->style)) != 0 &&
	    css_shadow_get(index, &list) == CSS_OK && list != NULL) {
		for (n = 0; n < (int) list->n_shadows; n++) {
			const css_shadow *s = &list->shadows[n];
			const css_unit_ctx *uc = &html->unit_len_ctx;
			int dx, dy, blur, spread, out;

			if (s->inset) {
				continue;
			}

			dx = nscss_len2px_pct(box->style, uc, s->x, s->x_unit,
					0);
			dy = nscss_len2px_pct(box->style, uc, s->y, s->y_unit,
					0);
			blur = nscss_len2px_pct(box->style, uc, s->blur,
					s->blur_unit, 0);
			spread = nscss_len2px_pct(box->style, uc, s->spread,
					s->spread_unit, 0);

			out = (blur < 0 ? 0 : blur) + (spread < 0 ? 0 : spread);
			out += (abs(dx) > abs(dy)) ? abs(dx) : abs(dy);

			if (out > max) {
				max = out;
			}
		}
	}

	for (child = box->children; child != NULL; child = child->next) {
		int v = hover_shadow_outset(html, child, budget);

		if (v > max) {
			max = v;
		}
	}

	return max;
}

/**
 * Ask for a box to be repainted, with everything it paints outside itself.
 *
 * html__redraw_a_box() covers the padding box, which is all a form control
 * needs; a hover that changes a border colour paints outside it.
 *
 * The border box is not the whole of what a box puts on screen. Its
 * descendants can hang out of it -- and a box that has just been hidden has to
 * be repainted over everything it WAS showing, or the part outside is left
 * standing. kolibrios.org's language menu closed onto its own leftovers: the
 * `::before` arrow above the panel (`descendant_y0` is -20 there) and the
 * bands of `box-shadow` around it survived every close, because the request
 * stopped at the panel's own rectangle plus four pixels.
 *
 * An inline box is repainted through its container. Its own x/y/width/height
 * describe one fragment, and a link that wraps across two lines has the rest
 * of itself in text boxes that are its siblings -- repainting the box alone
 * would leave the second line showing the old colour.
 */
static void hover_redraw_box(html_content *html, struct box *box)
{
	int x, y, x0, y0, x1, y1;
	int budget = HOVER_SHADOW_SCAN;
	/* An outline is drawn outside the border box; a few pixels of slack
	 * costs less than resolving its width. */
	const int slack = 4;

	while ((box->type == BOX_INLINE || box->type == BOX_INLINE_END ||
		box->type == BOX_TEXT) && box->parent != NULL) {
		box = box->parent;
	}

	if (box_coords_safe(box, &x, &y) == false) {
		return;	/* unplaced float mid-re-box: the reflow repaints */
	}

	x0 = x - box->border[LEFT].width;
	y0 = y - box->border[TOP].width;
	x1 = x + box->padding[LEFT] + box->width + box->padding[RIGHT] +
			box->border[RIGHT].width;
	y1 = y + box->padding[TOP] + box->height + box->padding[BOTTOM] +
			box->border[BOTTOM].width;

	if (x + box->descendant_x0 < x0)
		x0 = x + box->descendant_x0;
	if (y + box->descendant_y0 < y0)
		y0 = y + box->descendant_y0;
	if (x + box->descendant_x1 > x1)
		x1 = x + box->descendant_x1;
	if (y + box->descendant_y1 > y1)
		y1 = y + box->descendant_y1;

	{
		int out = hover_shadow_outset(html, box, &budget) + slack;

		x0 -= out;
		y0 -= out;
		x1 += out;
		y1 += out;
	}

	content__request_redraw((struct content *) html, x0, y0,
			x1 - x0, y1 - y0);
}

/* ------------------------------------------------------------------------ */
/* The restyle walk                                                         */
/* ------------------------------------------------------------------------ */

struct hover_walk {
	html_content *html;
	const css_computed_style *root_style;
	int budget;		/**< boxes left to re-select */
	bool reach;		/**< sheets style descendants off :hover */
	/** ...and the sheets name WHICH elements a rule can reach off, so
	 * the descent is decided per chain element rather than per page.
	 * Only the :hover path sets this; :focus-within has no equivalent
	 * report and stays page-wide. */
	bool carrier_gate;
	/** Can the chain element currently being walked restyle anything
	 * below it? Set once per chain element, read all the way down its
	 * subtree -- the elements inside it are visited BECAUSE of it. */
	bool reach_here;
	/** Chain elements whose descent the carrier gate skipped, for the
	 * trace. */
	int gated;
	/** Boxes left in the weak carrier's own allowance, or -1 when the
	 * carrier is strong and only the main budget applies. */
	int weak_left;
	bool needs_rebox;	/**< the walk could not say WHAT moved: it
				 *   ran out of budget, or a selection
				 *   failed. The caller falls back to the
				 *   chain top. */
	/** Elements whose own boxes have to be rebuilt, named individually.
	 * A layout difference is a fact about ONE element; escalating it to
	 * the chain top is what turned a nav link's hover into a rebuild of
	 * the site header and the whole topic list beside it. */
	bool collect;
	int nscopes;
	dom_node *scopes[HOVER_SCOPE_MAX];	/**< referenced */
};

/**
 * Name \a node as a re-box scope. Returns false when the caller must
 * escalate instead -- collection is off, or the list is full.
 */
static bool hover_scope_note(struct hover_walk *w, dom_node *node)
{
	int i;

	if (w->collect == false || node == NULL)
		return false;

	for (i = 0; i < w->nscopes; i++) {
		if (w->scopes[i] == node)
			return true;
	}

	if (w->nscopes == HOVER_SCOPE_MAX)
		return false;

	w->scopes[w->nscopes++] = dom_node_ref(node);
	return true;
}

static void hover_scopes_free(struct hover_walk *w)
{
	int i;

	for (i = 0; i < w->nscopes; i++)
		dom_node_unref(w->scopes[i]);
	w->nscopes = 0;
}

/**
 * The style this box's element inherits from.
 *
 * Down the DOM, not down the box tree -- box_parent_style_for_node() is the
 * same walk box construction used to select this element in the first place,
 * and a re-selection that disagreed with it computes a DIFFERENT element's
 * inheritance. The two only coincide for a block: the children of an inline
 * element are appended to the enclosing block's inline container, so the DOM
 * parent's box is their sibling and box->parent is the block above both.
 *
 * kolibrios.org's language switch is exactly that shape --
 * `<span id=lang-switch><img></span>` inside `<nav id=menu>` -- and the walk
 * up the box tree handed the image `#menu`'s `cursor: default` instead of the
 * span's `pointer`. Hovering the flag replaced its style with that one, so
 * the pointer turned back into an arrow the moment it arrived (and the same
 * miss took `#ffe36a` off the `<font>` inside the selected nav link).
 *
 * The box-tree walk stays as the fallback: an anonymous box has no node, and
 * a box whose ancestors are not yet registered has no DOM answer either.
 */
static const css_computed_style *hover_parent_style(struct box *box)
{
	struct box *p;

	if (box->node != NULL) {
		const css_computed_style *s =
				box_parent_style_for_node(box->node);

		if (s != NULL)
			return s;
	}

	for (p = box->parent; p != NULL; p = p->parent) {
		if (p->style != NULL)
			return p->style;
	}

	return NULL;
}

static bool hover_walk_box(struct hover_walk *w, struct box *box);

/**
 * Walk what is inside  box in the DOM sense.
 *
 * For a block that is its child list. For an INLINE element it is not: its
 * content was appended to the enclosing block's inline container, so its DOM
 * descendants are the boxes between it and its inline-end, as siblings.
 */
static void hover_walk_inside(struct hover_walk *w, struct box *box)
{
	struct box *child;

	if (box->type == BOX_INLINE && box->inline_end != NULL) {
		/* Across containers, like hover_repoint_borrowed(): a
		 * block-level child of the inline sits between two of the
		 * enclosing block's inline containers, and the run resumes
		 * in the second. The block itself is a sibling of the
		 * containers, so it is visited on the way past. */
		for (child = box->next;
		     child != NULL && child != box->inline_end; ) {
			hover_walk_box(w, child);
			if (child->next != NULL) {
				child = child->next;
				continue;
			}
			for (child = child->parent != NULL ?
					child->parent->next : NULL;
			     child != NULL; child = child->next) {
				if (child->type == BOX_INLINE_CONTAINER) {
					if (child->children == NULL)
						continue;
					child = child->children;
					break;
				}
				hover_walk_box(w, child);
			}
		}
		return;
	}

	for (child = box->children; child != NULL; child = child->next)
		hover_walk_box(w, child);
}

/**
 * Ask for a background image the box is not already holding.
 *
 * \param html   the document
 * \param box    the box being restyled
 * \param image  the new style's image URL
 * \param have   the object the box currently paints there, or NULL
 * \param layer  index into box->bg_layers, ignored unless is_layer
 * \param is_layer  true for a layer beneath the top background
 */
static void hover_refetch_bg(html_content *html, struct box *box,
		lwc_string *image, struct hlcache_handle *have,
		unsigned int layer, bool is_layer)
{
	static const content_type image_types = CONTENT_IMAGE;
	const char *str = lwc_string_data(image);
	size_t len = lwc_string_length(image);
	nsurl *url;

	/* A gradient the CSS preprocessor rewrote to an x-grad: url is
	 * decoded onto the box at construction and has no object. */
	if (len >= 7 && strncmp(str, "x-grad:", 7) == 0) {
		return;
	}

	if (nsurl_create(str, &url) != NSERROR_OK) {
		return;
	}

	/* Already the image being painted: a restyle that left the URL
	 * alone must not queue the fetch again. */
	if (have != NULL && hlcache_handle_get_url(have) != NULL &&
			nsurl_compare(hlcache_handle_get_url(have), url,
				NSURL_COMPLETE)) {
		nsurl_unref(url);
		return;
	}

	/* This box already fetched that image on an earlier swap: reuse it
	 * rather than growing object_list on every hover in and out. */
	if (html_object_reuse_background(html, url, box,
			is_layer ? HTML_OBJECT_BACKGROUND_LAYER :
				   HTML_OBJECT_BACKGROUND,
			is_layer ? layer : 0)) {
		nsurl_unref(url);
		return;
	}

	if (is_layer) {
		(void) html_fetch_object_bg_layer(html, url, box,
				image_types, layer);
	} else {
		(void) html_fetch_object(html, url, box, image_types,
				HTML_OBJECT_BACKGROUND);
	}

	nsurl_unref(url);
}

/**
 * Fetch whatever background images a paint-only restyle newly named.
 *
 * The fetch for a background image is started by box construction, which
 * is the one thing this path exists to skip -- so a style swap that changes
 * WHICH image is painted leaves the box holding the old object, or none.
 * imgur.com's tag cover is exactly that: the page renders `.TagsCover-bg`
 * with an empty cover id (`https://i.imgur.com/.jpg`, which 302s away), and
 * writes the real `background-image` inline once its API answers. The
 * computed style carried the photo and nothing ever asked for it, so the
 * hero stayed flat grey where Chrome shows the cover.
 *
 * Layers beneath the top one land in an array box construction sized, so a
 * style that grew new layers is left to the re-box that a layer count change
 * asks for anyway; only the slots that exist are refreshed here.
 */
static void hover_refresh_bg_objects(html_content *html, struct box *box)
{
	const css_computed_bg_layer *layers = NULL;
	lwc_string *image = NULL;
	unsigned int i;

	if (box->style == NULL) {
		return;
	}

	if (css_computed_background_image(box->style, &image) ==
			CSS_BACKGROUND_IMAGE_IMAGE && image != NULL) {
		hover_refetch_bg(html, box, image, box->background, 0, false);
	}

	if (css_computed_background_layers(box->style, &layers) !=
			CSS_BACKGROUND_LAYERS_SET || layers == NULL) {
		return;
	}

	for (i = 0; i < box->n_bg_layers && layers[i].set != 0; i++) {
		if ((layers[i].set & CSS_BG_LAYER_IMAGE) == 0 ||
		    layers[i].image_type != CSS_BACKGROUND_IMAGE_IMAGE ||
		    layers[i].image == NULL) {
			continue;
		}

		hover_refetch_bg(html, box, layers[i].image,
				box->bg_layers[i].content, i, true);
	}
}

/**
 * Swap in a paint-only style, and repaint whatever it moved.
 *
 * `transform: translate()` is not painted from the style -- layout bakes it
 * into box->x/y (layout_apply_transforms()) -- so a style swap with no
 * re-layout behind it leaves the box at the offset the OLD transform gave
 * it. That is exactly the write Popper and every dropdown library makes:
 * `el.style.transform = "translate(200px, 10px)"`, then measure. The box has
 * to be shifted here, or the change only lands when some unrelated mutation
 * forces a reflow -- tests/jscheck.html measured it not landing at all.
 *
 * The old offset has to be taken before hover_install(), which destroys the
 * results object the old computed style belongs to.
 *
 * Both positions are repainted: the box vacates one rectangle and arrives in
 * another, and the one it left would keep the stale pixels.
 */
/* A box moved without a layout: its ancestors' descendant extents (which
 * redraw culls against) must still cover where it is now. */
static void hover_grow_extents(struct box *box)
{
	int x0 = box->descendant_x0 < 0 ? box->descendant_x0 : 0;
	int y0 = box->descendant_y0 < 0 ? box->descendant_y0 : 0;
	int x1 = box->descendant_x1 > box->width ? box->descendant_x1 :
			box->width;
	int y1 = box->descendant_y1 > box->height ? box->descendant_y1 :
			box->height;
	struct box *b = box, *p;

	x0 -= box->border[LEFT].width;
	y0 -= box->border[TOP].width;
	x1 += box->padding[LEFT] + box->padding[RIGHT] +
			box->border[RIGHT].width;
	y1 += box->padding[TOP] + box->padding[BOTTOM] +
			box->border[BOTTOM].width;
	for (p = box->parent; p != NULL; b = p, p = p->parent) {
		x0 += b->x;
		x1 += b->x;
		y0 += b->y;
		y1 += b->y;
		if (x0 < p->descendant_x0)
			p->descendant_x0 = x0;
		if (y0 < p->descendant_y0)
			p->descendant_y0 = y0;
		if (x1 > p->descendant_x1)
			p->descendant_x1 = x1;
		if (y1 > p->descendant_y1)
			p->descendant_y1 = y1;
	}
}

static void hover_reinstall_painted(html_content *html, struct box *box,
		css_select_results *styles, int mdx, int mdy, bool quiet)
{
	int otx = 0, oty = 0, ntx = 0, nty = 0;
	bool moved;

	(void) layout_box_translate_for(&html->unit_len_ctx, box, box->style,
			&otx, &oty);

	hover_install(box, styles);
	hover_refresh_bg_objects(html, box);

	(void) layout_box_translate_for(&html->unit_len_ctx, box, box->style,
			&ntx, &nty);
	layout_box_refresh_scaled_hit(box);

	moved = (otx != ntx || oty != nty || mdx != 0 || mdy != 0);
	if (moved) {
		/* Repaint where it was, then move it and repaint where it is. */
		hover_redraw_box(html, box);
		box->x += ntx - otx + mdx;
		box->y += nty - oty + mdy;
		if (mdx != 0 || mdy != 0)
			hover_grow_extents(box);
	} else if (quiet) {
		return;		/* nothing this box paints has changed */
	}

	hover_redraw_box(html, box);
}


/**
 * Look at the element children of  box that have NO box.
 *
 * hover_walk_inside() walks the box tree, and an element that is
 * `display: none` at rest is not in it. That is exactly what a CSS-only
 * dropdown is: cnn.com's "More" menu is `.header__nav-more:hover >
 * .header__nav-item-dropdown { display: block }` over a child that is
 * `display: none` until the pointer arrives. The DIV itself re-selected to
 * a paint-only change (its hover background), the walk went inside it,
 * found the one text box and stopped -- the dropdown was never selected,
 * so nothing asked for the re-box that would have built it.
 *
 * So, for a walked element, re-select each boxless element child against
 * the element's (new) style and ask for a re-box if it would now generate
 * a box. Only when the sheets put `:hover` off the subject (w->reach) --
 * otherwise no rule can flip a child on an ancestor's state.
 *
 * Skipped inside replaced and form boxes: an inline `<svg>`'s `<path>`s and
 * a `<select>`'s `<option>`s have no box of their own by design and would
 * read as "newly visible" on every pointer move.
 */
static void hover_check_unboxed(struct hover_walk *w, struct box *box)
{
	dom_node *child = NULL;
	bool done = false;

	if (w->reach_here == false || w->needs_rebox || box->node == NULL ||
	    box->style == NULL || box->object != NULL ||
	    box->gadget != NULL || box->iframe != NULL)
		return;

	if (dom_node_get_first_child(box->node, &child) != DOM_NO_ERR)
		return;

	while (child != NULL && w->needs_rebox == false && done == false) {
		dom_node *next = NULL;
		dom_node_type t = DOM_TEXT_NODE;

		if (dom_node_get_node_type(child, &t) == DOM_NO_ERR &&
		    t == DOM_ELEMENT_NODE && box_for_node(child) == NULL) {
			if (w->budget-- <= 0) {
				w->needs_rebox = true;
			} else if (w->weak_left == 0) {
				/* Out of the weak carrier's allowance: stop
				 * looking rather than escalate. */
				break;
			} else {
				css_select_results *st;
				uint8_t d;

				html_style_cache_drop(child);
				if (w->weak_left > 0)
					w->weak_left--;
				st = html_box_get_style(w->html, box->style,
						w->root_style, child, false);
				if (st == NULL) {
					w->needs_rebox = true;
				} else {
					d = css_computed_display(st->styles[
						CSS_PSEUDO_ELEMENT_NONE],
						false);
					if (d != CSS_DISPLAY_NONE &&
					    d != CSS_DISPLAY_CONTENTS) {
						extern void nsk_log(const char *);
						static int budget = 20;

						if (budget > 0) {
							budget--;
							nsk_log("HOVER unboxed child "
								"becomes visible\n");
						}
						if (hover_scope_note(w,
								box->node) ==
								false)
							w->needs_rebox = true;
						else
							done = true;
					}
					css_select_results_destroy(st);
				}
			}
		}

		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(child);
		child = next;
	}

	if (child != NULL)
		dom_node_unref(child);
}

/**
 * Re-select one element box and apply the result.
 *
 * 
eturn true if everything inside the element was visited too, so that a
 *         caller working outwards-in knows the rest of the chain is covered.
 */
static bool hover_restyle_box(struct hover_walk *w, struct box *box)
{
	css_select_results *styles;
	enum hover_diff diff;
	unsigned int i;
	int mdx = 0, mdy = 0;
	bool quiet = false;

	if (w->budget-- <= 0) {
		w->needs_rebox = true;
		return false;
	}
	if (w->weak_left > 0)
		w->weak_left--;

	/* Never through the style cache: it is keyed on the element and its
	 * inherited styles, and knows nothing of the pointer. Both the entry
	 * that is there and the one this would write are wrong for the other
	 * hover state. */
	html_style_cache_drop(box->node);

	styles = html_box_get_style(w->html, hover_parent_style(box),
			w->root_style, box->node, false);
	if (styles == NULL) {
		w->needs_rebox = true;
		return false;
	}

	nsk_hover_diff_prop = "?";
	diff = hover_classify(box->style,
			styles->styles[CSS_PSEUDO_ELEMENT_NONE]);

	/* Only the custom-property environment differs -- a re-parsed sheet
	 * hands out new environment objects with the same values. Nothing
	 * this box paints changed; the descendants are still walked (PAINT_DEEP)
	 * and repaint themselves if their own styles did move. Monaco's
	 * editor rebuilds its <style> on edits, and every pointer move then
	 * repainted the whole editor through the hover walk. */
	if (diff == HOVER_DIFF_PAINT_DEEP &&
	    css_computed_style_equal_but_custom(box->style,
			styles->styles[CSS_PSEUDO_ELEMENT_NONE])) {
		quiet = true;
	}

	/* An absolute box that only moved: a shift, not a re-box. */
	if (diff == HOVER_DIFF_LAYOUT && box->node != NULL &&
	    box_for_node(box->node) == box &&
	    hover_offset_move(w->html, box->style,
			styles->styles[CSS_PSEUDO_ELEMENT_NONE], &mdx, &mdy)) {
		diff = hover_inherited_paint_differs(box->style,
				styles->styles[CSS_PSEUDO_ELEMENT_NONE]) ?
				HOVER_DIFF_PAINT_DEEP : HOVER_DIFF_PAINT;
	}

	/* A `::before` or `::after` is classified like the element itself.
	 * Its box borrows the pseudo style straight out of box->styles, so
	 * hover_install()'s repoint already moves it to the new one, and the
	 * element's repaint covers it -- which makes a paint-only change
	 * there exactly as cheap as one on the element. One that appears or
	 * disappears (NULL either side), or whose `content` or geometry moved,
	 * is a box that only construction can make or remove, so it still
	 * goes to the re-box. Both are interned and NULL on the overwhelming
	 * majority of elements, so the common case is a pointer compare.
	 *
	 * This used to send EVERY pseudo difference to the re-box. The hover
	 * highlight in consent.google.com's language menu is a Material
	 * ripple: the row's overlay span gets a class whose only rule is
	 * `::before { opacity: 0.08 }`, and that cost a band re-box of the
	 * whole page below the menu plus a two-thirds-of-the-screen blit
	 * (~110 ms) per row the pointer crossed. The walk keeps the worst
	 * verdict it has seen, and the enum is ordered for that. */
	for (i = CSS_PSEUDO_ELEMENT_NONE + 1;
	     i < CSS_PSEUDO_ELEMENT_COUNT && diff != HOVER_DIFF_LAYOUT; i++) {
		enum hover_diff pd;

		if (box->styles->styles[i] == styles->styles[i])
			continue;
		pd = hover_classify(box->styles->styles[i], styles->styles[i]);
		if (pd != HOVER_DIFF_NONE &&
		    !css_computed_style_equal_but_custom(
				box->styles->styles[i], styles->styles[i]))
			quiet = false;
		if (pd > diff)
			diff = pd;
		if (pd == HOVER_DIFF_LAYOUT)
			nsk_hover_diff_pseudo = (int) i;
	}


	switch (diff) {
	case HOVER_DIFF_LAYOUT:
		css_select_results_destroy(styles);
		/* Only THIS element's boxes have to be rebuilt, and the note
		 * that says so rebuilds its subtree with it -- so the walk
		 * need not descend into it, and can carry on over its
		 * siblings instead of abandoning the pass. Escalating to
		 * `needs_rebox` (and from there to the top of the hover
		 * chain) is the fallback for when the list is full. */
		if (hover_scope_note(w, box->node) == false) {
			w->needs_rebox = true;
			return false;
		}
		return true;

	case HOVER_DIFF_NONE:
		css_select_results_destroy(styles);
		/* The element's own style did not move, so nothing it passes
		 * down did either. What is inside it is worth visiting only
		 * if a rule can select it off an ancestor's hover state. */
		if (w->reach_here == false)
			return false;
		break;

	case HOVER_DIFF_PAINT:
		hover_reinstall_painted(w->html, box, styles, mdx, mdy, quiet);
		if (w->reach_here == false)
			return false;
		break;

	case HOVER_DIFF_PAINT_DEEP:
		hover_reinstall_painted(w->html, box, styles, mdx, mdy, quiet);
		break;
	}

	hover_walk_inside(w, box);
	hover_check_unboxed(w, box);

	/* Covered, unless a weak carrier's allowance ran out on the way
	 * down: then the rest of the chain still has to be walked. */
	return w->weak_left != 0;
}

/**
 * Walk down to the element boxes at or below  box.
 *
 * 
eturn true if the whole subtree was covered.
 */
static bool hover_walk_box(struct hover_walk *w, struct box *box)
{
	struct box *child;
	bool covered = true;

	if (w->needs_rebox)
		return false;

	/* The weak carrier's allowance is spent per BOX, not per selection,
	 * so a subtree of boxless wrappers cannot walk past it either. Out
	 * of it the descent stops where it stands: nothing is escalated, and
	 * -- reported as NOT covered -- the chain walk carries on inwards to
	 * the elements the pointer is actually on, which are the ones whose
	 * own `:hover` rules the reader can see. */
	if (w->weak_left == 0)
		return false;

	/* A CLONE is the continuation of a wrapped inline, not an element:
	 * it shares the original's node and `styles`, and restyling it here
	 * installed a fresh block and freed the one the original still held
	 * (nytimes.com, 2026-09-06). The original's own restyle carries the
	 * clone along (hover_install). */
	if (box->node != NULL && box->styles != NULL &&
	    (box->flags & CLONE) == 0)
		return hover_restyle_box(w, box);

	for (child = box->children; child != NULL; child = child->next) {
		if (hover_walk_box(w, child) == false)
			covered = false;
	}

	return covered;
}

/**
 * Restyle everything a change of hover state on  node can have moved.
 *
 * 
eturn true if the element's descendants were covered as well.
 */
static bool hover_restyle_element(struct hover_walk *w, dom_node *node)
{
	struct box *box = box_for_node(node);

	if (box == NULL) {
		/* No box, so nothing to paint here -- and nothing to descend
		 * through either, so the caller keeps working inwards. */
		return false;
	}

	/* A mapped box names its element back. One that does not is not
	 * this element's box at all: the mapping outlived the box (it is
	 * retired in box_talloc_destructor() now, so this should not fire)
	 * and whatever the allocator put there since is not for restyling.
	 * Said once, so a recurrence is visible in the log. */
	if (box->node != node) {
		extern void nsk_log(const char *);
		static int budget = 8;

		if (budget > 0) {
			char b[96];

			budget--;
			snprintf(b, sizeof(b),
				 "HOVERSTALE box=%p node=%p boxnode=%p\n",
				 (void *) box, (void *) node,
				 (void *) box->node);
			nsk_log(b);
		}
		return false;
	}

	return hover_walk_box(w, box);
}

/* ------------------------------------------------------------------------ */
/* Chain bookkeeping                                                        */
/* ------------------------------------------------------------------------ */

/**
 * The nearest element at or above \a node, or NULL. Returns a new reference.
 *
 * Hit testing hands back whatever node owns the box under the pointer, which
 * for a run of text is the text node. `:hover` is an element state.
 */
static dom_node *hover_nearest_element(dom_node *node)
{
	dom_node *n = dom_node_ref(node);
	int depth = 0;

	while (n != NULL && depth++ < HOVER_CHAIN_MAX) {
		dom_node_type type = DOM_ELEMENT_NODE;
		dom_node *parent = NULL;

		if (dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE) {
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
 * Is \a node inside \a ancestor (or the same element)?
 */
static bool hover_contains(dom_node *ancestor, dom_node *node)
{
	bool contains = false;

	if (ancestor == NULL || node == NULL)
		return false;

	if (dom_node_contains(ancestor, node, &contains) != DOM_NO_ERR)
		return false;

	return contains;
}

/**
 * Collect the part of  from's ancestor chain that is not also above  to.
 *
 * Those are exactly the elements whose hover state changed: the two chains
 * share a common ancestor, and from it upwards everything is hovered both
 * before and after. Entries come out innermost first, each holding a
 * reference.
 *
 * 
eturn the number collected
 */
static int hover_chain(dom_node *from, dom_node *to,
		dom_node **chain, int max)
{
	dom_node *n;
	int len = 0;

	for (n = dom_node_ref(from); n != NULL && len < max; ) {
		dom_node *parent = NULL;

		if (hover_contains(n, to)) {
			dom_node_unref(n);
			return len;
		}

		chain[len++] = n;	/* keeps the reference */

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR)
			parent = NULL;
		n = parent;
	}

	if (n != NULL)
		dom_node_unref(n);

	return len;
}

static void hover_chain_free(dom_node **chain, int len)
{
	while (len > 0)
		dom_node_unref(chain[--len]);
}

/**
 * The outermost element whose state a move from \a from to \a to changed.
 *
 * That is hover_chain()'s last entry: a child of the two chains' common
 * ancestor, since from the ancestor upwards the state is the same before and
 * after. Its subtree therefore contains everything hover_invalidate_chain()
 * retires on this side of the move, which makes it exactly the right re-box
 * target -- the difference between rebuilding a panel and rebuilding the
 * document. Returns a new reference, or NULL when nothing changed.
 */
static dom_node *hover_chain_top(dom_node *from, dom_node *to)
{
	dom_node *n = (from != NULL) ? dom_node_ref(from) : NULL;
	dom_node *top = NULL;
	int depth = 0;

	/* No other end: the climb below has nothing to stop at, so it walks
	 * to the root EVERY time -- and the root is the one answer this
	 * cannot use. `<html>`'s box IS the root and has no parent to splice
	 * against, so a note on it runs the resolution dry
	 * (`INCDRY HTML:noparent`) and buys a FULL document rebuild. On
	 * one.com that was `REBOXFULL ms=2680 sel=891` -- 2.7 seconds, paid
	 * on the way INTO the page, before the reader had clicked anything,
	 * because the focus arriving on a header button is a move from
	 * nothing (`FOCUSTRACE ... from=(none)`).
	 *
	 * The state really did change all the way up -- `<html>` is
	 * `:focus-within` now -- but what this returns is only the re-box
	 * SCOPE. hover_invalidate_chain() retires the cached styles along
	 * the whole chain either way, so an ancestor that restyles is still
	 * recomputed; what it gives up is having its subtree rebuilt in the
	 * SAME pass, the bounded gap this engine already accepts for
	 * `:has()` on an ancestor. In exchange the scope is the element
	 * itself, which splices.
	 *
	 * The principled version is to ask the sheets whether any rule with
	 * `:hover`/`:focus-within` could have the root as its subject --
	 * html_style_features_* is where that would live -- and climb only
	 * then. No page seen so far styles `html:hover`. */
	if (n != NULL && to == NULL) {
		{ extern void nsk_log(const char *);
		  extern int nsk_log_hot_enabled;
		  static int budget = 20;
		  if (budget > 0 && nsk_log_hot_enabled) { budget--;
			dom_string *nm = NULL;
			char b[96];

			dom_node_get_node_name(n, &nm);
			snprintf(b, sizeof(b),
				 "HOVERTOP no-other-end scope=<%.24s>\n",
				 nm != NULL ? dom_string_data(nm) : "?");
			nsk_log(b);
			if (nm != NULL)
				dom_string_unref(nm); } }
		return n;	/* the reference taken above */
	}

	while (n != NULL && depth++ < HOVER_CHAIN_MAX) {
		dom_node_type type = DOM_ELEMENT_NODE;
		dom_node *parent = NULL;

		if (hover_contains(n, to))
			break;

		/* The document node is above the root element and has no box;
		 * noting it would only be read as "scope unknown". */
		if (dom_node_get_node_type(n, &type) != DOM_NO_ERR ||
		    type != DOM_ELEMENT_NODE)
			break;

		if (top != NULL)
			dom_node_unref(top);
		top = dom_node_ref(n);

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR)
			parent = NULL;
		dom_node_unref(n);
		n = parent;
	}

	if (n != NULL)
		dom_node_unref(n);

	return top;
}

/**
 * Retire the styles a move between \a was and \a now can have changed, and
 * ask for the re-box that rebuilds the boxes they fed -- as a NOTED request,
 * naming the two subtrees it is for.
 *
 * An un-noted request vetoes the incremental path for the whole cycle, and
 * the veto is sticky: on gameLive's Game of Life one focus restyle per click
 * turned every re-box in the window into a full one, so 396 perfectly
 * well-noted mutation requests re-selected all 10141 elements behind it
 * (`REBOXLATE why=submod noted=1 n=0 all=1` against a single
 * `why=style noted=0`).
 */
static void hover_invalidate_chain(html_content *html,
		const struct hover_walk *w, dom_node *from, dom_node *to);

static void hover_rebox_chains(html_content *html, struct hover_walk *w,
		dom_node *was, dom_node *now)
{
	dom_node *a, *b;
	int i;

	/* The cached selections along both chains are stale either way: an
	 * ancestor that restyles is recomputed whether or not its subtree is
	 * rebuilt in the same pass. */
	hover_invalidate_chain(html, w, was, now);
	hover_invalidate_chain(html, w, now, was);

	/* The walk named the elements whose boxes actually moved: rebuild
	 * exactly those. The chain top is the fallback for a walk that could
	 * not say -- it ran out of budget, or a selection failed -- and it
	 * is expensive out of all proportion: the topmost element that
	 * changed hover state on a move between a page's header and its
	 * content IS the header, and the other side IS the content, so the
	 * pair covers the document. */
	if (w->needs_rebox == false && w->nscopes > 0) {
		for (i = 0; i < w->nscopes; i++)
			html_kos_schedule_style_reconvert_noted(html,
					w->scopes[i], NULL);
		return;
	}

	a = hover_chain_top(was, now);
	b = hover_chain_top(now, was);

	html_kos_schedule_style_reconvert_noted(html, a, b);

	if (a != NULL)
		dom_node_unref(a);
	if (b != NULL)
		dom_node_unref(b);
}

/**
 * Restyle a changed chain, outermost element first.
 *
 * The order is not a preference. An element inherits from its parent, so
 * re-selecting a child before the parent that feeds it would compute it
 * against a style that is about to be replaced. Working outwards-in also
 * means that once one element's restyle has descended through everything
 * inside it, the rest of the chain is covered and the walk can stop.
 */
static void hover_restyle_chain(struct hover_walk *w, dom_node *from,
		dom_node *to)
{
	dom_node *chain[HOVER_CHAIN_MAX];
	int len = hover_chain(from, to, chain, HOVER_CHAIN_MAX);
	int i;

	for (i = len - 1; i >= 0 && w->needs_rebox == false; i--) {
		/* Whether this element's hover transition can reach past
		 * itself is asked HERE, once per chain element, because it
		 * is this element the state changed on -- everything the
		 * walk visits below is visited on its account and inherits
		 * the answer.
		 *
		 * Without it the question was page-wide: one `X:hover Y`
		 * anywhere in the sheets, and every element the pointer
		 * crossed had its whole subtree re-selected. The two ends of
		 * a move between a site header and its content are the
		 * page's top-level containers, so that was the document --
		 * discuss.codemirror.net blew the 400-element budget on 11
		 * of its 24 hover re-boxes and then paid a 4-8 s rebuild of
		 * both containers for a pointer crossing a nav link. */
		int carrier = NSK_HOVER_CARRIER_STRONG;

		if (w->reach && w->carrier_gate)
			carrier = html_style_features_hover_carrier(w->html,
					chain[i]);

		w->reach_here = w->reach &&
				carrier != NSK_HOVER_CARRIER_NONE;
		w->weak_left = (carrier == NSK_HOVER_CARRIER_WEAK) ?
				HOVER_WEAK_BUDGET : -1;
		if (w->reach && w->reach_here == false)
			w->gated++;

		if (hover_restyle_element(w, chain[i]))
			break;
	}

	hover_chain_free(chain, len);
}

/**
 * Retire the cached selections a change of hover state on \a from can reach,
 * for the fallback path -- the fast path drops them as it goes.
 */
static void hover_invalidate_chain(html_content *html,
		const struct hover_walk *w, dom_node *from, dom_node *to)
{
	dom_node *n;
	int depth = 0;

	for (n = dom_node_ref(from);
	     n != NULL && depth < HOVER_CHAIN_MAX; depth++) {
		dom_node *parent = NULL;

		if (hover_contains(n, to)) {
			dom_node_unref(n);
			return;
		}

		/* Only as wide as the element's hover change can reach.
		 *
		 * When the pointer crosses between the light DOM and a
		 * shadow tree, hover_contains() -- DOM containment, the same
		 * test node_is_hover() makes -- finds no common ancestor, so
		 * this climbs all the way to <html>. The climb is right for
		 * this port's :hover model: those ancestors really do change
		 * state. The width was not. Every step used to drop the
		 * element's whole subtree, and the last one is the document:
		 * on r/KolibriOS each such move threw away every cached
		 * selection (DROPROOT: <BODY> via invalidate_scope, then
		 * <HEAD> and <BODY> again from drop_tree's recursion out of
		 * <html>), and the page's next geometry read paid a full
		 * re-box of ~2640 elements, 4-6 s, four times in one scroll.
		 *
		 * <body>, <html> and the layout containers in between cannot
		 * be the X of any `X:hover Y` rule (carrier NONE), so their
		 * hover transition changes their own style and nothing below
		 * it -- the children still miss on the new parent style if
		 * they inherit what changed. That is the test the restyle
		 * walk already trusts for the same elements (reach_here); a
		 * walk that does not trust it (focus: :focus-within reaches
		 * by design) keeps the wide drop. */
		{
			int carrier = NSK_HOVER_CARRIER_STRONG;
			bool narrow = false;

			if (w != NULL && w->carrier_gate) {
				if (w->reach == false) {
					carrier = NSK_HOVER_CARRIER_NONE;
					narrow = true;
				} else {
					carrier = html_style_features_hover_carrier(
							html, n);
					narrow = (carrier ==
						  NSK_HOVER_CARRIER_NONE);
				}
			}

			/* TEMPORARY (r/KolibriOS): with the narrowing in
			 * place the whole-document drops kept coming -- the
			 * same `HOVER unboxed child becomes visible`, then
			 * <BODY> via invalidate_scope and <HEAD>/<BODY> out of
			 * drop_tree's recursion from <html> -- although
			 * neither element carries a class. Say, for every
			 * element this still drops WIDE, which of the three
			 * inputs decided it: a walk that does not trust
			 * carriers (gate=0), or the carrier answer itself
			 * (2 = STRONG: a class/id match, or carriers the
			 * sheets could not bound, or features not yet
			 * rebuilt after a sheet change; 1 = WEAK: a tag
			 * carrier). No line for this element at all means
			 * the drop came from another caller. */
			if (narrow == false) {
				extern void nsk_log(const char *);
				static int budget = 150;

				if (budget > 0) {
					dom_string *nm = NULL;
					char b[112];

					budget--;
					dom_node_get_node_name(n, &nm);
					snprintf(b, sizeof(b),
						 "HOVERINV wide <%.24s> "
						 "gate=%d reach=%d "
						 "carrier=%d\n",
						 nm ? dom_string_data(nm) :
							"?",
						 (int) (w != NULL &&
							w->carrier_gate),
						 (int) (w != NULL &&
							w->reach),
						 carrier);
					nsk_log(b);
					if (nm != NULL)
						dom_string_unref(nm);
				}
			}

			if (narrow)
				html_style_cache_invalidate_self(html, n);
			else
				html_style_cache_invalidate_scope(html, n);
		}

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR)
			parent = NULL;
		dom_node_unref(n);
		n = parent;
	}

	if (n != NULL)
		dom_node_unref(n);
}

/* exported interface documented in html/hover.h */
void html_hover_fini(html_content *html)
{
	dom_node_unref(html->hover_node);
	html->hover_node = NULL;
	html_restyle_inplace_forget();
}

/* exported interface documented in html/hover.h */
/* TEMPORARY (paypal scroll): why the in-place restyle said no. The counter
 * in dom_event.c showed INLSTYLE rebox 40 out of 40 on a page whose inline
 * writes are transform/opacity parallax -- exactly what the paint path is
 * for -- and this names the exit that refused each one. */
const char *nsk_inlstyle_why = "?";

/* TEMPORARY (consent.google.com hover): WHICH property made the in-place
 * restyle say layout-diff, and on which pseudo-element (-1: the element
 * itself). Set by the DIFF_* macros above on the way out. */
const char *nsk_hover_diff_prop = "?";
int nsk_hover_diff_pseudo = -1;

/* The element whose in-place restyle last ran out of budget, while the re-box
 * that refusal asked for is still owed. A write to it or anywhere below it
 * would walk the same subtree to the same answer: the owed re-box re-selects
 * all of it anyway. youtube's ShadyCSS sets custom properties one
 * `style.setProperty` at a time on a host of ~400 elements; every write
 * re-selected 400 elements, ran out, and refused -- 16 writes, 6400 selects,
 * 10 s inside one `tick`. Held by reference; dropped by the next re-box and by
 * content destruction. */
static dom_node *inplace_refused_node;
static html_content *inplace_refused_html;

/* exported interface documented in html/hover.h */
void html_restyle_inplace_forget(void)
{
	if (inplace_refused_node != NULL)
		dom_node_unref(inplace_refused_node);
	inplace_refused_node = NULL;
	inplace_refused_html = NULL;
}

static void inplace_trace(const char *what, dom_node *node)
{
	extern void nsk_log(const char *);
	static int budget = 60;
	dom_string *nm = NULL;
	char b[96];

	if (budget <= 0)
		return;
	budget--;
	(void) dom_node_get_node_name(node, &nm);
	snprintf(b, sizeof(b), "INPLACEMEMO %s <%.24s>\n", what,
		 nm != NULL ? dom_string_data(nm) : "?");
	if (nm != NULL)
		dom_string_unref(nm);
	nsk_log(b);
}

bool html_restyle_element_inplace(html_content *html, dom_node *node)
{
	struct hover_walk w;

	nsk_inlstyle_why = "ok";
	nsk_hover_diff_prop = "?";
	nsk_hover_diff_pseudo = -1;

	if (node == NULL || html->layout == NULL || html->reflowing ||
	    html->box_conversion_context != NULL) {
		nsk_inlstyle_why = (html != NULL &&
				    html->box_conversion_context != NULL) ?
			"in-flight" : "no-layout";
		return false;
	}

	/* No box at all is not "nothing to do": an inline style is exactly
	 * how a script turns `display:none` into a rendered element, and
	 * that box has to be built. */
	if (box_for_node(node) == NULL) {
		nsk_inlstyle_why = "no-box";
		return false;
	}

	if (inplace_refused_node != NULL && inplace_refused_html == html &&
	    hover_contains(inplace_refused_node, node)) {
		nsk_inlstyle_why = "budget-owed";
		inplace_trace("hit", node);
		return false;
	}

	w.html = html;
	w.root_style = html->unit_len_ctx.root_style;
	w.budget = HOVER_RESTYLE_BUDGET;
	/* An inline style belongs to this element. It cannot change what
	 * OTHER elements match -- only what this one passes down, which is
	 * the PAINT_DEEP case and descends on its own account. */
	w.reach = false;
	w.carrier_gate = false;
	w.reach_here = false;
	w.gated = 0;
	w.weak_left = -1;
	w.needs_rebox = false;
	w.collect = false;
	w.nscopes = 0;

	hover_restyle_element(&w, node);

	if (w.needs_rebox) {
		nsk_inlstyle_why = (w.budget <= 0) ? "budget" : "layout-diff";
	}

	if (w.needs_rebox && w.budget <= 0) {
		html_restyle_inplace_forget();
		inplace_refused_node = dom_node_ref(node);
		inplace_refused_html = html;
		inplace_trace("set", node);
	}

	return w.needs_rebox == false;
}

/* exported interface documented in html/hover.h */
void html_hover_update(html_content *html, dom_node *node)
{
	struct hover_walk w;
	dom_node *was;

	/* Off by default: see the enable_hover commentary in options.h. With
	 * the state never recorded, node_is_hover() has nothing to match
	 * against and answers false for everything, which is exactly the
	 * behaviour this port had before any of this existed. */
	if (nsoption_fast_off(enable_hover) == false)
		return;

	/* Takes a reference, which html->hover_node inherits below. */
	node = hover_nearest_element(node);

	if (node == html->hover_node) {
		dom_node_unref(node);
		return;
	}

	was = html->hover_node;
	html->hover_node = node;

	/* The state is recorded either way, so that a re-box arriving for any
	 * other reason selects against the pointer's real position. What is
	 * skipped when no sheet mentions :hover is the restyle. */
	if (html_style_features_hover(html) == false ||
	    html->layout == NULL || html->reflowing ||
	    html->box_conversion_context != NULL) {
		dom_node_unref(was);
		return;
	}

	w.html = html;
	w.root_style = html->unit_len_ctx.root_style;
	w.budget = HOVER_RESTYLE_BUDGET;
	w.reach = html_style_features_hover_reach(html);
	w.carrier_gate = true;
	w.reach_here = w.reach;
	w.gated = 0;
	w.weak_left = -1;
	w.needs_rebox = false;
	w.collect = true;
	w.nscopes = 0;

	hover_restyle_chain(&w, was, node);
	hover_restyle_chain(&w, node, was);

	{
		extern void nsk_log(const char *);
		static int budget = 200;
		int used = HOVER_RESTYLE_BUDGET - w.budget;

		/* Only the interesting moves: a chain that re-selected
		 * nothing but the element under the pointer is every second
		 * mouse move, and would spend the whole trace budget before
		 * anything worth reading happened.
		 *
		 * `gated` is how many chain elements the carrier gate spared
		 * a subtree descent, `scopes` how many elements the pass
		 * named for the re-box; `rebox` with scopes=0 is the
		 * expensive fallback, and `prop` then says which property
		 * the in-place restyle could not express. */
		if (budget > 0 &&
		    (w.needs_rebox || w.nscopes > 0 || used > 1)) {
			char b[128];

			budget--;
			snprintf(b, sizeof(b),
				 "HOVER %s reach=%d gated=%d scopes=%d "
				 "used=%d prop=%.24s\n",
				 (w.needs_rebox || w.nscopes > 0) ?
					"rebox" : "paint",
				 (int) w.reach, w.gated, w.nscopes, used,
				 w.needs_rebox ? nsk_hover_diff_prop : "-");
			nsk_log(b);
		}
	}

	if (w.needs_rebox || w.nscopes > 0) {
		/* The fast path cannot express this one. Hand it to the
		 * ordinary debounced re-box, which is storm-controlled and
		 * scales its delay with what a rebuild costs here -- a
		 * pointer sweeping across a page of `:hover` rules must not
		 * be able to queue one rebuild per element it crosses. */
		hover_rebox_chains(html, &w, was, node);
	}

	hover_scopes_free(&w);
	dom_node_unref(was);
}

/* exported interface documented in html/hover.h */
void html_focus_restyle(html_content *html, dom_node *was, dom_node *now)
{
	struct hover_walk w;

	if (html == NULL || was == now)
		return;

	/* Nothing in the sheets reads the focus, so nothing it could change
	 * is on screen. The gate matters more here than the one on :hover:
	 * every click moves the focus, and the walk this skips ends in a
	 * re-box whenever any of the chain's boxes changed size. The default
	 * sheet mentions no :focus at all, so this is the answer for an
	 * ordinary page. */
	if (html_style_features_focus(html) == false)
		return;

	if (html->layout == NULL || html->reflowing ||
	    html->box_conversion_context != NULL) {
		/* Nothing to re-select against; the re-box that is coming
		 * will select with the new focus in place anyway. */
		return;
	}

	w.html = html;
	w.root_style = html->unit_len_ctx.root_style;
	w.budget = HOVER_RESTYLE_BUDGET;
	/* Unconditionally reaching, unlike `:hover`. `:focus-within` puts the
	 * state on every ancestor, and the rules that read it select a
	 * DESCENDANT off that ancestor -- kolibrios.org's language menu is
	 * `#lang-switch:focus-within #lang-dropdown` -- so the subtree is
	 * exactly what has to be re-selected. A focus change is a click or a
	 * script call, not a pointer sweep, so it can afford the walk.
	 *
	 * Not gated by the hover carrier sets: they name :hover / :active
	 * carriers only, so they say nothing about :focus-within. Reporting
	 * the focus family into them was tried and poisoned the hover walk
	 * (one unbounded focus carrier made everything STRONG). What this walk
	 * costs on r/KolibriOS -- each `focus()` a menu makes crosses into a
	 * shadow tree, the chain runs to <html>, and every cached selection in
	 * the document goes -- wants focus carriers of its own. */
	w.reach = true;
	w.carrier_gate = false;
	w.reach_here = true;
	w.gated = 0;
	w.weak_left = -1;
	w.needs_rebox = false;
	w.collect = true;
	w.nscopes = 0;

	hover_restyle_chain(&w, was, now);
	hover_restyle_chain(&w, now, was);

	if (w.needs_rebox || w.nscopes > 0)
		hover_rebox_chains(html, &w, was, now);

	hover_scopes_free(&w);
}
