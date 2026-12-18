/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_z_index(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_Z_INDEX_INHERIT;
	int32_t index = 0;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case Z_INDEX_SET:
			value = CSS_Z_INDEX_SET;

			index = *((int32_t *) style->bytecode);
			advance_bytecode(style, sizeof(index));
			break;
		case Z_INDEX_AUTO:
			value = CSS_Z_INDEX_AUTO;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		/* The bytecode carries a raw int32, matching the computed
		 * style and css_computed_z_index()'s out parameter. It used to
		 * be a css_fixed, which cost twice: `z-index: 10` read back as
		 * 10240 through getComputedStyle(), and -- because 22.10
		 * saturates at 2097151 -- every value past 2^21 collapsed onto
		 * the same one, so pcworld.com's menu (99999999) and its
		 * dimming overlay (99999998) tied and the overlay won on tree
		 * order. See css__parse_z_index(). */
		return set_z_index(state->computed, value, index);
	}

	return CSS_OK;
}

css_error css__set_z_index_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_z_index(style, hint->status, hint->data.integer);
}

css_error css__initial_z_index(css_select_state *state)
{
	return set_z_index(state->computed, CSS_Z_INDEX_AUTO, 0);
}

css_error css__copy_z_index(
		const css_computed_style *from,
		css_computed_style *to)
{
	int32_t index = 0;
	uint8_t type = get_z_index(from, &index);

	if (from == to) {
		return CSS_OK;
	}

	return set_z_index(to, type, index);
}

css_error css__compose_z_index(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	int32_t index = 0;
	uint8_t type = get_z_index(child, &index);

	return css__copy_z_index(
			type == CSS_Z_INDEX_INHERIT ? parent : child,
			result);
}

