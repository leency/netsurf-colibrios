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

static uint16_t computed_align(uint16_t value)
{
	switch (value & SCROLL_SNAP_ALIGN_MASK) {
	case SCROLL_SNAP_ALIGN_START:
		return CSS_SCROLL_SNAP_ALIGN_START;
	case SCROLL_SNAP_ALIGN_END:
		return CSS_SCROLL_SNAP_ALIGN_END;
	case SCROLL_SNAP_ALIGN_CENTER:
		return CSS_SCROLL_SNAP_ALIGN_CENTER;
	}

	return CSS_SCROLL_SNAP_ALIGN_NONE;
}

/* The block and inline alignments share one declaration, packed a nibble
 * apart in the OPV's value (see op_scroll_snap_align). */
css_error css__cascade_scroll_snap_align(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t block = CSS_SCROLL_SNAP_ALIGN_INHERIT;
	uint16_t inl = CSS_SCROLL_SNAP_ALIGN_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false) {
		uint16_t value = getValue(opv);

		block = computed_align(value);
		inl = computed_align(
				value >> SCROLL_SNAP_ALIGN_INLINE_SHIFT);
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_error error;

		error = set_scroll_snap_align_block(state->computed, block);
		if (error != CSS_OK)
			return error;

		return set_scroll_snap_align_inline(state->computed, inl);
	}

	return CSS_OK;
}

css_error css__set_scroll_snap_align_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error;

	error = set_scroll_snap_align_block(style, hint->status);
	if (error != CSS_OK)
		return error;

	return set_scroll_snap_align_inline(style, hint->status);
}

css_error css__initial_scroll_snap_align(css_select_state *state)
{
	css_error error;

	error = set_scroll_snap_align_block(state->computed,
			CSS_SCROLL_SNAP_ALIGN_NONE);
	if (error != CSS_OK)
		return error;

	return set_scroll_snap_align_inline(state->computed,
			CSS_SCROLL_SNAP_ALIGN_NONE);
}

css_error css__copy_scroll_snap_align(
		const css_computed_style *from,
		css_computed_style *to)
{
	css_error error;

	if (from == to) {
		return CSS_OK;
	}

	error = set_scroll_snap_align_block(to,
			get_scroll_snap_align_block(from));
	if (error != CSS_OK)
		return error;

	return set_scroll_snap_align_inline(to,
			get_scroll_snap_align_inline(from));
}

css_error css__compose_scroll_snap_align(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t block = get_scroll_snap_align_block(child);

	return css__copy_scroll_snap_align(
			block == CSS_SCROLL_SNAP_ALIGN_INHERIT ? parent : child,
			result);
}
