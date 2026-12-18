/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 */

/**
 * \file
 * font-style: normal | italic | oblique <angle [-90deg,90deg]>? (CSS Fonts 4
 * section 2.4). Replaces the generated parser, which knew no angle and so
 * dropped `oblique 15deg` -- the form a variable font's slant axis is set
 * through.
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

css_error css__parse_font_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag_value;
	bool match;
	css_error error;

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || token->type != CSS_TOKEN_IDENT) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE)
		return css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_FONT_STYLE);

	if (lwc_string_caseless_isequal(token->idata, c->strings[NORMAL],
			&match) == lwc_error_ok && match)
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_STYLE, 0, FONT_STYLE_NORMAL);
	if (lwc_string_caseless_isequal(token->idata, c->strings[ITALIC],
			&match) == lwc_error_ok && match)
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_STYLE, 0, FONT_STYLE_ITALIC);
	if (lwc_string_caseless_isequal(token->idata, c->strings[OBLIQUE],
			&match) != lwc_error_ok || match == false) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	/* oblique, with an optional angle */
	{
		/* Just past the keyword. What follows need not be ours: the
		 * angle is OPTIONAL, and inside the `font` shorthand the next
		 * token is the size. Falling back to here -- rather than to
		 * orig_ctx, which rewinds past `oblique` itself -- is the
		 * difference between the shorthand reading on and the whole
		 * declaration being thrown away: `font: oblique 10pt serif`
		 * used to set nothing at all, while `font: italic 10pt serif`
		 * and the `font-style: oblique` longhand both worked. */
		int32_t after_kw = *ctx;
		css_fixed angle = 0;
		uint32_t unit = UNIT_DEG;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, '!')) {
			*ctx = after_kw;
			return css__stylesheet_style_appendOPV(result,
					CSS_PROP_FONT_STYLE, 0,
					FONT_STYLE_OBLIQUE);
		}

		error = css__parse_unit_specifier(c, vector, ctx, UNIT_DEG,
				&angle, &unit);
		if (error != CSS_OK) {
			/* Not a number at all: a bare `oblique`. */
			*ctx = after_kw;
			return css__stylesheet_style_appendOPV(result,
					CSS_PROP_FONT_STYLE, 0,
					FONT_STYLE_OBLIQUE);
		}
		if (((unit & UNIT_ANGLE) == 0 && angle != 0)) {
			/* A number, but not an angle -- the shorthand's size,
			 * say. Hand it back and stay a bare `oblique`. */
			*ctx = after_kw;
			return css__stylesheet_style_appendOPV(result,
					CSS_PROP_FONT_STYLE, 0,
					FONT_STYLE_OBLIQUE);
		}
		if ((unit & UNIT_ANGLE) == 0)
			unit = UNIT_DEG;
		/* The range is -90deg..90deg; a degree value is checked here,
		 * the other units are bounded at compute time. */
		if (unit == UNIT_DEG && (angle < INTTOFIX(-90) ||
				angle > INTTOFIX(90))) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_STYLE, 0, FONT_STYLE_OBLIQUE_ANGLE);
		if (error == CSS_OK)
			error = css__stylesheet_style_vappend(result, 2, angle,
					unit);
		if (error != CSS_OK)
			*ctx = orig_ctx;
		return error;
	}
}
