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
 * `fill` and `stroke` (SVG 1.1 11.3): inherited paint properties.
 *
 * `transparent` is folded into a colour with a zero alpha, exactly as the
 * other colour properties do. `currentColor` is kept as its own state for the
 * client to resolve against the computed `color`, since the element's own
 * colour may still be cascading when this runs.
 */

#define PAINT_CASCADE(PROP, CAPS)					\
css_error css__cascade_##PROP(uint32_t opv, css_style *style,		\
		css_select_state *state)				\
{									\
	enum flag_value flag_value = getFlagValue(opv);			\
	uint16_t value = CSS_##CAPS##_INHERIT;				\
	css_color color = 0;						\
									\
	if (flag_value == FLAG_VALUE__NONE) {				\
		switch (getValue(opv)) {				\
		case CAPS##_TRANSPARENT:				\
			value = CSS_##CAPS##_COLOR;			\
			break;						\
		case CAPS##_CURRENT_COLOR:				\
			value = CSS_##CAPS##_CURRENT_COLOR;		\
			break;						\
		case CAPS##_NONE:					\
			value = CSS_##CAPS##_NONE;			\
			break;						\
		case CAPS##_SET:					\
			value = CSS_##CAPS##_COLOR;			\
			color = *((css_fixed *) style->bytecode);	\
			advance_bytecode(style, sizeof(color));		\
			break;						\
		}							\
	}								\
									\
	if (css__outranks_existing(getOpcode(opv), isImportant(opv),	\
			state, flag_value)) {				\
		return set_##PROP(state->computed, value, color);	\
	}								\
									\
	return CSS_OK;							\
}									\
									\
css_error css__set_##PROP##_from_hint(const css_hint *hint,		\
		css_computed_style *style)				\
{									\
	return set_##PROP(style, hint->status, hint->data.color);	\
}									\
									\
css_error css__initial_##PROP(css_select_state *state)			\
{									\
	return set_##PROP(state->computed, CSS_##CAPS##_UNSET, 0);	\
}									\
									\
css_error css__copy_##PROP(const css_computed_style *from,		\
		css_computed_style *to)					\
{									\
	css_color color;						\
	uint8_t type = get_##PROP(from, &color);			\
									\
	if (from == to) {						\
		return CSS_OK;						\
	}								\
									\
	return set_##PROP(to, type, color);				\
}									\
									\
css_error css__compose_##PROP(const css_computed_style *parent,		\
		const css_computed_style *child,			\
		css_computed_style *result)				\
{									\
	css_color color;						\
	uint8_t type = get_##PROP(child, &color);			\
									\
	return css__copy_##PROP(					\
			type == CSS_##CAPS##_INHERIT ? parent : child,	\
			result);					\
}

PAINT_CASCADE(fill, FILL)
PAINT_CASCADE(stroke, STROKE)
