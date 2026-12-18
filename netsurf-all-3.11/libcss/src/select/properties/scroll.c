/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* CSS Scroll Snap 1 -- the eight physical scroll-margin-* and
 * scroll-padding-* longhands. Neither is inherited. Both are kept in the
 * computed style's on-demand rare block (select/rare.h): a style that sets
 * none of them carries nothing, and reads as the initial values.
 *
 * `inherit` (explicit, or unset/revert resolved to it) is a bit per side in
 * the block until compose copies the parent's value in, the way every other
 * property's INHERIT type is; the getters report it as the INHERIT type.
 *
 * The flow-relative spellings resolve onto these (logical.c).
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "select/rare.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

#define MARGIN_INHERIT_BIT(side)	((uint8_t) (1u << (side)))
#define PADDING_INHERIT_BIT(side)	((uint8_t) (1u << ((side) + 4)))

/* ---- accessors on the rare block ---------------------------------------- */

static uint8_t get_scroll_margin(const css_computed_style *style, int side,
		css_fixed *length, css_unit *unit)
{
	const css_computed_rare *r = style->rare;

	*length = 0;
	*unit = CSS_UNIT_PX;

	if (r == NULL)
		return CSS_SCROLL_MARGIN_SET;

	if (r->scroll_inherit & MARGIN_INHERIT_BIT(side))
		return CSS_SCROLL_MARGIN_INHERIT;

	*length = r->scroll_margin[side];
	*unit = (css_unit) r->scroll_margin_unit[side];

	return CSS_SCROLL_MARGIN_SET;
}

static css_error set_scroll_margin(css_computed_style *style, int side,
		uint8_t type, css_fixed length, css_unit unit)
{
	css_computed_rare *r;

	/* The initial value needs no block. */
	if (style->rare == NULL && type == CSS_SCROLL_MARGIN_SET &&
			length == 0 && unit == CSS_UNIT_PX)
		return CSS_OK;

	r = css__rare_alloc(style);
	if (r == NULL)
		return CSS_NOMEM;

	if (type == CSS_SCROLL_MARGIN_INHERIT) {
		r->scroll_inherit |= MARGIN_INHERIT_BIT(side);
		length = 0;
		unit = CSS_UNIT_PX;
	} else {
		r->scroll_inherit &= (uint8_t) ~MARGIN_INHERIT_BIT(side);
	}

	r->scroll_margin[side] = length;
	r->scroll_margin_unit[side] = (uint8_t) unit;

	return CSS_OK;
}

static uint8_t get_scroll_padding(const css_computed_style *style, int side,
		css_fixed *length, css_unit *unit)
{
	const css_computed_rare *r = style->rare;

	*length = 0;
	*unit = CSS_UNIT_PX;

	if (r == NULL)
		return CSS_SCROLL_PADDING_AUTO;

	if (r->scroll_inherit & PADDING_INHERIT_BIT(side))
		return CSS_SCROLL_PADDING_INHERIT;

	if ((r->scroll_padding_set & (1u << side)) == 0)
		return CSS_SCROLL_PADDING_AUTO;

	*length = r->scroll_padding[side];
	*unit = (css_unit) r->scroll_padding_unit[side];

	return CSS_SCROLL_PADDING_SET;
}

static css_error set_scroll_padding(css_computed_style *style, int side,
		uint8_t type, css_fixed length, css_unit unit)
{
	css_computed_rare *r;

	if (style->rare == NULL && type == CSS_SCROLL_PADDING_AUTO)
		return CSS_OK;

	r = css__rare_alloc(style);
	if (r == NULL)
		return CSS_NOMEM;

	r->scroll_inherit &= (uint8_t) ~PADDING_INHERIT_BIT(side);
	r->scroll_padding_set &= (uint8_t) ~(1u << side);
	r->scroll_padding[side] = 0;
	r->scroll_padding_unit[side] = CSS_UNIT_PX;

	if (type == CSS_SCROLL_PADDING_SET) {
		r->scroll_padding_set |= (uint8_t) (1u << side);
		r->scroll_padding[side] = length;
		r->scroll_padding_unit[side] = (uint8_t) unit;
	} else if (type == CSS_SCROLL_PADDING_INHERIT) {
		r->scroll_inherit |= PADDING_INHERIT_BIT(side);
	}

	return CSS_OK;
}

/* ---- getters for computed.c --------------------------------------------- */

uint8_t css__computed_scroll_margin(const css_computed_style *style, int side,
		css_fixed *length, css_unit *unit)
{
	return get_scroll_margin(style, side, length, unit);
}

uint8_t css__computed_scroll_padding(const css_computed_style *style, int side,
		css_fixed *length, css_unit *unit)
{
	return get_scroll_padding(style, side, length, unit);
}

/* ---- cascade ------------------------------------------------------------- */

