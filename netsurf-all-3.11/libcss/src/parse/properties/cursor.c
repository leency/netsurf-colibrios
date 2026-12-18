/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/* Is this the image-set() function (CSS Images 4 section 4.3)? */
static bool cursor_is_image_set(css_language *c, const css_token *token)
{
	bool match = false;

	return token != NULL && token->type == CSS_TOKEN_FUNCTION &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[IMAGE_SET], &match) == lwc_error_ok &&
			match;
}

/*
 * Read an image-set() the parser has just stepped into, to its closing
 * parenthesis, and resolve its first url() as the image. The resolutions
 * and the type() annotations are stepped over: one platform, one cursor.
 */
static css_error cursor_image_set_uri(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		lwc_string **uri)
{
	const css_token *token;
	int depth = 1;
	css_error error;

	*uri = NULL;
	while (depth > 0) {
		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL)
			return CSS_INVALID;
		if (token->type == CSS_TOKEN_FUNCTION) {
			depth++;
		} else if (tokenIsChar(token, '(')) {
			depth++;
		} else if (tokenIsChar(token, ')')) {
			depth--;
		} else if (*uri == NULL && depth == 1 &&
				(token->type == CSS_TOKEN_URI ||
				 token->type == CSS_TOKEN_STRING)) {
			error = c->sheet->resolve(c->sheet->resolve_pw,
					c->sheet->url, token->idata, uri);
			if (error != CSS_OK)
				return error;
		}
	}
	return (*uri != NULL) ? CSS_OK : CSS_INVALID;
}

/**
 * Parse cursor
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
css_error css__parse_cursor(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_error error = CSS_OK;
	const css_token *token;
	enum flag_value flag_value;
	bool match;

	/* [ (URI ',')* IDENT(auto, crosshair, default, pointer, move, e-resize,
	 *              ne-resize, nw-resize, n-resize, se-resize, sw-resize,
	 *              s-resize, w-resize, text, wait, help, progress) ]
	 * | IDENT(inherit)
	 */
	token = parserutils_vector_iterate(vector, ctx);
	if ((token == NULL) ||
	    (token->type != CSS_TOKEN_IDENT &&
	     token->type != CSS_TOKEN_URI &&
	     !cursor_is_image_set(c, token))) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);

	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_CURSOR);
	} else {
		bool first = true;

/* Macro to output the value marker, awkward because we need to check
 * first to determine how the value is constructed.
 */
#define CSS_APPEND(CSSVAL) css__stylesheet_style_append(result, first?buildOPV(CSS_PROP_CURSOR, 0, CSSVAL):CSSVAL)


		/* [ <url> | image-set() ] [<x> <y>]? ',' ... */
		while (token != NULL && (token->type == CSS_TOKEN_URI ||
				cursor_is_image_set(c, token))) {
			lwc_string *uri;
			uint32_t uri_snumber;

			if (token->type != CSS_TOKEN_URI) {
				/* image-set(<image> <resolution>, ...): the
				 * first url() inside is the cursor. */
				error = cursor_image_set_uri(c, vector, ctx,
						&uri);
				if (error != CSS_OK) {
					*ctx = orig_ctx;
					return error;
				}
			} else {
				error = c->sheet->resolve(c->sheet->resolve_pw,
						c->sheet->url,
						token->idata, &uri);
				if (error != CSS_OK) {
					*ctx = orig_ctx;
					return error;
				}
			}

			error = css__stylesheet_string_add(c->sheet,
							  uri,
							  &uri_snumber);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}

			error = CSS_APPEND(CURSOR_URI);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}

			error = css__stylesheet_style_append(result, uri_snumber);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}

			consumeWhitespace(vector, ctx);

			/* An optional hotspot: two numbers (CSS UI 3
			 * section 7.1.1). It has nowhere to go -- the
			 * platform cursor is not drawn from the image -- so
			 * it is read and dropped. */
			token = parserutils_vector_peek(vector, *ctx);
			if (token != NULL && token->type == CSS_TOKEN_NUMBER) {
				parserutils_vector_iterate(vector, ctx);
				consumeWhitespace(vector, ctx);
				token = parserutils_vector_iterate(vector, ctx);
				if (token == NULL ||
						token->type != CSS_TOKEN_NUMBER) {
					*ctx = orig_ctx;
					return CSS_INVALID;
				}
				consumeWhitespace(vector, ctx);
			}

			/* Expect ',' */
			token = parserutils_vector_iterate(vector, ctx);
			if (token == NULL || tokenIsChar(token, ',') == false) {
				*ctx = orig_ctx;
				return CSS_INVALID;
			}

			consumeWhitespace(vector, ctx);

			/* Expect either URI, image-set() or IDENT */
			token = parserutils_vector_iterate(vector, ctx);
			if (token == NULL || (token->type != CSS_TOKEN_IDENT &&
					token->type != CSS_TOKEN_URI &&
					!cursor_is_image_set(c, token))) {
				*ctx = orig_ctx;
				return CSS_INVALID;
			}

			first = false;
		}

		/* IDENT */
		if (token != NULL && token->type == CSS_TOKEN_IDENT) {
			if ((lwc_string_caseless_isequal(
					token->idata, c->strings[AUTO],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_AUTO);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[CROSSHAIR],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_CROSSHAIR);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[DEFAULT],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_DEFAULT);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[POINTER],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_POINTER);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[MOVE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_MOVE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[E_RESIZE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_E_RESIZE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[NE_RESIZE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_NE_RESIZE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[NW_RESIZE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_NW_RESIZE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[N_RESIZE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_N_RESIZE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[SE_RESIZE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_SE_RESIZE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[SW_RESIZE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_SW_RESIZE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[S_RESIZE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_S_RESIZE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[W_RESIZE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_W_RESIZE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[LIBCSS_TEXT],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_TEXT);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[WAIT],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_WAIT);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[HELP],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_HELP);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[PROGRESS],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_PROGRESS);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[NONE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_NONE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[CONTEXT_MENU],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_CONTEXT_MENU);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[CELL],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_CELL);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[VERTICAL_TEXT],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_VERTICAL_TEXT);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[ALIAS],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_ALIAS);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[COPY],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_COPY);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[NO_DROP],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_NO_DROP);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[NOT_ALLOWED],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_NOT_ALLOWED);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[EW_RESIZE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_EW_RESIZE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[NS_RESIZE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_NS_RESIZE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[NESW_RESIZE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_NESW_RESIZE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[NWSE_RESIZE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_NWSE_RESIZE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[COL_RESIZE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_COL_RESIZE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[ROW_RESIZE],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_ROW_RESIZE);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[ALL_SCROLL],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_ALL_SCROLL);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[GRAB],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_GRAB);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[GRABBING],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_GRABBING);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[ZOOM_IN],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_ZOOM_IN);
			} else if ((lwc_string_caseless_isequal(
					token->idata, c->strings[ZOOM_OUT],
					&match) == lwc_error_ok && match)) {
				error=CSS_APPEND(CURSOR_ZOOM_OUT);
			} else {
				error =  CSS_INVALID;
			}
		}

	}

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

