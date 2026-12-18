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

/**
 * Cascade background-position-y
 *
 * The vertical half of the pair; background_position_x.c explains why setting
 * one axis has to read the other back first, and why the pair's own cascade
 * slot has to be claimed on the way out.
 */
css_error css__cascade_background_position_y(uint32_t opv, css_style *style,
		css_select_state *state)
{
	css_fixed hlength = 0;
	css_fixed vlength = 0;
	css_unit hunit = CSS_UNIT_PX;
	css_unit vunit = CSS_UNIT_PX;
	uint32_t unit = UNIT_PX;
	uint8_t type;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case BACKGROUND_POSITION_Y_SET:
			vlength = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(vlength));
			unit = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(unit));
			vunit = css__to_css_unit(unit);
			break;
		case BACKGROUND_POSITION_Y_CENTER:
			vlength = INTTOFIX(50);
			vunit = CSS_UNIT_PCT;
			break;
		case BACKGROUND_POSITION_Y_BOTTOM:
			vlength = INTTOFIX(100);
			vunit = CSS_UNIT_PCT;
			break;
		case BACKGROUND_POSITION_Y_TOP:
			vlength = INTTOFIX(0);
			vunit = CSS_UNIT_PCT;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv)) == false)
		return CSS_OK;

	/* Read the horizontal half back so the write does not erase it. */
	{
		css_fixed had_v = 0;
		css_unit had_vunit = CSS_UNIT_PX;

		type = get_background_position(state->computed, &hlength,
				&hunit, &had_v, &had_vunit);
	}
	if (type != CSS_BACKGROUND_POSITION_SET) {
		/* Nothing usable there yet: the initial horizontal position. */
		hlength = 0;
		hunit = CSS_UNIT_PCT;
	}

	css__claim_background_position_pair(state);

	return set_background_position(state->computed,
			CSS_BACKGROUND_POSITION_SET,
			hlength, hunit, vlength, vunit);
}

/**
 * Presentational hints do not name a single axis.
 *
 * The only hint that carries a background position is the whole property, so
 * this is unreachable; it exists because the dispatch table has a slot for it.
 */
css_error css__set_background_position_y_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	UNUSED(hint);
	UNUSED(style);

	return CSS_OK;
}

/**
 * The pair's initial value is set by background-position's own initial pass.
 *
 * Setting it again here would undo whichever of the two ran first.
 */
css_error css__initial_background_position_y(css_select_state *state)
{
	UNUSED(state);

	return CSS_OK;
}

css_error css__copy_background_position_y(
		const css_computed_style *from,
		css_computed_style *to)
{
	UNUSED(from);
	UNUSED(to);

	/* The pair travels with background-position. */
	return CSS_OK;
}

css_error css__compose_background_position_y(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	UNUSED(parent);
	UNUSED(child);
	UNUSED(result);

	return CSS_OK;
}
