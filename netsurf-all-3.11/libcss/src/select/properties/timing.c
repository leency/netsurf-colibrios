/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 */

/**
 * \file
 * Select side of the timing longhands. The transition ones live together
 * in the rare block's css_computed_transitions (one allocation, three
 * columns); the animation ones are three more columns of the element's
 * animation list, next to the name they belong to.
 */

#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "select/rare.h"
#include "utils/utils.h"
#include "select/properties/properties.h"
#include "select/properties/helpers.h"
#include "select/properties/misc.h"

/* ---- bytecode readers ---------------------------------------------------- */

static void read_timing_function(css_style *style, css_timing_function *f)
{
	memset(f, 0, sizeof(*f));
	f->type = (uint8_t) *((uint32_t *) style->bytecode);
	advance_bytecode(style, sizeof(uint32_t));
	if (f->type == CSS_TIMING_CUBIC_BEZIER) {
		int i;

		for (i = 0; i < 4; i++) {
			f->p[i] = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(css_fixed));
		}
	} else if (f->type == CSS_TIMING_STEPS) {
		f->steps = (int32_t) *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(uint32_t));
		f->step_position = (uint8_t) *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(uint32_t));
	}
}

/* ---- the transitions block ------------------------------------------------ */

static css_computed_transitions *transitions_alloc(css_computed_style *s)
{
	css_computed_rare *r = css__rare_alloc(s);

	if (r == NULL)
		return NULL;
	if (r->transitions == NULL) {
		r->transitions = calloc(1, sizeof(*r->transitions));
		if (r->transitions != NULL)
			r->transitions->property_type =
					CSS_TRANSITION_PROPERTY_ALL;
	}
	return r->transitions;
}

static void transitions_free_property(css_computed_transitions *t)
{
	uint32_t i;

	if (t->property != NULL) {
		for (i = 0; i < t->n_property; i++)
			lwc_string_unref(t->property[i]);
		free(t->property);
		t->property = NULL;
	}
	t->n_property = 0;
	t->property_type = CSS_TRANSITION_PROPERTY_ALL;
}

/* Drop the block when every column is back at its initial value. */
static void transitions_prune(css_computed_style *s)
{
	css_computed_rare *r = s->rare;
	css_computed_transitions *t;

	if (r == NULL || r->transitions == NULL)
		return;
	t = r->transitions;
	if ((r->misc_set & (MISC_TRANSITION_PROPERTY | MISC_TRANSITION_TIMING |
			MISC_TRANSITION_DELAY)) == 0 &&
			(r->misc_inherit & (MISC_TRANSITION_PROPERTY |
				MISC_TRANSITION_TIMING |
				MISC_TRANSITION_DELAY)) == 0) {
		css__transitions_destroy(t);
		r->transitions = NULL;
	}
}

/* exported interface documented in select/rare.h */
void css__transitions_destroy(css_computed_transitions *t)
{
	if (t == NULL)
		return;
	transitions_free_property(t);
	free(t->timing);
	free(t->delay_ms);
	free(t);
}

/* exported interface documented in select/rare.h */
bool css__transitions_equal(const css_computed_transitions *a,
		const css_computed_transitions *b)
{
	static const css_computed_transitions initial = {
		CSS_TRANSITION_PROPERTY_ALL, 0, 0, 0, NULL, NULL, NULL
	};
	uint32_t i;

	if (a == b)
		return true;
	if (a == NULL) a = &initial;
	if (b == NULL) b = &initial;
	if (a->property_type != b->property_type ||
			a->n_property != b->n_property ||
			a->n_timing != b->n_timing || a->n_delay != b->n_delay)
		return false;
	for (i = 0; i < a->n_property; i++)
		if (a->property[i] != b->property[i])
			return false;
	for (i = 0; i < a->n_timing; i++)
		if (memcmp(&a->timing[i], &b->timing[i],
				sizeof(a->timing[i])) != 0)
			return false;
	for (i = 0; i < a->n_delay; i++)
		if (a->delay_ms[i] != b->delay_ms[i])
			return false;
	return true;
}

/* ---- transition-property ------------------------------------------------- */

