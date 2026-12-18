/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 NetSurf KolibriOS port
 *
 * border-radius and its four corner longhands.
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/* The corner longhands, in the order the shorthand lists them. */
static const enum css_properties_e corner_props[4] = {
	CSS_PROP_BORDER_TOP_LEFT_RADIUS,
	CSS_PROP_BORDER_TOP_RIGHT_RADIUS,
	CSS_PROP_BORDER_BOTTOM_RIGHT_RADIUS,
	CSS_PROP_BORDER_BOTTOM_LEFT_RADIUS
};

/**
 * Parse one <length-percentage>, rejecting the units and signs a radius
 * cannot take.
 */
static css_error parse_radius_length(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_fixed *length, uint32_t *unit)
{
	css_error error;

	error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
			length, unit);
	if (error != CSS_OK)
		return error;

	if (*unit & UNIT_ANGLE || *unit & UNIT_TIME || *unit & UNIT_FREQ)
		return CSS_INVALID;

	/* "Negative values are invalid" (Backgrounds 3 5.1). */
	if (*length < 0)
		return CSS_INVALID;

	return CSS_OK;
}

/**
 * Emit one corner: OPV followed by the horizontal then vertical radius.
 */
static css_error append_corner(css_style *result, enum css_properties_e prop,
		css_fixed h, uint32_t hunit, css_fixed v, uint32_t vunit)
{
	css_error error;

	error = css__stylesheet_style_appendOPV(result, prop, 0,
			BORDER_RADIUS_SET);
	if (error != CSS_OK)
		return error;

	return css__stylesheet_style_vappend(result, 4, h, hunit, v, vunit);
}

/**
 * Parse one of the four corner longhands.
 *
 * Syntax: <length-percentage> <length-percentage>? | IDENT(inherit)
 * A single value sets both axes.
 */
css_error css__parse_border_radius_corner(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e prop)
{
	int32_t orig_ctx = *ctx;
	css_error error;
	const css_token *token;
	css_fixed length[2] = { 0, 0 };
	uint32_t unit[2] = { 0, 0 };
	enum flag_value flag_value;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);

	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		return css_stylesheet_style_flag_value(result, flag_value,
				prop);
	}

	error = parse_radius_length(c, vector, ctx, &length[0], &unit[0]);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	consumeWhitespace(vector, ctx);

	length[1] = length[0];
	unit[1] = unit[0];

	token = parserutils_vector_peek(vector, *ctx);
	if (token != NULL && tokenIsChar(token, '!') == false) {
		int32_t snapshot = *ctx;

		/* Attempt the vertical radius; anything else is left for the
		 * !important parser to deal with, as elsewhere. */
		if (parse_radius_length(c, vector, ctx, &length[1],
				&unit[1]) != CSS_OK) {
			*ctx = snapshot;
			length[1] = length[0];
			unit[1] = unit[0];
		}
	}

	error = append_corner(result, prop, length[0], unit[0],
			length[1], unit[1]);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	return CSS_OK;
}

css_error css__parse_border_top_left_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return css__parse_border_radius_corner(c, vector, ctx, result,
			CSS_PROP_BORDER_TOP_LEFT_RADIUS);
}

css_error css__parse_border_top_right_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return css__parse_border_radius_corner(c, vector, ctx, result,
			CSS_PROP_BORDER_TOP_RIGHT_RADIUS);
}

css_error css__parse_border_bottom_right_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return css__parse_border_radius_corner(c, vector, ctx, result,
			CSS_PROP_BORDER_BOTTOM_RIGHT_RADIUS);
}

css_error css__parse_border_bottom_left_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return css__parse_border_radius_corner(c, vector, ctx, result,
			CSS_PROP_BORDER_BOTTOM_LEFT_RADIUS);
}

/**
 * Read the 1-4 value list on one side of the shorthand's '/' and expand it
 * over the four corners, per the usual box shorthand rules: 1 -> all,
 * 2 -> (tl br) (tr bl), 3 -> tl (tr bl) br, 4 -> tl tr br bl.
 */
static css_error parse_corner_list(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_fixed length[4], uint32_t unit[4])
{
	css_error error;
	int n = 0;

	while (n < 4) {
		const css_token *token;
		int32_t snapshot;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, '/') ||
				tokenIsChar(token, '!'))
			break;

		snapshot = *ctx;
		error = parse_radius_length(c, vector, ctx, &length[n],
				&unit[n]);
		if (error != CSS_OK) {
			*ctx = snapshot;
			break;
		}
		n++;
	}

	if (n == 0)
		return CSS_INVALID;

	switch (n) {
	case 1:	/* all four */
		length[1] = length[2] = length[3] = length[0];
		unit[1] = unit[2] = unit[3] = unit[0];
		break;
	case 2:	/* tl+br, tr+bl */
		length[2] = length[0];
		unit[2] = unit[0];
		length[3] = length[1];
		unit[3] = unit[1];
		break;
	case 3:	/* tl, tr+bl, br */
		length[3] = length[1];
		unit[3] = unit[1];
		break;
	default:
		break;
	}

	return CSS_OK;
}

/**
 * Parse the border-radius shorthand
 *
 * Syntax: <length-percentage>{1,4} [ / <length-percentage>{1,4} ]?
 *
 * The values before the '/' are the horizontal radii and those after it the
 * vertical ones; with no '/' each corner is a circle. Both lists expand over
 * the corners independently, which is what lets a site draw an arc with
 * `border-radius: 50% 50% 0 0 / 100% 100% 0 0`.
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
css_error css__parse_border_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_error error;
	const css_token *token;
	css_fixed h[4] = { 0, 0, 0, 0 };
	css_fixed v[4] = { 0, 0, 0, 0 };
	uint32_t hunit[4] = { 0, 0, 0, 0 };
	uint32_t vunit[4] = { 0, 0, 0, 0 };
	enum flag_value flag_value;
	int i;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);

	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);

		for (i = 0; i < 4; i++) {
			error = css_stylesheet_style_flag_value(result,
					flag_value, corner_props[i]);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}
		}

		return CSS_OK;
	}

	error = parse_corner_list(c, vector, ctx, h, hunit);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	/* No '/': each corner's vertical radius equals its horizontal one. */
	for (i = 0; i < 4; i++) {
		v[i] = h[i];
		vunit[i] = hunit[i];
	}

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_peek(vector, *ctx);
	if (token != NULL && tokenIsChar(token, '/')) {
		parserutils_vector_iterate(vector, ctx);

		error = parse_corner_list(c, vector, ctx, v, vunit);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
	}

	for (i = 0; i < 4; i++) {
		error = append_corner(result, corner_props[i], h[i], hunit[i],
				v[i], vunit[i]);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
	}

	return CSS_OK;
}
