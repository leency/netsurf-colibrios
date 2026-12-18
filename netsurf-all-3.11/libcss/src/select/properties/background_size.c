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

css_error css__cascade_background_size(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_BACKGROUND_SIZE_INHERIT;
	css_fixed hlength = 0;
	css_fixed vlength = 0;
	uint32_t hunit = UNIT_PX;
	uint32_t vunit = UNIT_PX;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case BACKGROUND_SIZE_AUTO:
			value = CSS_BACKGROUND_SIZE_AUTO;
			break;
		case BACKGROUND_SIZE_COVER:
			value = CSS_BACKGROUND_SIZE_COVER;
			break;
		case BACKGROUND_SIZE_CONTAIN:
			value = CSS_BACKGROUND_SIZE_CONTAIN;
			break;
		case BACKGROUND_SIZE_DIMS:
			value = CSS_BACKGROUND_SIZE_DIMS;
			hlength = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(hlength));
			hunit = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(hunit));
			vlength = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(vlength));
			vunit = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(vunit));
			break;
		}
	}

	hunit = css__to_css_unit(hunit);
	vunit = css__to_css_unit(vunit);

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		if (value == CSS_BACKGROUND_SIZE_DIMS) {
			return set_background_size_dims(state->computed,
					hlength, hunit, vlength, vunit);
		}
		return set_background_size(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_background_size_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_background_size(style, hint->status);
}

css_error css__initial_background_size(css_select_state *state)
{
	return set_background_size(state->computed,
			CSS_BACKGROUND_SIZE_AUTO);
}

css_error css__copy_background_size(
		const css_computed_style *from,
		css_computed_style *to)
{
	css_fixed hlength = 0, vlength = 0;
	css_unit hunit = CSS_UNIT_PX, vunit = CSS_UNIT_PX;
	uint8_t type = get_background_size_dims(from, &hlength, &hunit,
			&vlength, &vunit);

	if (from == to) {
		return CSS_OK;
	}

	if (type == CSS_BACKGROUND_SIZE_DIMS) {
		return set_background_size_dims(to, hlength, hunit,
				vlength, vunit);
	}

	return set_background_size(to, type);
}

css_error css__compose_background_size(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_background_size(child);

	return css__copy_background_size(
			type == CSS_BACKGROUND_SIZE_INHERIT ? parent : child,
			result);
}
