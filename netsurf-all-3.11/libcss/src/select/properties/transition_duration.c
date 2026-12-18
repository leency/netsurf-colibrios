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

css_error css__cascade_transition_duration(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_TRANSITION_DURATION_INHERIT;
	css_fixed ms = 0;

	if (hasFlagValue(opv) == false) {
		value = CSS_TRANSITION_DURATION_SET;

		ms = *((css_fixed *) style->bytecode);
		advance_bytecode(style, sizeof(ms));
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_transition_duration(state->computed, value, ms);
	}

	return CSS_OK;
}

css_error css__set_transition_duration_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_transition_duration(style, hint->status, hint->data.fixed);
}

css_error css__initial_transition_duration(css_select_state *state)
{
	return set_transition_duration(state->computed,
			CSS_TRANSITION_DURATION_SET, 0);
}

css_error css__copy_transition_duration(
		const css_computed_style *from,
		css_computed_style *to)
{
	css_fixed ms = 0;
	uint8_t type = get_transition_duration(from, &ms);

	if (from == to) {
		return CSS_OK;
	}

	return set_transition_duration(to, type, ms);
}

css_error css__compose_transition_duration(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	css_fixed ms = 0;
	uint8_t type = get_transition_duration(child, &ms);

	/* Not inherited: an unset slot already reads as 0ms, the initial
	 * value. */
	UNUSED(parent);

	return set_transition_duration(result, type, ms);
}
