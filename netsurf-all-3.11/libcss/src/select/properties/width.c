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

/**
 * width is `auto | <length> | fit-content` -- fit-content takes it out of
 * the plain length-or-auto shape css__cascade_length_auto() handles, so it
 * gets its own cascade (the css__cascade_min_width() precedent).
 * bing.com's search-box wrapper is `width: fit-content; margin: auto`
 * overriding an earlier `width: 62.4%`; with the declaration dropped the
 * percentage won and the 800px form inside overflowed it to the right.
 */
css_error css__cascade_width(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_WIDTH_INHERIT;
	css_fixed length = 0;
	uint32_t unit = UNIT_PX;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case WIDTH_SET:
			value = CSS_WIDTH_SET;
			length = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(length));
			unit = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(unit));
			break;
		case WIDTH_FIT_CONTENT_LEN:
			/* fit-content(<length-percentage>): the argument
			 * follows exactly as a SET length does. */
			value = CSS_WIDTH_FIT_CONTENT_LEN;
			length = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(length));
			unit = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(unit));
			break;
		case WIDTH_AUTO:
			value = CSS_WIDTH_AUTO;
			break;
		case WIDTH_FIT_CONTENT:
			value = CSS_WIDTH_FIT_CONTENT;
			break;
		case WIDTH_MIN_CONTENT:
			value = CSS_WIDTH_MIN_CONTENT;
			break;
		case WIDTH_MAX_CONTENT:
			value = CSS_WIDTH_MAX_CONTENT;
			break;
		case WIDTH_STRETCH:
			value = CSS_WIDTH_STRETCH;
			break;
		}
	}

	unit = css__to_css_unit(unit);

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_width(state->computed, value, length, unit);
	}

	return CSS_OK;
}

css_error css__set_width_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_width(style, hint->status,
			hint->data.length.value, hint->data.length.unit);
}

css_error css__initial_width(css_select_state *state)
{
	return set_width(state->computed, CSS_WIDTH_AUTO, 0, CSS_UNIT_PX);
}

css_error css__copy_width(
		const css_computed_style *from,
		css_computed_style *to)
{
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type = get_width(from, &length, &unit);

	if (from == to) {
		return CSS_OK;
	}

	return set_width(to, type, length, unit);
}

css_error css__compose_width(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type = get_width(child, &length, &unit);

	return css__copy_width(
			type == CSS_WIDTH_INHERIT ? parent : child,
			result);
}

