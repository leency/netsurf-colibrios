/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_justify_self(uint32_t opv, css_style *style,
		css_select_state *state)
{
	/* CSS Box Alignment values are numbered the same in the bytecode
	 * and in the computed style (see opcodes.h), the `safe` bit
	 * included, so there is nothing here to translate. */
	uint16_t value = CSS_JUSTIFY_SELF_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false)
		value = getValue(opv);

	if (css__outranks_existing(getOpcode(opv), isImportant(opv),
			state, getFlagValue(opv))) {
		return set_justify_self(state->computed, (uint8_t) value);
	}

	return CSS_OK;
}

css_error css__set_justify_self_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_justify_self(style, hint->status);
}

css_error css__initial_justify_self(css_select_state *state)
{
	return set_justify_self(state->computed, CSS_JUSTIFY_SELF_AUTO);
}

css_error css__copy_justify_self(
		const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to) {
		return CSS_OK;
	}

	return set_justify_self(to, get_justify_self(from));
}

css_error css__compose_justify_self(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_justify_self(child);

	return css__copy_justify_self(
			type == CSS_JUSTIFY_SELF_INHERIT ? parent : child,
			result);
}
