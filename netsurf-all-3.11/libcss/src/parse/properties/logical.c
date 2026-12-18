/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* CSS Logical Properties and Values Level 1 -- the parse side.
 *
 * A flow-relative property (`margin-inline-start`, `border-block-end-width`,
 * `inline-size`, ...) takes exactly the value its physical counterpart
 * takes; what differs is which physical side it lands on, and that depends
 * on the element's writing-mode and direction, which are not known until
 * the element's style is selected. So each longhand here is parsed by the
 * SAME routine as its physical twin, emitting the same bytecode under its
 * own opcode, and select/properties/logical.c maps the opcode to a physical
 * one when the cascade has run (CSS Logical 1 section 1.1, "logical property
 * groups": the flow-relative and physical declarations cascade together,
 * and the mapping is applied at computed-value time).
 *
 * The shorthands expand at parse time into those longhands, exactly as
 * `margin` expands into `margin-top` and friends:
 *
 *   margin-block, margin-inline, padding-block, padding-inline,
 *   inset-block, inset-inline               1-2 values: start [end]
 *   border-block-width/-style/-color,
 *   border-inline-width/-style/-color       1-2 values: start [end]
 *   border-block-start, border-block-end,
 *   border-inline-start, border-inline-end  <width> || <style> || <color>
 *   border-block, border-inline             the same, on both sides
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/* ---- longhands ---------------------------------------------------------- */

#define LONGHAND(ident, parser, OP)					\
css_error css__parse_##ident(css_language *c,				\
		const parserutils_vector *vector, int32_t *ctx,		\
		css_style *result)						\
{									\
	return parser(c, vector, ctx, result, OP);			\
}

LONGHAND(margin_block_start, css__parse_margin_side, CSS_PROP_MARGIN_BLOCK_START)
LONGHAND(margin_block_end, css__parse_margin_side, CSS_PROP_MARGIN_BLOCK_END)
LONGHAND(margin_inline_start, css__parse_margin_side, CSS_PROP_MARGIN_INLINE_START)
LONGHAND(margin_inline_end, css__parse_margin_side, CSS_PROP_MARGIN_INLINE_END)

LONGHAND(padding_block_start, css__parse_padding_side, CSS_PROP_PADDING_BLOCK_START)
LONGHAND(padding_block_end, css__parse_padding_side, CSS_PROP_PADDING_BLOCK_END)
LONGHAND(padding_inline_start, css__parse_padding_side, CSS_PROP_PADDING_INLINE_START)
LONGHAND(padding_inline_end, css__parse_padding_side, CSS_PROP_PADDING_INLINE_END)

/* Insets share the margin grammar: auto | <length-percentage>, negatives
 * allowed. The bytecode codes agree too (BOTTOM_SET == MARGIN_SET), which
 * the cascade side asserts. */
LONGHAND(inset_block_start, css__parse_margin_side, CSS_PROP_INSET_BLOCK_START)
LONGHAND(inset_block_end, css__parse_margin_side, CSS_PROP_INSET_BLOCK_END)
LONGHAND(inset_inline_start, css__parse_margin_side, CSS_PROP_INSET_INLINE_START)
LONGHAND(inset_inline_end, css__parse_margin_side, CSS_PROP_INSET_INLINE_END)

LONGHAND(block_size, css__parse_size_op, CSS_PROP_BLOCK_SIZE)
LONGHAND(inline_size, css__parse_size_op, CSS_PROP_INLINE_SIZE)
LONGHAND(min_block_size, css__parse_size_op, CSS_PROP_MIN_BLOCK_SIZE)
LONGHAND(min_inline_size, css__parse_size_op, CSS_PROP_MIN_INLINE_SIZE)
LONGHAND(max_block_size, css__parse_size_op, CSS_PROP_MAX_BLOCK_SIZE)
LONGHAND(max_inline_size, css__parse_size_op, CSS_PROP_MAX_INLINE_SIZE)

LONGHAND(border_block_start_width, css__parse_border_side_width, CSS_PROP_BORDER_BLOCK_START_WIDTH)
LONGHAND(border_block_end_width, css__parse_border_side_width, CSS_PROP_BORDER_BLOCK_END_WIDTH)
LONGHAND(border_inline_start_width, css__parse_border_side_width, CSS_PROP_BORDER_INLINE_START_WIDTH)
LONGHAND(border_inline_end_width, css__parse_border_side_width, CSS_PROP_BORDER_INLINE_END_WIDTH)

