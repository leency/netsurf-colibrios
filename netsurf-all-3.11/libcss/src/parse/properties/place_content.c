/*
 * This file is part of LibCSS.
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
 * Parse place-content shorthand
 *
 * `place-content: <align-content> <justify-content>?`; with one value given it
 * applies to both axes (CSS Box Alignment 3 s6.3). The companion of
 * place-items, and written for the same reason: `display: grid;
 * place-content: center` is how a grid centres its tracks in one line.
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
css_error css__parse_place_content(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	int32_t align_ctx;
	const css_token *token;
	css_error error;
	css_style *align_style;
	css_style *justify_style;
	enum flag_value flag_value;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);

	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_ALIGN_CONTENT);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_JUSTIFY_CONTENT);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);

		return error;
	}

	error = css__stylesheet_style_create(c->sheet, &align_style);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_create(c->sheet, &justify_style);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(align_style);
		return error;
	}

	align_ctx = *ctx;

	error = css__parse_align_content(c, vector, ctx, align_style);
	if (error != CSS_OK)
		goto cleanup;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_peek(vector, *ctx);
	if (token != NULL &&
			css__parse_justify_content(c, vector, ctx,
					justify_style) == CSS_OK) {
		/* Two values given: the second is the inline axis. */
	} else {
		/* One value sets both axes. The two longhands do not take
		 * quite the same keyword set, so a value the block axis
		 * accepted may not parse for the inline one; the align half
		 * still stands, and the inline axis falls back to its initial
		 * value rather than the declaration being thrown away. */
		int32_t reread = align_ctx;

		error = css__parse_justify_content(c, vector, &reread,
				justify_style);
		if (error != CSS_OK) {
			error = css__stylesheet_style_appendOPV(justify_style,
					CSS_PROP_JUSTIFY_CONTENT, 0,
					JUSTIFY_CONTENT_FLEX_START);
			if (error != CSS_OK)
				goto cleanup;
		}
	}

	error = css__stylesheet_merge_style(result, align_style);
	if (error != CSS_OK)
		goto cleanup;

	error = css__stylesheet_merge_style(result, justify_style);

cleanup:
	css__stylesheet_style_destroy(justify_style);
	css__stylesheet_style_destroy(align_style);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}
