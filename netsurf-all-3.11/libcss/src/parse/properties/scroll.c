/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* CSS Scroll Snap Module Level 1, sections 5 and 6:
 *
 *   scroll-padding-*   auto | <length-percentage [0,inf]>     initial auto
 *   scroll-margin-*    <length>                              initial 0
 *
 * Physical longhands (-top/-right/-bottom/-left), flow-relative longhands
 * (-block-start and friends, which resolve like every other logical
 * property: select/properties/logical.c), and the shorthands:
 *
 *   scroll-padding, scroll-margin            1-4 values, TRBL order
 *   scroll-padding-block, -inline,
 *   scroll-margin-block, -inline             1-2 values, start [end]
 *
 * Bytecode: SCROLL_MARGIN_SET / SCROLL_PADDING_SET carry a length + unit,
 * SCROLL_PADDING_AUTO nothing (see important.c).
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/**
 * One scroll-margin value: any <length>, negatives allowed.
 */
static css_error parse_scroll_margin_value(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_fixed length = 0;
	uint32_t unit = 0;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		enum flag_value flag = get_css_flag_value(c, token);

		if (flag == FLAG_VALUE__NONE)
			return CSS_INVALID;

		parserutils_vector_iterate(vector, ctx);
		return css_stylesheet_style_flag_value(result, flag, op);
	}

	error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
			&length, &unit);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	if ((unit & UNIT_MASK_SCROLL_MARGIN) == 0) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	error = css__stylesheet_style_appendOPV(result, op, 0,
			SCROLL_MARGIN_SET);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	return css__stylesheet_style_vappend(result, 2, length, unit);
}

/**
 * One scroll-padding value: auto, or a non-negative <length-percentage>.
 */
static css_error parse_scroll_padding_value(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_fixed length = 0;
	uint32_t unit = 0;
	css_error error;
	bool match;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		enum flag_value flag = get_css_flag_value(c, token);

		if (flag != FLAG_VALUE__NONE) {
			parserutils_vector_iterate(vector, ctx);
			return css_stylesheet_style_flag_value(result, flag,
					op);
		}

		if (lwc_string_caseless_isequal(token->idata,
				c->strings[AUTO], &match) == lwc_error_ok &&
				match) {
			parserutils_vector_iterate(vector, ctx);
			return css__stylesheet_style_appendOPV(result, op, 0,
					SCROLL_PADDING_AUTO);
		}

		return CSS_INVALID;
	}

	error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
			&length, &unit);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	if ((unit & UNIT_MASK_SCROLL_PADDING) == 0 || length < 0) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	error = css__stylesheet_style_appendOPV(result, op, 0,
			SCROLL_PADDING_SET);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	return css__stylesheet_style_vappend(result, 2, length, unit);
}

typedef css_error (*value_parser)(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op);

/**
 * Parse `<value>{1,n}` (n = 2 or 4) and distribute over the longhands in
 * `ops`, with the usual box-shorthand expansion: for four sides 1 -> all,
 * 2 -> (top bottom) (right left), 3 -> top (right left) bottom, 4 -> TRBL;
 * for two, 1 -> both, 2 -> start end.
 *
 * Each value is parsed once into its own style and replayed for every
 * longhand that shares it by re-reading the same tokens, which keeps the
 * shorthand's grammar exactly the longhand's.
 */
static css_error parse_box_shorthand(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, value_parser parse,
		const enum css_properties_e *ops, int n_ops)
{
	int32_t orig_ctx = *ctx;
	int32_t start[4], end[4];
	int count = 0, i;
	const css_token *token;
	enum flag_value flag;
	css_style *tmp = NULL;
	css_error error = CSS_OK;
	static const int expand4[4][4] = {
		{ 0, 0, 0, 0 }, { 0, 1, 0, 1 }, { 0, 1, 2, 1 }, { 0, 1, 2, 3 }
	};
	static const int expand2[2][2] = { { 0, 0 }, { 0, 1 } };

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag = get_css_flag_value(c, token);
	if (flag != FLAG_VALUE__NONE) {
		for (i = 0; i < n_ops; i++) {
			error = css_stylesheet_style_flag_value(result, flag,
					ops[i]);
			if (error != CSS_OK)
				return error;
		}
		parserutils_vector_iterate(vector, ctx);
		return CSS_OK;
	}

	error = css__stylesheet_style_create(c->sheet, &tmp);
	if (error != CSS_OK)
		return error;

	/* Find the values: parse each into the scratch style to validate
	 * it and learn where it ends. */
	while (count < n_ops) {
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, '!'))
			break;
		if (get_css_flag_value(c, token) != FLAG_VALUE__NONE) {
			error = CSS_INVALID;
			goto cleanup;
		}

		start[count] = *ctx;
		error = parse(c, vector, ctx, tmp, ops[0]);
		if (error != CSS_OK)
			goto cleanup;
		end[count] = *ctx;
		count++;
	}

	if (count == 0) {
		error = CSS_INVALID;
		goto cleanup;
	}

	/* Emit, in longhand order, re-reading the value each side takes. */
	for (i = 0; i < n_ops; i++) {
		int v = (n_ops == 4) ? expand4[count - 1][i] :
				expand2[count - 1][i];

		*ctx = start[v];
		error = parse(c, vector, ctx, result, ops[i]);
		if (error != CSS_OK)
			goto cleanup;
	}

	*ctx = end[count - 1];

