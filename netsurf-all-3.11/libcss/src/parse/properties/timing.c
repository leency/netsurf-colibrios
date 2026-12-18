/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 */

/**
 * \file
 * The timing longhands of CSS Transitions 1 and CSS Animations 1 --
 * transition-property, transition-timing-function, transition-delay,
 * animation-duration, animation-timing-function, animation-delay -- and the
 * `transition` shorthand, which spreads over them.
 *
 * Nothing here runs an animation: this port applies keyframes statically
 * (css__select_apply_animations) and reveals transitioned content after the
 * longest duration. The values are parsed and computed exactly so that
 * feature detection, getComputedStyle() and the cascade see what the sheet
 * said -- a `transition-delay` inside an otherwise valid declaration used to
 * take the whole declaration down with it.
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

static bool is_ident(css_language *c, const css_token *token, int string)
{
	bool match;

	return token != NULL && token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[string], &match) == lwc_error_ok &&
			match;
}

static css_error parse_flag(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op)
{
	const css_token *token = parserutils_vector_peek(vector, *ctx);
	enum flag_value flag_value;

	if (token == NULL)
		return CSS_INVALID;
	flag_value = get_css_flag_value(c, token);
	if (flag_value == FLAG_VALUE__NONE)
		return CSS_INVALID;
	parserutils_vector_iterate(vector, ctx);
	return css_stylesheet_style_flag_value(result, flag_value, op);
}

/* ---- <easing-function> ---------------------------------------------------- */

static bool parse_number(const css_token *token, css_fixed *out)
{
	size_t consumed = 0;

	if (token == NULL || token->type != CSS_TOKEN_NUMBER)
		return false;
	*out = css__number_from_lwc_string(token->idata, false, &consumed);
	return consumed == lwc_string_length(token->idata);
}

/* exported interface documented in parse/properties/properties.h */
css_error css__parse_timing_function(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_timing_function *out)
{
	int32_t orig_ctx = *ctx;
	const css_token *token = parserutils_vector_peek(vector, *ctx);
	bool match = false;

	memset(out, 0, sizeof(*out));
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		static const struct { int str; uint8_t type; } kw[] = {
			{ EASE, CSS_TIMING_EASE },
			{ LINEAR, CSS_TIMING_LINEAR },
			{ EASE_IN, CSS_TIMING_EASE_IN },
			{ EASE_OUT, CSS_TIMING_EASE_OUT },
			{ EASE_IN_OUT, CSS_TIMING_EASE_IN_OUT },
			{ STEP_START, CSS_TIMING_STEP_START },
			{ STEP_END, CSS_TIMING_STEP_END },
		};
		size_t i;

		for (i = 0; i < sizeof(kw) / sizeof(kw[0]); i++) {
			if (is_ident(c, token, kw[i].str)) {
				parserutils_vector_iterate(vector, ctx);
				out->type = kw[i].type;
				return CSS_OK;
			}
		}
		return CSS_INVALID;
	}

	if (token->type != CSS_TOKEN_FUNCTION)
		return CSS_INVALID;

	if (lwc_string_caseless_isequal(token->idata,
			c->strings[CUBIC_BEZIER], &match) == lwc_error_ok &&
			match) {
		int i;

		parserutils_vector_iterate(vector, ctx);
		for (i = 0; i < 4; i++) {
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_iterate(vector, ctx);
			if (!parse_number(token, &out->p[i]))
				goto invalid;
			/* x1 and x2 stay inside [0, 1]; y may overshoot. */
			if ((i == 0 || i == 2) &&
					(out->p[i] < 0 || out->p[i] > F_1))
				goto invalid;
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_iterate(vector, ctx);
			if (token == NULL ||
					!tokenIsChar(token, i == 3 ? ')' : ','))
				goto invalid;
		}
		out->type = CSS_TIMING_CUBIC_BEZIER;
		return CSS_OK;
	}

	if (lwc_string_caseless_isequal(token->idata, c->strings[STEPS],
			&match) == lwc_error_ok && match) {
		css_fixed n = 0;

		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (!parse_number(token, &n) || n < F_1 ||
				(n & 0x3ff) != 0)
			goto invalid;	/* a positive integer */
		out->steps = FIXTOINT(n);
		out->step_position = CSS_STEP_JUMP_END;
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL)
			goto invalid;
		if (tokenIsChar(token, ',')) {
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_iterate(vector, ctx);
			if (is_ident(c, token, START) ||
					is_ident(c, token, JUMP_START))
				out->step_position = CSS_STEP_JUMP_START;
			else if (is_ident(c, token, END) ||
					is_ident(c, token, JUMP_END))
				out->step_position = CSS_STEP_JUMP_END;
			else if (is_ident(c, token, JUMP_NONE))
				out->step_position = CSS_STEP_JUMP_NONE;
			else if (is_ident(c, token, JUMP_BOTH))
				out->step_position = CSS_STEP_JUMP_BOTH;
			else
				goto invalid;
			/* steps(1, jump-none) has no step to take. */
			if (out->step_position == CSS_STEP_JUMP_NONE &&
					out->steps < 2)
				goto invalid;
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_iterate(vector, ctx);
		}
		if (token == NULL || !tokenIsChar(token, ')'))
			goto invalid;
		out->type = CSS_TIMING_STEPS;
		return CSS_OK;
	}

