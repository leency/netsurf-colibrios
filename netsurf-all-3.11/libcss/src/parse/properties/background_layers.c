/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 *
 * The internal `background-layers` property: everything a comma-separated
 * `background` or `background-image` declares past its first layer. Nothing
 * parses it from stylesheet text -- css__parse_background_layers() exists
 * only because the handler table is indexed by property position -- so the
 * interesting half of this file is the emitter the two background parsers
 * call.
 */

#include <assert.h>
#include <string.h>

#include <libcss/computed.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/* exported interface documented in parse/properties/properties.h */
void css__bg_layer_styles_destroy(struct css_bg_layer_styles *layer)
{
	if (layer->attachment != NULL)
		css__stylesheet_style_destroy(layer->attachment);
	if (layer->image != NULL)
		css__stylesheet_style_destroy(layer->image);
	if (layer->position != NULL)
		css__stylesheet_style_destroy(layer->position);
	if (layer->repeat != NULL)
		css__stylesheet_style_destroy(layer->repeat);
	if (layer->size != NULL)
		css__stylesheet_style_destroy(layer->size);
	if (layer->clip != NULL)
		css__stylesheet_style_destroy(layer->clip);
	if (layer->origin != NULL)
		css__stylesheet_style_destroy(layer->origin);

	memset(layer, 0, sizeof(*layer));
}

/* exported interface documented in parse/properties/properties.h */
css_error css__bg_layer_styles_create(css_language *c,
		struct css_bg_layer_styles *layer)
{
	css_error error;

	memset(layer, 0, sizeof(*layer));

	error = css__stylesheet_style_create(c->sheet, &layer->attachment);
	if (error == CSS_OK)
		error = css__stylesheet_style_create(c->sheet, &layer->image);
	if (error == CSS_OK)
		error = css__stylesheet_style_create(c->sheet,
				&layer->position);
	if (error == CSS_OK)
		error = css__stylesheet_style_create(c->sheet, &layer->repeat);

	if (error != CSS_OK)
		css__bg_layer_styles_destroy(layer);

	return error;
}

/**
 * Append one sub-style's payload to the layer record being built.
 *
 * A sub-style holds exactly one declaration: its OPV followed by however many
 * data words that property's value asks for. Only the OPV's *value* is worth
 * keeping -- the opcode is implied by which field this is, and the flags are
 * always clear here (`inherit` is rejected inside a layer, and `!important`
 * is applied to the merged style afterwards) -- so the value goes out
 * followed by the data words verbatim. The cascade decodes them back with the
 * same per-property rules.
 *
 * \param result  Style to append to
 * \param src     Sub-style to transcode, or NULL if the layer lacks the field
 * \param set     In/out: accumulated css_bg_layer_field_e bits
 * \param bit     The bit this field contributes
 * \return CSS_OK on success, appropriate error otherwise
 */
static css_error bg_layer_append_field(css_style *result,
		const css_style *src, uint32_t *set, uint32_t bit)
{
	css_error error;
	uint32_t i;

	if (src == NULL || src->used == 0)
		return CSS_OK;

	error = css__stylesheet_style_append(result,
			getValue(src->bytecode[0]));
	if (error != CSS_OK)
		return error;

	for (i = 1; i < src->used; i++) {
		error = css__stylesheet_style_append(result, src->bytecode[i]);
		if (error != CSS_OK)
			return error;
	}

	*set |= bit;

	return CSS_OK;
}

/**
 * Measure what bg_layer_append_field() would write, without writing it.
 *
 * The layer record leads with its field mask, so the mask has to be known
 * before the fields can be appended -- and a style has no way to go back and
 * patch a word already written.
 */
static uint32_t bg_layer_field_bit(const css_style *src, uint32_t bit)
{
	return (src != NULL && src->used > 0) ? bit : 0;
}

