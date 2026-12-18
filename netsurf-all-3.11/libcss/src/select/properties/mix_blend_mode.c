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

/**
 * Map a blend-mode opcode value to its computed value.
 *
 * Shared by mix-blend-mode and background-blend-mode: one op_blend_mode
 * enum serves both, so one mapping does too.
 */
uint16_t css__blend_mode_value(uint32_t v)
{
	switch (v) {
	case BLEND_MODE_NORMAL:      return CSS_BLEND_MODE_NORMAL;
	case BLEND_MODE_MULTIPLY:    return CSS_BLEND_MODE_MULTIPLY;
	case BLEND_MODE_SCREEN:      return CSS_BLEND_MODE_SCREEN;
	case BLEND_MODE_OVERLAY:     return CSS_BLEND_MODE_OVERLAY;
	case BLEND_MODE_DARKEN:      return CSS_BLEND_MODE_DARKEN;
	case BLEND_MODE_LIGHTEN:     return CSS_BLEND_MODE_LIGHTEN;
	case BLEND_MODE_COLOR_DODGE: return CSS_BLEND_MODE_COLOR_DODGE;
	case BLEND_MODE_COLOR_BURN:  return CSS_BLEND_MODE_COLOR_BURN;
	case BLEND_MODE_HARD_LIGHT:  return CSS_BLEND_MODE_HARD_LIGHT;
	case BLEND_MODE_SOFT_LIGHT:  return CSS_BLEND_MODE_SOFT_LIGHT;
	case BLEND_MODE_DIFFERENCE:  return CSS_BLEND_MODE_DIFFERENCE;
	case BLEND_MODE_EXCLUSION:   return CSS_BLEND_MODE_EXCLUSION;
	}

	return CSS_BLEND_MODE_NORMAL;
}

css_error css__cascade_mix_blend_mode(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_BLEND_MODE_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false)
		value = css__blend_mode_value(getValue(opv));

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_mix_blend_mode(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_mix_blend_mode_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_mix_blend_mode(style, hint->status);
}

css_error css__initial_mix_blend_mode(css_select_state *state)
{
	return set_mix_blend_mode(state->computed, CSS_BLEND_MODE_NORMAL);
}

css_error css__copy_mix_blend_mode(
		const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to) {
		return CSS_OK;
	}

	return set_mix_blend_mode(to, get_mix_blend_mode(from));
}

css_error css__compose_mix_blend_mode(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_mix_blend_mode(child);

	/* Not inherited: a blended box must not tint its descendants. An
	 * unset slot reads as INHERIT, which here means "take the initial
	 * value", not "take the parent's". */
	UNUSED(parent);

	return set_mix_blend_mode(result,
			type == CSS_BLEND_MODE_INHERIT ?
				CSS_BLEND_MODE_NORMAL : type);
}