LONGHAND(border_block_start_style, css__parse_border_side_style, CSS_PROP_BORDER_BLOCK_START_STYLE)
LONGHAND(border_block_end_style, css__parse_border_side_style, CSS_PROP_BORDER_BLOCK_END_STYLE)
LONGHAND(border_inline_start_style, css__parse_border_side_style, CSS_PROP_BORDER_INLINE_START_STYLE)
LONGHAND(border_inline_end_style, css__parse_border_side_style, CSS_PROP_BORDER_INLINE_END_STYLE)

LONGHAND(border_block_start_color, css__parse_border_side_color, CSS_PROP_BORDER_BLOCK_START_COLOR)
LONGHAND(border_block_end_color, css__parse_border_side_color, CSS_PROP_BORDER_BLOCK_END_COLOR)
LONGHAND(border_inline_start_color, css__parse_border_side_color, CSS_PROP_BORDER_INLINE_START_COLOR)
LONGHAND(border_inline_end_color, css__parse_border_side_color, CSS_PROP_BORDER_INLINE_END_COLOR)

LONGHAND(border_start_start_radius, css__parse_border_radius_corner, CSS_PROP_BORDER_START_START_RADIUS)
LONGHAND(border_start_end_radius, css__parse_border_radius_corner, CSS_PROP_BORDER_START_END_RADIUS)
LONGHAND(border_end_start_radius, css__parse_border_radius_corner, CSS_PROP_BORDER_END_START_RADIUS)
LONGHAND(border_end_end_radius, css__parse_border_radius_corner, CSS_PROP_BORDER_END_END_RADIUS)

/* ---- two-value shorthands ------------------------------------------------ */

typedef css_error (*side_parser)(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op);

/**
 * Parse `<value>{1,2}` into a start and an end longhand.
 *
 * One value sets both; two set start then end (CSS Logical 1 section 4.1).
 * Each value is read by the longhand's own parser, so the shorthand accepts
 * precisely what its longhands do and nothing else. A defaulting keyword
 * (inherit, initial, unset, revert) applies to both longhands, as it would
 * to every longhand of any shorthand.
 */
static css_error parse_pair(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, side_parser parse,
		enum css_properties_e op_start, enum css_properties_e op_end)
{
	int32_t orig_ctx = *ctx;
	int32_t after_first;
	const css_token *token;
	enum flag_value flag;
	css_style *start = NULL, *end = NULL;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag = get_css_flag_value(c, token);
	if (flag != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag, op_start);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_flag_value(result, flag, op_end);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);

		return error;
	}

	error = css__stylesheet_style_create(c->sheet, &start);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_create(c->sheet, &end);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(start);
		return error;
	}

	error = parse(c, vector, ctx, start, op_start);
	if (error != CSS_OK)
		goto cleanup;

	after_first = *ctx;
	consumeWhitespace(vector, ctx);

	token = parserutils_vector_peek(vector, *ctx);
	if (token != NULL && tokenIsChar(token, '!') == false) {
		/* A second value is the end side. A defaulting keyword is
		 * not a value here: `margin-block: 1px inherit` is invalid. */
		if (get_css_flag_value(c, token) != FLAG_VALUE__NONE) {
			error = CSS_INVALID;
			goto cleanup;
		}

		error = parse(c, vector, ctx, end, op_end);
		if (error != CSS_OK)
			goto cleanup;
	} else {
		/* One value: read it again for the end side. */
		int32_t resume = after_first;

		*ctx = orig_ctx;
		error = parse(c, vector, ctx, end, op_end);
		if (error != CSS_OK)
			goto cleanup;

		*ctx = resume;
	}

	error = css__stylesheet_merge_style(result, start);
	if (error == CSS_OK)
		error = css__stylesheet_merge_style(result, end);

cleanup:
	css__stylesheet_style_destroy(start);
	css__stylesheet_style_destroy(end);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

#define PAIR(ident, parser, START, END)					\
css_error css__parse_##ident(css_language *c,				\
		const parserutils_vector *vector, int32_t *ctx,		\
		css_style *result)						\
{									\
	return parse_pair(c, vector, ctx, result, parser, START, END);	\
}

PAIR(margin_block, css__parse_margin_side,
		CSS_PROP_MARGIN_BLOCK_START, CSS_PROP_MARGIN_BLOCK_END)
PAIR(margin_inline, css__parse_margin_side,
		CSS_PROP_MARGIN_INLINE_START, CSS_PROP_MARGIN_INLINE_END)