/* Takes ownership of \a names (already referenced). */
static css_error set_transition_property(css_computed_style *s,
		uint8_t type, bool inherit, lwc_string **names, uint32_t n)
{
	css_computed_transitions *t;
	bool set = type != CSS_TRANSITION_PROPERTY_ALL;
	uint32_t i;

	if (s->rare != NULL && s->rare->transitions != NULL)
		transitions_free_property(s->rare->transitions);
	if (css__misc_mark(s, MISC_TRANSITION_PROPERTY, set, inherit) == NULL ||
			(!set && !inherit)) {
		for (i = 0; i < n; i++)
			lwc_string_unref(names[i]);
		free(names);
		transitions_prune(s);
		return (set || inherit) ? CSS_NOMEM : CSS_OK;
	}
	t = transitions_alloc(s);
	if (t == NULL) {
		for (i = 0; i < n; i++)
			lwc_string_unref(names[i]);
		free(names);
		return CSS_NOMEM;
	}
	t->property_type = inherit ? CSS_TRANSITION_PROPERTY_ALL : type;
	if (inherit) {
		for (i = 0; i < n; i++)
			lwc_string_unref(names[i]);
		free(names);
	} else {
		t->property = names;
		t->n_property = (uint8_t) n;
	}
	return CSS_OK;
}

css_error css__cascade_transition_property(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint8_t type = CSS_TRANSITION_PROPERTY_ALL;
	lwc_string **names = NULL;
	uint32_t n = 0, i;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case TRANSITION_PROPERTY_NONE:
			type = CSS_TRANSITION_PROPERTY_NONE;
			break;
		case TRANSITION_PROPERTY_SET:
			type = CSS_TRANSITION_PROPERTY_SET;
			n = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(n));
			if (n > 0) {
				names = calloc(n, sizeof(*names));
				if (names == NULL)
					return CSS_NOMEM;
			}
			for (i = 0; i < n; i++) {
				lwc_string *name = NULL;

				css__stylesheet_string_get(style->sheet,
						*((css_code_t *) style->bytecode),
						&name);
				advance_bytecode(style, sizeof(css_code_t));
				names[i] = lwc_string_ref(name);
			}
			/* a list that is just `all` is the initial value */
			if (n == 1 && lwc_string_length(names[0]) == 3 &&
					strncasecmp(lwc_string_data(names[0]),
						"all", 3) == 0) {
				lwc_string_unref(names[0]);
				free(names);
				names = NULL;
				n = 0;
				type = CSS_TRANSITION_PROPERTY_ALL;
			}
			break;
		default:
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_transition_property(state->computed, type,
				getFlagValue(opv) == FLAG_VALUE_INHERIT, names, n);
	}
	for (i = 0; i < n; i++)
		lwc_string_unref(names[i]);
	free(names);
	return CSS_OK;
}

css_error css__set_transition_property_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	UNUSED(hint); UNUSED(style);
	return CSS_OK;
}

css_error css__initial_transition_property(css_select_state *state)
{
	return set_transition_property(state->computed,
			CSS_TRANSITION_PROPERTY_ALL, false, NULL, 0);
}

css_error css__copy_transition_property(const css_computed_style *from,
		css_computed_style *to)
{
	const css_computed_transitions *t;
	lwc_string **names = NULL;
	uint32_t i;

	if (from == to)
		return CSS_OK;
	if (!css__misc_is_set(from, MISC_TRANSITION_PROPERTY))
		return set_transition_property(to, CSS_TRANSITION_PROPERTY_ALL,
				false, NULL, 0);
	t = from->rare->transitions;
	if (t->n_property > 0) {
		names = calloc(t->n_property, sizeof(*names));
		if (names == NULL)
			return CSS_NOMEM;
		for (i = 0; i < t->n_property; i++)
			names[i] = lwc_string_ref(t->property[i]);
	}
	return set_transition_property(to, t->property_type, false, names,
			t->n_property);
}

css_error css__compose_transition_property(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	return css__copy_transition_property(
			css__misc_is_inherit(child, MISC_TRANSITION_PROPERTY) ?
				parent : child, result);
}

/* ---- transition-timing-function ------------------------------------------- */

