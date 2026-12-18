/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/*
 * Cascade, initial, copy and compose for the five animation longhands.
 *
 * They share one allocation on the computed style but cascade separately, so
 * each is a full set of dispatch entries of its own; what they share is the
 * shape of the bytecode (a count then that many items) and so most of the
 * code. See parse/properties/animation.c for what is and is not stored, and
 * select.c's css__select_apply_animations() for the one consumer.
 */

#include <stdlib.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "stylesheet.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

/******************************************************************************
 * animation-name							      *
 ******************************************************************************/

css_error css__cascade_animation_name(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_ANIMATION_NAME_INHERIT;
	lwc_string **names = NULL;
	uint32_t n_names = 0;

	if (hasFlagValue(opv) == false) {
		if (getValue(opv) == ANIMATION_NAME_NONE) {
			value = CSS_ANIMATION_NAME_NONE;
		} else {
			uint32_t i;

			value = CSS_ANIMATION_NAME_SET;

			n_names = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(n_names));

			if (n_names > 0) {
				names = calloc(n_names, sizeof(*names));
				if (names == NULL)
					return CSS_NOMEM;
			}

			for (i = 0; i < n_names; i++) {
				uint32_t tag;
				css_code_t snumber;
				lwc_string *name = NULL;

				tag = *((uint32_t *) style->bytecode);
				advance_bytecode(style, sizeof(tag));

				snumber = *((css_code_t *) style->bytecode);
				advance_bytecode(style, sizeof(snumber));

				if (tag == ANIMATION_NAME_ITEM_IDENT) {
					css__stylesheet_string_get(style->sheet,
							snumber, &name);
					if (name != NULL)
						lwc_string_ref(name);
				}

				names[i] = name;
			}
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_animation_name(state->computed, value, names,
				n_names);
	}

	/* set_animation_name() owns what it is handed; on the losing path the
	 * references have to go back here. */
	if (names != NULL) {
		uint32_t i;

		for (i = 0; i < n_names; i++) {
			if (names[i] != NULL)
				lwc_string_unref(names[i]);
		}
		free(names);
	}

	return CSS_OK;
}

css_error css__set_animation_name_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	/* Nothing hints an animation. */
	return set_animation_name(style, hint->status, NULL, 0);
}

css_error css__initial_animation_name(css_select_state *state)
{
	return set_animation_name(state->computed, CSS_ANIMATION_NAME_NONE,
			NULL, 0);
}

css_error css__copy_animation_name(const css_computed_style *from,
		css_computed_style *to)
{
	const css_computed_animation_list *list = NULL;
	uint32_t n = 0;
	lwc_string **names;
	uint32_t i;

	if (from == to)
		return CSS_OK;

	if (get_animation_name(from, &list, &n) != CSS_ANIMATION_NAME_SET ||
			n == 0) {
		return set_animation_name(to, CSS_ANIMATION_NAME_NONE, NULL, 0);
	}

	names = calloc(n, sizeof(*names));
	if (names == NULL)
		return CSS_NOMEM;

	for (i = 0; i < n; i++) {
		names[i] = list->items[i].name;
		if (names[i] != NULL)
			lwc_string_ref(names[i]);
	}

	return set_animation_name(to, CSS_ANIMATION_NAME_SET, names, n);
}

css_error css__compose_animation_name(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	/* None of these is an inherited property, and none stores an INHERIT
	 * state to compose against: `inherit` is resolved during selection,
	 * before a style is ever composed. So the child's value is the
	 * answer, exactly as for `transform`. */
	UNUSED(parent);

	return css__copy_animation_name(child, result);
}

/******************************************************************************
 * The keyword columns						              *
 ******************************************************************************/

/**
 * Read a one-word-per-item list out of the bytecode.
 *
 * \param values  Updated to a malloc'd array; caller frees.
 */
