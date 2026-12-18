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
 * Is the next token this keyword? Consumes it if so.
 */
static bool eat_ident(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, int id)
{
	const css_token *token = parserutils_vector_peek(vector, *ctx);
	bool match = false;

	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return false;

	if (lwc_string_caseless_isequal(token->idata, c->strings[id],
			&match) != lwc_error_ok || match == false)
		return false;

	parserutils_vector_iterate(vector, ctx);

	return true;
}

/**
 * Parse scroll-snap-type
 *
 * Grammar (CSS Scroll Snap 1, section 6.1):
 *   none | [ x | y | block | inline | both ] [ mandatory | proximity ]?
 * The strictness defaults to proximity.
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
css_error css__parse_scroll_snap_type(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag_value;
	uint16_t value;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		return css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_SCROLL_SNAP_TYPE);
	}

	if (eat_ident(c, vector, ctx, NONE)) {
		value = SCROLL_SNAP_TYPE_NONE;
	} else if (eat_ident(c, vector, ctx, X_AXIS)) {
		value = SCROLL_SNAP_TYPE_X;
	} else if (eat_ident(c, vector, ctx, Y_AXIS)) {
		value = SCROLL_SNAP_TYPE_Y;
	} else if (eat_ident(c, vector, ctx, BLOCK)) {
		value = SCROLL_SNAP_TYPE_BLOCK;
	} else if (eat_ident(c, vector, ctx, INLINE)) {
		value = SCROLL_SNAP_TYPE_INLINE;
	} else if (eat_ident(c, vector, ctx, BOTH)) {
		value = SCROLL_SNAP_TYPE_BOTH;
	} else {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	if (value != SCROLL_SNAP_TYPE_NONE) {
		int32_t before = *ctx;

		consumeWhitespace(vector, ctx);

		if (eat_ident(c, vector, ctx, MANDATORY)) {
			value |= SCROLL_SNAP_TYPE_MANDATORY;
		} else if (eat_ident(c, vector, ctx, PROXIMITY)) {
			value |= SCROLL_SNAP_TYPE_PROXIMITY;
		} else {
			/* Strictness omitted: proximity, and the whitespace
			 * we ate belongs to whoever comes next. */
			*ctx = before;
			value |= SCROLL_SNAP_TYPE_PROXIMITY;
		}
	}

	return css__stylesheet_style_appendOPV(result,
			CSS_PROP_SCROLL_SNAP_TYPE, 0, value);
}

/**
 * Parse one scroll-snap-align keyword
 */
static bool parse_align_keyword(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint16_t *value)
{
	if (eat_ident(c, vector, ctx, NONE))
		*value = SCROLL_SNAP_ALIGN_NONE;
	else if (eat_ident(c, vector, ctx, START_KW))
		*value = SCROLL_SNAP_ALIGN_START;
	else if (eat_ident(c, vector, ctx, END_KW))
		*value = SCROLL_SNAP_ALIGN_END;
	else if (eat_ident(c, vector, ctx, CENTER))
		*value = SCROLL_SNAP_ALIGN_CENTER;
	else
		return false;

	return true;
}

/**
 * Parse scroll-snap-align
 *
 * Grammar (CSS Scroll Snap 1, section 4.1):
 *   [ none | start | end | center ]{1,2}
 * One value sets both axes; two set block then inline.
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
css_error css__parse_scroll_snap_align(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag_value;
	uint16_t block, inl;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		return css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_SCROLL_SNAP_ALIGN);
	}

	if (parse_align_keyword(c, vector, ctx, &block) == false) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	inl = block;

	{
		int32_t before = *ctx;

		consumeWhitespace(vector, ctx);

		if (parse_align_keyword(c, vector, ctx, &inl) == false) {
			*ctx = before;
			inl = block;
		}
	}

	return css__stylesheet_style_appendOPV(result,
			CSS_PROP_SCROLL_SNAP_ALIGN, 0,
			block | (inl << SCROLL_SNAP_ALIGN_INLINE_SHIFT));
}
