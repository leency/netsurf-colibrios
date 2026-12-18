/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 *
 * The cascade half of the internal `background-layers` property: it reads
 * back what css__emit_background_layers() wrote and hands the select machinery
 * a css_computed_bg_layer array. See parse/properties/background_layers.c for
 * the bytecode shape.
 */

#include <stdlib.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"
#include "select/helpers.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

/**
 * Count the layers in a list, terminator excluded.
 */
static size_t bg_layers_len(const css_computed_bg_layer *layers)
{
	size_t n = 0;

	while (layers != NULL && layers[n].set != 0)
		n++;

	return n;
}

/**
 * Duplicate a layer list, terminator included, taking references to the URLs.
 */
static css_computed_bg_layer *bg_layers_dup(
		const css_computed_bg_layer *layers)
{
	size_t n, i;
	css_computed_bg_layer *copy;

	if (layers == NULL)
		return NULL;

	n = bg_layers_len(layers) + 1;

	copy = malloc(n * sizeof(*copy));
	if (copy == NULL)
		return NULL;

	memcpy(copy, layers, n * sizeof(*copy));

	for (i = 0; i < n - 1; i++) {
		if (copy[i].image != NULL)
			copy[i].image = lwc_string_ref(copy[i].image);
	}

	return copy;
}

/**
 * Read one layer record out of the bytecode.
 *
 * \param style  Style being cascaded; its bytecode pointer is advanced
 * \param state  Select state, for resolving string numbers
 * \param layer  Zeroed layer to fill in
 * \return CSS_OK on success, appropriate error otherwise
 */
