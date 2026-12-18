/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/**
 * Parse the line keywords of text-decoration / text-decoration-line
 *
 * \param c         Parsing context
 * \param vector    Vector of tokens to process
 * \param ctx       Pointer to vector iteration context
 * \param result    Pointer to location to receive resulting style
 * \param shorthand Whether this is the shorthand's line component, in which
 *                  case an ident that is not a line keyword ends the value
 *                  (it belongs to the style or colour component) instead of
 *                  invalidating it
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion,
 *         CSS_INVALID if the input is not valid
 *
 * Post condition: \a *ctx is updated with the next token to process
 *                 If the input is invalid, then \a *ctx remains unchanged.
 */
static css_error parse_text_decoration_line(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, bool shorthand)
{
	int32_t orig_ctx = *ctx;
	css_error error;
	const css_token *token;
	enum flag_value flag_value;
	uint16_t value = 0;
	bool match;

	/* IDENT([ underline || overline || line-through || blink ])
	 * | IDENT (none, inherit, initial, revert, unset) */
	token = parserutils_vector_iterate(vector, ctx);
	if ((token == NULL) || (token->type != CSS_TOKEN_IDENT)) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_TEXT_DECORATION);
		if (error != CSS_OK)
			*ctx = orig_ctx;
		return error;
	}

	if (lwc_string_caseless_isequal(token->idata, c->strings[NONE],
			&match) == lwc_error_ok && match) {
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_TEXT_DECORATION, 0,
				TEXT_DECORATION_NONE);
		if (error != CSS_OK)
			*ctx = orig_ctx;
		return error;
	}

	/* Re-read from the start: the loop below wants every keyword to go
	 * through the same "remember where this token began" path, so that a
	 * foreign ident can be handed back to the shorthand untouched. */
	*ctx = orig_ctx;

	for (;;) {
		int32_t before;
		uint16_t bit;

		consumeWhitespace(vector, ctx);

		before = *ctx;
		token = parserutils_vector_iterate(vector, ctx);
		if ((token == NULL) || (token->type != CSS_TOKEN_IDENT)) {
			*ctx = before;
			break;
		}

		if (lwc_string_caseless_isequal(token->idata,
				c->strings[UNDERLINE],
				&match) == lwc_error_ok && match) {
			bit = TEXT_DECORATION_UNDERLINE;
		} else if (lwc_string_caseless_isequal(token->idata,
				c->strings[OVERLINE],
				&match) == lwc_error_ok && match) {
			bit = TEXT_DECORATION_OVERLINE;
		} else if (lwc_string_caseless_isequal(token->idata,
				c->strings[LINE_THROUGH],
				&match) == lwc_error_ok && match) {
			bit = TEXT_DECORATION_LINE_THROUGH;
		} else if (lwc_string_caseless_isequal(token->idata,
				c->strings[BLINK],
				&match) == lwc_error_ok && match) {
			bit = TEXT_DECORATION_BLINK;
		} else {
			/* Not a line keyword. In the shorthand it is the
			 * style or the colour, so stop here and let them have
			 * it; in the longhand it is simply invalid. */
			*ctx = before;
			if (shorthand && value != 0)
				break;
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		/* Each line may be given only once */
		if ((value & bit) != 0) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		value |= bit;
	}

	if (value == 0) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_TEXT_DECORATION, 0, value);
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/**
 * Parse text-decoration-line
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param result  Pointer to location to receive resulting style
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion,
 *         CSS_INVALID if the input is not valid
 *
 * Post condition: \a *ctx is updated with the next token to process
 *                 If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_text_decoration_line(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_text_decoration_line(c, vector, ctx, result, false);
}

/**
 * Parse text-decoration shorthand
 *
 * text-decoration: <'text-decoration-line'> || <'text-decoration-style'> ||
 *                  <'text-decoration-color'> || <'text-decoration-thickness'>
 *                                            (CSS Text Decoration 4, 2.5)
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param result  Pointer to location to receive resulting style
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion,
 *         CSS_INVALID if the input is not valid
 *
 * Post condition: \a *ctx is updated with the next token to process
 *                 If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_text_decoration(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	int32_t prev_ctx;
	const css_token *token;
	css_error error;
	bool line = true;
	bool style = true;
	bool color = true;
	bool thickness = true;
	css_style *line_style;
	css_style *style_style;
	css_style *color_style;
	css_style *thickness_style;
	enum flag_value flag_value;

	/* Firstly, handle inherit and friends: they apply to all three
	 * longhands. */
	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);

	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_TEXT_DECORATION);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_TEXT_DECORATION_STYLE);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_TEXT_DECORATION_COLOR);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_TEXT_DECORATION_THICKNESS);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);

		return error;
	}

	/* Allocate for styles */
	error = css__stylesheet_style_create(c->sheet, &line_style);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_create(c->sheet, &style_style);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(line_style);
		return error;
	}

	error = css__stylesheet_style_create(c->sheet, &color_style);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(line_style);
		css__stylesheet_style_destroy(style_style);
		return error;
	}

	error = css__stylesheet_style_create(c->sheet, &thickness_style);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(line_style);
		css__stylesheet_style_destroy(style_style);
		css__stylesheet_style_destroy(color_style);
		return error;
	}

	/* Attempt to parse the various longhand properties */
	do {
		prev_ctx = *ctx;
		error = CSS_OK;

		/* Ensure that we're not about to parse another flag value:
		 * `underline inherit` is not a thing. */
		token = parserutils_vector_peek(vector, *ctx);
		if (token != NULL &&
				get_css_flag_value(c, token) !=
					FLAG_VALUE__NONE) {
			error = CSS_INVALID;
			goto css__parse_text_decoration_cleanup;
		}

		if ((line) &&
				(error = parse_text_decoration_line(c, vector,
						ctx, line_style, true)) ==
					CSS_OK) {
			line = false;
		} else if ((style) &&
				(error = css__parse_text_decoration_style(c,
						vector, ctx, style_style)) ==
					CSS_OK) {
			style = false;
		} else if ((color) &&
				(error = css__parse_text_decoration_color(c,
						vector, ctx, color_style)) ==
					CSS_OK) {
			color = false;
		} else if ((thickness) &&
				(error = css__parse_text_decoration_thickness(
						c, vector, ctx,
						thickness_style)) == CSS_OK) {
			thickness = false;
		}

		if (error == CSS_OK) {
			consumeWhitespace(vector, ctx);

			token = parserutils_vector_peek(vector, *ctx);
		} else {
			/* Forcibly cause loop to exit */
			token = NULL;
		}
	} while (*ctx != prev_ctx && token != NULL);

	/* Nothing at all matched -- the declaration is not ours */
	if (line && style && color && thickness) {
		error = CSS_INVALID;
		goto css__parse_text_decoration_cleanup;
	}

	/* Set unset properties to their initial values */
	if (line) {
		error = css__stylesheet_style_appendOPV(line_style,
				CSS_PROP_TEXT_DECORATION, 0,
				TEXT_DECORATION_NONE);
		if (error != CSS_OK)
			goto css__parse_text_decoration_cleanup;
	}

	if (style) {
		error = css__stylesheet_style_appendOPV(style_style,
				CSS_PROP_TEXT_DECORATION_STYLE, 0,
				TEXT_DECORATION_STYLE_SOLID);
		if (error != CSS_OK)
			goto css__parse_text_decoration_cleanup;
	}

	if (color) {
		/* currentColor carries no appended colour word */
		error = css__stylesheet_style_appendOPV(color_style,
				CSS_PROP_TEXT_DECORATION_COLOR, 0,
				TEXT_DECORATION_COLOR_CURRENT_COLOR);
		if (error != CSS_OK)
			goto css__parse_text_decoration_cleanup;
	}

	if (thickness) {
		error = css__stylesheet_style_appendOPV(thickness_style,
				CSS_PROP_TEXT_DECORATION_THICKNESS, 0,
				TEXT_DECORATION_THICKNESS_AUTO);
		if (error != CSS_OK)
			goto css__parse_text_decoration_cleanup;
	}

	/* Merge styles into the result */
	error = css__stylesheet_merge_style(result, line_style);
	if (error != CSS_OK)
		goto css__parse_text_decoration_cleanup;

	error = css__stylesheet_merge_style(result, style_style);
	if (error != CSS_OK)
		goto css__parse_text_decoration_cleanup;

	error = css__stylesheet_merge_style(result, color_style);
	if (error != CSS_OK)
		goto css__parse_text_decoration_cleanup;

	error = css__stylesheet_merge_style(result, thickness_style);


css__parse_text_decoration_cleanup:

	css__stylesheet_style_destroy(thickness_style);
	css__stylesheet_style_destroy(color_style);
	css__stylesheet_style_destroy(style_style);
	css__stylesheet_style_destroy(line_style);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}
