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

/* One <blend-mode> keyword to its opcode value, or -1. Non-separable modes
 * (hue, saturation, color, luminosity) are valid but compute to NORMAL --
 * the compositor has no per-pixel HSL round trip. */
static int blend_mode_of_ident(css_language *c, const css_token *token)
{
	static const struct {
		int str;
		int value;
	} map[] = {
		{ NORMAL,      BLEND_MODE_NORMAL },
		{ MULTIPLY,    BLEND_MODE_MULTIPLY },
		{ SCREEN,      BLEND_MODE_SCREEN },
		{ OVERLAY,     BLEND_MODE_OVERLAY },
		{ DARKEN,      BLEND_MODE_DARKEN },
		{ LIGHTEN,     BLEND_MODE_LIGHTEN },
		{ COLOR_DODGE, BLEND_MODE_COLOR_DODGE },
		{ COLOR_BURN,  BLEND_MODE_COLOR_BURN },
		{ HARD_LIGHT,  BLEND_MODE_HARD_LIGHT },
		{ SOFT_LIGHT,  BLEND_MODE_SOFT_LIGHT },
		{ DIFFERENCE,  BLEND_MODE_DIFFERENCE },
		{ EXCLUSION,   BLEND_MODE_EXCLUSION },
		{ HUE,         BLEND_MODE_NORMAL },
		{ SATURATION,  BLEND_MODE_NORMAL },
		{ COLOR,       BLEND_MODE_NORMAL },
		{ LUMINOSITY,  BLEND_MODE_NORMAL },
	};
	size_t i;
	bool match = false;

	if (token->type != CSS_TOKEN_IDENT)
		return -1;

	for (i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[map[i].str],
				&match) == lwc_error_ok && match)
			return map[i].value;
	}

	return -1;
}

/**
 * Parse background-blend-mode
 *
 * Grammar: <blend-mode>#, one entry per background layer. The computed
 * style keeps one mode and the paint path composites one background layer,
 * so the FIRST entry is kept and the rest are validated and discarded.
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
css_error css__parse_background_blend_mode(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag_value;
	int first;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		return css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_BACKGROUND_BLEND_MODE);
	}

	first = blend_mode_of_ident(c, token);
	if (first < 0) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}
	parserutils_vector_iterate(vector, ctx);
	consumeWhitespace(vector, ctx);

	/* Remaining `, <blend-mode>` entries: validate and discard. */
	while ((token = parserutils_vector_peek(vector, *ctx)) != NULL &&
			tokenIsChar(token, ',')) {
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || blend_mode_of_ident(c, token) < 0) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
	}

	return css__stylesheet_style_appendOPV(result,
			CSS_PROP_BACKGROUND_BLEND_MODE, 0, (uint16_t) first);
}
