/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

/**
 * Cascade box-shadow
 *
 * The whole value is one interned index (css_shadow_get()), so there are no
 * packed bits: a zero slot reads as `none`, which is the initial value.
 */
css_error css__cascade_box_shadow(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint32_t index = 0;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case BOX_SHADOW_SET:
			index = *((css_code_t *) style->bytecode);
			advance_bytecode(style, sizeof(css_code_t));
			break;
		case BOX_SHADOW_NONE:
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_box_shadow(state->computed, index);
	}

	return CSS_OK;
}

css_error css__set_box_shadow_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	(void) hint;

	return set_box_shadow(style, 0);
}

css_error css__initial_box_shadow(css_select_state *state)
{
	return set_box_shadow(state->computed, 0);
}

css_error css__copy_box_shadow(
		const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to) {
		return CSS_OK;
	}

	return set_box_shadow(to, get_box_shadow(from));
}

css_error css__compose_box_shadow(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	/* Not inherited, and an unset child slot already reads as the initial
	 * value (none), so the child always wins. */
	(void) parent;

	return css__copy_box_shadow(child, result);
}