invalid:
	*ctx = orig_ctx;
	return CSS_INVALID;
}

/* exported interface documented in parse/properties/properties.h */
css_error css__emit_timing_function(css_style *result,
		const css_timing_function *f)
{
	css_error error = css__stylesheet_style_append(result, f->type);

	if (error != CSS_OK)
		return error;
	if (f->type == CSS_TIMING_CUBIC_BEZIER)
		error = css__stylesheet_style_vappend(result, 4, f->p[0],
				f->p[1], f->p[2], f->p[3]);
	else if (f->type == CSS_TIMING_STEPS)
		error = css__stylesheet_style_vappend(result, 2,
				(uint32_t) f->steps,
				(uint32_t) f->step_position);
	return error;
}

/* exported interface documented in parse/properties/properties.h */
css_error css__emit_timing_list(css_style *result, enum css_properties_e op,
		const css_timing_function *fns, uint32_t n)
{
	css_error error;
	uint32_t i;

	error = css__stylesheet_style_appendOPV(result, op, 0,
			TIMING_FUNCTION_SET);
	if (error != CSS_OK)
		return error;
	error = css__stylesheet_style_append(result, n);
	for (i = 0; error == CSS_OK && i < n; i++)
		error = css__emit_timing_function(result, &fns[i]);
	return error;
}

/* exported interface documented in parse/properties/properties.h */
css_error css__emit_time_list(css_style *result, enum css_properties_e op,
		const css_fixed *ms, uint32_t n)
{
	css_error error;
	uint32_t i;

	error = css__stylesheet_style_appendOPV(result, op, 0, TIME_LIST_SET);
	if (error != CSS_OK)
		return error;
	error = css__stylesheet_style_append(result, n);
	for (i = 0; error == CSS_OK && i < n; i++)
		error = css__stylesheet_style_append(result, ms[i]);
	return error;
}

/* ---- the comma lists ------------------------------------------------------ */

#define LIST_MAX 32

/* <easing-function># */
static css_error parse_timing_list(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op)
{
	int32_t orig_ctx = *ctx;
	css_timing_function fns[LIST_MAX];
	uint32_t n = 0;
	css_error error;

	if (parse_flag(c, vector, ctx, result, op) == CSS_OK)
		return CSS_OK;

	for (;;) {
		const css_token *token;

		if (n == LIST_MAX) {
			error = CSS_INVALID;
			goto fail;
		}
		consumeWhitespace(vector, ctx);
		error = css__parse_timing_function(c, vector, ctx, &fns[n]);
		if (error != CSS_OK)
			goto fail;
		n++;
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, '!'))
			break;
		if (!tokenIsChar(token, ',')) {
			error = CSS_INVALID;
			goto fail;
		}
		parserutils_vector_iterate(vector, ctx);
	}

	error = css__emit_timing_list(result, op, fns, n);
	if (error == CSS_OK)
		return CSS_OK;
fail:
	*ctx = orig_ctx;
	return error;
}

