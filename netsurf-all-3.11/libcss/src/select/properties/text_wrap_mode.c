/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* `text-wrap-mode` -- computed, by folding into `white-space`.
 *
 * CSS Text 4 splits the old `white-space` into `white-space-collapse` (how
 * runs of spaces and newlines are treated) and `text-wrap-mode` (whether
 * lines may break). The five legacy `white-space` keywords are exactly the
 * useful combinations of the two, and libcss's computed style has three bits
 * holding one of them -- so rather than give text-wrap-mode a field of its
 * own (every bit here is memcmp'd on every arena lookup, on every element),
 * it edits the wrapping half of the white-space value already there:
 *
 *      value      collapse         wrap?     wrap ->     nowrap ->
 *      normal     collapse         yes       normal      nowrap
 *      nowrap     collapse         no        normal      nowrap
 *      pre        preserve         no        pre-wrap    pre
 *      pre-wrap   preserve         yes       pre-wrap    pre
 *      pre-line   preserve-breaks  yes       pre-line    pre     (*)
 *
 * (*) preserve-breaks + nowrap has no legacy spelling; `pre` keeps the
 * preserved newlines and is the closest of the five.
 *
 * The catch is inheritance: at cascade time this element's own white-space
 * may still be CSS_WHITE_SPACE_INHERIT, with the parent's value not yet
 * known. Two spare patterns in the same three bits stand for "inherit the
 * collapse behaviour, then force this wrap mode", and css__compose_white_space
 * resolves them against the parent. Nothing outside the cascade ever sees
 * them: compose runs for every element, and css_computed_white_space() maps
 * them defensively as well.
 *
 * Bookkeeping is done under CSS_PROP_WHITE_SPACE, so `white-space` and
 * `text-wrap` compete for the wrapping half on equal terms -- specificity,
 * origin and order all behave as they do between a shorthand and its
 * longhand. The one thing this cannot reproduce is a *later* `white-space`
 * in the same block resetting an earlier `text-wrap`... which it does, since
 * the later declaration outranks and overwrites both halves. Good.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

uint8_t css__white_space_set_wrap(uint8_t ws, bool wrap)
{
	if (wrap) {
		switch (ws) {
		case CSS_WHITE_SPACE_NOWRAP:	return CSS_WHITE_SPACE_NORMAL;
		case CSS_WHITE_SPACE_PRE:	return CSS_WHITE_SPACE_PRE_WRAP;
		case CSS_WHITE_SPACE_INHERIT:
		case CSS_WHITE_SPACE_INHERIT_WRAP:
		case CSS_WHITE_SPACE_INHERIT_NOWRAP:
						return CSS_WHITE_SPACE_INHERIT_WRAP;
		default:			return ws;
		}
	}

	switch (ws) {
	case CSS_WHITE_SPACE_NORMAL:	return CSS_WHITE_SPACE_NOWRAP;
	case CSS_WHITE_SPACE_PRE_WRAP:
	case CSS_WHITE_SPACE_PRE_LINE:
	case CSS_WHITE_SPACE_BREAK_SPACES: return CSS_WHITE_SPACE_PRE;
	case CSS_WHITE_SPACE_INHERIT:
	case CSS_WHITE_SPACE_INHERIT_WRAP:
	case CSS_WHITE_SPACE_INHERIT_NOWRAP:
					return CSS_WHITE_SPACE_INHERIT_NOWRAP;
	default:			return ws;
	}
}

css_error css__cascade_text_wrap_mode(uint32_t opv, css_style *style,
		css_select_state *state)
{
	bool wrap;

	UNUSED(style);

	if (hasFlagValue(opv)) {
		/* text-wrap-mode is an inherited property, so `inherit` and
		 * `unset` both mean "whatever the parent wraps like" -- which
		 * is what the inherited white-space already says. Leave it
		 * alone; same for `revert`, whose earlier-origin value we
		 * cannot reconstruct from here. Only `initial` states a
		 * value of its own. */
		if (getFlagValue(opv) != FLAG_VALUE_INITIAL)
			return CSS_OK;
		wrap = true;
	} else {
		switch (getValue(opv)) {
		case TEXT_WRAP_MODE_NOWRAP:
			wrap = false;
			break;
		case TEXT_WRAP_MODE_WRAP:
		default:
			wrap = true;
			break;
		}
	}

	/* Ranked as white-space: this sets half of it. */
	if (css__outranks_existing(CSS_PROP_WHITE_SPACE, isImportant(opv),
			state, getFlagValue(opv))) {
		return set_white_space(state->computed,
				css__white_space_set_wrap(
					get_white_space(state->computed),
					wrap));
	}

	return CSS_OK;
}

css_error css__set_text_wrap_mode_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	UNUSED(hint);
	UNUSED(style);

	return CSS_OK;
}

css_error css__initial_text_wrap_mode(css_select_state *state)
{
	/* white-space's own initial value carries this. */
	UNUSED(state);

	return CSS_OK;
}

css_error css__copy_text_wrap_mode(
		const css_computed_style *from,
		css_computed_style *to)
{
	UNUSED(from);
	UNUSED(to);

	return CSS_OK;
}

css_error css__compose_text_wrap_mode(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	/* Composed with white-space, in css__compose_white_space(). */
	UNUSED(parent);
	UNUSED(child);
	UNUSED(result);

	return CSS_OK;
}
