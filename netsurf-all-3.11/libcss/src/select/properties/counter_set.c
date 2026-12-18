/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 */

/**
 * \file
 * counter-set (CSS Lists 3 section 4.3): the same shape as counter-reset,
 * stored in the rare block. The parser is generated from properties.gen.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "select/rare.h"
#include "utils/utils.h"
#include "select/properties/properties.h"
#include "select/properties/helpers.h"
#include "select/properties/misc.h"

/* Takes ownership of \a counters (the names are referenced here, as
 * set_counter_reset() does). */
static css_error set_counter_set(css_computed_style *style, uint8_t type,
		css_computed_counter *counters)
{
	css_computed_rare *r;
	css_computed_counter *c;
	bool set = type == CSS_COUNTER_SET_NAMED && counters != NULL;

	for (c = counters; c != NULL && c->name != NULL; c++)
		c->name = lwc_string_ref(c->name);

	if (style->rare != NULL && style->rare->counter_set != NULL) {
		for (c = style->rare->counter_set; c->name != NULL; c++)
			lwc_string_unref(c->name);
		if (style->rare->counter_set != counters)
			free(style->rare->counter_set);
		style->rare->counter_set = NULL;
	}

	r = css__misc_mark(style, MISC_COUNTER_SET, set,
			type == CSS_COUNTER_SET_INHERIT);
	if (r == NULL) {
		if (counters != NULL) {
			for (c = counters; c->name != NULL; c++)
				lwc_string_unref(c->name);
			free(counters);
		}
		return set ? CSS_NOMEM : CSS_OK;
	}
	if (set) {
		r->counter_set = counters;
	} else if (counters != NULL) {
		for (c = counters; c->name != NULL; c++)
			lwc_string_unref(c->name);
		free(counters);
	}
	return CSS_OK;
}

css_error css__cascade_counter_set(uint32_t opv, css_style *style,
		css_select_state *state)
{
	/* counter-set shares counter-reset's bytecode shape and enum values */
	return css__cascade_counter_increment_reset(opv, style, state,
			set_counter_set);
}

css_error css__set_counter_set_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	UNUSED(hint);
	UNUSED(style);
	return CSS_OK;
}

css_error css__initial_counter_set(css_select_state *state)
{
	return set_counter_set(state->computed, CSS_COUNTER_SET_NONE, NULL);
}

css_error css__copy_counter_set(const css_computed_style *from,
		css_computed_style *to)
{
	const css_computed_counter *counters = NULL;
	css_computed_counter *copy = NULL;
	uint8_t type;
	css_error error;

	if (from == to)
		return CSS_OK;
	type = css_computed_counter_set(from, &counters);
	if (type != CSS_COUNTER_SET_NAMED || counters == NULL)
		return set_counter_set(to, CSS_COUNTER_SET_NONE, NULL);
	error = css__copy_computed_counter_array(false, counters, &copy);
	if (error != CSS_OK)
		return error;
	return set_counter_set(to, CSS_COUNTER_SET_NAMED, copy);
}

css_error css__compose_counter_set(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	return css__copy_counter_set(
			css__misc_is_inherit(child, MISC_COUNTER_SET) ?
				parent : child, result);
}

uint8_t css_computed_counter_set(const css_computed_style *style,
		const css_computed_counter **counters)
{
	*counters = NULL;
	if (css__misc_is_inherit(style, MISC_COUNTER_SET))
		return CSS_COUNTER_SET_INHERIT;
	if (!css__misc_is_set(style, MISC_COUNTER_SET))
		return CSS_COUNTER_SET_NONE;
	*counters = style->rare->counter_set;
	return CSS_COUNTER_SET_NAMED;
}
