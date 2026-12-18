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

css_error css__cascade_text_decoration_style(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_TEXT_DECORATION_STYLE_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case TEXT_DECORATION_STYLE_SOLID:
			value = CSS_TEXT_DECORATION_STYLE_SOLID;
			break;
		case TEXT_DECORATION_STYLE_DOUBLE:
			value = CSS_TEXT_DECORATION_STYLE_DOUBLE;
			break;
		case TEXT_DECORATION_STYLE_DOTTED:
			value = CSS_TEXT_DECORATION_STYLE_DOTTED;
			break;
		case TEXT_DECORATION_STYLE_DASHED:
			value = CSS_TEXT_DECORATION_STYLE_DASHED;
			break;
		case TEXT_DECORATION_STYLE_WAVY:
			value = CSS_TEXT_DECORATION_STYLE_WAVY;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_text_decoration_style(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_text_decoration_style_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_text_decoration_style(style, hint->status);
}

css_error css__initial_text_decoration_style(css_select_state *state)
{
	return set_text_decoration_style(state->computed,
			CSS_TEXT_DECORATION_STYLE_SOLID);
}

css_error css__copy_text_decoration_style(
		const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to) {
		return CSS_OK;
	}

	return set_text_decoration_style(to, get_text_decoration_style(from));
}

css_error css__compose_text_decoration_style(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_text_decoration_style(child);

	return css__copy_text_decoration_style(
			type == CSS_TEXT_DECORATION_STYLE_INHERIT ?
					parent : child,
			result);
}