/* <time>#, negatives allowed when \a allow_negative (a delay may be). */
static css_error parse_time_list(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op, bool allow_negative)
{
	int32_t orig_ctx = *ctx;
	css_fixed ms[LIST_MAX];
	uint32_t n = 0;
	css_error error;

	if (parse_flag(c, vector, ctx, result, op) == CSS_OK)
		return CSS_OK;

	for (;;) {
		const css_token *token;
		bool negative = false;
		css_fixed v;

		if (n == LIST_MAX) {
			error = CSS_INVALID;
			goto fail;
		}
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL) {
			error = CSS_INVALID;
			goto fail;
		}
		v = css__time_ms(token, &negative);
		if (v < 0 || (negative && !allow_negative)) {
			error = CSS_INVALID;
			goto fail;
		}
		ms[n++] = negative ? -v : v;
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, '!'))
			break;
		if (!tokenIsChar(token, ',')) {
			error = CSS_INVALID;
			goto fail;
		}
		parserutils_vector_iterate(vector, ctx);
	}

	error = css__emit_time_list(result, op, ms, n);
	if (error == CSS_OK)
		return CSS_OK;
fail:
	*ctx = orig_ctx;
	return error;
}

css_error css__parse_transition_timing_function(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_timing_list(c, vector, ctx, result,
			CSS_PROP_TRANSITION_TIMING_FUNCTION);
}

css_error css__parse_animation_timing_function(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_timing_list(c, vector, ctx, result,
			CSS_PROP_ANIMATION_TIMING_FUNCTION);
}

css_error css__parse_transition_delay(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_time_list(c, vector, ctx, result,
			CSS_PROP_TRANSITION_DELAY, true);
}

css_error css__parse_animation_delay(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_time_list(c, vector, ctx, result,
			CSS_PROP_ANIMATION_DELAY, true);
}

css_error css__parse_animation_duration(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_time_list(c, vector, ctx, result,
			CSS_PROP_ANIMATION_DURATION, false);
}

/* ---- transition-property -------------------------------------------------- */

/* A <single-transition-property> is a <custom-ident> other than `none`. */
static bool transition_property_ident(css_language *c,
		const css_token *token)
{
	return token != NULL && token->type == CSS_TOKEN_IDENT &&
			!is_ident(c, token, NONE) &&
			get_css_flag_value(c, token) == FLAG_VALUE__NONE;
}

/* exported interface documented in parse/properties/properties.h */
css_error css__emit_transition_property(css_style *result,
		const uint32_t *snumbers, uint32_t n, bool none)
{
	css_error error;
	uint32_t i;

	if (none)
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_TRANSITION_PROPERTY, 0,
				TRANSITION_PROPERTY_NONE);
	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_TRANSITION_PROPERTY, 0,
			TRANSITION_PROPERTY_SET);
	if (error != CSS_OK)
		return error;
	error = css__stylesheet_style_append(result, n);
	for (i = 0; error == CSS_OK && i < n; i++)
		error = css__stylesheet_style_append(result, snumbers[i]);
	return error;
}

css_error css__parse_transition_property(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	uint32_t snumbers[LIST_MAX];
	uint32_t n = 0;
	const css_token *token;
	css_error error;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_TRANSITION_PROPERTY) ==
			CSS_OK)
		return CSS_OK;

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, token, NONE)) {
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token != NULL && !tokenIsChar(token, '!')) {
			*ctx = orig_ctx;
			return CSS_INVALID;	/* `none` stands alone */
		}
		return css__emit_transition_property(result, NULL, 0, true);
	}

	for (;;) {
		if (n == LIST_MAX) {
			error = CSS_INVALID;
			goto fail;
		}
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (!transition_property_ident(c, token)) {
			error = CSS_INVALID;
			goto fail;
		}
		error = css__stylesheet_string_add(c->sheet,
				lwc_string_ref(token->idata), &snumbers[n]);
		if (error != CSS_OK)
			goto fail;
		n++;
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, '!'))
			break;
		if (!tokenIsChar(token, ',')) {
			error = CSS_INVALID;
			goto fail;
		}
		parserutils_vector_iterate(vector, ctx);
	}

	error = css__emit_transition_property(result, snumbers, n, false);
	if (error == CSS_OK)
		return CSS_OK;
fail:
	*ctx = orig_ctx;
	return error;
}

/* ---- the transition shorthand -------------------------------------------- */

/*
 * transition: <single-transition># where a single transition is
 * [ none | <single-transition-property> ] || <time> || <easing-function> ||
 * <time> (CSS Transitions 1 section 2.5): the first time is the duration,
 * the second the delay. `none` may only stand alone in its item and only in
 * a one-item list.
 */
