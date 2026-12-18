/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

/* One declaration, two computed values: the axis and the strictness travel
 * together in the OPV's value (see op_scroll_snap_type). */
css_error css__cascade_scroll_snap_type(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t axis = CSS_SCROLL_SNAP_TYPE_INHERIT;
	uint16_t strictness = CSS_SCROLL_SNAP_STRICTNESS_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false) {
		uint16_t value = getValue(opv);

		switch (value & SCROLL_SNAP_TYPE_AXIS_MASK) {
		case SCROLL_SNAP_TYPE_NONE:
			axis = CSS_SCROLL_SNAP_TYPE_NONE;
			break;
		case SCROLL_SNAP_TYPE_X:
			axis = CSS_SCROLL_SNAP_TYPE_X;
			break;
		case SCROLL_SNAP_TYPE_Y:
			axis = CSS_SCROLL_SNAP_TYPE_Y;
			break;
		case SCROLL_SNAP_TYPE_BLOCK:
			axis = CSS_SCROLL_SNAP_TYPE_BLOCK;
			break;
		case SCROLL_SNAP_TYPE_INLINE:
			axis = CSS_SCROLL_SNAP_TYPE_INLINE;
			break;
		case SCROLL_SNAP_TYPE_BOTH:
			axis = CSS_SCROLL_SNAP_TYPE_BOTH;
			break;
		}

		if (axis == CSS_SCROLL_SNAP_TYPE_NONE) {
			strictness = CSS_SCROLL_SNAP_STRICTNESS_PROXIMITY;
		} else if (value & SCROLL_SNAP_TYPE_MANDATORY) {
			strictness = CSS_SCROLL_SNAP_STRICTNESS_MANDATORY;
		} else {
			strictness = CSS_SCROLL_SNAP_STRICTNESS_PROXIMITY;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_error error;

		error = set_scroll_snap_type(state->computed, axis);
		if (error != CSS_OK)
			return error;

		return set_scroll_snap_strictness(state->computed, strictness);
	}

	return CSS_OK;
}

css_error css__set_scroll_snap_type_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_scroll_snap_type(style, hint->status);
}

css_error css__initial_scroll_snap_type(css_select_state *state)
{
	css_error error;

	error = set_scroll_snap_type(state->computed,
			CSS_SCROLL_SNAP_TYPE_NONE);
	if (error != CSS_OK)
		return error;

	return set_scroll_snap_strictness(state->computed,
			CSS_SCROLL_SNAP_STRICTNESS_PROXIMITY);
}

css_error css__copy_scroll_snap_type(
		const css_computed_style *from,
		css_computed_style *to)
{
	css_error error;

	if (from == to) {
		return CSS_OK;
	}

	error = set_scroll_snap_type(to, get_scroll_snap_type(from));
	if (error != CSS_OK)
		return error;

	return set_scroll_snap_strictness(to,
			get_scroll_snap_strictness(from));
}

css_error css__compose_scroll_snap_type(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_scroll_snap_type(child);

	return css__copy_scroll_snap_type(
			type == CSS_SCROLL_SNAP_TYPE_INHERIT ? parent : child,
			result);
}
