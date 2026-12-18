/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* CSS Logical Properties and Values Level 1 -- the select side.
 *
 * A flow-relative property has no computed value of its own: `margin-
 * inline-start` IS `margin-left` on a left-to-right horizontal element and
 * `margin-right` on a right-to-left one (section 1.1, "logical property
 * groups"). Which one it is depends on the element's own writing-mode and
 * direction, and those may be declared by any rule in the cascade, before
 * or after the flow-relative declaration. So these properties do not apply
 * at cascade time. Each one is held back with its full cascade rank
 * (css__select_defer_logical) and replayed against its physical twin once
 * every rule is in and the two axis properties are final
 * (css__select_resolve_logical, called from css_select_style()).
 *
 * Replaying at the ORIGINAL rank is what makes the cascade between the two
 * spellings come out right:
 *
 *   margin-left: 1px; margin-inline-start: 2px    -> 2px (later wins)
 *   margin-inline-start: 2px; margin-left: 1px    -> 1px (later wins)
 *   .a { margin-inline-start: 2px !important }
 *   .a.b { margin-left: 1px }                     -> 2px (important)
 *
 * The bytecode a flow-relative longhand carries is exactly its physical
 * twin's (the parse side uses the same routine under a different opcode),
 * so the replay is the twin's own cascade function on the saved words with
 * the opcode swapped. Nothing here knows how a margin or a colour is
 * stored.
 */

#include <string.h>

#include <libcss/computed.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/dispatch.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

enum logical_kind {
	LK_LENGTH,		/* scroll-margin: a <length>, always present */
	LK_LENGTH_AUTO,		/* margin, inset: auto | <length-percentage> */
	LK_SIZE,		/* the box sizes, see css__parse_size_op() */
	LK_BORDER_WIDTH,
	LK_BORDER_STYLE,
	LK_COLOR,
	LK_RADIUS
};

enum logical_side {
	LS_BLOCK_START, LS_BLOCK_END, LS_INLINE_START, LS_INLINE_END
};

enum physical_side { PS_TOP, PS_RIGHT, PS_BOTTOM, PS_LEFT };

/* One entry per flow-relative longhand, indexed by its opcode less
 * CSS_PROP_MARGIN_BLOCK_START -- the order hosttools/addlogical.py
 * assigned. `phys` is the physical group in top/right/bottom/left order
 * (corners: top-left/top-right/bottom-right/bottom-left; sizes: the
 * vertical then the horizontal one), `a` and `b` name the logical side(s). */
struct logical_info {
	uint8_t kind;
	uint8_t a, b;
	uint16_t phys[4];
};

#define MARGINS  { CSS_PROP_MARGIN_TOP, CSS_PROP_MARGIN_RIGHT, \
		   CSS_PROP_MARGIN_BOTTOM, CSS_PROP_MARGIN_LEFT }
#define PADDINGS { CSS_PROP_PADDING_TOP, CSS_PROP_PADDING_RIGHT, \
		   CSS_PROP_PADDING_BOTTOM, CSS_PROP_PADDING_LEFT }
#define INSETS   { CSS_PROP_TOP, CSS_PROP_RIGHT, CSS_PROP_BOTTOM, \
		   CSS_PROP_LEFT }
#define BWIDTHS  { CSS_PROP_BORDER_TOP_WIDTH, CSS_PROP_BORDER_RIGHT_WIDTH, \
		   CSS_PROP_BORDER_BOTTOM_WIDTH, CSS_PROP_BORDER_LEFT_WIDTH }
#define BSTYLES  { CSS_PROP_BORDER_TOP_STYLE, CSS_PROP_BORDER_RIGHT_STYLE, \
		   CSS_PROP_BORDER_BOTTOM_STYLE, CSS_PROP_BORDER_LEFT_STYLE }
#define BCOLORS  { CSS_PROP_BORDER_TOP_COLOR, CSS_PROP_BORDER_RIGHT_COLOR, \
		   CSS_PROP_BORDER_BOTTOM_COLOR, CSS_PROP_BORDER_LEFT_COLOR }