/* exported interface documented in parse/properties/properties.h */
css_error css__emit_background_layers(css_style *result,
		const struct css_bg_layer_styles *layers, uint32_t n,
		uint32_t fields)
{
	css_error error;
	uint32_t i;

	/* The image list is what sets the layer count, so a declaration that
	 * owns that field and names no extra image leaves no layers at all --
	 * and says so in one word rather than three. */
	if (n == 0 && (fields & CSS_BG_LAYER_IMAGE) != 0) {
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_BACKGROUND_LAYERS, 0,
				BACKGROUND_LAYERS_NONE);
	}

	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_BACKGROUND_LAYERS, 0, BACKGROUND_LAYERS_SET);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_append(result, fields);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_append(result, n);
	if (error != CSS_OK)
		return error;

	for (i = 0; i < n; i++) {
		const struct css_bg_layer_styles *l = &layers[i];
		uint32_t set = 0;

		set |= bg_layer_field_bit(l->image, CSS_BG_LAYER_IMAGE);
		set |= bg_layer_field_bit(l->position, CSS_BG_LAYER_POSITION);
		set |= bg_layer_field_bit(l->size, CSS_BG_LAYER_SIZE);
		set |= bg_layer_field_bit(l->repeat, CSS_BG_LAYER_REPEAT);
		set |= bg_layer_field_bit(l->attachment,
				CSS_BG_LAYER_ATTACHMENT);
		set |= bg_layer_field_bit(l->clip, CSS_BG_LAYER_CLIP);

		error = css__stylesheet_style_append(result, set);
		if (error != CSS_OK)
			return error;

		set = 0;
		error = bg_layer_append_field(result, l->image, &set,
				CSS_BG_LAYER_IMAGE);
		if (error == CSS_OK)
			error = bg_layer_append_field(result, l->position,
					&set, CSS_BG_LAYER_POSITION);
		if (error == CSS_OK)
			error = bg_layer_append_field(result, l->size,
					&set, CSS_BG_LAYER_SIZE);
		if (error == CSS_OK)
			error = bg_layer_append_field(result, l->repeat,
					&set, CSS_BG_LAYER_REPEAT);
		if (error == CSS_OK)
			error = bg_layer_append_field(result, l->attachment,
					&set, CSS_BG_LAYER_ATTACHMENT);
		if (error == CSS_OK)
			error = bg_layer_append_field(result, l->clip,
					&set, CSS_BG_LAYER_CLIP);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

/**
 * Which slot of the layer record a field bit names.
 */
static css_style **bg_layer_field_slot(struct css_bg_layer_styles *layer,
		uint32_t field)
{
	switch (field) {
	case CSS_BG_LAYER_IMAGE:	return &layer->image;
	case CSS_BG_LAYER_POSITION:	return &layer->position;
	case CSS_BG_LAYER_SIZE:		return &layer->size;
	case CSS_BG_LAYER_REPEAT:	return &layer->repeat;
	case CSS_BG_LAYER_ATTACHMENT:	return &layer->attachment;
	case CSS_BG_LAYER_CLIP:		return &layer->clip;
	}

	return NULL;
}

/* exported interface documented in parse/properties/properties.h */
css_error css__parse_background_layer_tail(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, uint32_t field,
		css_error (*parse_one)(css_language *c,
				const parserutils_vector *vector,
				int32_t *ctx, css_style *result))
{
	struct css_bg_layer_styles layers[CSS_BG_MAX_LAYERS];
	uint32_t n_layers = 0;
	const css_token *token;
	css_error error = CSS_OK;
	uint32_t i;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL || tokenIsChar(token, ',') == false) {
		/* Not a list. Emitting a "this field is mine" record for
		 * every single-valued background-position in every sheet
		 * would cost more than the one case it buys: a lower rule's
		 * per-layer value surviving a single-valued override. */
		return CSS_OK;
	}

	memset(layers, 0, sizeof(layers));

	for (;;) {
		css_style *item;
		css_style **slot;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, ',') == false)
			break;

		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);

		error = css__stylesheet_style_create(c->sheet, &item);
		if (error != CSS_OK)
			goto cleanup;

		error = parse_one(c, vector, ctx, item);
		if (error != CSS_OK) {
			css__stylesheet_style_destroy(item);
			goto cleanup;
		}

		slot = (n_layers < CSS_BG_MAX_LAYERS) ?
				bg_layer_field_slot(&layers[n_layers], field) :
				NULL;
		if (slot == NULL) {
			css__stylesheet_style_destroy(item);
			continue;
		}

		*slot = item;
		n_layers++;
	}

	error = css__emit_background_layers(result, layers, n_layers,
			field | BACKGROUND_LAYERS_MERGE);

cleanup:
	for (i = 0; i < CSS_BG_MAX_LAYERS; i++)
		css__bg_layer_styles_destroy(&layers[i]);

	return error;
}

/**
 * Parse -libcss-background-layers
 *
 * Never valid from a stylesheet: the property is written by the `background`
 * and `background-image` parsers and has a name no author uses.
 */
css_error css__parse_background_layers(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	UNUSED(c);
	UNUSED(vector);
	UNUSED(ctx);
	UNUSED(result);

	return CSS_INVALID;
}