cleanup:
	css__stylesheet_style_destroy(tmp);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/* ---- longhands ---------------------------------------------------------- */

#define LONGHAND(ident, parser, OP)					\
css_error css__parse_##ident(css_language *c,				\
		const parserutils_vector *vector, int32_t *ctx,		\
		css_style *result)						\
{									\
	return parser(c, vector, ctx, result, OP);			\
}

LONGHAND(scroll_margin_top, parse_scroll_margin_value, CSS_PROP_SCROLL_MARGIN_TOP)
LONGHAND(scroll_margin_right, parse_scroll_margin_value, CSS_PROP_SCROLL_MARGIN_RIGHT)
LONGHAND(scroll_margin_bottom, parse_scroll_margin_value, CSS_PROP_SCROLL_MARGIN_BOTTOM)
LONGHAND(scroll_margin_left, parse_scroll_margin_value, CSS_PROP_SCROLL_MARGIN_LEFT)
LONGHAND(scroll_margin_block_start, parse_scroll_margin_value, CSS_PROP_SCROLL_MARGIN_BLOCK_START)
LONGHAND(scroll_margin_block_end, parse_scroll_margin_value, CSS_PROP_SCROLL_MARGIN_BLOCK_END)
LONGHAND(scroll_margin_inline_start, parse_scroll_margin_value, CSS_PROP_SCROLL_MARGIN_INLINE_START)
LONGHAND(scroll_margin_inline_end, parse_scroll_margin_value, CSS_PROP_SCROLL_MARGIN_INLINE_END)

LONGHAND(scroll_padding_top, parse_scroll_padding_value, CSS_PROP_SCROLL_PADDING_TOP)
LONGHAND(scroll_padding_right, parse_scroll_padding_value, CSS_PROP_SCROLL_PADDING_RIGHT)
LONGHAND(scroll_padding_bottom, parse_scroll_padding_value, CSS_PROP_SCROLL_PADDING_BOTTOM)
LONGHAND(scroll_padding_left, parse_scroll_padding_value, CSS_PROP_SCROLL_PADDING_LEFT)
LONGHAND(scroll_padding_block_start, parse_scroll_padding_value, CSS_PROP_SCROLL_PADDING_BLOCK_START)
LONGHAND(scroll_padding_block_end, parse_scroll_padding_value, CSS_PROP_SCROLL_PADDING_BLOCK_END)
LONGHAND(scroll_padding_inline_start, parse_scroll_padding_value, CSS_PROP_SCROLL_PADDING_INLINE_START)
LONGHAND(scroll_padding_inline_end, parse_scroll_padding_value, CSS_PROP_SCROLL_PADDING_INLINE_END)

/* ---- shorthands --------------------------------------------------------- */

#define SHORTHAND(ident, parser, ...)					\
css_error css__parse_##ident(css_language *c,				\
		const parserutils_vector *vector, int32_t *ctx,		\
		css_style *result)						\
{									\
	static const enum css_properties_e ops[] = { __VA_ARGS__ };	\
	return parse_box_shorthand(c, vector, ctx, result, parser,	\
			ops, sizeof(ops) / sizeof(ops[0]));			\
}

SHORTHAND(scroll_margin, parse_scroll_margin_value,
		CSS_PROP_SCROLL_MARGIN_TOP, CSS_PROP_SCROLL_MARGIN_RIGHT,
		CSS_PROP_SCROLL_MARGIN_BOTTOM, CSS_PROP_SCROLL_MARGIN_LEFT)
SHORTHAND(scroll_margin_block, parse_scroll_margin_value,
		CSS_PROP_SCROLL_MARGIN_BLOCK_START,
		CSS_PROP_SCROLL_MARGIN_BLOCK_END)
SHORTHAND(scroll_margin_inline, parse_scroll_margin_value,
		CSS_PROP_SCROLL_MARGIN_INLINE_START,
		CSS_PROP_SCROLL_MARGIN_INLINE_END)
SHORTHAND(scroll_padding, parse_scroll_padding_value,
		CSS_PROP_SCROLL_PADDING_TOP, CSS_PROP_SCROLL_PADDING_RIGHT,
		CSS_PROP_SCROLL_PADDING_BOTTOM, CSS_PROP_SCROLL_PADDING_LEFT)
SHORTHAND(scroll_padding_block, parse_scroll_padding_value,
		CSS_PROP_SCROLL_PADDING_BLOCK_START,
		CSS_PROP_SCROLL_PADDING_BLOCK_END)
SHORTHAND(scroll_padding_inline, parse_scroll_padding_value,
		CSS_PROP_SCROLL_PADDING_INLINE_START,
		CSS_PROP_SCROLL_PADDING_INLINE_END)
