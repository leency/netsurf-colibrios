/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/language.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"
#include "shadow.h"

/**
 * Parse box-shadow
 *
 * \param c	  Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx	  Pointer to vector iteration context
 * \param result  Pointer to location to receive resulting style
 * \return CSS_OK on success,
 *	   CSS_NOMEM on memory exhaustion,
 *	   CSS_INVALID if the input is not valid
 *
 * Post condition: \a ctx is updated with the next token to process
 *		   If the input is invalid, then \a ctx remains unchanged.
 */
css_error css__parse_box_shadow(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_error error;
	const css_token *token;
	bool match;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(token->idata,
			c->strings[INHERIT], &match) == lwc_error_ok &&
			match)) {
		parserutils_vector_iterate(vector, ctx);
		error = css_stylesheet_style_inherit(result,
				CSS_PROP_BOX_SHADOW);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(token->idata,
			c->strings[INITIAL], &match) == lwc_error_ok &&
			match)) {
		parserutils_vector_iterate(vector, ctx);
		error = css_stylesheet_style_initial(result,
				CSS_PROP_BOX_SHADOW);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(token->idata,
			c->strings[REVERT], &match) == lwc_error_ok &&
			match)) {
		parserutils_vector_iterate(vector, ctx);
		error = css_stylesheet_style_revert(result,
				CSS_PROP_BOX_SHADOW);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(token->idata,
			c->strings[UNSET], &match) == lwc_error_ok &&
			match)) {
		parserutils_vector_iterate(vector, ctx);
		error = css_stylesheet_style_unset(result,
				CSS_PROP_BOX_SHADOW);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(token->idata,
			c->strings[NONE], &match) == lwc_error_ok &&
			match)) {
		parserutils_vector_iterate(vector, ctx);
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_BOX_SHADOW, 0, BOX_SHADOW_NONE);

	} else {
		uint32_t index = 0;

		error = css__parse_shadow_list(c, vector, ctx, &index);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_BOX_SHADOW, 0, BOX_SHADOW_SET);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		error = css__stylesheet_style_append(result, index);
	}

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}
