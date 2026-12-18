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

/**
 * Parse aspect-ratio
 *
 * Grammar (CSS Sizing 4): auto || <ratio>, where <ratio> is
 * <number [0,inf]> [ / <number [0,inf]> ]?.  The combined `auto <ratio>`
 * form only matters for replaced elements with a degenerate intrinsic
 * ratio; when both appear we keep the ratio, which is what every consumer
 * here wants.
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
css_error css__parse_aspect_ratio(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_error error;
	const css_token *token;
	enum flag_value flag_value;
	bool match = false;
	bool saw_auto = false;
	bool saw_ratio = false;
	css_fixed num = 0, den = 0;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		return css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_ASPECT_RATIO);
	}

	/* auto || <number> [ / <number> ]? in either order */
	while ((token = parserutils_vector_peek(vector, *ctx)) != NULL) {
		if (token->type == CSS_TOKEN_IDENT &&
				lwc_string_caseless_isequal(token->idata,
					c->strings[AUTO],
					&match) == lwc_error_ok && match) {
			if (saw_auto) {
				*ctx = orig_ctx;
				return CSS_INVALID;
			}
			saw_auto = true;
			parserutils_vector_iterate(vector, ctx);
		} else if (token->type == CSS_TOKEN_NUMBER &&
				saw_ratio == false) {
			size_t consumed = 0;

			num = css__number_from_lwc_string(token->idata,
					false, &consumed);
			if (consumed != lwc_string_length(token->idata) ||
					num < 0) {
				*ctx = orig_ctx;
				return CSS_INVALID;
			}
			parserutils_vector_iterate(vector, ctx);

			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
			if (token != NULL && tokenIsChar(token, '/')) {
				parserutils_vector_iterate(vector, ctx);
				consumeWhitespace(vector, ctx);

				token = parserutils_vector_peek(vector, *ctx);
				if (token == NULL ||
						token->type != CSS_TOKEN_NUMBER) {
					*ctx = orig_ctx;
					return CSS_INVALID;
				}
				den = css__number_from_lwc_string(token->idata,
						false, &consumed);
				if (consumed != lwc_string_length(
						token->idata) || den < 0) {
					*ctx = orig_ctx;
					return CSS_INVALID;
				}
				parserutils_vector_iterate(vector, ctx);
			} else {
				den = INTTOFIX(1);
			}
			saw_ratio = true;
		} else {
			break;
		}

		consumeWhitespace(vector, ctx);
	}

	if (saw_auto == false && saw_ratio == false) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	/* A degenerate ratio (a zero on either side) behaves as auto. */
	if (saw_ratio && (num <= 0 || den <= 0))
		saw_ratio = false;

	if (saw_ratio == false) {
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_ASPECT_RATIO, 0, ASPECT_RATIO_AUTO);
	}

	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_ASPECT_RATIO, 0, ASPECT_RATIO_SET);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	error = css__stylesheet_style_vappend(result, 2, num, den);
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}