#define CORNERS  { CSS_PROP_BORDER_TOP_LEFT_RADIUS, \
		   CSS_PROP_BORDER_TOP_RIGHT_RADIUS, \
		   CSS_PROP_BORDER_BOTTOM_RIGHT_RADIUS, \
		   CSS_PROP_BORDER_BOTTOM_LEFT_RADIUS }
#define SMARGINS { CSS_PROP_SCROLL_MARGIN_TOP, CSS_PROP_SCROLL_MARGIN_RIGHT, \
		   CSS_PROP_SCROLL_MARGIN_BOTTOM, CSS_PROP_SCROLL_MARGIN_LEFT }
#define SPADDINGS { CSS_PROP_SCROLL_PADDING_TOP, \
		    CSS_PROP_SCROLL_PADDING_RIGHT, \
		    CSS_PROP_SCROLL_PADDING_BOTTOM, CSS_PROP_SCROLL_PADDING_LEFT }
#define SIZES    { CSS_PROP_HEIGHT, CSS_PROP_WIDTH, 0, 0 }
#define MINSIZES { CSS_PROP_MIN_HEIGHT, CSS_PROP_MIN_WIDTH, 0, 0 }
#define MAXSIZES { CSS_PROP_MAX_HEIGHT, CSS_PROP_MAX_WIDTH, 0, 0 }

#define FOUR_SIDES(kind, group)						\
	{ kind, LS_BLOCK_START, 0, group },				\
	{ kind, LS_BLOCK_END, 0, group },				\
	{ kind, LS_INLINE_START, 0, group },				\
	{ kind, LS_INLINE_END, 0, group }

static const struct logical_info logical_table[] = {
	FOUR_SIDES(LK_LENGTH_AUTO, MARGINS),		/* margin-* */
	FOUR_SIDES(LK_LENGTH_AUTO, PADDINGS),		/* padding-* */
	FOUR_SIDES(LK_LENGTH_AUTO, INSETS),		/* inset-* */
	{ LK_SIZE, 0, 0, SIZES },			/* block-size */
	{ LK_SIZE, 1, 0, SIZES },			/* inline-size */
	{ LK_SIZE, 0, 0, MINSIZES },			/* min-block-size */
	{ LK_SIZE, 1, 0, MINSIZES },			/* min-inline-size */
	{ LK_SIZE, 0, 0, MAXSIZES },			/* max-block-size */
	{ LK_SIZE, 1, 0, MAXSIZES },			/* max-inline-size */
	FOUR_SIDES(LK_BORDER_WIDTH, BWIDTHS),
	FOUR_SIDES(LK_BORDER_STYLE, BSTYLES),
	FOUR_SIDES(LK_COLOR, BCOLORS),
	/* Corners: `a` is the block side, `b` the inline side (section 4.6,
	 * "patterned as border-block-inline-radius"). */
	{ LK_RADIUS, LS_BLOCK_START, LS_INLINE_START, CORNERS },
	{ LK_RADIUS, LS_BLOCK_START, LS_INLINE_END, CORNERS },
	{ LK_RADIUS, LS_BLOCK_END, LS_INLINE_START, CORNERS },
	{ LK_RADIUS, LS_BLOCK_END, LS_INLINE_END, CORNERS },
	/* CSS Scroll Snap 1 (hosttools/addscroll.py keeps these next). */
	FOUR_SIDES(LK_LENGTH, SMARGINS),		/* scroll-margin-* */
	FOUR_SIDES(LK_LENGTH_AUTO, SPADDINGS),		/* scroll-padding-* */
};

#define N_LOGICAL (sizeof(logical_table) / sizeof(logical_table[0]))

/**
 * The physical side a logical side names under a writing mode.
 *
 * CSS Writing Modes 4 section 6.4: in horizontal-tb the block axis runs
 * top to bottom; in the vertical modes it runs right to left (vertical-rl)
 * or left to right (vertical-lr), and the inline axis runs top to bottom
 * for ltr, bottom to top for rtl.
 */
