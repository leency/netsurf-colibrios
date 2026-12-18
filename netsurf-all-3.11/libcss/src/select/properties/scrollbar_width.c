/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* `scrollbar-width` -- computed for real since 2026-08-28.
 *
 * It was parsed-but-dropped for a long time ("a value no layout consults
 * would cost every element on every page for nothing"), but the layout
 * consults it now: a box with `scrollbar-width: none` keeps its scrollbar
 * OBJECT -- element.scrollLeft still has to work, that is how every
 * carousel moves -- and stops painting the bar, reserving space for it, or
 * hit-testing it. microsoft.com's hero carousel is the canonical page: its
 * scroller is `overflow: scroll` with the bar hidden via
 * `::part(layout__base) { scrollbar-width: none }`, and without this a
 * permanent dead bar sat under every slide.
 *
 * Storage is 2 bits in the free middle of bits word 17 (see the triple in
 * select/computed.h), so the memcmp'd `i` block grows by nothing. `thin` is
 * stored and reported truthfully but paints at the normal width -- the
 * ColibriOS scrollbar has one metric.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_scrollbar_width(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_SCROLLBAR_WIDTH_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case SCROLLBAR_WIDTH_AUTO:
			value = CSS_SCROLLBAR_WIDTH_AUTO;
			break;
		case SCROLLBAR_WIDTH_THIN:
			value = CSS_SCROLLBAR_WIDTH_THIN;
			break;
		case SCROLLBAR_WIDTH_NONE:
			value = CSS_SCROLLBAR_WIDTH_NONE;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_scrollbar_width(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_scrollbar_width_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_scrollbar_width(style, hint->status);
}

css_error css__initial_scrollbar_width(css_select_state *state)
{
	return set_scrollbar_width(state->computed, CSS_SCROLLBAR_WIDTH_AUTO);
}

css_error css__copy_scrollbar_width(
		const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to) {
		return CSS_OK;
	}

	return set_scrollbar_width(to, get_scrollbar_width(from));
}

css_error css__compose_scrollbar_width(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_scrollbar_width(child);

	return css__copy_scrollbar_width(
			type == CSS_SCROLLBAR_WIDTH_INHERIT ? parent : child,
			result);
}
