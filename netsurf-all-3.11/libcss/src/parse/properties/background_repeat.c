/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

/*
 * background-repeat (CSS Backgrounds 3 section 3.4), also the item parser of
 * mask-repeat (CSS Masking 1 section 7.4.3):
 *
 *   <repeat-style> = repeat-x | repeat-y | [ repeat | space | round | no-repeat ]{1,2}
 *
 * The two-value form names the horizontal then the vertical axis; one value
 * sets both. A pair that has a one-keyword spelling is emitted as that
 * keyword (`repeat no-repeat` is `repeat-x`), so every reader that only knows
 * the four old codes keeps working, and the AXES encoding (bytecode/opcodes.h)
 * is reserved for the pairs involving space or round.
 */

#include <libcss/computed.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

static bool repeat_axis_keyword(css_language *c, const css_token *token,
		uint8_t *axis)
{
	bool match;

	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return false;
	if (lwc_string_caseless_isequal(token->idata, c->strings[REPEAT],
			&match) == lwc_error_ok && match) {
		*axis = BG_REPEAT_AXIS_REPEAT;
	} else if (lwc_string_caseless_isequal(token->idata,
			c->strings[NO_REPEAT], &match) == lwc_error_ok && match) {
		*axis = BG_REPEAT_AXIS_NO_REPEAT;
	} else if (lwc_string_caseless_isequal(token->idata,
			c->strings[SPACE], &match) == lwc_error_ok && match) {
		*axis = BG_REPEAT_AXIS_SPACE;
	} else if (lwc_string_caseless_isequal(token->idata,
			c->strings[ROUND], &match) == lwc_error_ok && match) {
		*axis = BG_REPEAT_AXIS_ROUND;
	} else {
		return false;
	}
	return true;
}

/**
 * The bytecode value for a horizontal / vertical axis pair.
 */
uint16_t css__background_repeat_value(uint8_t x, uint8_t y)
{
	if (x == BG_REPEAT_AXIS_REPEAT && y == BG_REPEAT_AXIS_REPEAT)
		return BACKGROUND_REPEAT_REPEAT;
	if (x == BG_REPEAT_AXIS_NO_REPEAT && y == BG_REPEAT_AXIS_NO_REPEAT)
		return BACKGROUND_REPEAT_NO_REPEAT;
	if (x == BG_REPEAT_AXIS_REPEAT && y == BG_REPEAT_AXIS_NO_REPEAT)
		return BACKGROUND_REPEAT_REPEAT_X;
	if (x == BG_REPEAT_AXIS_NO_REPEAT && y == BG_REPEAT_AXIS_REPEAT)
		return BACKGROUND_REPEAT_REPEAT_Y;
	return BACKGROUND_REPEAT_AXES | (x << 2) | y;
}

/**
 * Parse background-repeat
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
css_error css__parse_background_repeat(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag_value;
	uint8_t x, y;
	bool match;

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || token->type != CSS_TOKEN_IDENT) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE)
		return css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_BACKGROUND_REPEAT);

	if (lwc_string_caseless_isequal(token->idata, c->strings[REPEAT_X],
			&match) == lwc_error_ok && match) {
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_BACKGROUND_REPEAT, 0,
				BACKGROUND_REPEAT_REPEAT_X);
	}
	if (lwc_string_caseless_isequal(token->idata, c->strings[REPEAT_Y],
			&match) == lwc_error_ok && match) {
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_BACKGROUND_REPEAT, 0,
				BACKGROUND_REPEAT_REPEAT_Y);
	}

	if (!repeat_axis_keyword(c, token, &x)) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}
	y = x;

	/* An optional second keyword for the vertical axis. Only a plain
	 * axis keyword is read; anything else belongs to the caller (the
	 * background shorthand's next component, a comma in a list). */
	{
		int32_t after = *ctx;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (repeat_axis_keyword(c, token, &y))
			parserutils_vector_iterate(vector, ctx);
		else
			*ctx = after;
	}

	return css__stylesheet_style_appendOPV(result,
			CSS_PROP_BACKGROUND_REPEAT, 0,
			css__background_repeat_value(x, y));
}

/**
 * Parse the background-repeat property: a comma-separated list, one
 * <repeat-style> per background layer.
 *
 * See css__parse_background_position_prop() for what the tail does and why a
 * short list falls back to layer 0 rather than cycling.
 */
css_error css__parse_background_repeat_prop(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_error error;

	error = css__parse_background_repeat(c, vector, ctx, result);
	if (error != CSS_OK)
		return error;

	error = css__parse_background_layer_tail(c, vector, ctx, result,
			CSS_BG_LAYER_REPEAT, css__parse_background_repeat);
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}