static css_error bg_layer_read(css_style *style, css_select_state *state,
		css_computed_bg_layer *layer)
{
	uint32_t set;

	set = *((uint32_t *) style->bytecode);
	advance_bytecode(style, sizeof(set));

	layer->set = (uint8_t) set;

	if (set & CSS_BG_LAYER_IMAGE) {
		uint32_t value = *((uint32_t *) style->bytecode);

		advance_bytecode(style, sizeof(value));

		if (value == BACKGROUND_IMAGE_URI) {
			lwc_string *uri = NULL;
			uint32_t snumber;
			css_error error;

			snumber = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(snumber));

			error = css__stylesheet_string_get(style->sheet,
					snumber, &uri);
			if (error != CSS_OK)
				return error;

			layer->image_type = CSS_BACKGROUND_IMAGE_IMAGE;
			layer->image = lwc_string_ref(uri);
		} else if (value == BACKGROUND_IMAGE_GRADIENT) {
			/* A gradient libcss parsed for itself carries an
			 * interned descriptor index in the NEXT word (see
			 * css__cascade_background_image). Not reading it
			 * left the bytecode pointer one word short of the
			 * next field, so everything after this layer in the
			 * block decoded as garbage: `CSSBAD opcode=256 ...
			 * after=161` eight times per load on about.gitlab.com,
			 * with the rest of each such declaration block
			 * silently dropped.
			 *
			 * Most gradients never come this way: the CSS source
			 * rewrite turns a literal one into an `x-grad:` url,
			 * which takes the URI arm above. One assembled out of
			 * var() references cannot be rewritten and arrives
			 * here instead -- which is every Tailwind v4
			 * gradient, and gitlab is built on Tailwind. */
			layer->image_type = CSS_BACKGROUND_IMAGE_NONE;
			layer->gradient = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(uint32_t));
		} else {
			layer->image_type = CSS_BACKGROUND_IMAGE_NONE;
		}
	}

	if (set & CSS_BG_LAYER_POSITION) {
		uint32_t value = *((uint32_t *) style->bytecode);

		advance_bytecode(style, sizeof(value));

		switch (value & 0xf0) {
		case BACKGROUND_POSITION_HORZ_SET:
		{
			css_fixed len = *((css_fixed *) style->bytecode);
			uint32_t unit;

			advance_bytecode(style, sizeof(len));
			unit = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(unit));

			layer->position_a = len;
			layer->position_unit_a =
					(uint8_t) css__to_css_unit(unit);
			break;
		}
		case BACKGROUND_POSITION_HORZ_CENTER:
			layer->position_a = INTTOFIX(50);
			layer->position_unit_a = CSS_UNIT_PCT;
			break;
		case BACKGROUND_POSITION_HORZ_RIGHT:
			layer->position_a = INTTOFIX(100);
			layer->position_unit_a = CSS_UNIT_PCT;
			break;
		default:
			layer->position_a = 0;
			layer->position_unit_a = CSS_UNIT_PCT;
			break;
		}

		switch (value & 0x0f) {
		case BACKGROUND_POSITION_VERT_SET:
		{
			css_fixed len = *((css_fixed *) style->bytecode);
			uint32_t unit;

			advance_bytecode(style, sizeof(len));
			unit = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(unit));

			layer->position_b = len;
			layer->position_unit_b =
					(uint8_t) css__to_css_unit(unit);
			break;
		}
		case BACKGROUND_POSITION_VERT_CENTER:
			layer->position_b = INTTOFIX(50);
			layer->position_unit_b = CSS_UNIT_PCT;
			break;
		case BACKGROUND_POSITION_VERT_BOTTOM:
			layer->position_b = INTTOFIX(100);
			layer->position_unit_b = CSS_UNIT_PCT;
			break;
		default:
			layer->position_b = 0;
			layer->position_unit_b = CSS_UNIT_PCT;
			break;
		}
	}

	if (set & CSS_BG_LAYER_SIZE) {
		uint32_t value = *((uint32_t *) style->bytecode);

		advance_bytecode(style, sizeof(value));

		switch (value) {
		case BACKGROUND_SIZE_COVER:
			layer->size_type = CSS_BACKGROUND_SIZE_COVER;
			break;
		case BACKGROUND_SIZE_CONTAIN:
			layer->size_type = CSS_BACKGROUND_SIZE_CONTAIN;
			break;
		case BACKGROUND_SIZE_DIMS:
		{
			css_fixed a, b;
			uint32_t ua, ub;

			a = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(a));
			ua = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(ua));
			b = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(b));
			ub = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(ub));

			layer->size_type = CSS_BACKGROUND_SIZE_DIMS;
			layer->size_a = a;
			layer->size_b = b;
			layer->size_unit_a = (uint8_t) css__to_css_unit(ua);
			layer->size_unit_b = (uint8_t) css__to_css_unit(ub);
			break;
		}
		default:
			layer->size_type = CSS_BACKGROUND_SIZE_AUTO;
			break;
		}
	}

	if (set & CSS_BG_LAYER_REPEAT) {
		uint32_t value = *((uint32_t *) style->bytecode);

		advance_bytecode(style, sizeof(value));

		switch (value) {
		case BACKGROUND_REPEAT_NO_REPEAT:
			layer->repeat = CSS_BACKGROUND_REPEAT_NO_REPEAT;
			break;
		case BACKGROUND_REPEAT_REPEAT_X:
			layer->repeat = CSS_BACKGROUND_REPEAT_REPEAT_X;
			break;
		case BACKGROUND_REPEAT_REPEAT_Y:
			layer->repeat = CSS_BACKGROUND_REPEAT_REPEAT_Y;
			break;
		case BACKGROUND_REPEAT_REPEAT:
			layer->repeat = CSS_BACKGROUND_REPEAT_REPEAT;
			break;
		default:
			/* the AXES form, numbered alike in both enums */
			layer->repeat = (uint8_t) value;
			break;
		}
	}

	if (set & CSS_BG_LAYER_ATTACHMENT) {
		uint32_t value = *((uint32_t *) style->bytecode);

		advance_bytecode(style, sizeof(value));

		layer->attachment = (value == BACKGROUND_ATTACHMENT_FIXED) ?
				CSS_BACKGROUND_ATTACHMENT_FIXED :
				CSS_BACKGROUND_ATTACHMENT_SCROLL;
	}

	if (set & CSS_BG_LAYER_CLIP) {
		uint32_t value = *((uint32_t *) style->bytecode);

		advance_bytecode(style, sizeof(value));

		switch (value) {
		case BACKGROUND_CLIP_PADDING_BOX:
			layer->clip = CSS_BACKGROUND_CLIP_PADDING_BOX;
			break;
		case BACKGROUND_CLIP_CONTENT_BOX:
			layer->clip = CSS_BACKGROUND_CLIP_CONTENT_BOX;
			break;
		case BACKGROUND_CLIP_TEXT:
			layer->clip = CSS_BACKGROUND_CLIP_TEXT;
			break;
		default:
			layer->clip = CSS_BACKGROUND_CLIP_BORDER_BOX;
			break;
		}
	}

	return CSS_OK;
}

