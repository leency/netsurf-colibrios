/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* The six box size properties -- width, height and their min-/max- forms --
 * and their flow-relative twins (inline-size, block-size, ...).
 *
 * CSS Sizing 3 gives all of them the same value space beyond CSS 2.1's
 * length | percentage | auto (or `none` for the max- pair):
 *
 *     min-content | max-content | fit-content | stretch | fit-content(<lp>)
 *
 * The keyword forms were generated from properties.gen; the functional
 * `fit-content(<length-percentage>)` cannot be expressed there, so the whole
 * family is hand-written and shares one parser. Twelve properties differ only
 * in their opcode and in whether the "nothing" keyword spells `auto` or
 * `none`, and both are read off the opcode here.
 *
 * Bytecode: the keyword codes are the ones the generated parsers emitted, so
 * the cascade side (css__cascade_length_intrinsic) needed only the one new
 * code, WIDTH_FIT_CONTENT_LEN, which carries a length + unit like WIDTH_SET.
 * All six properties number their values identically (asserted in
 * important.c), which is what lets one parser serve them all.
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/**
 * Parse a box size value for the property \a op.
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param result  Pointer to location to receive resulting style
 * \param op      Property opcode to emit
 * \return CSS_OK on success,
 *         CSS_INVALID if the input is not valid
 */
css_error css__parse_size_op(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_error error;
	bool match;
	bool is_max = (op == CSS_PROP_MAX_WIDTH || op == CSS_PROP_MAX_HEIGHT ||
			op == CSS_PROP_MAX_INLINE_SIZE ||
			op == CSS_PROP_MAX_BLOCK_SIZE);
	uint32_t mask;

	/* Percentages resolve against the containing block for all six. */
	mask = UNIT_LENGTH | UNIT_PCT;

	/* The keyword codes are shared: WIDTH_AUTO == MAX_WIDTH_NONE, and so
	 * on down the list. Say so once, here, rather than hoping. */
	assert(WIDTH_AUTO == (enum op_width) HEIGHT_AUTO);
	assert(WIDTH_AUTO == (enum op_width) MIN_WIDTH_AUTO);
	assert(WIDTH_AUTO == (enum op_width) MIN_HEIGHT_AUTO);
	assert(WIDTH_AUTO == (enum op_width) MAX_WIDTH_NONE);
	assert(WIDTH_AUTO == (enum op_width) MAX_HEIGHT_NONE);
	assert(WIDTH_FIT_CONTENT == (enum op_width) MAX_WIDTH_FIT_CONTENT);
	assert(WIDTH_STRETCH == (enum op_width) MIN_HEIGHT_STRETCH);
	assert(WIDTH_SET == (enum op_width) MAX_HEIGHT_SET);
	assert(WIDTH_FIT_CONTENT_LEN == (enum op_width) MAX_HEIGHT_FIT_CONTENT_LEN);

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		enum flag_value flag = get_css_flag_value(c, token);
		uint16_t value;

		if (flag != FLAG_VALUE__NONE)
			return css_stylesheet_style_flag_value(result, flag, op);

		if (lwc_string_caseless_isequal(token->idata,
				c->strings[is_max ? NONE : AUTO],
				&match) == lwc_error_ok && match) {
			value = WIDTH_AUTO;
		} else if (lwc_string_caseless_isequal(token->idata,
				c->strings[FIT_CONTENT],
				&match) == lwc_error_ok && match) {
			value = WIDTH_FIT_CONTENT;
		} else if (lwc_string_caseless_isequal(token->idata,
				c->strings[MIN_CONTENT],
				&match) == lwc_error_ok && match) {
			value = WIDTH_MIN_CONTENT;
		} else if (lwc_string_caseless_isequal(token->idata,
				c->strings[MAX_CONTENT],
				&match) == lwc_error_ok && match) {
			value = WIDTH_MAX_CONTENT;
		} else if (css__token_is_stretch(c, token)) {
			value = WIDTH_STRETCH;
		} else {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		return css__stylesheet_style_appendOPV(result, op, 0, value);
	}

	if (token->type == CSS_TOKEN_FUNCTION &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[FIT_CONTENT],
				&match) == lwc_error_ok && match) {
		/* fit-content(<length-percentage>) -- CSS Sizing 3 section
		 * 4.4: clamp the max-content size to the argument, never
		 * below the min-content size. Any other function --
		 * calc(), clamp(), min(), max() -- is a <length-percentage>
		 * and belongs to the unit parser below. */
		css_fixed length = 0;
		uint32_t unit = 0;

		consumeWhitespace(vector, ctx);

		error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
				&length, &unit);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		if ((unit & mask) == 0 || length < 0) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || tokenIsChar(token, ')') == false) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		error = css__stylesheet_style_appendOPV(result, op, 0,
				WIDTH_FIT_CONTENT_LEN);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		return css__stylesheet_style_vappend(result, 2, length, unit);
	}

	/* A plain <length-percentage>. */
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

		if ((unit & mask) == 0 || length < 0) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		error = css__stylesheet_style_appendOPV(result, op, 0,
				WIDTH_SET);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		return css__stylesheet_style_vappend(result, 2, length, unit);
	}
}

#define SIZE_PARSER(ident, OP)						\
css_error css__parse_##ident(css_language *c,				\
		const parserutils_vector *vector, int32_t *ctx,		\
		css_style *result)						\
{									\
	return css__parse_size_op(c, vector, ctx, result, OP);		\
}

SIZE_PARSER(width, CSS_PROP_WIDTH)
SIZE_PARSER(height, CSS_PROP_HEIGHT)
SIZE_PARSER(min_width, CSS_PROP_MIN_WIDTH)
SIZE_PARSER(min_height, CSS_PROP_MIN_HEIGHT)
SIZE_PARSER(max_width, CSS_PROP_MAX_WIDTH)
SIZE_PARSER(max_height, CSS_PROP_MAX_HEIGHT)