static enum physical_side physical_side(enum logical_side side,
		uint8_t wm, uint8_t dir)
{
	bool rtl = (dir == CSS_DIRECTION_RTL);

	if (wm == CSS_WRITING_MODE_HORIZONTAL_TB) {
		switch (side) {
		case LS_BLOCK_START:	return PS_TOP;
		case LS_BLOCK_END:	return PS_BOTTOM;
		case LS_INLINE_START:	return rtl ? PS_RIGHT : PS_LEFT;
		default:		return rtl ? PS_LEFT : PS_RIGHT;
		}
	}

	switch (side) {
	case LS_BLOCK_START:
		return (wm == CSS_WRITING_MODE_VERTICAL_LR) ? PS_LEFT : PS_RIGHT;
	case LS_BLOCK_END:
		return (wm == CSS_WRITING_MODE_VERTICAL_LR) ? PS_RIGHT : PS_LEFT;
	case LS_INLINE_START:
		return rtl ? PS_BOTTOM : PS_TOP;
	default:
		return rtl ? PS_TOP : PS_BOTTOM;
	}
}

/**
 * The physical property a flow-relative one resolves to.
 */
static enum css_properties_e physical_property(
		const struct logical_info *li, uint8_t wm, uint8_t dir)
{
	enum physical_side s, t;

	switch (li->kind) {
	case LK_SIZE:
		/* phys[0] is the vertical size (height), phys[1] the
		 * horizontal (width). Block axis is vertical in
		 * horizontal-tb and horizontal in the vertical modes. */
		if (wm == CSS_WRITING_MODE_HORIZONTAL_TB)
			return li->phys[li->a == 0 ? 0 : 1];
		return li->phys[li->a == 0 ? 1 : 0];

	case LK_RADIUS:
		s = physical_side(li->a, wm, dir);
		t = physical_side(li->b, wm, dir);
		/* One of the two is top/bottom, the other left/right. */
		if (s == PS_LEFT || s == PS_RIGHT) {
			enum physical_side x = s;
			s = t;
			t = x;
		}
		if (s == PS_TOP)
			return li->phys[t == PS_LEFT ? 0 : 1];
		return li->phys[t == PS_LEFT ? 3 : 2];

	default:
		return li->phys[physical_side(li->a, wm, dir)];
	}
}

/**
 * How many code words follow the OPV of a flow-relative declaration.
 *
 * Mirrors what the physical cascade helpers read (select/properties/
 * helpers.c and border_top_left_radius.c), and what parse/important.c
 * skips; the three must agree or the bytecode after this declaration is
 * read out of step.
 */
static uint32_t logical_words(uint8_t kind, uint32_t opv)
{
	uint16_t value;

	if (hasFlagValue(opv))
		return 0;

	value = getValue(opv);

	switch (kind) {
	case LK_LENGTH:
		return 2;
	case LK_LENGTH_AUTO:
		return (value == MARGIN_SET) ? 2 : 0;
	case LK_SIZE:
		return (value == WIDTH_SET || value == WIDTH_FIT_CONTENT_LEN) ?
				2 : 0;
	case LK_BORDER_WIDTH:
		return (value == BORDER_WIDTH_SET) ? 2 : 0;
	case LK_COLOR:
		return (value == BORDER_COLOR_SET) ? 1 : 0;
	case LK_RADIUS:
		return 4;
	default:
		return 0;
	}
}

/**
 * Cascade entry point shared by every flow-relative longhand: hold the
 * declaration back, consuming its bytecode.
 */
static css_error cascade_logical(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint32_t index = getOpcode(opv) - CSS_PROP_MARGIN_BLOCK_START;
	uint32_t n;
	css_error error;

	if (index >= N_LOGICAL)
		return CSS_BADPARM;

	n = logical_words(logical_table[index].kind, opv);

	error = css__select_defer_logical(state, opv, style->bytecode, n,
			style->sheet);

	advance_bytecode(style, n * sizeof(css_code_t));

	return error;
}

/**
 * The element's writing-mode and direction, as the cascade left them.
 *
 * Both are inherited: what this element does not set itself it takes from
 * its parent (a pseudo-element, from its originating element), whose style
 * the client has already composed. The initial values stand in when there
 * is nothing else to ask.
 */
