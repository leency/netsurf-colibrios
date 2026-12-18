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
 * Map a text-wrap-mode keyword token onto its bytecode value
 */
static bool text_wrap_mode_keyword(css_language *c, const css_token *token,
		uint16_t *value)
{
	bool match;

	if (lwc_string_caseless_isequal(token->idata,
			c->strings[WRAP_STRING], &match) == lwc_error_ok &&
			match) {
		*value = TEXT_WRAP_MODE_WRAP;
	} else if (lwc_string_caseless_isequal(token->idata,
			c->strings[NOWRAP], &match) == lwc_error_ok && match) {
		*value = TEXT_WRAP_MODE_NOWRAP;
	} else {
		return false;
	}

	return true;
}

/**
 * Map a text-wrap-style keyword token onto its bytecode value
 */
static bool text_wrap_style_keyword(css_language *c, const css_token *token,
		uint16_t *value)
{
	bool match;

	if (lwc_string_caseless_isequal(token->idata,
			c->strings[AUTO], &match) == lwc_error_ok && match) {
		*value = TEXT_WRAP_STYLE_AUTO;
	} else if (lwc_string_caseless_isequal(token->idata,
			c->strings[BALANCE], &match) == lwc_error_ok && match) {
		*value = TEXT_WRAP_STYLE_BALANCE;
	} else if (lwc_string_caseless_isequal(token->idata,
			c->strings[STABLE], &match) == lwc_error_ok && match) {
		*value = TEXT_WRAP_STYLE_STABLE;
	} else if (lwc_string_caseless_isequal(token->idata,
			c->strings[PRETTY], &match) == lwc_error_ok && match) {
		*value = TEXT_WRAP_STYLE_PRETTY;
	} else {
		return false;
	}

	return true;
}

/**
 * Parse the text-wrap shorthand
 *
 * text-wrap: <text-wrap-mode> || <text-wrap-style>
 *
 * Tailwind's `text-wrap` / `text-nowrap` / `text-balance` / `text-pretty`
 * utilities all emit this shorthand, never the longhands, so parsing only
 * text-wrap-mode/-style left the declaration on the floor. chatgpt.com is
 * where that showed: its sidebar scrollport is `whitespace-nowrap` and the
 * login blurb inside it is `text-wrap`, which is the only thing that lets
 * that one paragraph wrap. Unparsed, the sentence ran off the sidebar.
 *
 * Post condition: \a *ctx is updated with the next token to process
 *		   If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_text_wrap(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_error error1 = CSS_OK, error2 = CSS_OK;
	const css_token *token;
	enum flag_value flag_value;
	uint16_t mode = TEXT_WRAP_MODE_WRAP;
	uint16_t style = TEXT_WRAP_STYLE_AUTO;
	bool have_mode = false, have_style = false;

	token = parserutils_vector_iterate(vector, ctx);
	if ((token == NULL) || (token->type != CSS_TOKEN_IDENT)) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);

	if (flag_value != FLAG_VALUE__NONE) {
		error1 = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_TEXT_WRAP_MODE);
		error2 = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_TEXT_WRAP_STYLE);

		if (error2 != CSS_OK)
			error1 = error2;
		if (error1 != CSS_OK)
			*ctx = orig_ctx;

		return error1;
	}

	/* Up to one keyword of each kind, in either order. */
	while (token != NULL && token->type == CSS_TOKEN_IDENT) {
		if (have_mode == false &&
				text_wrap_mode_keyword(c, token, &mode)) {
			have_mode = true;
		} else if (have_style == false &&
				text_wrap_style_keyword(c, token, &style)) {
			have_style = true;
		} else {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if ((token != NULL) && (token->type == CSS_TOKEN_IDENT))
			parserutils_vector_iterate(vector, ctx);
		else
			break;
	}

	if (have_mode == false && have_style == false) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	/* An omitted component is set to its initial value, as for any
	 * shorthand. */
	error1 = css__stylesheet_style_appendOPV(result,
			CSS_PROP_TEXT_WRAP_MODE, 0, mode);
	error2 = css__stylesheet_style_appendOPV(result,
			CSS_PROP_TEXT_WRAP_STYLE, 0, style);

	if (error2 != CSS_OK)
		error1 = error2;

	if (error1 != CSS_OK)
		*ctx = orig_ctx;

	return error1;
}