static bool timing_is_initial(const css_timing_function *fns, uint32_t n)
{
	uint32_t i;

	for (i = 0; i < n; i++)
		if (fns[i].type != CSS_TIMING_EASE)
			return false;
	return true;
}

static css_error set_transition_timing(css_computed_style *s, bool inherit,
		const css_timing_function *fns, uint32_t n)
{
	css_computed_transitions *t;
	bool set = n > 0 && !timing_is_initial(fns, n);

	if (s->rare != NULL && s->rare->transitions != NULL) {
		free(s->rare->transitions->timing);
		s->rare->transitions->timing = NULL;
		s->rare->transitions->n_timing = 0;
	}
	if (css__misc_mark(s, MISC_TRANSITION_TIMING, set, inherit) == NULL ||
			(!set && !inherit)) {
		transitions_prune(s);
		return (set || inherit) ? CSS_NOMEM : CSS_OK;
	}
	if (!set)
		return CSS_OK;
	t = transitions_alloc(s);
	if (t == NULL)
		return CSS_NOMEM;
	t->timing = malloc(n * sizeof(*t->timing));
	if (t->timing == NULL)
		return CSS_NOMEM;
	memcpy(t->timing, fns, n * sizeof(*t->timing));
	t->n_timing = (uint8_t) n;
	return CSS_OK;
}

css_error css__cascade_transition_timing_function(uint32_t opv,
		css_style *style, css_select_state *state)
{
	css_timing_function stack[16];
	css_timing_function *fns = stack;
	uint32_t n = 0, i;
	css_error error = CSS_OK;

	if (hasFlagValue(opv) == false) {
		n = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(n));
		if (n > sizeof(stack) / sizeof(stack[0])) {
			fns = malloc(n * sizeof(*fns));
			if (fns == NULL)
				return CSS_NOMEM;
		}
		for (i = 0; i < n; i++)
			read_timing_function(style, &fns[i]);
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		error = set_transition_timing(state->computed,
				getFlagValue(opv) == FLAG_VALUE_INHERIT, fns, n);
	}
	if (fns != stack)
		free(fns);
	return error;
}

css_error css__set_transition_timing_function_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	UNUSED(hint); UNUSED(style);
	return CSS_OK;
}

css_error css__initial_transition_timing_function(css_select_state *state)
{
	return set_transition_timing(state->computed, false, NULL, 0);
}

css_error css__copy_transition_timing_function(const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to)
		return CSS_OK;
	if (!css__misc_is_set(from, MISC_TRANSITION_TIMING))
		return set_transition_timing(to, false, NULL, 0);
	return set_transition_timing(to, false, from->rare->transitions->timing,
			from->rare->transitions->n_timing);
}

css_error css__compose_transition_timing_function(
		const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	return css__copy_transition_timing_function(
			css__misc_is_inherit(child, MISC_TRANSITION_TIMING) ?
				parent : child, result);
}

/* ---- transition-delay ---------------------------------------------------- */

static css_error set_transition_delay(css_computed_style *s, bool inherit,
		const css_fixed *ms, uint32_t n)
{
	css_computed_transitions *t;
	bool set = false;
	uint32_t i;

	for (i = 0; i < n; i++)
		if (ms[i] != 0)
			set = true;
	if (s->rare != NULL && s->rare->transitions != NULL) {
		free(s->rare->transitions->delay_ms);
		s->rare->transitions->delay_ms = NULL;
		s->rare->transitions->n_delay = 0;
	}
	if (css__misc_mark(s, MISC_TRANSITION_DELAY, set, inherit) == NULL ||
			(!set && !inherit)) {
		transitions_prune(s);
		return (set || inherit) ? CSS_NOMEM : CSS_OK;
	}
	if (!set)
		return CSS_OK;
	t = transitions_alloc(s);
	if (t == NULL)
		return CSS_NOMEM;
	t->delay_ms = malloc(n * sizeof(*t->delay_ms));
	if (t->delay_ms == NULL)
		return CSS_NOMEM;
	memcpy(t->delay_ms, ms, n * sizeof(*t->delay_ms));
	t->n_delay = (uint8_t) n;
	return CSS_OK;
}