static css_error animation_read_words(css_style *style, uint8_t **values,
		uint32_t *n_values)
{
	uint32_t n, i;
	uint8_t *v = NULL;

	n = *((uint32_t *) style->bytecode);
	advance_bytecode(style, sizeof(n));

	if (n > 0) {
		v = malloc(n);
		if (v == NULL)
			return CSS_NOMEM;
	}

	for (i = 0; i < n; i++) {
		uint32_t word = *((uint32_t *) style->bytecode);

		advance_bytecode(style, sizeof(word));
		v[i] = (uint8_t) word;
	}

	*values = v;
	*n_values = n;

	return CSS_OK;
}

/** Shared body of the three keyword longhands' cascade. */
static css_error animation_cascade_words(uint32_t opv, css_style *style,
		css_select_state *state, uint16_t inherit_value,
		uint16_t set_value,
		css_error (*set)(css_computed_style *, uint8_t,
				const uint8_t *, uint32_t))
{
	uint16_t value = inherit_value;
	uint8_t *values = NULL;
	uint32_t n_values = 0;
	css_error error;

	if (hasFlagValue(opv) == false) {
		value = set_value;

		error = animation_read_words(style, &values, &n_values);
		if (error != CSS_OK)
			return error;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		error = set(state->computed, (uint8_t) value, values, n_values);
	} else {
		error = CSS_OK;
	}

	free(values);

	return error;
}

/** Shared body of the three keyword longhands' copy. */
static css_error animation_copy_words(const css_computed_style *from,
		css_computed_style *to, uint16_t set_value, size_t offset,
		uint8_t (*get)(const css_computed_style *,
				const css_computed_animation_list **,
				uint32_t *),
		css_error (*set)(css_computed_style *, uint8_t,
				const uint8_t *, uint32_t))
{
	const css_computed_animation_list *list = NULL;
	uint32_t n = 0;
	uint8_t stack[32];
	uint8_t *values = stack;
	css_error error;
	uint32_t i;

	if (from == to)
		return CSS_OK;

	get(from, &list, &n);

	if (n == 0)
		return set(to, (uint8_t) set_value, NULL, 0);

	if (n > sizeof(stack)) {
		values = malloc(n);
		if (values == NULL)
			return CSS_NOMEM;
	}

	for (i = 0; i < n; i++) {
		const uint8_t *row = (const uint8_t *) &list->items[i];

		values[i] = *(row + offset);
	}

	error = set(to, (uint8_t) set_value, values, n);

	if (values != stack)
		free(values);

	return error;
}

css_error css__cascade_animation_direction(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return animation_cascade_words(opv, style, state,
			CSS_ANIMATION_DIRECTION_INHERIT,
			CSS_ANIMATION_DIRECTION_SET, set_animation_direction);
}

css_error css__set_animation_direction_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_animation_direction(style, hint->status, NULL, 0);
}

css_error css__initial_animation_direction(css_select_state *state)
{
	return set_animation_direction(state->computed,
			CSS_ANIMATION_DIRECTION_SET, NULL, 0);
}

css_error css__copy_animation_direction(const css_computed_style *from,
		css_computed_style *to)
{
	return animation_copy_words(from, to, CSS_ANIMATION_DIRECTION_SET,
			offsetof(css_computed_animation, direction),
			get_animation_direction, set_animation_direction);
}

css_error css__compose_animation_direction(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	UNUSED(parent);

	return css__copy_animation_direction(child, result);
}

css_error css__cascade_animation_fill_mode(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return animation_cascade_words(opv, style, state,
			CSS_ANIMATION_FILL_MODE_INHERIT,
			CSS_ANIMATION_FILL_MODE_SET, set_animation_fill_mode);
}

css_error css__set_animation_fill_mode_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_animation_fill_mode(style, hint->status, NULL, 0);
}

css_error css__initial_animation_fill_mode(css_select_state *state)
{
	return set_animation_fill_mode(state->computed,
			CSS_ANIMATION_FILL_MODE_SET, NULL, 0);
}