/**
 * Drop the payload of the fields \a fields names, leaving the rest of the
 * layer as it was.
 */
static void bg_layer_clear_fields(css_computed_bg_layer *layer,
		uint32_t fields)
{
	if (fields & CSS_BG_LAYER_IMAGE) {
		if (layer->image != NULL)
			lwc_string_unref(layer->image);
		layer->image = NULL;
		layer->image_type = 0;
		layer->gradient = 0;
	}

	layer->set &= (uint8_t) ~fields;
}

/**
 * Copy the fields \a fields names from \a src, where \a src has them.
 */
static void bg_layer_overlay(css_computed_bg_layer *dst,
		const css_computed_bg_layer *src, uint32_t fields)
{
	uint32_t have = fields & src->set;

	if (have & CSS_BG_LAYER_IMAGE) {
		dst->image_type = src->image_type;
		dst->gradient = src->gradient;
		dst->image = (src->image != NULL) ?
				lwc_string_ref(src->image) : NULL;
	}
	if (have & CSS_BG_LAYER_POSITION) {
		dst->position_a = src->position_a;
		dst->position_b = src->position_b;
		dst->position_unit_a = src->position_unit_a;
		dst->position_unit_b = src->position_unit_b;
	}
	if (have & CSS_BG_LAYER_SIZE) {
		dst->size_type = src->size_type;
		dst->size_a = src->size_a;
		dst->size_b = src->size_b;
		dst->size_unit_a = src->size_unit_a;
		dst->size_unit_b = src->size_unit_b;
	}
	if (have & CSS_BG_LAYER_REPEAT)
		dst->repeat = src->repeat;
	if (have & CSS_BG_LAYER_ATTACHMENT)
		dst->attachment = src->attachment;
	if (have & CSS_BG_LAYER_CLIP)
		dst->clip = src->clip;

	dst->set |= (uint8_t) have;
}

/**
 * Fold a declaration that speaks for only some of a layer's fields into the
 * layers already cascaded.
 *
 * `background-image: a, b` and `background-position: p, q` are separate
 * longhands that happen to share one internal property, so neither may take
 * the other's values off the layers with it. Only the fields the declaration
 * owns are replaced; the ones it does not name are kept, and a layer past the
 * end of its list simply loses those fields and falls back to layer 0.
 *
 * The image list is what fixes the layer count, so a declaration owning that
 * field truncates as well as overlays.
 *
 * \param state     Select state, holding the layers cascaded so far
 * \param incoming  This declaration's layers; consumed either way
 * \param n         Number of layers in \a incoming
 * \param fields    css_bg_layer_field_e bits the declaration owns
 * \param result    Out: the merged list, NULL if it came out empty
 * \return CSS_OK on success, appropriate error otherwise
 */