/* A time list off the bytecode: n, then n milliseconds. */
static css_error read_time_list(uint32_t opv, css_style *style,
		css_fixed **out, uint32_t *n_out, css_fixed *stack, uint32_t cap)
{
	css_fixed *ms = stack;
	uint32_t n = 0, i;

	if (hasFlagValue(opv) == false) {
		n = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(n));
		if (n > cap) {
			ms = malloc(n * sizeof(*ms));
			if (ms == NULL)
				return CSS_NOMEM;
		}
		for (i = 0; i < n; i++) {
			ms[i] = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(css_fixed));
		}
	}
	*out = ms;
	*n_out = n;
	return CSS_OK;
}

css_error css__cascade_transition_delay(uint32_t opv, css_style *style,
		css_select_state *state)
{
	css_fixed stack[16], *ms;
	uint32_t n;
	css_error error;

	error = read_time_list(opv, style, &ms, &n, stack, 16);
	if (error != CSS_OK)
		return error;
	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		error = set_transition_delay(state->computed,
				getFlagValue(opv) == FLAG_VALUE_INHERIT, ms, n);
	}
	if (ms != stack)
		free(ms);
	return error;
}

css_error css__set_transition_delay_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	UNUSED(hint); UNUSED(style);
	return CSS_OK;
}

css_error css__initial_transition_delay(css_select_state *state)
{
	return set_transition_delay(state->computed, false, NULL, 0);
}

css_error css__copy_transition_delay(const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to)
		return CSS_OK;
	if (!css__misc_is_set(from, MISC_TRANSITION_DELAY))
		return set_transition_delay(to, false, NULL, 0);
	return set_transition_delay(to, false,
			from->rare->transitions->delay_ms,
			from->rare->transitions->n_delay);
}

css_error css__compose_transition_delay(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	return css__copy_transition_delay(
			css__misc_is_inherit(child, MISC_TRANSITION_DELAY) ?
				parent : child, result);
}

const css_computed_transitions *css_computed_transitions_get(
		const css_computed_style *style)
{
	if (style->rare == NULL)
		return NULL;
	return style->rare->transitions;
}

/* ---- the animation columns ------------------------------------------------ */

/* animation-timing-function: a struct column, which css__set_animation_column
 * (a byte or a css_fixed per row) cannot write. */
static css_error set_animation_timing(css_computed_style *style, bool set,
		const css_timing_function *fns, uint32_t n)
{
	css_error error;
	uint32_t i;

	if (!set)
		n = 0;
	if (n > 0) {
		error = css__animation_list_ensure(&style->animation, n);
		if (error != CSS_OK)
			return error;
	}
	if (style->animation == NULL)
		return CSS_OK;
	for (i = 0; i < n; i++)
		style->animation->items[i].timing = fns[i];
	style->animation->n_timing = (uint8_t) n;
	css__animation_list_prune(style);
	return CSS_OK;
}

css_error css__cascade_animation_timing_function(uint32_t opv,
		css_style *style, css_select_state *state)
{
	css_timing_function stack[16];
	css_timing_function *fns = stack;
	uint32_t n = 0, i;
	css_error error = CSS_OK;
	bool set = false;

	if (hasFlagValue(opv) == false) {
		set = true;
		n = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(n));
		if (n > sizeof(stack) / sizeof(stack[0])) {
			fns = malloc(n * sizeof(*fns));
			if (fns == NULL)
				return CSS_NOMEM;
		}
		for (i = 0; i < n; i++)
			read_timing_function(style, &fns[i]);
	}
	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		error = set_animation_timing(state->computed, set, fns, n);
	}
	if (fns != stack)
		free(fns);
	return error;
}

css_error css__set_animation_timing_function_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	UNUSED(hint); UNUSED(style);
	return CSS_OK;
}

css_error css__initial_animation_timing_function(css_select_state *state)
{
	return set_animation_timing(state->computed, false, NULL, 0);
}

css_error css__copy_animation_timing_function(const css_computed_style *from,
		css_computed_style *to)
{
	const css_computed_animation_list *l = from->animation;
	css_timing_function stack[16], *fns = stack;
	uint32_t n, i;
	css_error error;

	if (from == to)
		return CSS_OK;
	n = (l != NULL) ? l->n_timing : 0;
	if (n > 16) {
		fns = malloc(n * sizeof(*fns));
		if (fns == NULL)
			return CSS_NOMEM;
	}
	for (i = 0; i < n; i++)
		fns[i] = l->items[i].timing;
	error = set_animation_timing(to, n > 0, fns, n);
	if (fns != stack)
		free(fns);
	return error;
}

