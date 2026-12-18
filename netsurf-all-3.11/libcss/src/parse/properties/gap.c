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
 * Parse the gap shorthand (and its legacy grid-gap spelling)
 *
 * \param c	  Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx	  Pointer to vector iteration context
 * \param result  Pointer to location to receive resulting style
 * \return CSS_OK on success,
 *	   CSS_NOMEM on memory exhaustion,
 *	   CSS_INVALID if the input is not valid
 *
 * `gap: <row-gap> <column-gap>?` -- with one value given, it sets both.
 *
 * Post condition: \a *ctx is updated with the next token to process
 *		   If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_gap(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	int32_t first_ctx;
	int32_t after_first;
	int32_t second_ctx;
	const css_token *token;
	css_error error;
	css_style *row_style;
	css_style *col_style;
	enum flag_value flag_value;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);

	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_ROW_GAP);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_COLUMN_GAP);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);

		return error;
	}

	error = css__stylesheet_style_create(c->sheet, &row_style);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_create(c->sheet, &col_style);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(row_style);
		return error;
	}

	first_ctx = *ctx;

	error = css__parse_row_gap(c, vector, ctx, row_style);
	if (error != CSS_OK)
		goto css__parse_gap_cleanup;

	after_first = *ctx;

	/* A second value, if there is one, is the column gap; otherwise the
	 * single value applies to both axes, so parse it again from the top. */
	second_ctx = after_first;
	consumeWhitespace(vector, &second_ctx);

	error = css__parse_column_gap(c, vector, &second_ctx, col_style);
	if (error == CSS_OK) {
		*ctx = second_ctx;
	} else {
		int32_t again = first_ctx;

		error = css__parse_column_gap(c, vector, &again, col_style);
		if (error != CSS_OK)
			goto css__parse_gap_cleanup;

		*ctx = after_first;
	}

	error = css__stylesheet_merge_style(result, row_style);
	if (error != CSS_OK)
		goto css__parse_gap_cleanup;

	error = css__stylesheet_merge_style(result, col_style);

css__parse_gap_cleanup:
	css__stylesheet_style_destroy(row_style);
	css__stylesheet_style_destroy(col_style);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}
