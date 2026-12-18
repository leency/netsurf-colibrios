/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/**
 * Parse the `fill` / `stroke` SVG paint properties (SVG 1.1 11.3).
 *
 *   <paint> = none | currentColor | <color> | <url> [none|currentColor|<color>]?
 *
 * A `url(...)` paint server is REJECTED rather than mapped to something else:
 * a dropped declaration leaves the element's own `fill=` presentation
 * attribute in charge, which is a far better approximation of a gradient than
 * either black or nothing. `inherit`/`initial`/`revert`/`unset` are handled
 * the way every other property handles them.
 */
static css_error parse_paint(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e property)
{
	int32_t orig_ctx = *ctx;
	css_error error;
	const css_token *token;
	bool match;

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	if (token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[INHERIT], &match) ==
				lwc_error_ok && match) {
		error = css_stylesheet_style_inherit(result, property);

	} else if (token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[INITIAL], &match) ==
				lwc_error_ok && match) {
		error = css_stylesheet_style_initial(result, property);

	} else if (token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[REVERT], &match) ==
				lwc_error_ok && match) {
		error = css_stylesheet_style_revert(result, property);

	} else if (token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[UNSET], &match) ==
				lwc_error_ok && match) {
		error = css_stylesheet_style_unset(result, property);

	} else if (token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[NONE], &match) ==
				lwc_error_ok && match) {
		error = css__stylesheet_style_appendOPV(result, property, 0,
				FILL_NONE);

	} else {
		uint16_t value = 0;
		uint32_t color = 0;

		*ctx = orig_ctx;

		error = css__parse_colour_specifier(c, vector, ctx,
				&value, &color);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		error = css__stylesheet_style_appendOPV(result, property, 0,
				value);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		if (value == FILL_SET)
			error = css__stylesheet_style_append(result, color);
	}

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

css_error css__parse_fill(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_paint(c, vector, ctx, result, CSS_PROP_FILL);
}

css_error css__parse_stroke(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_paint(c, vector, ctx, result, CSS_PROP_STROKE);
}
