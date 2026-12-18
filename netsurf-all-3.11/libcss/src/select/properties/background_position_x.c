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
 * Cascade background-position-x
 *
 * The computed style keeps one horizontal and one vertical value, not a
 * property apiece, so setting one axis is a read-modify-write of the pair: the
 * other axis keeps whatever the cascade has given it so far. That is what
 * makes the longhand worth having --
 *
 *     background-position: 0 8px;
 *     background-position-x: right 20px;
 *
 * must move the sprite horizontally and leave the 8px alone.
 *
 * The pair lives in CSS_PROP_BACKGROUND_POSITION's slot, but the cascade
 * bookkeeping is per property id, so writing here leaves that slot looking
 * untouched -- and the initial-value pass that runs after the cascade would
 * then reset the pair to 0% 0%, throwing the write away. Hence the claim.
 */
css_error css__cascade_background_position_x(uint32_t opv, css_style *style,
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
		case BACKGROUND_POSITION_X_SET:
			hlength = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(hlength));
			unit = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(unit));
			hunit = css__to_css_unit(unit);
			break;
		case BACKGROUND_POSITION_X_CENTER:
			hlength = INTTOFIX(50);
			hunit = CSS_UNIT_PCT;
			break;
		case BACKGROUND_POSITION_X_RIGHT:
			hlength = INTTOFIX(100);
			hunit = CSS_UNIT_PCT;
			break;
		case BACKGROUND_POSITION_X_LEFT:
			hlength = INTTOFIX(0);
			hunit = CSS_UNIT_PCT;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv)) == false)
		return CSS_OK;

	/* Read the vertical half back so the write does not erase it. */
	{
		css_fixed had_h = 0;
		css_unit had_hunit = CSS_UNIT_PX;

		type = get_background_position(state->computed, &had_h,
				&had_hunit, &vlength, &vunit);
	}
	if (type != CSS_BACKGROUND_POSITION_SET) {
		/* Nothing usable there yet: the initial vertical position. */
		vlength = 0;
		vunit = CSS_UNIT_PCT;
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
css_error css__set_background_position_x_from_hint(const css_hint *hint,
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
css_error css__initial_background_position_x(css_select_state *state)
{
	UNUSED(state);

	return CSS_OK;
}

css_error css__copy_background_position_x(
		const css_computed_style *from,
		css_computed_style *to)
{
	UNUSED(from);
	UNUSED(to);

	/* The pair travels with background-position. */
	return CSS_OK;
}

css_error css__compose_background_position_x(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	UNUSED(parent);
	UNUSED(child);
	UNUSED(result);

	return CSS_OK;
}
