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
 * min-width is `auto | <length> | fit-content` -- not the plain
 * length-or-auto shape css__cascade_length_auto() handles, so it gets its
 * own cascade. bbc.com's cards carry `min-width: fit-content` next to a
 * `max-width` that is smaller; dropping the declaration as invalid let the
 * max-width win and laid the card out narrower than the rest of the page.
 */
css_error css__cascade_min_width(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_MIN_WIDTH_INHERIT;
	css_fixed length = 0;
	uint32_t unit = UNIT_PX;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case MIN_WIDTH_SET:
			value = CSS_MIN_WIDTH_SET;
			length = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(length));
			unit = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(unit));
			break;
		case MIN_WIDTH_FIT_CONTENT_LEN:
			/* fit-content(<length-percentage>): the argument
			 * follows exactly as a SET length does. */
			value = CSS_MIN_WIDTH_FIT_CONTENT_LEN;
			length = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(length));
			unit = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(unit));
			break;
		case MIN_WIDTH_AUTO:
			value = CSS_MIN_WIDTH_AUTO;
			break;
		case MIN_WIDTH_FIT_CONTENT:
			value = CSS_MIN_WIDTH_FIT_CONTENT;
			break;
		case MIN_WIDTH_MIN_CONTENT:
			value = CSS_MIN_WIDTH_MIN_CONTENT;
			break;
		case MIN_WIDTH_MAX_CONTENT:
			value = CSS_MIN_WIDTH_MAX_CONTENT;
			break;
		case MIN_WIDTH_STRETCH:
			value = CSS_MIN_WIDTH_STRETCH;
			break;
		}
	}

	unit = css__to_css_unit(unit);

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_min_width(state->computed, value, length, unit);
	}

	return CSS_OK;
}

css_error css__set_min_width_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_min_width(style, hint->status,
			hint->data.length.value, hint->data.length.unit);
}

css_error css__initial_min_width(css_select_state *state)
{
	return set_min_width(state->computed, CSS_MIN_WIDTH_AUTO,
			0, CSS_UNIT_PX);
}

css_error css__copy_min_width(
		const css_computed_style *from,
		css_computed_style *to)
{
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type = get_min_width(from, &length, &unit);

	if (from == to) {
		return CSS_OK;
	}

	return set_min_width(to, type, length, unit);
}

css_error css__compose_min_width(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type = get_min_width(child, &length, &unit);

	return css__copy_min_width(
			type == CSS_MIN_WIDTH_INHERIT ? parent : child,
			result);
}

