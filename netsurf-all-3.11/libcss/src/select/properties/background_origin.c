/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* `background-origin` -- the box a background's POSITIONING area is measured
 * from. Sibling of background_clip.c in every respect but the question it
 * answers: clip says which area is painted, origin says which area
 * `background-position` percentages and `background-size` percentages are
 * resolved against. The initial value is `padding-box`, which is the area
 * html_redraw_background() already used unconditionally; the two other
 * keywords move it out to the border box or in to the content box.
 *
 * The value lives in a plain byte of the packed `i` block (propset.h /
 * propget.h, next to background_clip), so the arena's memcmp covers it for
 * free and the generator never has to reshuffle bits for it.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_background_origin(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_BACKGROUND_ORIGIN_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case BACKGROUND_ORIGIN_BORDER_BOX:
			value = CSS_BACKGROUND_ORIGIN_BORDER_BOX;
			break;
		case BACKGROUND_ORIGIN_PADDING_BOX:
			value = CSS_BACKGROUND_ORIGIN_PADDING_BOX;
			break;
		case BACKGROUND_ORIGIN_CONTENT_BOX:
			value = CSS_BACKGROUND_ORIGIN_CONTENT_BOX;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_background_origin(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_background_origin_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_background_origin(style, hint->status);
}

css_error css__initial_background_origin(css_select_state *state)
{
	return set_background_origin(state->computed,
			CSS_BACKGROUND_ORIGIN_PADDING_BOX);
}

css_error css__copy_background_origin(
		const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to) {
		return CSS_OK;
	}

	return set_background_origin(to, get_background_origin(from));
}

css_error css__compose_background_origin(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_background_origin(child);

	return css__copy_background_origin(
			type == CSS_BACKGROUND_ORIGIN_INHERIT ? parent : child,
			result);
}
