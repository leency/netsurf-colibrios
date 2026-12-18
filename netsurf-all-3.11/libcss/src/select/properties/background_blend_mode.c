/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

/* Defined in mix_blend_mode.c; one op_blend_mode enum serves both. */
uint16_t css__blend_mode_value(uint32_t v);

css_error css__cascade_background_blend_mode(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_BLEND_MODE_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false)
		value = css__blend_mode_value(getValue(opv));

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_background_blend_mode(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_background_blend_mode_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_background_blend_mode(style, hint->status);
}

css_error css__initial_background_blend_mode(css_select_state *state)
{
	return set_background_blend_mode(state->computed,
			CSS_BLEND_MODE_NORMAL);
}

css_error css__copy_background_blend_mode(
		const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to) {
		return CSS_OK;
	}

	return set_background_blend_mode(to, get_background_blend_mode(from));
}

css_error css__compose_background_blend_mode(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_background_blend_mode(child);

	/* Not inherited; see css__compose_mix_blend_mode(). */
	UNUSED(parent);

	return set_background_blend_mode(result,
			type == CSS_BLEND_MODE_INHERIT ?
				CSS_BLEND_MODE_NORMAL : type);
}
