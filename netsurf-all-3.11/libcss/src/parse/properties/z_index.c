/*
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/**
 * Parse a CSS <integer> out of a token's text, clamped to int32_t.
 *
 * Deliberately not css__number_from_lwc_string(): that yields a css_fixed,
 * which is 22.10, so EVERY integer past 2^21 saturates to the same 2097151.
 * pcworld.com's burger menu stacks `#MenuAside { z-index: 99999999 }` over
 * `.MenuOverlay { z-index: 99999998 }`; both arrived as 2097151, the tie
 * broke on tree order, and the dimming overlay -- which comes later in the
 * DOM -- painted on top of the menu it exists to dim behind.
 *
 * The bytecode slot is one css_code_t, so the value travels as a raw int32
 * from here; css__cascade_z_index() reads it back the same way rather than
 * with FIXTOINT().
 *
 * \param data      Token text
 * \param len       Length of \a data
 * \param consumed  Updated to the number of bytes read
 * \return the integer, clamped to the int32_t range
 */
static int32_t z_index_integer_from_string(const uint8_t *data, size_t len,
		size_t *consumed)
{
	const uint8_t *ptr = data;
	bool negative = false;
	int64_t value = 0;

	*consumed = 0;

	if (data == NULL || len == 0)
		return 0;

	if (ptr[0] == '-' || ptr[0] == '+') {
		negative = (ptr[0] == '-');
		ptr++;
		len--;
	}

	if (len == 0 || ptr[0] < '0' || '9' < ptr[0])
		return 0;

	while (len > 0 && '0' <= ptr[0] && ptr[0] <= '9') {
		/* Stop accumulating once we are past the range we can
		 * return; the digits still have to be consumed, or a
		 * perfectly valid `z-index: 9999999999` reads as trailing
		 * junk and the declaration is dropped. */
		if (value <= (int64_t) 0x7fffffff)
			value = value * 10 + (ptr[0] - '0');
		ptr++;
		len--;
	}

	*consumed = (size_t) (ptr - data);

	if (negative)
		value = -value;

	if (value > (int64_t) 0x7fffffff)
		return (int32_t) 0x7fffffff;
	if (value < -(int64_t) 0x80000000)
		return (int32_t) (-0x7fffffff - 1);

	return (int32_t) value;
}

/**
 * Parse z-index
 *
 * Hand-written rather than generated because of calc(): the generated shape
 * (IDENT | NUMBER) rejects a FUNCTION token outright, so
 * `z-index: calc(var(--z-default) - 2)` -- what tv.apple.com writes for every
 * button's `:before` scrim -- was dropped as invalid and the box kept
 * `z-index: auto`. An `auto` absolutely positioned child paints AFTER its
 * parent's in-flow content instead of behind it, so the scrim
 * (`background: hsla(0,0%,100%,.92)`) covered the label it is meant to sit
 * under: "Accept Free Trial" came out near-white on white.
 *
 * calc() resolves to a plain number here (a length would be invalid for
 * z-index), so css__parse_calc_number() is the whole of it. The result is
 * rounded to the nearest integer, which is what CSS 2.1 s9.9.1 asks for.
 *
 * Both paths append the integer to the bytecode as a raw int32, NOT as a
 * css_fixed -- see z_index_integer_from_string() above.
 *
 * \param c	  Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx	  Pointer to vector iteration context
 * \param result  resulting style
 * \return CSS_OK on success,
 *	   CSS_NOMEM on memory exhaustion,
 *	   CSS_INVALID if the input is not valid
 *
 * Post condition: \a *ctx is updated with the next token to process
 *		   If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_z_index(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_error error;
	const css_token *token;
	css_fixed num = 0;
	bool match;

	/* calc() before the token walk below: it arrives as a FUNCTION token,
	 * which neither the IDENT nor the NUMBER branch accepts. */
	if (css__parse_calc_number(c, vector, ctx, &num) == CSS_OK) {
		int32_t index = FIXTOINT(num + F_0_5);

		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_Z_INDEX, 0, Z_INDEX_SET);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		error = css__stylesheet_style_append(result,
				(css_code_t) index);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
		}

		return error;
	}

	token = parserutils_vector_iterate(vector, ctx);
	if ((token == NULL) || ((token->type != CSS_TOKEN_IDENT) &&
			(token->type != CSS_TOKEN_NUMBER))) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[INHERIT],
			&match) == lwc_error_ok && match)) {
		error = css_stylesheet_style_inherit(result,
				CSS_PROP_Z_INDEX);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[INITIAL],
			&match) == lwc_error_ok && match)) {
		error = css_stylesheet_style_initial(result,
				CSS_PROP_Z_INDEX);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[REVERT],
			&match) == lwc_error_ok && match)) {
		error = css_stylesheet_style_revert(result,
				CSS_PROP_Z_INDEX);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[UNSET],
			&match) == lwc_error_ok && match)) {
		error = css_stylesheet_style_unset(result,
				CSS_PROP_Z_INDEX);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[AUTO],
			&match) == lwc_error_ok && match)) {
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_Z_INDEX,
				0, Z_INDEX_AUTO);

	} else if (token->type == CSS_TOKEN_NUMBER) {
		size_t consumed = 0;
		int32_t index;

		index = z_index_integer_from_string(
				(const uint8_t *) lwc_string_data(token->idata),
				lwc_string_length(token->idata), &consumed);
		/* Invalid if there are trailing characters */
		if (consumed != lwc_string_length(token->idata)) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_Z_INDEX, 0, Z_INDEX_SET);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		error = css__stylesheet_style_append(result,
				(css_code_t) index);
	} else {
		error = CSS_INVALID;
	}

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/**
 * Parse order, with calc().
 *
 * The generated css__parse_order() takes IDENT | NUMBER only. rozetka.com.ua
 * places its listing banners with `order: var(--order)`, where --order is a
 * calc() -- dropped, the banners kept order 0 and jumped to the first row.
 */
css_error css__parse_order_calc(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_error error;
	css_fixed num = 0;

	if (css__parse_calc_number(c, vector, ctx, &num) != CSS_OK)
		return css__parse_order(c, vector, ctx, result);

	/* stored as a css_fixed integer, like the generated parser */
	num = INTTOFIX(FIXTOINT(num + (num < 0 ? -F_0_5 : F_0_5)));

	error = css__stylesheet_style_appendOPV(result, CSS_PROP_ORDER, 0,
			ORDER_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_append(result, num);
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}
