/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 */

/**
 * \file
 * CSS Transforms 2: the individual transform properties translate, scale
 * and rotate, and perspective / perspective-origin.
 *
 * The three individual properties cascade on their own and compose in the
 * order translate, rotate, scale, transform (section 6); the composition is
 * done once per element after the cascade (css__select_compose_transform in
 * select/properties/individual.c), so a consumer of css_computed_transform()
 * sees one list and Tailwind's `.rotate-45 .scale-150` utilities no longer
 * fight over a single `transform` declaration.
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

static bool is_ident(css_language *c, const css_token *token, int string)
{
	bool match;

	return token != NULL && token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[string], &match) == lwc_error_ok &&
			match;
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

static bool at_end(const parserutils_vector *vector, int32_t ctx)
{
	const css_token *token;

	consumeWhitespace(vector, &ctx);
	token = parserutils_vector_peek(vector, ctx);
	return token == NULL || tokenIsChar(token, '!');
}

/* `none`, alone. */
static css_error parse_none(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op, uint16_t value)
{
	const css_token *token = parserutils_vector_peek(vector, *ctx);

	if (!is_ident(c, token, NONE))
		return CSS_INVALID;
	parserutils_vector_iterate(vector, ctx);
	if (!at_end(vector, *ctx))
		return CSS_INVALID;
	return css__stylesheet_style_appendOPV(result, op, 0, value);
}

static bool parse_number(const css_token *token, css_fixed *out)
{
	size_t consumed = 0;

	if (token == NULL || token->type != CSS_TOKEN_NUMBER)
		return false;
	*out = css__number_from_lwc_string(token->idata, false, &consumed);
	return consumed == lwc_string_length(token->idata);
}

/* ---- translate: none | <length-percentage> [ <length-percentage> <length>? ]? */

css_error css__parse_translate(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_fixed v[3] = { 0, 0, 0 };
	uint32_t u[3] = { UNIT_PX, UNIT_PX, UNIT_PX };
	int n = 0;
	css_error error;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_TRANSLATE) == CSS_OK)
		return CSS_OK;
	if (parse_none(c, vector, ctx, result, CSS_PROP_TRANSLATE,
			TRANSLATE_NONE) == CSS_OK)
		return CSS_OK;
	*ctx = orig_ctx;

	while (n < 3 && !at_end(vector, *ctx)) {
		consumeWhitespace(vector, ctx);
		error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
				&v[n], &u[n]);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
		if ((u[n] & UNIT_LENGTH) == 0 && u[n] != UNIT_PCT &&
				u[n] != UNIT_CALC && v[n] != 0) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		/* z is a length, never a percentage */
		if (n == 2 && u[n] == UNIT_PCT) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		if ((u[n] & UNIT_LENGTH) == 0 && u[n] != UNIT_PCT &&
				u[n] != UNIT_CALC)
			u[n] = UNIT_PX;
		n++;
	}
	if (n == 0 || !at_end(vector, *ctx)) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	error = css__stylesheet_style_appendOPV(result, CSS_PROP_TRANSLATE, 0,
			TRANSLATE_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(result, 6, v[0], u[0],
				v[1], u[1], v[2], u[2]);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/* ---- scale: none | [ <number> | <percentage> ]{1,3} ----------------------- */

css_error css__parse_scale(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_fixed v[3] = { F_1, F_1, F_1 };
	int n = 0;
	css_error error;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_SCALE) == CSS_OK)
		return CSS_OK;
	if (parse_none(c, vector, ctx, result, CSS_PROP_SCALE, SCALE_NONE) ==
			CSS_OK)
		return CSS_OK;
	*ctx = orig_ctx;

	while (n < 3 && !at_end(vector, *ctx)) {
		const css_token *token;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (token != NULL && token->type == CSS_TOKEN_PERCENTAGE) {
			size_t consumed = 0;
			css_fixed pct = css__number_from_lwc_string(token->idata,
					false, &consumed);

			if (consumed != lwc_string_length(token->idata)) {
				*ctx = orig_ctx;
				return CSS_INVALID;
			}
			v[n] = FDIV(pct, INTTOFIX(100));
		} else if (!parse_number(token, &v[n])) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		n++;
	}
	if (n == 0 || !at_end(vector, *ctx)) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}
	/* One value scales both axes (section 6.1). */
	if (n == 1)
		v[1] = v[0];

	error = css__stylesheet_style_appendOPV(result, CSS_PROP_SCALE, 0,
			SCALE_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(result, 3, v[0], v[1],
				v[2]);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/* ---- rotate: none | <angle> | [ x | y | z | <number>{3} ] && <angle> ------- */

css_error css__parse_rotate(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_fixed axis[3] = { 0, 0, F_1 };
	css_fixed angle = 0;
	uint32_t unit = UNIT_DEG;
	bool have_axis = false, have_angle = false;
	css_error error;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_ROTATE) == CSS_OK)
		return CSS_OK;
	if (parse_none(c, vector, ctx, result, CSS_PROP_ROTATE, ROTATE_NONE) ==
			CSS_OK)
		return CSS_OK;
	*ctx = orig_ctx;

	while (!at_end(vector, *ctx)) {
		const css_token *token;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL)
			break;

		if (!have_axis && (is_ident(c, token, X) ||
				is_ident(c, token, Y) || is_ident(c, token, Z))) {
			axis[0] = is_ident(c, token, X) ? F_1 : 0;
			axis[1] = is_ident(c, token, Y) ? F_1 : 0;
			axis[2] = is_ident(c, token, Z) ? F_1 : 0;
			parserutils_vector_iterate(vector, ctx);
			have_axis = true;
		} else if (!have_axis && token->type == CSS_TOKEN_NUMBER) {
			int i;

			for (i = 0; i < 3; i++) {
				consumeWhitespace(vector, ctx);
				token = parserutils_vector_iterate(vector, ctx);
				if (!parse_number(token, &axis[i])) {
					*ctx = orig_ctx;
					return CSS_INVALID;
				}
			}
			have_axis = true;
		} else if (!have_angle) {
			error = css__parse_unit_specifier(c, vector, ctx,
					UNIT_DEG, &angle, &unit);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}
			if ((unit & UNIT_ANGLE) == 0 && angle != 0) {
				*ctx = orig_ctx;
				return CSS_INVALID;
			}
			if ((unit & UNIT_ANGLE) == 0)
				unit = UNIT_DEG;
			have_angle = true;
		} else {
			break;
		}
	}
	if (!have_angle || !at_end(vector, *ctx)) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	error = css__stylesheet_style_appendOPV(result, CSS_PROP_ROTATE, 0,
			ROTATE_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(result, 5, axis[0],
				axis[1], axis[2], angle, unit);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/* ---- perspective: none | <length [0,inf]> --------------------------------- */

css_error css__parse_perspective(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_fixed length = 0;
	uint32_t unit = UNIT_PX;
	css_error error;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_PERSPECTIVE) == CSS_OK)
		return CSS_OK;
	if (parse_none(c, vector, ctx, result, CSS_PROP_PERSPECTIVE,
			PERSPECTIVE_NONE) == CSS_OK)
		return CSS_OK;
	*ctx = orig_ctx;

	error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX, &length,
			&unit);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}
	if ((unit & UNIT_LENGTH) == 0 || length < 0 || !at_end(vector, *ctx)) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}
	error = css__stylesheet_style_appendOPV(result, CSS_PROP_PERSPECTIVE, 0,
			PERSPECTIVE_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(result, 2, length, unit);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}
