/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 *
 * Hand-written because gen_parser only emits keyword parsers, and
 * background-size also takes one or two lengths/percentages
 * (CSS Backgrounds and Borders Level 3, ss 3.9).
 */

#include <assert.h>
#include <string.h>

#include <libcss/computed.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/**
 * Parse background-size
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
css_error css__parse_background_size(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_error error;
	const css_token *token;
	bool match;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[INHERIT],
			&match) == lwc_error_ok && match)) {
		parserutils_vector_iterate(vector, ctx);
		error = css_stylesheet_style_inherit(result,
				CSS_PROP_BACKGROUND_SIZE);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[INITIAL],
			&match) == lwc_error_ok && match)) {
		parserutils_vector_iterate(vector, ctx);
		error = css_stylesheet_style_initial(result,
				CSS_PROP_BACKGROUND_SIZE);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[REVERT],
			&match) == lwc_error_ok && match)) {
		parserutils_vector_iterate(vector, ctx);
		error = css_stylesheet_style_revert(result,
				CSS_PROP_BACKGROUND_SIZE);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[UNSET],
			&match) == lwc_error_ok && match)) {
		parserutils_vector_iterate(vector, ctx);
		error = css_stylesheet_style_unset(result,
				CSS_PROP_BACKGROUND_SIZE);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[COVER],
			&match) == lwc_error_ok && match)) {
		parserutils_vector_iterate(vector, ctx);
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_BACKGROUND_SIZE,
				0, BACKGROUND_SIZE_COVER);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[CONTAIN],
			&match) == lwc_error_ok && match)) {
		parserutils_vector_iterate(vector, ctx);
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_BACKGROUND_SIZE,
				0, BACKGROUND_SIZE_CONTAIN);

	} else {
		/* [ <length> | <percentage> | auto ]{1,2}
		 * An `auto` component is encoded as a negative length
		 * (see enum op_background_size). */
		css_fixed length[2] = { INTTOFIX(-1), INTTOFIX(-1) };
		uint32_t unit[2] = { UNIT_PX, UNIT_PX };
		bool is_auto[2] = { false, false };
		int i;

		error = CSS_OK;

		for (i = 0; i < 2; i++) {
			token = parserutils_vector_peek(vector, *ctx);
			if (token == NULL)
				break;

			if ((token->type == CSS_TOKEN_IDENT) &&
					(lwc_string_caseless_isequal(
					token->idata, c->strings[AUTO],
					&match) == lwc_error_ok && match)) {
				parserutils_vector_iterate(vector, ctx);
				is_auto[i] = true;
			} else {
				/* Attempt a length; failing on the second
				 * component just ends the list -- trailing
				 * junk is rejected by the core !important
				 * parser. */
				error = css__parse_unit_specifier(c, vector,
						ctx, UNIT_PX,
						&length[i], &unit[i]);
				if (error != CSS_OK) {
					if (i == 0) {
						*ctx = orig_ctx;
						return CSS_INVALID;
					}
					length[i] = INTTOFIX(-1);
					unit[i] = UNIT_PX;
					error = CSS_OK;
					break;
				}

				if (unit[i] & UNIT_ANGLE ||
						unit[i] & UNIT_TIME ||
						unit[i] & UNIT_FREQ ||
						length[i] < 0) {
					*ctx = orig_ctx;
					return CSS_INVALID;
				}
			}

			consumeWhitespace(vector, ctx);
		}

		if (is_auto[0] && (is_auto[1] || length[1] < 0)) {
			/* `auto` / `auto auto`: the initial value */
			error = css__stylesheet_style_appendOPV(result,
					CSS_PROP_BACKGROUND_SIZE,
					0, BACKGROUND_SIZE_AUTO);
		} else {
			if (is_auto[0]) {
				length[0] = INTTOFIX(-1);
				unit[0] = UNIT_PX;
			}
			if (is_auto[1]) {
				length[1] = INTTOFIX(-1);
				unit[1] = UNIT_PX;
			}

			error = css__stylesheet_style_appendOPV(result,
					CSS_PROP_BACKGROUND_SIZE,
					0, BACKGROUND_SIZE_DIMS);
			if (error == CSS_OK) {
				error = css__stylesheet_style_vappend(result,
						4,
						length[0], unit[0],
						length[1], unit[1]);
			}
		}
	}

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/**
 * Parse the background-size property: a comma-separated list, one size per
 * background layer.
 *
 * See css__parse_background_position_prop() for what the tail does and why a
 * short list falls back to layer 0 rather than cycling.
 */
css_error css__parse_background_size_prop(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_error error;

	error = css__parse_background_size(c, vector, ctx, result);
	if (error != CSS_OK)
		return error;

	error = css__parse_background_layer_tail(c, vector, ctx, result,
			CSS_BG_LAYER_SIZE, css__parse_background_size);
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}