css_error css__parse_transition(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	uint32_t props[LIST_MAX];
	css_fixed durations[LIST_MAX], delays[LIST_MAX];
	css_timing_function timings[LIST_MAX];
	uint32_t n = 0;
	bool none = false;
	/* transition-duration is one scalar in this port -- the longest
	 * duration of the list, exactly as the longhand parser computes it.
	 * The delay is NOT folded in: `transition: opacity 3s linear 1s` has
	 * a duration of 3s, and getComputedStyle must say so. A caller that
	 * wants to know when the transition is over adds the delay itself
	 * (see nsk_transition_check_cb() in the browser's dom_event.c). */
	css_fixed max_ms = 0;
	const css_token *token;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;
	{
		enum flag_value flag_value = get_css_flag_value(c, token);

		if (flag_value != FLAG_VALUE__NONE) {
			static const enum css_properties_e ops[] = {
				CSS_PROP_TRANSITION_PROPERTY,
				CSS_PROP_TRANSITION_DURATION,
				CSS_PROP_TRANSITION_TIMING_FUNCTION,
				CSS_PROP_TRANSITION_DELAY
			};
			size_t i;

			parserutils_vector_iterate(vector, ctx);
			for (i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) {
				error = css_stylesheet_style_flag_value(result,
						flag_value, ops[i]);
				if (error != CSS_OK) {
					*ctx = orig_ctx;
					return error;
				}
			}
			return CSS_OK;
		}
	}

	for (;;) {
		bool saw_prop = false, saw_timing = false;
		int n_times = 0;
		bool progressed;

		if (n == LIST_MAX) {
			error = CSS_INVALID;
			goto fail;
		}
		/* An item starts at every longhand's initial value. */
		props[n] = 0;
		durations[n] = 0;
		delays[n] = 0;
		memset(&timings[n], 0, sizeof(timings[n]));
		timings[n].type = CSS_TIMING_EASE;

		do {
			progressed = false;
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
			if (token == NULL || tokenIsChar(token, ',') ||
					tokenIsChar(token, '!'))
				break;

			if (n_times < 2 && (token->type == CSS_TOKEN_DIMENSION ||
					token->type == CSS_TOKEN_NUMBER)) {
				bool negative = false;
				css_fixed ms = css__time_ms(token, &negative);

				if (ms < 0 || (negative && n_times == 0)) {
					error = CSS_INVALID;
					goto fail;
				}
				parserutils_vector_iterate(vector, ctx);
				if (n_times == 0)
					durations[n] = ms;
				else
					delays[n] = negative ? -ms : ms;
				n_times++;
				progressed = true;
			} else if (!saw_timing &&
					css__parse_timing_function(c, vector,
						ctx, &timings[n]) == CSS_OK) {
				saw_timing = true;
				progressed = true;
			} else if (!saw_prop && is_ident(c, token, NONE)) {
				parserutils_vector_iterate(vector, ctx);
				none = true;
				saw_prop = true;
				progressed = true;
			} else if (!saw_prop &&
					transition_property_ident(c, token)) {
				parserutils_vector_iterate(vector, ctx);
				error = css__stylesheet_string_add(c->sheet,
						lwc_string_ref(token->idata),
						&props[n]);
				if (error != CSS_OK)
					goto fail;
				saw_prop = true;
				progressed = true;
			}
		} while (progressed);

		if (!saw_prop && !saw_timing && n_times == 0) {
			error = CSS_INVALID;
			goto fail;
		}
		if (!saw_prop) {
			/* The property defaults to `all`. */
			error = css__stylesheet_string_add(c->sheet,
					lwc_string_ref(c->strings[ALL]),
					&props[n]);
			if (error != CSS_OK)
				goto fail;
		}
		if (durations[n] > max_ms)
			max_ms = durations[n];
		n++;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, '!'))
			break;
		if (!tokenIsChar(token, ',')) {
			error = CSS_INVALID;
			goto fail;
		}
		parserutils_vector_iterate(vector, ctx);
	}

	/* `none` is a whole-list value, not an item's. */
	if (none && n != 1) {
		error = CSS_INVALID;
		goto fail;
	}

	error = css__emit_transition_property(result, props, none ? 0 : n,
			none);
	if (error == CSS_OK)
		error = css__emit_transition_duration(result, max_ms);
	if (error == CSS_OK)
		error = css__emit_timing_list(result,
				CSS_PROP_TRANSITION_TIMING_FUNCTION, timings, n);
	if (error == CSS_OK)
		error = css__emit_time_list(result, CSS_PROP_TRANSITION_DELAY,
				delays, n);
	if (error == CSS_OK)
		return CSS_OK;
fail:
	*ctx = orig_ctx;
	return error;
}