css_error css__compose_animation_timing_function(
		const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	UNUSED(parent);
	/* not inherited; an explicit inherit is what the copy of the child
	 * (which holds nothing then) resolves to as well as it can */
	return css__copy_animation_timing_function(child, result);
}

/* animation-duration / animation-delay: css_fixed columns. */
#define TIME_COLUMN(ident, setter)					\
css_error css__cascade_##ident(uint32_t opv, css_style *style,		\
		css_select_state *state)					\
{									\
	css_fixed stack[16], *ms;					\
	uint32_t n;							\
	css_error error;						\
	uint8_t type = hasFlagValue(opv) ? 0 : 1;			\
									\
	error = read_time_list(opv, style, &ms, &n, stack, 16);		\
	if (error != CSS_OK)						\
		return error;						\
	if (css__outranks_existing(getOpcode(opv), isImportant(opv),	\
			state, getFlagValue(opv))) {			\
		error = setter(state->computed, type, ms, n);		\
	}								\
	if (ms != stack)						\
		free(ms);						\
	return error;							\
}									\
css_error css__set_##ident##_from_hint(const css_hint *hint,		\
		css_computed_style *style)					\
{									\
	UNUSED(hint); UNUSED(style);					\
	return CSS_OK;							\
}									\
css_error css__initial_##ident(css_select_state *state)		\
{									\
	return setter(state->computed, 0, NULL, 0);			\
}									\
css_error css__copy_##ident(const css_computed_style *from,		\
		css_computed_style *to)					\
{									\
	const css_computed_animation_list *l = from->animation;	\
	css_fixed stack[16], *ms = stack;				\
	uint32_t n, i;							\
	css_error error;						\
									\
	if (from == to)							\
		return CSS_OK;						\
	n = (l != NULL) ? COUNT_OF(l) : 0;				\
	if (n > 16) {							\
		ms = malloc(n * sizeof(*ms));				\
		if (ms == NULL)						\
			return CSS_NOMEM;				\
	}								\
	for (i = 0; i < n; i++)						\
		ms[i] = FIELD_OF(l, i);					\
	error = setter(to, n > 0 ? 1 : 0, ms, n);			\
	if (ms != stack)						\
		free(ms);						\
	return error;							\
}									\
css_error css__compose_##ident(const css_computed_style *parent,	\
		const css_computed_style *child,				\
		css_computed_style *result)					\
{									\
	UNUSED(parent);							\
	return css__copy_##ident(child, result);			\
}

#define COUNT_OF(l) ((l)->n_duration)
#define FIELD_OF(l, i) ((l)->items[i].duration_ms)
TIME_COLUMN(animation_duration, set_animation_duration)
#undef COUNT_OF
#undef FIELD_OF

#define COUNT_OF(l) ((l)->n_delay)
#define FIELD_OF(l, i) ((l)->items[i].delay_ms)
TIME_COLUMN(animation_delay, set_animation_delay)
#undef COUNT_OF
#undef FIELD_OF

/* ---- the _at() readers ----------------------------------------------------- */

css_fixed css_computed_animation_duration_at(
		const css_computed_animation_list *list, uint32_t n)
{
	if (list == NULL || list->n_duration == 0)
		return 0;
	return list->items[n % list->n_duration].duration_ms;
}

css_fixed css_computed_animation_delay_at(
		const css_computed_animation_list *list, uint32_t n)
{
	if (list == NULL || list->n_delay == 0)
		return 0;
	return list->items[n % list->n_delay].delay_ms;
}

const css_timing_function *css_computed_animation_timing_at(
		const css_computed_animation_list *list, uint32_t n)
{
	static const css_timing_function ease = { CSS_TIMING_EASE, 0, 0,
			{ 0, 0, 0, 0 } };

	if (list == NULL || list->n_timing == 0)
		return &ease;
	return &list->items[n % list->n_timing].timing;
}
