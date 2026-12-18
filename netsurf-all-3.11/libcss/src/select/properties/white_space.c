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

css_error css__cascade_white_space(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_WHITE_SPACE_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case WHITE_SPACE_NORMAL:
			value = CSS_WHITE_SPACE_NORMAL;
			break;
		case WHITE_SPACE_PRE:
			value = CSS_WHITE_SPACE_PRE;
			break;
		case WHITE_SPACE_NOWRAP:
			value = CSS_WHITE_SPACE_NOWRAP;
			break;
		case WHITE_SPACE_PRE_WRAP:
			value = CSS_WHITE_SPACE_PRE_WRAP;
			break;
		case WHITE_SPACE_PRE_LINE:
			value = CSS_WHITE_SPACE_PRE_LINE;
			break;
		case WHITE_SPACE_BREAK_SPACES:
			value = CSS_WHITE_SPACE_BREAK_SPACES;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_white_space(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_white_space_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_white_space(style, hint->status);
}

css_error css__initial_white_space(css_select_state *state)
{
	return set_white_space(state->computed, CSS_WHITE_SPACE_NORMAL);
}

css_error css__copy_white_space(
		const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to) {
		return CSS_OK;
	}

	return set_white_space(to, get_white_space(from));
}

css_error css__compose_white_space(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_white_space(child);

	/* `text-wrap` on an element whose white-space is inherited: take the
	 * parent's collapse behaviour, keep the declared wrap mode. */
	if (type == CSS_WHITE_SPACE_INHERIT_WRAP ||
			type == CSS_WHITE_SPACE_INHERIT_NOWRAP) {
		uint8_t inherited = (parent != NULL) ?
				get_white_space(parent) :
				CSS_WHITE_SPACE_NORMAL;

		if (inherited == CSS_WHITE_SPACE_INHERIT)
			inherited = CSS_WHITE_SPACE_NORMAL;

		return set_white_space(result, css__white_space_set_wrap(
				inherited,
				type == CSS_WHITE_SPACE_INHERIT_WRAP));
	}

	return css__copy_white_space(
			type == CSS_WHITE_SPACE_INHERIT ? parent : child,
			result);
}

