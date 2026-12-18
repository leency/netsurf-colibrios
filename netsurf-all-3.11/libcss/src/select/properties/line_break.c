/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* `line-break` -- CSS Text 3, section 5.2. Stored and acted on.
 *
 * `anywhere` (CSS Text 4) is the one keyword with an effect here: it permits
 * a break between any two characters, including around punctuation, which
 * makes it the strictest form of "fit this into a narrow column at any cost".
 * Layout treats it exactly like `word-break: break-all`.
 *
 * `loose`, `normal` and `strict` differ only in how tolerant they are of
 * breaking before small kana, iteration marks, and the CJK punctuation that
 * may not start a line. All three need the Unicode line-breaking classes to
 * mean anything; without those tables they are stored and behave as the
 * default. `auto` is the default.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_line_break(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_LINE_BREAK_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case LINE_BREAK_AUTO:
			value = CSS_LINE_BREAK_AUTO;
			break;
		case LINE_BREAK_LOOSE:
			value = CSS_LINE_BREAK_LOOSE;
			break;
		case LINE_BREAK_NORMAL:
			value = CSS_LINE_BREAK_NORMAL;
			break;
		case LINE_BREAK_STRICT:
			value = CSS_LINE_BREAK_STRICT;
			break;
		case LINE_BREAK_ANYWHERE:
			value = CSS_LINE_BREAK_ANYWHERE;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_line_break(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_line_break_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_line_break(style, hint->status);
}

css_error css__initial_line_break(css_select_state *state)
{
	return set_line_break(state->computed, CSS_LINE_BREAK_AUTO);
}

css_error css__copy_line_break(
		const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to) {
		return CSS_OK;
	}

	return set_line_break(to, get_line_break(from));
}

css_error css__compose_line_break(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_line_break(child);

	return css__copy_line_break(
			type == CSS_LINE_BREAK_INHERIT ? parent : child,
			result);
}