static void logical_axes(const css_select_state *state, uint8_t pseudo,
		uint8_t *wm, uint8_t *dir)
{
	uint8_t v;

	v = CSS_DIRECTION_INHERIT;
	if (state->props[CSS_PROP_DIRECTION][pseudo].set)
		v = css_computed_direction(state->results->styles[pseudo]);
	if (v == CSS_DIRECTION_INHERIT && pseudo != CSS_PSEUDO_ELEMENT_NONE &&
			state->props[CSS_PROP_DIRECTION]
				[CSS_PSEUDO_ELEMENT_NONE].set)
		v = css_computed_direction(
				state->results->styles[CSS_PSEUDO_ELEMENT_NONE]);
	if (v == CSS_DIRECTION_INHERIT && state->parent_style != NULL)
		v = css_computed_direction(state->parent_style);
	*dir = (v == CSS_DIRECTION_INHERIT) ? CSS_DIRECTION_LTR : v;

	v = CSS_WRITING_MODE_INHERIT;
	if (state->props[CSS_PROP_WRITING_MODE][pseudo].set)
		v = css_computed_writing_mode(state->results->styles[pseudo]);
	if (v == CSS_WRITING_MODE_INHERIT &&
			pseudo != CSS_PSEUDO_ELEMENT_NONE &&
			state->props[CSS_PROP_WRITING_MODE]
				[CSS_PSEUDO_ELEMENT_NONE].set)
		v = css_computed_writing_mode(
				state->results->styles[CSS_PSEUDO_ELEMENT_NONE]);
	if (v == CSS_WRITING_MODE_INHERIT && state->parent_style != NULL)
		v = css_computed_writing_mode(state->parent_style);
	*wm = (v == CSS_WRITING_MODE_INHERIT) ?
			CSS_WRITING_MODE_HORIZONTAL_TB : v;
}

/**
 * Replay every held-back flow-relative declaration against its physical
 * property, at the rank it held in the cascade.
 */
css_error css__select_resolve_logical(css_select_state *state)
{
	css_pseudo_element saved_pseudo = state->current_pseudo;
	css_computed_style *saved_computed = state->computed;
	css_origin saved_origin = state->current_origin;
	uint32_t saved_specificity = state->current_specificity;
	uint32_t saved_seq = state->current_seq;
	uint32_t saved_layer = state->current_layer;
	uint8_t saved_scoped = state->current_scoped;
	bool saved_visited = state->current_visited;
	bool saved_pinned = state->seq_pinned;
	uint8_t axes_known = 0;
	uint8_t wm[CSS_PSEUDO_ELEMENT_COUNT], dir[CSS_PSEUDO_ELEMENT_COUNT];
	css_error error = CSS_OK;
	uint32_t i;

	for (i = 0; i < state->n_logical; i++) {
		const css_logical_decl *d = &state->logical[i];
		const struct logical_info *li;
		enum css_properties_e phys;
		css_code_t buf[5];
		css_style s;
		uint32_t index;

		if (state->results->styles[d->pseudo] == NULL)
			continue;

		index = getOpcode(d->opv) - CSS_PROP_MARGIN_BLOCK_START;
		if (index >= N_LOGICAL)
			continue;
		li = &logical_table[index];

		if ((axes_known & (1u << d->pseudo)) == 0) {
			logical_axes(state, d->pseudo, &wm[d->pseudo],
					&dir[d->pseudo]);
			axes_known |= (uint8_t) (1u << d->pseudo);
		}

		phys = physical_property(li, wm[d->pseudo], dir[d->pseudo]);

		/* A `:visited` rule may only set colours (see
		 * visited_may_set() in select.c); a border colour is one. */
		if (d->visited && li->kind != LK_COLOR)
			continue;

		buf[0] = (d->opv & ~(css_code_t) 0x3ff) | phys;
		if (d->n_words > 0)
			memcpy(&buf[1], d->words,
					d->n_words * sizeof(css_code_t));

		/* The cascade routine is entered the way cascade_style_at()
		 * enters it: with the OPV already consumed. */
		s.bytecode = &buf[1];
		s.used = d->n_words;
		s.allocated = d->n_words;
		s.sheet = d->sheet;

		state->current_pseudo = (css_pseudo_element) d->pseudo;
		state->computed = state->results->styles[d->pseudo];
		state->current_origin = (css_origin) d->origin;
		state->current_specificity = d->specificity;
		state->current_seq = d->seq;
		state->current_layer = d->layer;
		state->current_scoped = d->scoped;
		state->current_visited = d->visited != 0;
		state->seq_pinned = true;

		error = prop_dispatch[phys].cascade(buf[0], &s, state);
		if (error != CSS_OK)
			break;
	}

	state->n_logical = 0;

	state->current_pseudo = saved_pseudo;
	state->computed = saved_computed;
	state->current_origin = saved_origin;
	state->current_specificity = saved_specificity;
	state->current_seq = saved_seq;
	state->current_layer = saved_layer;
	state->current_scoped = saved_scoped;
	state->current_visited = saved_visited;
	state->seq_pinned = saved_pinned;

	return error;
}