PAIR(padding_block, css__parse_padding_side,
		CSS_PROP_PADDING_BLOCK_START, CSS_PROP_PADDING_BLOCK_END)
PAIR(padding_inline, css__parse_padding_side,
		CSS_PROP_PADDING_INLINE_START, CSS_PROP_PADDING_INLINE_END)
PAIR(inset_block, css__parse_margin_side,
		CSS_PROP_INSET_BLOCK_START, CSS_PROP_INSET_BLOCK_END)
PAIR(inset_inline, css__parse_margin_side,
		CSS_PROP_INSET_INLINE_START, CSS_PROP_INSET_INLINE_END)

PAIR(border_block_width, css__parse_border_side_width,
		CSS_PROP_BORDER_BLOCK_START_WIDTH, CSS_PROP_BORDER_BLOCK_END_WIDTH)
PAIR(border_block_style, css__parse_border_side_style,
		CSS_PROP_BORDER_BLOCK_START_STYLE, CSS_PROP_BORDER_BLOCK_END_STYLE)
PAIR(border_block_color, css__parse_border_side_color,
		CSS_PROP_BORDER_BLOCK_START_COLOR, CSS_PROP_BORDER_BLOCK_END_COLOR)
PAIR(border_inline_width, css__parse_border_side_width,
		CSS_PROP_BORDER_INLINE_START_WIDTH, CSS_PROP_BORDER_INLINE_END_WIDTH)
PAIR(border_inline_style, css__parse_border_side_style,
		CSS_PROP_BORDER_INLINE_START_STYLE, CSS_PROP_BORDER_INLINE_END_STYLE)
PAIR(border_inline_color, css__parse_border_side_color,
		CSS_PROP_BORDER_INLINE_START_COLOR, CSS_PROP_BORDER_INLINE_END_COLOR)

/* ---- border shorthands -------------------------------------------------- */

#define BORDER_SIDE(ident, SIDE)					\
css_error css__parse_border_##ident(css_language *c,			\
		const parserutils_vector *vector, int32_t *ctx,		\
		css_style *result)						\
{									\
	return css__parse_border_side_ops(c, vector, ctx, result,	\
			CSS_PROP_BORDER_##SIDE##_COLOR,			\
			CSS_PROP_BORDER_##SIDE##_STYLE,			\
			CSS_PROP_BORDER_##SIDE##_WIDTH);			\
}

BORDER_SIDE(block_start, BLOCK_START)
BORDER_SIDE(block_end, BLOCK_END)
BORDER_SIDE(inline_start, INLINE_START)
BORDER_SIDE(inline_end, INLINE_END)

/**
 * `border-block` / `border-inline`: one `<width> || <style> || <color>`
 * applied to both sides of the axis (CSS Logical 1 section 4.3). The value
 * is read twice, once per side, from the same starting point; the second
 * pass necessarily ends where the first did.
 */
static css_error parse_border_axis(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result,
		enum css_properties_e sc, enum css_properties_e ss,
		enum css_properties_e sw,
		enum css_properties_e ec, enum css_properties_e es,
		enum css_properties_e ew)
{
	int32_t orig_ctx = *ctx;
	int32_t after;
	css_error error;

	error = css__parse_border_side_ops(c, vector, ctx, result, sc, ss, sw);
	if (error != CSS_OK)
		return error;

	after = *ctx;
	*ctx = orig_ctx;

	error = css__parse_border_side_ops(c, vector, ctx, result, ec, es, ew);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	*ctx = after;

	return CSS_OK;
}

css_error css__parse_border_block(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_border_axis(c, vector, ctx, result,
			CSS_PROP_BORDER_BLOCK_START_COLOR,
			CSS_PROP_BORDER_BLOCK_START_STYLE,
			CSS_PROP_BORDER_BLOCK_START_WIDTH,
			CSS_PROP_BORDER_BLOCK_END_COLOR,
			CSS_PROP_BORDER_BLOCK_END_STYLE,
			CSS_PROP_BORDER_BLOCK_END_WIDTH);
}

css_error css__parse_border_inline(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_border_axis(c, vector, ctx, result,
			CSS_PROP_BORDER_INLINE_START_COLOR,
			CSS_PROP_BORDER_INLINE_START_STYLE,
			CSS_PROP_BORDER_INLINE_START_WIDTH,
			CSS_PROP_BORDER_INLINE_END_COLOR,
			CSS_PROP_BORDER_INLINE_END_STYLE,
			CSS_PROP_BORDER_INLINE_END_WIDTH);
}
