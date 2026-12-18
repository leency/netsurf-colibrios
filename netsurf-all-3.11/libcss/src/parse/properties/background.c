/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/language.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/**
 * Give a layer the initial value of every field it did not name.
 *
 * \param c      Parsing context
 * \param layer  Layer to complete
 * \return CSS_OK on success, appropriate error otherwise
 */
static css_error bg_layer_fill_initial(css_language *c,
		struct css_bg_layer_styles *layer)
{
	css_error error;

	if (layer->has_attachment == false) {
		error = css__stylesheet_style_appendOPV(layer->attachment,
				CSS_PROP_BACKGROUND_ATTACHMENT, 0,
				BACKGROUND_ATTACHMENT_SCROLL);
		if (error != CSS_OK)
			return error;
	}

	if (layer->has_image == false) {
		error = css__stylesheet_style_appendOPV(layer->image,
				CSS_PROP_BACKGROUND_IMAGE, 0,
				BACKGROUND_IMAGE_NONE);
		if (error != CSS_OK)
			return error;
	}

	if (layer->has_position == false) {
		error = css__stylesheet_style_appendOPV(layer->position,
				CSS_PROP_BACKGROUND_POSITION, 0,
				BACKGROUND_POSITION_HORZ_LEFT |
				BACKGROUND_POSITION_VERT_TOP);
		if (error != CSS_OK)
			return error;
	}

	if (layer->has_repeat == false) {
		error = css__stylesheet_style_appendOPV(layer->repeat,
				CSS_PROP_BACKGROUND_REPEAT, 0,
				BACKGROUND_REPEAT_REPEAT);
		if (error != CSS_OK)
			return error;
	}

	if (layer->size == NULL) {
		error = css__stylesheet_style_create(c->sheet, &layer->size);
		if (error != CSS_OK)
			return error;

		error = css__stylesheet_style_appendOPV(layer->size,
				CSS_PROP_BACKGROUND_SIZE, 0,
				BACKGROUND_SIZE_AUTO);
		if (error != CSS_OK)
			return error;
	}

