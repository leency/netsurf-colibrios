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

css_error css__cascade_text_decoration_thickness(uint32_t opv,
		css_style *style, css_select_state *state)
{
	uint16_t value = CSS_TEXT_DECORATION_THICKNESS_INHERIT;
	css_fixed length = 0;
	uint32_t unit = UNIT_PX;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case TEXT_DECORATION_THICKNESS_SET:
			value = CSS_TEXT_DECORATION_THICKNESS_SET;
			length = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(length));
			unit = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(unit));
			break;
		case TEXT_DECORATION_THICKNESS_AUTO:
			value = CSS_TEXT_DECORATION_THICKNESS_AUTO;
			break;
		case TEXT_DECORATION_THICKNESS_FROM_FONT:
			value = CSS_TEXT_DECORATION_THICKNESS_FROM_FONT;
			break;
		}
	}

	unit = css__to_css_unit(unit);

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_text_decoration_thickness(state->computed, value,
				length, (css_unit) unit);
	}

	return CSS_OK;
}

css_error css__set_text_decoration_thickness_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_text_decoration_thickness(style, hint->status,
			hint->data.length.value, hint->data.length.unit);
}

css_error css__initial_text_decoration_thickness(css_select_state *state)
{
	return set_text_decoration_thickness(state->computed,
			CSS_TEXT_DECORATION_THICKNESS_AUTO, 0, CSS_UNIT_PX);
}

css_error css__copy_text_decoration_thickness(
		const css_computed_style *from,
		css_computed_style *to)
{
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type = get_text_decoration_thickness(from, &length, &unit);

	if (from == to) {
		return CSS_OK;
	}

	return set_text_decoration_thickness(to, type, length, unit);
}

css_error css__compose_text_decoration_thickness(
		const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type = get_text_decoration_thickness(child, &length, &unit);

	return css__copy_text_decoration_thickness(
			type == CSS_TEXT_DECORATION_THICKNESS_INHERIT ?
					parent : child,
			result);
}
