/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

/*
 * flex-basis (CSS Flexbox 1 section 7.2.3):
 *
 *   content | <'width'>
 *
 * where <'width'> is auto | <length-percentage [0,inf]> | min-content |
 * max-content | fit-content | fit-content(<lp>) | stretch (CSS Sizing 3/4).
 * The intrinsic keywords carry the same bytecode shape as width's, so the
 * flex layout can resolve them with the min/max-content machinery it
 * already has for widths.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/**
 * Parse flex-basis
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
css_error css__parse_flex_basis(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_error error;
	bool match;

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	if (token->type == CSS_TOKEN_IDENT) {
		enum flag_value flag = get_css_flag_value(c, token);
		uint16_t value;

		if (flag != FLAG_VALUE__NONE)
			return css_stylesheet_style_flag_value(result, flag,
					CSS_PROP_FLEX_BASIS);

		if (lwc_string_caseless_isequal(token->idata,
				c->strings[AUTO], &match) == lwc_error_ok &&
				match) {
			value = FLEX_BASIS_AUTO;
		} else if (lwc_string_caseless_isequal(token->idata,
				c->strings[CONTENT], &match) == lwc_error_ok &&
				match) {
			value = FLEX_BASIS_CONTENT;
		} else if (lwc_string_caseless_isequal(token->idata,
				c->strings[MIN_CONTENT], &match) ==
				lwc_error_ok && match) {
			value = FLEX_BASIS_MIN_CONTENT;
		} else if (lwc_string_caseless_isequal(token->idata,
				c->strings[MAX_CONTENT], &match) ==
				lwc_error_ok && match) {
			value = FLEX_BASIS_MAX_CONTENT;
		} else if (lwc_string_caseless_isequal(token->idata,
				c->strings[FIT_CONTENT], &match) ==
				lwc_error_ok && match) {
			value = FLEX_BASIS_FIT_CONTENT;
		} else if (css__token_is_stretch(c, token)) {
			value = FLEX_BASIS_STRETCH;
		} else {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_FLEX_BASIS, 0, value);
	}

	if (token->type == CSS_TOKEN_FUNCTION &&
			lwc_string_caseless_isequal(token->idata,
			c->strings[FIT_CONTENT], &match) == lwc_error_ok &&
			match) {
		css_fixed length = 0;
		uint32_t unit = 0;

		consumeWhitespace(vector, ctx);
		error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
				&length, &unit);
		if (error != CSS_OK || (unit & UNIT_MASK_FLEX_BASIS) == 0 ||
				length < 0) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || !tokenIsChar(token, ')')) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_FLEX_BASIS, 0,
				FLEX_BASIS_FIT_CONTENT_LEN);
		if (error == CSS_OK)
			error = css__stylesheet_style_vappend(result, 2,
					length, unit);
		if (error != CSS_OK)
			*ctx = orig_ctx;
		return error;
	}

	/* <length-percentage>, non-negative */
	{
		css_fixed length = 0;
		uint32_t unit = 0;

		*ctx = orig_ctx;
		error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
				&length, &unit);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
		if ((unit & UNIT_MASK_FLEX_BASIS) == 0 || length < 0) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_FLEX_BASIS, 0, FLEX_BASIS_SET);
		if (error == CSS_OK)
			error = css__stylesheet_style_vappend(result, 2,
					length, unit);
		if (error != CSS_OK)
			*ctx = orig_ctx;
		return error;
	}
}