	if (layer->clip == NULL) {
		error = css__stylesheet_style_create(c->sheet, &layer->clip);
		if (error != CSS_OK)
			return error;

		error = css__stylesheet_style_appendOPV(layer->clip,
				CSS_PROP_BACKGROUND_CLIP, 0,
				BACKGROUND_CLIP_BORDER_BOX);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

/**
 * Parse one comma-separated layer of the `background` shorthand.
 *
 * The CSS 2.1 components (attachment, colour, image, position, repeat) may
 * come in any order; on top of those this accepts the Backgrounds and Borders
 * Level 3 additions: a `/ <bg-size>` immediately after the position, and one
 * or two <box> keywords naming the origin and clip boxes.
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context, advanced past the layer
 * \param layer   Receives this layer's values
 * \param color   Shared colour style; may already hold a previous layer's
 * \param seen_color  In/out: whether a colour has been parsed yet
 * \return CSS_OK on success, appropriate error otherwise
 */
static css_error css__parse_background_layer(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		struct css_bg_layer_styles *layer, css_style *color,
		bool *seen_color)
{
	const css_token *token;
	css_error error;
	bool size = true;
	int boxes = 0;
	int prev_ctx;

	token = parserutils_vector_peek(vector, *ctx);

	do {
		prev_ctx = *ctx;
		error = CSS_OK;

		/* `inherit` and friends are whole-declaration values; the
		 * longhand parsers accept them, so they must be rejected
		 * here or `background: red inherit` would take. */
		if (token != NULL &&
		    get_css_flag_value(c, token) != FLAG_VALUE__NONE)
			return CSS_INVALID;

		if ((layer->has_attachment == false) &&
		    (error = css__parse_background_attachment(c, vector, ctx,
					    layer->attachment)) == CSS_OK) {
			layer->has_attachment = true;
		} else if ((*seen_color == false) &&
			   (error = css__parse_background_color(c, vector, ctx,
					    color)) == CSS_OK) {
			*seen_color = true;
		} else if ((layer->has_image == false) &&
			   (error = css__parse_background_image_one(c, vector,
					ctx, layer->image)) == CSS_OK) {
			layer->has_image = true;
		} else if ((layer->has_position == false) &&
			   (error = css__parse_background_position(c, vector,
					ctx, layer->position)) == CSS_OK) {
			layer->has_position = true;

			/* `<bg-position> / <bg-size>` */
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
			if (size && token != NULL && tokenIsChar(token, '/')) {
				parserutils_vector_iterate(vector, ctx);
				consumeWhitespace(vector, ctx);

				error = css__stylesheet_style_create(c->sheet,
						&layer->size);
				if (error != CSS_OK)
					return error;

				error = css__parse_background_size(c, vector,
						ctx, layer->size);
				if (error != CSS_OK)
					return error;

				size = false;
			}
		} else if ((layer->has_repeat == false) &&
			   (error = css__parse_background_repeat(c, vector,
					ctx, layer->repeat)) == CSS_OK) {
			layer->has_repeat = true;
		} else if (boxes < 2) {
			/* <box>{1,2}: origin then clip, and a lone <box> sets
			 * both. So every <box> overwrites the clip, and only
			 * the FIRST one is the origin.
			 *
			 * The origin parser is run over the same tokens from
			 * a copy of the context rather than mapping the clip
			 * keyword across: `text` is a clip-only value, and
			 * the two enumerations do not line up (clip's TEXT
			 * shares a number with origin's CONTENT_BOX). A
			 * keyword origin does not accept simply leaves the
			 * origin unset, which is what the initial value
			 * already says. */
			css_style *box_style;
			int32_t box_ctx = *ctx;

			error = css__stylesheet_style_create(c->sheet,
					&box_style);
			if (error != CSS_OK)
				return error;

			error = css__parse_background_clip(c, vector, ctx,
					box_style);
			if (error == CSS_OK) {
				if (layer->clip != NULL)
					css__stylesheet_style_destroy(
							layer->clip);
				layer->clip = box_style;

				if (boxes == 0) {
					css_style *origin_style;
					int32_t origin_ctx = box_ctx;

					error = css__stylesheet_style_create(
							c->sheet,
							&origin_style);
					if (error != CSS_OK)
						return error;

					if (css__parse_background_origin(c,
							vector, &origin_ctx,
							origin_style) ==
							CSS_OK) {
						if (layer->origin != NULL)
							css__stylesheet_style_destroy(
								layer->origin);
						layer->origin = origin_style;
					} else {
						css__stylesheet_style_destroy(
								origin_style);
					}

					error = CSS_OK;
				}

				boxes++;
			} else {
				css__stylesheet_style_destroy(box_style);
			}
		}

		if (error == CSS_OK) {
			consumeWhitespace(vector, ctx);

			token = parserutils_vector_peek(vector, *ctx);
			if (token != NULL && tokenIsChar(token, ','))
				break;
		} else {
			/* Forcibly cause loop to exit */
			token = NULL;
		}
	} while (*ctx != prev_ctx && token != NULL);

	/* A component that matched nothing is not an error here: *ctx is left
	 * pointing at it, and the declaration parser rejects the whole
	 * declaration for the trailing tokens -- which is also how
	 * `!important` gets a chance to be seen. */
	return CSS_OK;
}

/**
 * Parse background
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
css_error css__parse_background(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_error error = CSS_OK;
	bool seen_color = false;
	struct css_bg_layer_styles layers[CSS_BG_MAX_LAYERS];
	uint32_t n_layers = 0;
	css_style *color_style;
	uint32_t i;
	enum flag_value flag_value;

	/* Firstly, handle inherit */
	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);

	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_BACKGROUND_ATTACHMENT);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_BACKGROUND_COLOR);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_BACKGROUND_IMAGE);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_BACKGROUND_POSITION);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_BACKGROUND_REPEAT);
		if (error != CSS_OK)
			return error;

		/* t.me `.emoji:before { background: inherit }` needs the size */
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_BACKGROUND_SIZE);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_BACKGROUND_CLIP);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_BACKGROUND_ORIGIN);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_BACKGROUND_LAYERS);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);

		return error;
	}

	/* allocate styles */
	memset(layers, 0, sizeof(layers));

	error = css__stylesheet_style_create(c->sheet, &color_style);
	if (error != CSS_OK)
		return error;

	error = css__bg_layer_styles_create(c, &layers[0]);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(color_style);
		return error;
	}

	/* Parse the comma-separated layers. Layer 0 becomes the ordinary
	 * background-* values -- it is the one painted on top, and the one
	 * everything that predates layers reads -- and the rest go out as a
	 * single CSS_PROP_BACKGROUND_LAYERS value. */
	error = css__parse_background_layer(c, vector, ctx, &layers[0],
			color_style, &seen_color);
	if (error != CSS_OK)
		goto css__parse_background_cleanup;

	for (;;) {
		struct css_bg_layer_styles *layer;

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, ',') == false)
			break;

		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);

		/* Past the cap a layer is parsed into the last slot and
		 * overwritten, which keeps the declaration valid without
		 * growing the array. */
		if (n_layers + 1 < CSS_BG_MAX_LAYERS)
			n_layers++;
		layer = &layers[n_layers];

		css__bg_layer_styles_destroy(layer);

		error = css__bg_layer_styles_create(c, layer);
		if (error != CSS_OK)
			goto css__parse_background_cleanup;

		error = css__parse_background_layer(c, vector, ctx, layer,
				color_style, &seen_color);
		if (error != CSS_OK)
			goto css__parse_background_cleanup;
	}

	/* Every layer past the first is fully specified: the shorthand resets
	 * each of its longhands, so a field this layer did not name is that
	 * longhand's initial value, NOT layer 0's. `background: a/21px, b`
	 * gives b `background-size: auto`, and only a list written as a
	 * longhand -- `background-image: a, b` next to a single-valued
	 * `background-size` -- repeats layer 0's value down the layers. */
	for (i = 1; i <= n_layers; i++) {
		error = bg_layer_fill_initial(c, &layers[i]);
		if (error != CSS_OK)
			goto css__parse_background_cleanup;
	}

	if (layers[0].has_attachment == false) {
		error = css__stylesheet_style_appendOPV(layers[0].attachment,
				CSS_PROP_BACKGROUND_ATTACHMENT, 0,
				BACKGROUND_ATTACHMENT_SCROLL);
		if (error != CSS_OK)
			goto css__parse_background_cleanup;
	}

	if (seen_color == false) {
		error = css__stylesheet_style_appendOPV(color_style,
				CSS_PROP_BACKGROUND_COLOR, 0,
				BACKGROUND_COLOR_TRANSPARENT);
		if (error != CSS_OK)
			goto css__parse_background_cleanup;
	}

	if (layers[0].has_image == false) {
		error = css__stylesheet_style_appendOPV(layers[0].image,
				CSS_PROP_BACKGROUND_IMAGE,
				0, BACKGROUND_IMAGE_NONE);
		if (error != CSS_OK)
			goto css__parse_background_cleanup;
	}

	if (layers[0].has_position == false) {
		error = css__stylesheet_style_appendOPV(layers[0].position,
				CSS_PROP_BACKGROUND_POSITION,
				0, BACKGROUND_POSITION_HORZ_LEFT |
				BACKGROUND_POSITION_VERT_TOP);
		if (error != CSS_OK)
			goto css__parse_background_cleanup;
	}

	if (layers[0].has_repeat == false) {
		error = css__stylesheet_style_appendOPV(layers[0].repeat,
				CSS_PROP_BACKGROUND_REPEAT,
				0, BACKGROUND_REPEAT_REPEAT);
		if (error != CSS_OK)
			goto css__parse_background_cleanup;
	}

	/* background-size, background-clip and background-origin are only
	 * emitted when the shorthand named them. Resetting them to their
	 * initial values when it does not would be the letter of the spec,
	 * but no existing sheet in the wild depends on that and it would
	 * silently undo a preceding `background-size:` / `background-clip:` /
	 * `background-origin:` longhand. */

	error = css__stylesheet_merge_style(result, layers[0].attachment);
	if (error != CSS_OK)
		goto css__parse_background_cleanup;

	error = css__stylesheet_merge_style(result, color_style);
	if (error != CSS_OK)
		goto css__parse_background_cleanup;

	error = css__stylesheet_merge_style(result, layers[0].image);
	if (error != CSS_OK)
		goto css__parse_background_cleanup;

	error = css__stylesheet_merge_style(result, layers[0].position);
	if (error != CSS_OK)
		goto css__parse_background_cleanup;

	error = css__stylesheet_merge_style(result, layers[0].repeat);
	if (error != CSS_OK)
		goto css__parse_background_cleanup;

	if (layers[0].size != NULL) {
		error = css__stylesheet_merge_style(result, layers[0].size);
		if (error != CSS_OK)
			goto css__parse_background_cleanup;
	}

	if (layers[0].clip != NULL) {
		error = css__stylesheet_merge_style(result, layers[0].clip);
		if (error != CSS_OK)
			goto css__parse_background_cleanup;
	}

	if (layers[0].origin != NULL) {
		error = css__stylesheet_merge_style(result, layers[0].origin);
		if (error != CSS_OK)
			goto css__parse_background_cleanup;
	}

	/* The shorthand resets every background longhand, so its list is the
	 * whole truth: no merge flag. */
	error = css__emit_background_layers(result, &layers[1], n_layers,
			CSS_BG_LAYER_IMAGE | CSS_BG_LAYER_POSITION |
			CSS_BG_LAYER_SIZE | CSS_BG_LAYER_REPEAT |
			CSS_BG_LAYER_ATTACHMENT | CSS_BG_LAYER_CLIP);

css__parse_background_cleanup:
	for (i = 0; i < CSS_BG_MAX_LAYERS; i++)
		css__bg_layer_styles_destroy(&layers[i]);
	css__stylesheet_style_destroy(color_style);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}






