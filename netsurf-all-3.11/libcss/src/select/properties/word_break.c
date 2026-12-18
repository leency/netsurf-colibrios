/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* `word-break` -- CSS Text 3, section 5.1. Stored and acted on.
 *
 * Of the six keywords only `break-all` changes anything here: it lets a line
 * break between any two characters of a Latin-script word, which is what a
 * narrow column full of long unbroken tokens needs. The others are honest
 * no-ops rather than pretences:
 *
 *   normal        the default; break at spaces.
 *   keep-all      forbids breaking between CJK characters. This breaker
 *                 never breaks there anyway -- it splits at spaces -- so
 *                 keep-all already describes what happens.
 *   break-word    deprecated, and defined as `word-break: normal` plus
 *                 `overflow-wrap: anywhere`. The overflow-wrap half is a
 *                 separate property that layout already honours, so mapping
 *                 it here would double-apply; stored as itself.
 *   manual,       CSS Text 4 additions concerned with phrase boundaries in
 *   auto-phrase   Japanese. No tables, no answer.
 *
 * Do not "improve" the CJK ones by guessing: a wrong break inside a CJK run
 * is a visible corruption, whereas not breaking is merely a long line.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_word_break(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_WORD_BREAK_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case WORD_BREAK_NORMAL:
			value = CSS_WORD_BREAK_NORMAL;
			break;
		case WORD_BREAK_KEEP_ALL:
			value = CSS_WORD_BREAK_KEEP_ALL;
			break;
		case WORD_BREAK_BREAK_ALL:
			value = CSS_WORD_BREAK_BREAK_ALL;
			break;
		case WORD_BREAK_BREAK_WORD:
			value = CSS_WORD_BREAK_BREAK_WORD;
			break;
		case WORD_BREAK_MANUAL:
			value = CSS_WORD_BREAK_MANUAL;
			break;
		case WORD_BREAK_AUTO_PHRASE:
			value = CSS_WORD_BREAK_AUTO_PHRASE;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_word_break(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_word_break_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_word_break(style, hint->status);
}

css_error css__initial_word_break(css_select_state *state)
{
	return set_word_break(state->computed, CSS_WORD_BREAK_NORMAL);
}

css_error css__copy_word_break(
		const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to) {
		return CSS_OK;
	}

	return set_word_break(to, get_word_break(from));
}

css_error css__compose_word_break(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_word_break(child);

	return css__copy_word_break(
			type == CSS_WORD_BREAK_INHERIT ? parent : child,
			result);
}