static css_error bg_layers_merge(css_select_state *state,
		css_computed_bg_layer *incoming, uint32_t n, uint32_t fields,
		css_computed_bg_layer **result)
{
	const css_computed_bg_layer *old = NULL;
	css_computed_bg_layer *out;
	uint32_t n_old, n_out, i;

	if (get_background_layers(state->computed, &old) !=
			CSS_BACKGROUND_LAYERS_SET)
		old = NULL;

	n_old = (uint32_t) bg_layers_len(old);

	n_out = (fields & CSS_BG_LAYER_IMAGE) ? n :
			((n > n_old) ? n : n_old);

	if (n_out == 0) {
		css__bg_layers_destroy(incoming);
		*result = NULL;
		return CSS_OK;
	}

	out = calloc(n_out + 1, sizeof(*out));
	if (out == NULL) {
		css__bg_layers_destroy(incoming);
		return CSS_NOMEM;
	}

	for (i = 0; i < n_out; i++) {
		if (i < n_old) {
			out[i] = old[i];
			if (out[i].image != NULL)
				out[i].image = lwc_string_ref(out[i].image);
			bg_layer_clear_fields(&out[i], fields);
		}

		if (i < n)
			bg_layer_overlay(&out[i], &incoming[i], fields);
	}

	css__bg_layers_destroy(incoming);

	*result = out;

	return CSS_OK;
}

css_error css__cascade_background_layers(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_BACKGROUND_LAYERS_INHERIT;
	css_computed_bg_layer *layers = NULL;
	uint32_t fields = 0;
	uint32_t n_layers = 0;

	if (hasFlagValue(opv) == false) {
		value = CSS_BACKGROUND_LAYERS_NONE;

		if (getValue(opv) == BACKGROUND_LAYERS_SET) {
			uint32_t n, i;

			fields = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(fields));

			n = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(n));

			if (n > 0) {
				layers = calloc(n + 1, sizeof(*layers));
				if (layers == NULL)
					return CSS_NOMEM;
			}

			for (i = 0; i < n; i++) {
				css_error error;

				error = bg_layer_read(style, state, &layers[i]);
				if (error != CSS_OK) {
					css__bg_layers_destroy(layers);
					return error;
				}
			}

			n_layers = n;
			if (n_layers > 0)
				value = CSS_BACKGROUND_LAYERS_SET;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv)) == false) {
		css__bg_layers_destroy(layers);
		return CSS_OK;
	}

	if (fields & BACKGROUND_LAYERS_MERGE) {
		css_error error;

		error = bg_layers_merge(state, layers, n_layers,
				fields & ~BACKGROUND_LAYERS_MERGE, &layers);
		if (error != CSS_OK)
			return error;

		value = (layers != NULL) ? CSS_BACKGROUND_LAYERS_SET :
				CSS_BACKGROUND_LAYERS_NONE;
	}

	return set_background_layers(state->computed, (uint8_t) value, layers);
}

css_error css__set_background_layers_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	/* Presentational hints never name a background layer. */
	return set_background_layers(style, hint->status, NULL);
}

css_error css__initial_background_layers(css_select_state *state)
{
	return set_background_layers(state->computed,
			CSS_BACKGROUND_LAYERS_NONE, NULL);
}

css_error css__copy_background_layers(
		const css_computed_style *from,
		css_computed_style *to)
{
	const css_computed_bg_layer *layers = NULL;
	uint8_t type = get_background_layers(from, &layers);
	css_computed_bg_layer *copy;

	if (from == to)
		return CSS_OK;

	if (type != CSS_BACKGROUND_LAYERS_SET)
		return set_background_layers(to, type, NULL);

	copy = bg_layers_dup(layers);
	if (copy == NULL)
		return CSS_NOMEM;

	return set_background_layers(to, type, copy);
}

css_error css__compose_background_layers(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	const css_computed_bg_layer *layers = NULL;
	uint8_t type = get_background_layers(child, &layers);

	return css__copy_background_layers(
			type == CSS_BACKGROUND_LAYERS_INHERIT ? parent : child,
			result);
}