static css_error cascade_scroll_margin(uint32_t opv, css_style *style,
		css_select_state *state, int side)
{
	uint8_t type = CSS_SCROLL_MARGIN_INHERIT;
	css_fixed length = 0;
	uint32_t unit = UNIT_PX;

	if (hasFlagValue(opv) == false) {
		type = CSS_SCROLL_MARGIN_SET;
		length = *((css_fixed *) style->bytecode);
		advance_bytecode(style, sizeof(length));
		unit = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(unit));
	}

	unit = css__to_css_unit(unit);

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_scroll_margin(state->computed, side, type, length,
				unit);
	}

	return CSS_OK;
}

static css_error cascade_scroll_padding(uint32_t opv, css_style *style,
		css_select_state *state, int side)
{
	uint8_t type = CSS_SCROLL_PADDING_INHERIT;
	css_fixed length = 0;
	uint32_t unit = UNIT_PX;

	if (hasFlagValue(opv) == false) {
		if (getValue(opv) == SCROLL_PADDING_SET) {
			type = CSS_SCROLL_PADDING_SET;
			length = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(length));
			unit = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(unit));
		} else {
			type = CSS_SCROLL_PADDING_AUTO;
		}
	}

	unit = css__to_css_unit(unit);

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_scroll_padding(state->computed, side, type, length,
				unit);
	}

	return CSS_OK;
}

#define SCROLL_MARGIN_PROP(ident, SIDE)					\
css_error css__cascade_##ident(uint32_t opv, css_style *style,		\
		css_select_state *state)					\
{									\
	return cascade_scroll_margin(opv, style, state, SIDE);		\
}									\
css_error css__set_##ident##_from_hint(const css_hint *hint,		\
		css_computed_style *style)					\
{									\
	return set_scroll_margin(style, SIDE, hint->status,		\
			hint->data.length.value, hint->data.length.unit); \
}									\
css_error css__initial_##ident(css_select_state *state)		\
{									\
	return set_scroll_margin(state->computed, SIDE,			\
			CSS_SCROLL_MARGIN_SET, 0, CSS_UNIT_PX);			\
}									\
css_error css__copy_##ident(const css_computed_style *from,		\
		css_computed_style *to)					\
{									\
	css_fixed length = 0;						\
	css_unit unit = CSS_UNIT_PX;					\
	uint8_t type;							\
	if (from == to)							\
		return CSS_OK;						\
	type = get_scroll_margin(from, SIDE, &length, &unit);		\
	return set_scroll_margin(to, SIDE, type, length, unit);		\
}									\
css_error css__compose_##ident(const css_computed_style *parent,	\
		const css_computed_style *child,				\
		css_computed_style *result)					\
{									\
	css_fixed length = 0;						\
	css_unit unit = CSS_UNIT_PX;					\
	uint8_t type = get_scroll_margin(child, SIDE, &length, &unit);	\
	return css__copy_##ident(					\
			type == CSS_SCROLL_MARGIN_INHERIT ? parent : child,	\
			result);						\
}

#define SCROLL_PADDING_PROP(ident, SIDE)				\
css_error css__cascade_##ident(uint32_t opv, css_style *style,		\
		css_select_state *state)					\
{									\
	return cascade_scroll_padding(opv, style, state, SIDE);		\
}									\
css_error css__set_##ident##_from_hint(const css_hint *hint,		\
		css_computed_style *style)					\
{									\
	return set_scroll_padding(style, SIDE, hint->status,		\
			hint->data.length.value, hint->data.length.unit); \
}									\
css_error css__initial_##ident(css_select_state *state)		\
{									\
	return set_scroll_padding(state->computed, SIDE,		\
			CSS_SCROLL_PADDING_AUTO, 0, CSS_UNIT_PX);		\
}									\
css_error css__copy_##ident(const css_computed_style *from,		\
		css_computed_style *to)					\
{									\
	css_fixed length = 0;						\
	css_unit unit = CSS_UNIT_PX;					\
	uint8_t type;							\
	if (from == to)							\
		return CSS_OK;						\
	type = get_scroll_padding(from, SIDE, &length, &unit);		\
	return set_scroll_padding(to, SIDE, type, length, unit);	\
}									\
css_error css__compose_##ident(const css_computed_style *parent,	\
		const css_computed_style *child,				\
		css_computed_style *result)					\
{									\
	css_fixed length = 0;						\
	css_unit unit = CSS_UNIT_PX;					\
	uint8_t type = get_scroll_padding(child, SIDE, &length, &unit);	\
	return css__copy_##ident(					\
			type == CSS_SCROLL_PADDING_INHERIT ? parent : child,	\
			result);						\
}

SCROLL_MARGIN_PROP(scroll_margin_top, CSS_RARE_TOP)
SCROLL_MARGIN_PROP(scroll_margin_right, CSS_RARE_RIGHT)
SCROLL_MARGIN_PROP(scroll_margin_bottom, CSS_RARE_BOTTOM)
SCROLL_MARGIN_PROP(scroll_margin_left, CSS_RARE_LEFT)

SCROLL_PADDING_PROP(scroll_padding_top, CSS_RARE_TOP)
SCROLL_PADDING_PROP(scroll_padding_right, CSS_RARE_RIGHT)
SCROLL_PADDING_PROP(scroll_padding_bottom, CSS_RARE_BOTTOM)
SCROLL_PADDING_PROP(scroll_padding_left, CSS_RARE_LEFT)
