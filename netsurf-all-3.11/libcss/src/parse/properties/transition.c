/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/*
 * `transition` and `transition-duration`, reduced to the one number this
 * engine can use.
 *
 * There is no animator here: a transition is instantaneous, and the only
 * thing the declaration changes is WHEN the deferred `transitionend` event
 * fires. So the duration collapses to one number -- the max over the comma
 * list -- stored in milliseconds as a single css_fixed bytecode word.
 *
 * Only the duration collapses. The delay is its own longhand list
 * (transition-delay, parse/properties/timing.c) and is NOT added in here:
 * `transition: opacity 3s linear 1s` is a 3s duration and a 1s delay, and
 * getComputedStyle() must be able to say both. Whoever needs the moment the
 * transition ends adds them together -- dom_event.c does.
 *
 * A declaration that mentions no time at all is a valid zero
 * (`transition: opacity` computes to 0s), matching the initial value.
 *
 * ---- OFF SWITCH ----------------------------------------------------------
 * Transitions are not wanted on this port, and every `transition:` in a
 * stylesheet (36 of them in bing.com's main sheet alone) otherwise costs a
 * parse, a bytecode word and a cascade entry. With this set, both parsers
 * reject the declaration exactly as an unknown property would, so the
 * computed value stays at its initial 0ms and no transitionend ever comes
 * due. Set to 0 to switch the property back on; nothing else has to change.
 */
#define CSS_TRANSITION_DISABLED 0

/** A <time> token's value in milliseconds, or -1 if not a <time>. */
static css_fixed transition_time_ms(const css_token *token);
static css_error transition_emit(css_style *result, css_fixed ms);

/* The magnitude of a <time> token in milliseconds, or -1 if the token is not
 * one. `-1s` reports 1000 with *negative set: a delay may be negative, a
 * duration may not, and the caller knows which it is reading. */
css_fixed css__time_ms(const css_token *token, bool *negative)
{
	const char *data;
	size_t len, consumed = 0;
	css_fixed num;

	*negative = false;
	if (token == NULL || (token->type != CSS_TOKEN_DIMENSION &&
			token->type != CSS_TOKEN_NUMBER))
		return -1;

	data = lwc_string_data(token->idata);
	len = lwc_string_length(token->idata);
	if (len > 0 && data[0] == '-') {
		*negative = true;
		data++;
		len--;
	} else if (len > 0 && data[0] == '+') {
		data++;
		len--;
	}
	num = css__number_from_string((const uint8_t *) data, len, false,
			&consumed);
	if (consumed == 0)
		return -1;
	if (token->type == CSS_TOKEN_NUMBER) {
		/* Only a literal 0 is acceptable unitless. */
		return (consumed == len && num == 0) ? 0 : -1;
	}
	if (consumed == len - 1 && (data[len - 1] == 's' || data[len - 1] == 'S'))
		return FMUL(num, INTTOFIX(1000));
	if (consumed == len - 2 && (data[len - 2] == 'm' || data[len - 2] == 'M') &&
			(data[len - 1] == 's' || data[len - 1] == 'S'))
		return num;
	return -1;
}

static css_fixed transition_time_ms(const css_token *token)
{
	size_t consumed = 0;
	size_t len;
	const char *data;
	css_fixed num;

	if (token->type != CSS_TOKEN_DIMENSION &&
	    token->type != CSS_TOKEN_NUMBER)
		return -1;

	len = lwc_string_length(token->idata);
	data = lwc_string_data(token->idata);

	num = css__number_from_lwc_string(token->idata, false, &consumed);

	if (token->type == CSS_TOKEN_NUMBER) {
		/* Only a literal 0 is acceptable unitless (and it is what
		 * `transition: opacity 0s` minifies to in the wild). */
		return (consumed == len && num == 0) ? 0 : -1;
	}

	if (consumed == len - 1 &&
	    (data[len - 1] == 's' || data[len - 1] == 'S')) {
		return FMUL(num, INTTOFIX(1000));
	}
	if (consumed == len - 2 &&
	    (data[len - 2] == 'm' || data[len - 2] == 'M') &&
	    (data[len - 1] == 's' || data[len - 1] == 'S')) {
		return num;
	}

	return -1;
}

/* exported interface documented in parse/properties/properties.h */
css_error css__emit_transition_duration(css_style *result, css_fixed ms)
{
	return transition_emit(result, ms);
}

static css_error transition_emit(css_style *result, css_fixed ms)
{
	css_error error;

	if (ms < 0)
		ms = 0;

	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_TRANSITION_DURATION, 0,
			TRANSITION_DURATION_SET);
	if (error != CSS_OK)
		return error;

	return css__stylesheet_style_append(result, ms);
}

/**
 * Parse transition-duration: <time>#
 *
 * \param c	  Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx	  Pointer to vector iteration context
 * \param result  Pointer to location to receive resulting style
 * \return CSS_OK on success,
 *	   CSS_NOMEM on memory exhaustion,
 *	   CSS_INVALID if the input is not valid
 *
 * Post condition: \a *ctx is updated with the next token to process
 *		   If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_transition_duration(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag_value;
	css_fixed max_ms = 0;
	bool want_time = true;
	css_error error;

#if CSS_TRANSITION_DISABLED
	UNUSED(c);
	UNUSED(vector);
	UNUSED(result);
	*ctx = orig_ctx;
	return CSS_INVALID;
#else

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		return css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_TRANSITION_DURATION);
	}

	while ((token = parserutils_vector_peek(vector, *ctx)) != NULL) {
		if (want_time) {
			css_fixed ms = transition_time_ms(token);

			if (ms < 0)
				break;
			if (ms > max_ms)
				max_ms = ms;
			want_time = false;
		} else {
			if (!tokenIsChar(token, ','))
				break;
			want_time = true;
		}
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
	}

	/* Must end on a value, having seen at least one. */
	if (want_time) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	error = transition_emit(result, max_ms);
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
#endif
}