/* ---- the dispatch-table functions, one set per longhand ----------------- */

#define LOGICAL_PROP(ident)						\
css_error css__cascade_##ident(uint32_t opv, css_style *style,		\
		css_select_state *state)					\
{									\
	return cascade_logical(opv, style, state);			\
}									\
css_error css__set_##ident##_from_hint(const css_hint *hint,		\
		css_computed_style *style)					\
{									\
	UNUSED(hint);							\
	UNUSED(style);							\
	return CSS_OK;							\
}									\
css_error css__initial_##ident(css_select_state *state)		\
{									\
	UNUSED(state);							\
	return CSS_OK;							\
}									\
css_error css__copy_##ident(const css_computed_style *from,		\
		css_computed_style *to)					\
{									\
	UNUSED(from);							\
	UNUSED(to);							\
	return CSS_OK;							\
}									\
css_error css__compose_##ident(const css_computed_style *parent,	\
		const css_computed_style *child,				\
		css_computed_style *result)					\
{									\
	UNUSED(parent);							\
	UNUSED(child);							\
	UNUSED(result);							\
	return CSS_OK;							\
}

LOGICAL_PROP(margin_block_start)
LOGICAL_PROP(margin_block_end)
LOGICAL_PROP(margin_inline_start)
LOGICAL_PROP(margin_inline_end)
LOGICAL_PROP(padding_block_start)
LOGICAL_PROP(padding_block_end)
LOGICAL_PROP(padding_inline_start)
LOGICAL_PROP(padding_inline_end)
LOGICAL_PROP(inset_block_start)
LOGICAL_PROP(inset_block_end)
LOGICAL_PROP(inset_inline_start)
LOGICAL_PROP(inset_inline_end)
LOGICAL_PROP(block_size)
LOGICAL_PROP(inline_size)
LOGICAL_PROP(min_block_size)
LOGICAL_PROP(min_inline_size)
LOGICAL_PROP(max_block_size)
LOGICAL_PROP(max_inline_size)
LOGICAL_PROP(border_block_start_width)
LOGICAL_PROP(border_block_end_width)
LOGICAL_PROP(border_inline_start_width)
LOGICAL_PROP(border_inline_end_width)
LOGICAL_PROP(border_block_start_style)
LOGICAL_PROP(border_block_end_style)
LOGICAL_PROP(border_inline_start_style)
LOGICAL_PROP(border_inline_end_style)
LOGICAL_PROP(border_block_start_color)
LOGICAL_PROP(border_block_end_color)
LOGICAL_PROP(border_inline_start_color)
LOGICAL_PROP(border_inline_end_color)
LOGICAL_PROP(border_start_start_radius)
LOGICAL_PROP(border_start_end_radius)
LOGICAL_PROP(border_end_start_radius)
LOGICAL_PROP(border_end_end_radius)
LOGICAL_PROP(scroll_margin_block_start)
LOGICAL_PROP(scroll_margin_block_end)
LOGICAL_PROP(scroll_margin_inline_start)
LOGICAL_PROP(scroll_margin_inline_end)
LOGICAL_PROP(scroll_padding_block_start)
LOGICAL_PROP(scroll_padding_block_end)
LOGICAL_PROP(scroll_padding_inline_start)
LOGICAL_PROP(scroll_padding_inline_end)
