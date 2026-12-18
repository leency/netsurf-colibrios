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

css_error css__cascade_text_decoration_color(uint32_t opv, css_style *style,
		css_select_state *state)
{
	enum flag_value flag_value = getFlagValue(opv);
	uint16_t value = CSS_TEXT_DECORATION_COLOR_INHERIT;
	css_color color = 0;

	if (flag_value == FLAG_VALUE__NONE) {
		switch (getValue(opv)) {
		case TEXT_DECORATION_COLOR_TRANSPARENT:
			value = CSS_TEXT_DECORATION_COLOR_COLOR;
			break;
		case TEXT_DECORATION_COLOR_CURRENT_COLOR:
			value = CSS_TEXT_DECORATION_COLOR_CURRENT_COLOR;
			break;
		case TEXT_DECORATION_COLOR_SET:
			value = CSS_TEXT_DECORATION_COLOR_COLOR;
			color = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(color));
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			flag_value)) {
		return set_text_decoration_color(state->computed, value, color);
	}

	return CSS_OK;
}

css_error css__set_text_decoration_color_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_text_decoration_color(style, hint->status, hint->data.color);
}

css_error css__initial_text_decoration_color(css_select_state *state)
{
	return set_text_decoration_color(state->computed,
			CSS_TEXT_DECORATION_COLOR_CURRENT_COLOR, 0);
}

css_error css__copy_text_decoration_color(
		const css_computed_style *from,
		css_computed_style *to)
{
	css_color color;
	uint8_t type = get_text_decoration_color(from, &color);

	if (from == to) {
		return CSS_OK;
	}

	return set_text_decoration_color(to, type, color);
}

css_error css__compose_text_decoration_color(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	css_color color;
	uint8_t type = get_text_decoration_color(child, &color);

	return css__copy_text_decoration_color(
			type == CSS_TEXT_DECORATION_COLOR_INHERIT ?
					parent : child,
			result);
}
