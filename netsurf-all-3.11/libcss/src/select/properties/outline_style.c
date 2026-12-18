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

css_error css__cascade_outline_style(uint32_t opv, css_style *style,
		css_select_state *state)
{
	/* `auto` (CSS UI 3 section 4.1) is outline-style's own; the border
	 * cascade underneath does not know it. */
	if (hasFlagValue(opv) == false && getValue(opv) == OUTLINE_STYLE_AUTO) {
		if (css__outranks_existing(getOpcode(opv), isImportant(opv),
				state, getFlagValue(opv))) {
			return set_outline_style(state->computed,
					CSS_OUTLINE_STYLE_AUTO);
		}
		return CSS_OK;
	}
	return css__cascade_border_style(opv, style, state, set_outline_style);
}

css_error css__set_outline_style_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_outline_style(style, hint->status);
}

css_error css__initial_outline_style(css_select_state *state)
{
	return set_outline_style(state->computed, CSS_OUTLINE_STYLE_NONE);
}

css_error css__copy_outline_style(
		const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to) {
		return CSS_OK;
	}

	return set_outline_style(to, get_outline_style(from));
}

css_error css__compose_outline_style(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_outline_style(child);

	return css__copy_outline_style(
			type == CSS_OUTLINE_STYLE_INHERIT ? parent : child,
			result);
}

