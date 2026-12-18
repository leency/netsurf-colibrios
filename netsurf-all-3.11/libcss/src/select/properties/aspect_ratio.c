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

css_error css__cascade_aspect_ratio(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_ASPECT_RATIO_INHERIT;
	css_fixed num = 0, den = 0;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case ASPECT_RATIO_SET:
			value = CSS_ASPECT_RATIO_SET;
			num = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(css_fixed));
			den = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(css_fixed));
			break;
		case ASPECT_RATIO_AUTO:
			value = CSS_ASPECT_RATIO_AUTO;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_aspect_ratio(state->computed, value, num, den);
	}

	return CSS_OK;
}

css_error css__set_aspect_ratio_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_aspect_ratio(style, hint->status,
			hint->data.position.h.value,
			hint->data.position.v.value);
}

css_error css__initial_aspect_ratio(css_select_state *state)
{
	return set_aspect_ratio(state->computed, CSS_ASPECT_RATIO_AUTO, 0, 0);
}

css_error css__copy_aspect_ratio(
		const css_computed_style *from,
		css_computed_style *to)
{
	css_fixed num = 0, den = 0;
	uint8_t type = get_aspect_ratio(from, &num, &den);

	if (from == to) {
		return CSS_OK;
	}

	return set_aspect_ratio(to, type, num, den);
}

css_error css__compose_aspect_ratio(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	css_fixed num = 0, den = 0;
	uint8_t type = get_aspect_ratio(child, &num, &den);

	/* Not inherited; with no bits an unset child slot already reads as
	 * the initial value (auto), so the child always wins. */
	(void) parent;
	(void) type;

	return css__copy_aspect_ratio(child, result);
}
