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
#include "select/properties/misc.h"

/* An <angle> in degrees, whatever unit it came in. */
static css_fixed angle_degrees(css_fixed value, css_unit unit)
{
	switch (unit) {
	case CSS_UNIT_GRAD:
		return FMUL(value, FLTTOFIX(0.9));
	case CSS_UNIT_RAD:
		return FMUL(value, FLTTOFIX(57.2957795));
	case CSS_UNIT_TURN:
		return FMUL(value, INTTOFIX(360));
	default:
		return value;
	}
}

css_error css__cascade_font_style(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_FONT_STYLE_INHERIT;
	css_fixed angle = 0;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case FONT_STYLE_NORMAL:
			value = CSS_FONT_STYLE_NORMAL;
			break;
		case FONT_STYLE_ITALIC:
			value = CSS_FONT_STYLE_ITALIC;
			break;
		case FONT_STYLE_OBLIQUE:
			value = CSS_FONT_STYLE_OBLIQUE;
			break;
		case FONT_STYLE_OBLIQUE_ANGLE:
		{
			uint32_t unit;

			value = CSS_FONT_STYLE_OBLIQUE;
			angle = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(angle));
			unit = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(unit));
			angle = angle_degrees(angle, css__to_css_unit(unit));
			/* the slant range is -90deg..90deg */
			if (angle < INTTOFIX(-90)) angle = INTTOFIX(-90);
			if (angle > INTTOFIX(90)) angle = INTTOFIX(90);
			break;
		}
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_error error = set_font_style(state->computed, value);

		if (error == CSS_OK)
			error = css__set_font_style_angle(state->computed,
					angle);
		return error;
	}

	return CSS_OK;
}

css_error css__set_font_style_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_font_style(style, hint->status);
}

css_error css__initial_font_style(css_select_state *state)
{
	return set_font_style(state->computed, CSS_FONT_STYLE_NORMAL);
}

css_error css__copy_font_style(
		const css_computed_style *from,
		css_computed_style *to)
{
	css_error error;

	if (from == to) {
		return CSS_OK;
	}

	error = set_font_style(to, get_font_style(from));
	if (error == CSS_OK)
		error = css__set_font_style_angle(to,
				css_computed_font_style_angle(from));
	return error;
}

css_error css__compose_font_style(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_font_style(child);

	return css__copy_font_style(
			type == CSS_FONT_STYLE_INHERIT ? parent : child,
			result);
}

