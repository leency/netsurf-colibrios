/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_overflow_wrap(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_OVERFLOW_WRAP_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case OVERFLOW_WRAP_NORMAL:
			value = CSS_OVERFLOW_WRAP_NORMAL;
			break;
		case OVERFLOW_WRAP_BREAK_WORD:
			value = CSS_OVERFLOW_WRAP_BREAK_WORD;
			break;
		case OVERFLOW_WRAP_ANYWHERE:
			value = CSS_OVERFLOW_WRAP_ANYWHERE;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_overflow_wrap(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_overflow_wrap_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_overflow_wrap(style, hint->status);
}

css_error css__initial_overflow_wrap(css_select_state *state)
{
	return set_overflow_wrap(state->computed, CSS_OVERFLOW_WRAP_NORMAL);
}

css_error css__copy_overflow_wrap(
		const css_computed_style *from,
		css_computed_style *to)
{
	uint8_t type = get_overflow_wrap(from);

	if (from == to) {
		return CSS_OK;
	}

	return set_overflow_wrap(to, type);
}

css_error css__compose_overflow_wrap(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_overflow_wrap(child);

	return css__copy_overflow_wrap(
			type == CSS_OVERFLOW_WRAP_INHERIT ? parent : child,
			result);
}
