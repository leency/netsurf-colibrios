/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 *
 * Hand-written, replacing the gen_parser output, because `background-image`
 * takes a comma-separated list: everything past the first image becomes a
 * CSS_PROP_BACKGROUND_LAYERS value. The single-image half is unchanged from
 * what the generator used to emit, and the `background` shorthand still calls
 * it directly -- the shorthand splits its own layers, so it must not have the
 * comma eaten out from under it.
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/language.h"
#include "parse/properties/properties.h"
#include "gradient.h"
#include "parse/properties/utils.h"

/* exported interface documented in parse/properties/properties.h */
css_error css__parse_background_image_one(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_error error;
	const css_token *token;
	bool match;
	bool repeating = false;

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[INHERIT],
			&match) == lwc_error_ok && match)) {
		error = css_stylesheet_style_inherit(result,
				CSS_PROP_BACKGROUND_IMAGE);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[INITIAL],
			&match) == lwc_error_ok && match)) {
		error = css_stylesheet_style_initial(result,
				CSS_PROP_BACKGROUND_IMAGE);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[REVERT],
			&match) == lwc_error_ok && match)) {
		error = css_stylesheet_style_revert(result,
				CSS_PROP_BACKGROUND_IMAGE);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[UNSET],
			&match) == lwc_error_ok && match)) {
		error = css_stylesheet_style_unset(result,
				CSS_PROP_BACKGROUND_IMAGE);

	} else if ((token->type == CSS_TOKEN_IDENT) &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[NONE],
			&match) == lwc_error_ok && match)) {
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_BACKGROUND_IMAGE,
				0, BACKGROUND_IMAGE_NONE);

	} else if (css__gradient_is_function(token, &repeating)) {
		/* A <gradient> is an <image>, exactly as a url() is. The token
		 * has already been consumed by the iterate() above, so hand the
		 * parser a context that still points at it. */
		uint32_t index = 0;
		int32_t gctx = *ctx - 1;

		error = css__parse_gradient(c, vector, &gctx, &index);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
		*ctx = gctx;

		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_BACKGROUND_IMAGE, 0,
				BACKGROUND_IMAGE_GRADIENT);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		error = css__stylesheet_style_append(result, index);

	} else if (token->type == CSS_TOKEN_URI) {
		lwc_string *uri = NULL;
		uint32_t uri_snumber;

		error = c->sheet->resolve(c->sheet->resolve_pw,
				c->sheet->url,
				token->idata, &uri);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		error = css__stylesheet_string_add(c->sheet, uri, &uri_snumber);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_BACKGROUND_IMAGE, 0,
				BACKGROUND_IMAGE_URI);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		error = css__stylesheet_style_append(result, uri_snumber);
	} else {
		error = CSS_INVALID;
	}

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/**
 * Parse background-image
 *
 * \param c	  Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx	  Pointer to vector iteration context
 * \param result  resulting style
 * \return CSS_OK on success,
 *	   CSS_NOMEM on memory exhaustion,
 *	   CSS_INVALID if the input is not valid
 *
 * Post condition: \a *ctx is updated with the next token to process
 *		   If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_background_image(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	struct css_bg_layer_styles layers[CSS_BG_MAX_LAYERS];
	uint32_t n_layers = 0;
	const css_token *token;
	enum flag_value flag_value;
	css_error error;
	uint32_t i;

	memset(layers, 0, sizeof(layers));

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	/* A whole-declaration keyword takes the layer list with it. */
	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		error = css__parse_background_image_one(c, vector, ctx, result);
		if (error != CSS_OK)
			return error;

		return css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_BACKGROUND_LAYERS);
	}

	error = css__parse_background_image_one(c, vector, ctx, result);
	if (error != CSS_OK)
		return error;

	for (;;) {
		css_style *image;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, ',') == false)
			break;

		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);

		error = css__stylesheet_style_create(c->sheet, &image);
		if (error != CSS_OK)
			goto cleanup;

		error = css__parse_background_image_one(c, vector, ctx, image);
		if (error != CSS_OK) {
			css__stylesheet_style_destroy(image);
			goto cleanup;
		}

		if (n_layers < CSS_BG_MAX_LAYERS) {
			layers[n_layers].image = image;
			layers[n_layers].has_image = true;
			n_layers++;
		} else {
			css__stylesheet_style_destroy(image);
		}
	}

	/* Emitted even when there is only one image: it is what resets a
	 * layer list an earlier declaration set on the same element. Merging
	 * rather than replacing keeps the per-layer positions and sizes a
	 * neighbouring longhand set, whichever order the two were written
	 * in; the image count still truncates the list. */
	error = css__emit_background_layers(result, layers, n_layers,
			CSS_BG_LAYER_IMAGE | BACKGROUND_LAYERS_MERGE);

cleanup:
	for (i = 0; i < CSS_BG_MAX_LAYERS; i++)
		css__bg_layer_styles_destroy(&layers[i]);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}
