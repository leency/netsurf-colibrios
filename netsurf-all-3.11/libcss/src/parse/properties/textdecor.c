/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

/*
 * CSS Text Decoration 3, the parts that were missing:
 *
 *   text-underline-position: auto | [ from-font | under ] || [ left | right ]
 *   text-emphasis-style:     none | [ [ filled | open ] ||
 *                            [ dot | circle | double-circle | triangle |
 *                              sesame ] ] | <string>
 *   text-emphasis-color:     <color>
 *   text-emphasis-position:  [ over | under ] && [ right | left ]?
 *   text-emphasis:           <'text-emphasis-style'> || <'text-emphasis-color'>
 *
 * (from-font is the Level 4 addition to text-underline-position; it is
 * accepted and computes like auto, there being no underline metric in the
 * font backend to read.)
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

static bool is_ident(css_language *c, const css_token *token, int name)
{
	bool match;

	return token != NULL && token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
			c->strings[name], &match) == lwc_error_ok && match;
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

/* ---- text-underline-position -------------------------------------------- */

css_error css__parse_text_underline_position(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	uint16_t bits = 0;
	int n = 0;

	if (parse_flag(c, vector, ctx, result,
			CSS_PROP_TEXT_UNDERLINE_POSITION) == CSS_OK)
		return CSS_OK;

	token = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, token, AUTO)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_TEXT_UNDERLINE_POSITION, 0,
				TEXT_UNDERLINE_POSITION_AUTO);
	}

	/* [ from-font | under ] || [ left | right ]: one of each group at
	 * most, in either order. */
	for (;;) {
		int32_t before = *ctx;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if ((bits & (TEXT_UNDERLINE_POSITION_UNDER |
				TEXT_UNDERLINE_POSITION_FROM_FONT)) == 0 &&
				is_ident(c, token, UNDER)) {
			bits |= TEXT_UNDERLINE_POSITION_UNDER;
		} else if ((bits & (TEXT_UNDERLINE_POSITION_UNDER |
				TEXT_UNDERLINE_POSITION_FROM_FONT)) == 0 &&
				is_ident(c, token, FROM_FONT)) {
			bits |= TEXT_UNDERLINE_POSITION_FROM_FONT;
		} else if ((bits & (TEXT_UNDERLINE_POSITION_LEFT |
				TEXT_UNDERLINE_POSITION_RIGHT)) == 0 &&
				is_ident(c, token, LEFT)) {
			bits |= TEXT_UNDERLINE_POSITION_LEFT;
		} else if ((bits & (TEXT_UNDERLINE_POSITION_LEFT |
				TEXT_UNDERLINE_POSITION_RIGHT)) == 0 &&
				is_ident(c, token, RIGHT)) {
			bits |= TEXT_UNDERLINE_POSITION_RIGHT;
		} else {
			*ctx = before;
			break;
		}
		parserutils_vector_iterate(vector, ctx);
		n++;
	}

	if (n == 0) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	return css__stylesheet_style_appendOPV(result,
			CSS_PROP_TEXT_UNDERLINE_POSITION, 0, bits);
}

/* ---- text-emphasis-style -------------------------------------------------- */

/*
 * The value proper, shared with the shorthand. Reads nothing and returns
 * CSS_INVALID when the next tokens are not a style value.
 */
static css_error parse_emphasis_style_value(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	uint16_t fill = 0, shape = 0;
	bool have_fill = false, have_shape = false;
	css_error error;

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	if (is_ident(c, token, NONE)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_TEXT_EMPHASIS_STYLE, 0,
				TEXT_EMPHASIS_STYLE_NONE);
	}

	if (token->type == CSS_TOKEN_STRING) {
		uint32_t snumber;

		parserutils_vector_iterate(vector, ctx);
		error = css__stylesheet_string_add(c->sheet,
				lwc_string_ref(token->idata), &snumber);
		if (error == CSS_OK)
			error = css__stylesheet_style_appendOPV(result,
					CSS_PROP_TEXT_EMPHASIS_STYLE, 0,
					TEXT_EMPHASIS_STYLE_STRING);
		if (error == CSS_OK)
			error = css__stylesheet_style_append(result, snumber);
		if (error != CSS_OK)
			*ctx = orig_ctx;
		return error;
	}

	for (;;) {
		int32_t before = *ctx;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (!have_fill && is_ident(c, token, FILLED)) {
			have_fill = true;
			fill = 0;
		} else if (!have_fill && is_ident(c, token, OPEN)) {
			have_fill = true;
			fill = 1;
		} else if (!have_shape && is_ident(c, token, DOT)) {
			have_shape = true;
			shape = 1;
		} else if (!have_shape && is_ident(c, token, CIRCLE)) {
			have_shape = true;
			shape = 2;
		} else if (!have_shape && is_ident(c, token, DOUBLE_CIRCLE)) {
			have_shape = true;
			shape = 3;
		} else if (!have_shape && is_ident(c, token, TRIANGLE)) {
			have_shape = true;
			shape = 4;
		} else if (!have_shape && is_ident(c, token, SESAME)) {
			have_shape = true;
			shape = 5;
		} else {
			*ctx = before;
			break;
		}
		parserutils_vector_iterate(vector, ctx);
	}

	if (!have_fill && !have_shape) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	return css__stylesheet_style_appendOPV(result,
			CSS_PROP_TEXT_EMPHASIS_STYLE, 0,
			TEXT_EMPHASIS_STYLE_KEYWORD |
			(fill << TEXT_EMPHASIS_STYLE_FILL_SHIFT) |
			(shape << TEXT_EMPHASIS_STYLE_SHAPE_SHIFT));
}

