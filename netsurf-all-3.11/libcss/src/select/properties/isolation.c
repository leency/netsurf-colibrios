/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* `isolation` -- computed, a byte in css_computed_style like mix-blend-mode.
 *
 * The one reader is the painter: `isolation: isolate` makes a stacking
 * context, so a z-indexed descendant competes inside the box and never
 * lifts it. reddit wraps every feed video in `relative overflow-hidden
 * isolate` around a `z-[3]` layer; with the value dropped the wrapper
 * borrowed that 3 and painted over the post's own `z-index:1` overflow
 * menu, which opens downwards across the video.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_isolation(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_ISOLATION_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case ISOLATION_AUTO:
			value = CSS_ISOLATION_AUTO;
			break;
		case ISOLATION_ISOLATE:
			value = CSS_ISOLATION_ISOLATE;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_isolation(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_isolation_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_isolation(style, hint->status);
}

css_error css__initial_isolation(css_select_state *state)
{
	return set_isolation(state->computed, CSS_ISOLATION_AUTO);
}

css_error css__copy_isolation(
		const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to) {
		return CSS_OK;
	}

	return set_isolation(to, get_isolation(from));
}

css_error css__compose_isolation(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_isolation(child);

	/* Not inherited: an unset slot reads as INHERIT, which here means
	 * the initial value, not the parent's. */
	UNUSED(parent);

	return set_isolation(result,
			type == CSS_ISOLATION_INHERIT ?
				CSS_ISOLATION_AUTO : type);
}