css_error css__copy_animation_fill_mode(const css_computed_style *from,
		css_computed_style *to)
{
	return animation_copy_words(from, to, CSS_ANIMATION_FILL_MODE_SET,
			offsetof(css_computed_animation, fill_mode),
			get_animation_fill_mode, set_animation_fill_mode);
}

css_error css__compose_animation_fill_mode(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	UNUSED(parent);

	return css__copy_animation_fill_mode(child, result);
}

css_error css__cascade_animation_play_state(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return animation_cascade_words(opv, style, state,
			CSS_ANIMATION_PLAY_STATE_INHERIT,
			CSS_ANIMATION_PLAY_STATE_SET, set_animation_play_state);
}

css_error css__set_animation_play_state_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_animation_play_state(style, hint->status, NULL, 0);
}

css_error css__initial_animation_play_state(css_select_state *state)
{
	return set_animation_play_state(state->computed,
			CSS_ANIMATION_PLAY_STATE_SET, NULL, 0);
}

css_error css__copy_animation_play_state(const css_computed_style *from,
		css_computed_style *to)
{
	return animation_copy_words(from, to, CSS_ANIMATION_PLAY_STATE_SET,
			offsetof(css_computed_animation, play_state),
			get_animation_play_state, set_animation_play_state);
}

css_error css__compose_animation_play_state(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	UNUSED(parent);

	return css__copy_animation_play_state(child, result);
}

/******************************************************************************
 * animation-iteration-count					              *
 ******************************************************************************/

css_error css__cascade_animation_iteration_count(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_ANIMATION_ITERATION_COUNT_INHERIT;
	css_fixed stack[32];
	css_fixed *counts = stack;
	uint32_t n = 0;
	css_error error;

	if (hasFlagValue(opv) == false) {
		uint32_t i;

		value = CSS_ANIMATION_ITERATION_COUNT_SET;

		n = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(n));

		if (n > sizeof(stack) / sizeof(stack[0])) {
			counts = malloc(n * sizeof(*counts));
			if (counts == NULL)
				return CSS_NOMEM;
		}

		for (i = 0; i < n; i++) {
			counts[i] = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(css_fixed));
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		error = set_animation_iteration_count(state->computed,
				(uint8_t) value, counts, n);
	} else {
		error = CSS_OK;
	}

	if (counts != stack)
		free(counts);

	return error;
}

css_error css__set_animation_iteration_count_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_animation_iteration_count(style, hint->status, NULL, 0);
}

css_error css__initial_animation_iteration_count(css_select_state *state)
{
	return set_animation_iteration_count(state->computed,
			CSS_ANIMATION_ITERATION_COUNT_SET, NULL, 0);
}

css_error css__copy_animation_iteration_count(const css_computed_style *from,
		css_computed_style *to)
{
	const css_computed_animation_list *list = NULL;
	css_fixed stack[32];
	css_fixed *counts = stack;
	uint32_t n = 0;
	css_error error;
	uint32_t i;

	if (from == to)
		return CSS_OK;

	get_animation_iteration_count(from, &list, &n);

	if (n == 0) {
		return set_animation_iteration_count(to,
				CSS_ANIMATION_ITERATION_COUNT_SET, NULL, 0);
	}

	if (n > sizeof(stack) / sizeof(stack[0])) {
		counts = malloc(n * sizeof(*counts));
		if (counts == NULL)
			return CSS_NOMEM;
	}

	for (i = 0; i < n; i++)
		counts[i] = list->items[i].iteration_count;

	error = set_animation_iteration_count(to,
			CSS_ANIMATION_ITERATION_COUNT_SET, counts, n);

	if (counts != stack)
		free(counts);

	return error;
}

css_error css__compose_animation_iteration_count(
		const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	UNUSED(parent);

	return css__copy_animation_iteration_count(child, result);
}