css_error css__parse_text_emphasis_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	if (parse_flag(c, vector, ctx, result,
			CSS_PROP_TEXT_EMPHASIS_STYLE) == CSS_OK)
		return CSS_OK;
	return parse_emphasis_style_value(c, vector, ctx, result);
}

/* ---- text-emphasis-color -------------------------------------------------- */

static css_error parse_emphasis_color_value(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	uint16_t value = 0;
	uint32_t colour = 0;
	css_error error;

	error = css__parse_colour_specifier(c, vector, ctx, &value, &colour);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}
	if (value == COLOR_TRANSPARENT) {
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_TEXT_EMPHASIS_COLOR, 0,
				TEXT_EMPHASIS_COLOR_TRANSPARENT);
	} else if (value == COLOR_CURRENT_COLOR) {
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_TEXT_EMPHASIS_COLOR, 0,
				TEXT_EMPHASIS_COLOR_CURRENT_COLOR);
	} else {
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_TEXT_EMPHASIS_COLOR, 0,
				TEXT_EMPHASIS_COLOR_SET);
		if (error == CSS_OK)
			error = css__stylesheet_style_append(result, colour);
	}
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

css_error css__parse_text_emphasis_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	if (parse_flag(c, vector, ctx, result,
			CSS_PROP_TEXT_EMPHASIS_COLOR) == CSS_OK)
		return CSS_OK;
	return parse_emphasis_color_value(c, vector, ctx, result);
}

/* ---- text-emphasis-position ----------------------------------------------- */

css_error css__parse_text_emphasis_position(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	uint16_t bits = 0;
	bool have_v = false, have_h = false;

	if (parse_flag(c, vector, ctx, result,
			CSS_PROP_TEXT_EMPHASIS_POSITION) == CSS_OK)
		return CSS_OK;

	for (;;) {
		int32_t before = *ctx;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (!have_v && is_ident(c, token, OVER)) {
			have_v = true;
		} else if (!have_v && is_ident(c, token, UNDER)) {
			have_v = true;
			bits |= TEXT_EMPHASIS_POSITION_UNDER;
		} else if (!have_h && is_ident(c, token, RIGHT)) {
			have_h = true;
		} else if (!have_h && is_ident(c, token, LEFT)) {
			have_h = true;
			bits |= TEXT_EMPHASIS_POSITION_LEFT;
		} else {
			*ctx = before;
			break;
		}
		parserutils_vector_iterate(vector, ctx);
	}

	/* over / under is required; right / left is optional */
	if (!have_v) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	return css__stylesheet_style_appendOPV(result,
			CSS_PROP_TEXT_EMPHASIS_POSITION, 0, bits);
}

/* ---- text-emphasis shorthand ---------------------------------------------- */

css_error css__parse_text_emphasis(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag_value;
	css_style *style_s = NULL, *color_s = NULL;
	bool have_style = false, have_color = false;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_TEXT_EMPHASIS_STYLE);
		if (error != CSS_OK)
			return error;
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_TEXT_EMPHASIS_COLOR);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);
		return error;
	}

	error = css__stylesheet_style_create(c->sheet, &style_s);
	if (error != CSS_OK)
		return error;
	error = css__stylesheet_style_create(c->sheet, &color_s);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(style_s);
		return error;
	}

	for (;;) {
		int32_t before = *ctx;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, '!')) {
			*ctx = before;
			break;
		}
		if (get_css_flag_value(c, token) != FLAG_VALUE__NONE) {
			error = CSS_INVALID;
			goto cleanup;
		}

		if (!have_style && parse_emphasis_style_value(c, vector, ctx,
				style_s) == CSS_OK) {
			have_style = true;
		} else if (!have_color && parse_emphasis_color_value(c,
				vector, ctx, color_s) == CSS_OK) {
			have_color = true;
		} else {
			*ctx = before;
			break;
		}
	}

	if (!have_style && !have_color) {
		error = CSS_INVALID;
		goto cleanup;
	}

	if (!have_style) {
		error = css__stylesheet_style_appendOPV(style_s,
				CSS_PROP_TEXT_EMPHASIS_STYLE, 0,
				TEXT_EMPHASIS_STYLE_NONE);
		if (error != CSS_OK)
			goto cleanup;
	}
	if (!have_color) {
		error = css__stylesheet_style_appendOPV(color_s,
				CSS_PROP_TEXT_EMPHASIS_COLOR, 0,
				TEXT_EMPHASIS_COLOR_CURRENT_COLOR);
		if (error != CSS_OK)
			goto cleanup;
	}

	error = css__stylesheet_merge_style(result, style_s);
	if (error == CSS_OK)
		error = css__stylesheet_merge_style(result, color_s);

cleanup:
	css__stylesheet_style_destroy(style_s);
	css__stylesheet_style_destroy(color_s);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}
