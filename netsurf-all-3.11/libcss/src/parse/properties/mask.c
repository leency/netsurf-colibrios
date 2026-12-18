/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* CSS Masking Module Level 1 -- the parse side.
 *
 * Section 7, "Mask Images": every mask longhand is a comma-separated list
 * with one entry per mask layer, layered exactly as CSS Backgrounds 3
 * section 2.3 layers backgrounds, and each longhand cascades on its own.
 * A layer's fields are matched up at use time by repeating each shorter
 * list to the length of mask-image (the render side does that).
 *
 *   mask-image       <mask-reference>#     none | <image> | url()
 *   mask-mode        <masking-mode>#       alpha | luminance | match-source
 *   mask-repeat      <repeat-style>#
 *   mask-position    <position>#
 *   mask-clip        [<geometry-box> | no-clip]#
 *   mask-origin      <geometry-box>#
 *   mask-size        <bg-size>#
 *   mask-composite   <compositing-operator>#   add | subtract | intersect
 *                                              | exclude
 *   mask             <mask-layer>#  (the shorthand, section 7.9)
 *
 * and section 5, `clip-path`: none | url() | <basic-shape> || <geometry-box>
 * (CSS Shapes 1: inset(), circle(), ellipse(), polygon(), path()).
 *
 * Bytecode. A list property's OPV carries MASK_LIST_SET, followed by the
 * item count and the items. Image, position and size items are encoded
 * exactly as the background layer fields are (value word plus its extra
 * words -- see select/properties/background_layers.c), so the same reader
 * decodes them; keyword items are one word each. `mask-image` keeps the
 * single-image CSS_PROP_MASK_IMAGE declaration too, for the fetch wiring
 * that reads it, and adds the full list as CSS_PROP_MASK_IMAGES.
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/* ---- helpers ------------------------------------------------------------ */

/**
 * Append a parsed single-value declaration's payload -- its value and the
 * words after the OPV -- as one list item.
 */
static css_error append_item(css_style *list, const css_style *tmp)
{
	css_error error;
	uint32_t i;

	if (tmp->used == 0)
		return CSS_INVALID;

	error = css__stylesheet_style_append(list, getValue(tmp->bytecode[0]));
	if (error != CSS_OK)
		return error;

	for (i = 1; i < tmp->used; i++) {
		error = css__stylesheet_style_append(list, tmp->bytecode[i]);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

typedef css_error (*item_parser)(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *tmp);

/**
 * Emit `op` as a list of `n` items whose payload is in `items`.
 */
static css_error emit_list(css_style *result, enum css_properties_e op,
		uint32_t n, const css_style *items)
{
	css_error error;
	uint32_t i;

	error = css__stylesheet_style_appendOPV(result, op, 0, MASK_LIST_SET);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_append(result, n);
	if (error != CSS_OK)
		return error;

	for (i = 0; i < items->used; i++) {
		error = css__stylesheet_style_append(result, items->bytecode[i]);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

/**
 * Parse `<item>#` for the list property `op`.
 *
 * A defaulting keyword (inherit, initial, unset, revert) is the whole value.
 */
static css_error parse_list(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op, item_parser parse)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_style *items = NULL, *tmp = NULL;
	uint32_t n = 0;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		enum flag_value flag = get_css_flag_value(c, token);

		if (flag != FLAG_VALUE__NONE) {
			parserutils_vector_iterate(vector, ctx);
			return css_stylesheet_style_flag_value(result, flag,
					op);
		}
	}

	error = css__stylesheet_style_create(c->sheet, &items);
	if (error != CSS_OK)
		return error;

	for (;;) {
		error = css__stylesheet_style_create(c->sheet, &tmp);
		if (error != CSS_OK)
			goto cleanup;

		consumeWhitespace(vector, ctx);

		error = parse(c, vector, ctx, tmp);
		if (error != CSS_OK)
			goto cleanup;

		error = append_item(items, tmp);
		if (error != CSS_OK)
			goto cleanup;

		css__stylesheet_style_destroy(tmp);
		tmp = NULL;
		n++;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, ',') == false)
			break;

		parserutils_vector_iterate(vector, ctx);
	}

	error = emit_list(result, op, n, items);

cleanup:
	if (tmp != NULL)
		css__stylesheet_style_destroy(tmp);
	css__stylesheet_style_destroy(items);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/** Match one keyword out of a table, emitting its index as the value. */
static css_error parse_keyword_item(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *tmp, const int *strings, const uint16_t *values,
		int n)
{
	const css_token *token;
	bool match;
	int i;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return CSS_INVALID;

	for (i = 0; i < n; i++) {
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[strings[i]], &match) == lwc_error_ok &&
				match) {
			parserutils_vector_iterate(vector, ctx);
			return css__stylesheet_style_appendOPV(tmp,
					CSS_PROP_MASK_MODE, 0, values[i]);
		}
	}

	return CSS_INVALID;
}

/* ---- the item grammars ---------------------------------------------------- */

static const int mode_strings[] = { ALPHA, LUMINANCE, MATCH_SOURCE };
static const uint16_t mode_values[] = { MASK_MODE_ALPHA, MASK_MODE_LUMINANCE,
		MASK_MODE_MATCH_SOURCE };

static const int composite_strings[] = { ADD, SUBTRACT, INTERSECT, EXCLUDE };
static const uint16_t composite_values[] = { MASK_COMPOSITE_ADD,
		MASK_COMPOSITE_SUBTRACT, MASK_COMPOSITE_INTERSECT,
		MASK_COMPOSITE_EXCLUDE };

/* <geometry-box> = <shape-box> | fill-box | stroke-box | view-box;
 * <shape-box> = content-box | padding-box | border-box | margin-box.
 * mask-clip adds no-clip, mask-origin does not take margin-box or no-clip. */
static const int box_strings[] = { CONTENT_BOX, PADDING_BOX, BORDER_BOX,
		MARGIN_BOX, FILL_BOX, STROKE_BOX, VIEW_BOX, NO_CLIP };
static const uint16_t box_values[] = { MASK_BOX_CONTENT, MASK_BOX_PADDING,
		MASK_BOX_BORDER, MASK_BOX_MARGIN, MASK_BOX_FILL,
		MASK_BOX_STROKE, MASK_BOX_VIEW, MASK_BOX_NO_CLIP };

static css_error parse_mode_item(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_style *tmp)
{
	return parse_keyword_item(c, vector, ctx, tmp, mode_strings,
			mode_values, 3);
}

static css_error parse_composite_item(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_style *tmp)
{
	return parse_keyword_item(c, vector, ctx, tmp, composite_strings,
			composite_values, 4);
}

static css_error parse_clip_item(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_style *tmp)
{
	return parse_keyword_item(c, vector, ctx, tmp, box_strings,
			box_values, 8);
}

static css_error parse_origin_item(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_style *tmp)
{
	/* Everything but margin-box and no-clip: the first three and the
	 * SVG boxes. */
	static const int strings[] = { CONTENT_BOX, PADDING_BOX, BORDER_BOX,
			FILL_BOX, STROKE_BOX, VIEW_BOX };
	static const uint16_t values[] = { MASK_BOX_CONTENT, MASK_BOX_PADDING,
			MASK_BOX_BORDER, MASK_BOX_FILL, MASK_BOX_STROKE,
			MASK_BOX_VIEW };

	return parse_keyword_item(c, vector, ctx, tmp, strings, values, 6);
}

/** none | <image>: the background-image item grammar, gradients included. */
static css_error parse_image_item(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_style *tmp)
{
	return css__parse_background_image_one(c, vector, ctx, tmp);
}

static css_error parse_repeat_item(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_style *tmp)
{
	const css_token *token = parserutils_vector_peek(vector, *ctx);

	/* The background parser accepts the defaulting keywords as a value;
	 * inside a list they are not one. */
	if (token != NULL && get_css_flag_value(c, token) != FLAG_VALUE__NONE)
		return CSS_INVALID;

	return css__parse_background_repeat(c, vector, ctx, tmp);
}

static css_error parse_position_item(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_style *tmp)
{
	const css_token *token = parserutils_vector_peek(vector, *ctx);

	if (token != NULL && get_css_flag_value(c, token) != FLAG_VALUE__NONE)
		return CSS_INVALID;

	return css__parse_background_position(c, vector, ctx, tmp);
}

static css_error parse_size_item(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_style *tmp)
{
	const css_token *token = parserutils_vector_peek(vector, *ctx);

	if (token != NULL && get_css_flag_value(c, token) != FLAG_VALUE__NONE)
		return CSS_INVALID;

	return css__parse_background_size(c, vector, ctx, tmp);
}

/* ---- the list longhands --------------------------------------------------- */

css_error css__parse_mask_images(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_list(c, vector, ctx, result, CSS_PROP_MASK_IMAGES,
			parse_image_item);
}

/**
 * mask-image: the list, plus the legacy single-image declaration the box
 * constructor's fetch path reads (first url() layer, or none).
 */
css_error css__parse_mask_image(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	int32_t scan;
	const css_token *token;
	css_style *list = NULL;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		enum flag_value flag = get_css_flag_value(c, token);

		if (flag != FLAG_VALUE__NONE) {
			parserutils_vector_iterate(vector, ctx);
			error = css_stylesheet_style_flag_value(result, flag,
					CSS_PROP_MASK_IMAGE);
			if (error != CSS_OK)
				return error;
			return css_stylesheet_style_flag_value(result, flag,
					CSS_PROP_MASK_IMAGES);
		}
	}

	error = css__stylesheet_style_create(c->sheet, &list);
	if (error != CSS_OK)
		return error;

	error = parse_list(c, vector, ctx, list, CSS_PROP_MASK_IMAGES,
			parse_image_item);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(list);
		*ctx = orig_ctx;
		return error;
	}

	/* The legacy single image: the first url() in the list, read from
	 * the tokens again. */
	scan = orig_ctx;
	while (scan < *ctx) {
		token = parserutils_vector_peek(vector, scan);
		if (token == NULL)
			break;
		if (token->type == CSS_TOKEN_URI)
			break;
		scan++;
	}

	if (token != NULL && scan < *ctx && token->type == CSS_TOKEN_URI) {
		lwc_string *uri = NULL;
		uint32_t snumber;

		error = c->sheet->resolve(c->sheet->resolve_pw, c->sheet->url,
				token->idata, &uri);
		if (error == CSS_OK)
			error = css__stylesheet_string_add(c->sheet, uri,
					&snumber);
		if (error == CSS_OK)
			error = css__stylesheet_style_appendOPV(result,
					CSS_PROP_MASK_IMAGE, 0, MASK_IMAGE_URI);
		if (error == CSS_OK)
			error = css__stylesheet_style_append(result, snumber);
	} else {
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_MASK_IMAGE, 0, MASK_IMAGE_NONE);
	}

	if (error == CSS_OK)
		error = css__stylesheet_merge_style(result, list);

	css__stylesheet_style_destroy(list);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

#define LIST_LONGHAND(ident, OP, item)					\
css_error css__parse_##ident(css_language *c,				\
		const parserutils_vector *vector, int32_t *ctx,		\
		css_style *result)						\
{									\
	return parse_list(c, vector, ctx, result, OP, item);		\
}

LIST_LONGHAND(mask_mode, CSS_PROP_MASK_MODE, parse_mode_item)
LIST_LONGHAND(mask_repeat, CSS_PROP_MASK_REPEAT, parse_repeat_item)
LIST_LONGHAND(mask_position, CSS_PROP_MASK_POSITION, parse_position_item)
LIST_LONGHAND(mask_clip, CSS_PROP_MASK_CLIP, parse_clip_item)
LIST_LONGHAND(mask_origin, CSS_PROP_MASK_ORIGIN, parse_origin_item)
LIST_LONGHAND(mask_size, CSS_PROP_MASK_SIZE, parse_size_item)
LIST_LONGHAND(mask_composite, CSS_PROP_MASK_COMPOSITE, parse_composite_item)

/* ---- the `mask` shorthand -------------------------------------------------- */

struct mask_layer {
	css_style *image, *position, *size, *repeat, *box1, *box2,
		*composite, *mode;
	int boxes;
};

static void mask_layer_destroy(struct mask_layer *l)
{
	css__stylesheet_style_destroy(l->image);
	css__stylesheet_style_destroy(l->position);
	css__stylesheet_style_destroy(l->size);
	css__stylesheet_style_destroy(l->repeat);
	css__stylesheet_style_destroy(l->box1);
	css__stylesheet_style_destroy(l->box2);
	css__stylesheet_style_destroy(l->composite);
	css__stylesheet_style_destroy(l->mode);
	memset(l, 0, sizeof(*l));
}

/**
 * One <mask-layer>: the components in any order, each at most once
 * (section 7.9). The first <geometry-box> is mask-origin; a second, or
 * `no-clip`, is mask-clip; one box alone sets both.
 */
static css_error parse_mask_layer(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		struct mask_layer *l)
{
	const css_token *token;
	css_error error;
	int prev_ctx;
	int found = 0;

	memset(l, 0, sizeof(*l));

	do {
		css_style *tmp;

		prev_ctx = *ctx;
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, ',') ||
				tokenIsChar(token, '!'))
			break;
		if (get_css_flag_value(c, token) != FLAG_VALUE__NONE)
			return CSS_INVALID;

		error = css__stylesheet_style_create(c->sheet, &tmp);
		if (error != CSS_OK)
			return error;

		if (l->image == NULL &&
				parse_image_item(c, vector, ctx, tmp) == CSS_OK) {
			l->image = tmp;
		} else if (l->position == NULL &&
				parse_position_item(c, vector, ctx, tmp) ==
					CSS_OK) {
			l->position = tmp;
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
			if (token != NULL && tokenIsChar(token, '/')) {
				parserutils_vector_iterate(vector, ctx);
				consumeWhitespace(vector, ctx);
				error = css__stylesheet_style_create(c->sheet,
						&l->size);
				if (error != CSS_OK)
					return error;
				error = parse_size_item(c, vector, ctx, l->size);
				if (error != CSS_OK)
					return CSS_INVALID;
			}
		} else if (l->repeat == NULL &&
				parse_repeat_item(c, vector, ctx, tmp) == CSS_OK) {
			l->repeat = tmp;
		} else if (l->boxes == 0 &&
				parse_origin_item(c, vector, ctx, tmp) == CSS_OK) {
			l->box1 = tmp;
			l->boxes = 1;
		} else if (l->boxes == 1 &&
				parse_clip_item(c, vector, ctx, tmp) == CSS_OK) {
			l->box2 = tmp;
			l->boxes = 2;
		} else if (l->boxes == 0 &&
				parse_clip_item(c, vector, ctx, tmp) == CSS_OK) {
			/* `no-clip` alone: clip only, origin default. */
			l->box2 = tmp;
			l->boxes = 2;
		} else if (l->composite == NULL &&
				parse_composite_item(c, vector, ctx, tmp) ==
					CSS_OK) {
			l->composite = tmp;
		} else if (l->mode == NULL &&
				parse_mode_item(c, vector, ctx, tmp) == CSS_OK) {
			l->mode = tmp;
		} else {
			css__stylesheet_style_destroy(tmp);
			return CSS_INVALID;
		}

		found++;
	} while (*ctx != prev_ctx);

	return found > 0 ? CSS_OK : CSS_INVALID;
}

/** Emit one component's item, or its initial value when it was not given. */
static css_error layer_item(css_style *items, const css_style *given,
		uint16_t initial, const css_code_t *initial_words, int n_words)
{
	css_error error;
	int i;

	if (given != NULL)
		return append_item(items, given);

	error = css__stylesheet_style_append(items, initial);
	if (error != CSS_OK)
		return error;

	for (i = 0; i < n_words; i++) {
		error = css__stylesheet_style_append(items, initial_words[i]);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

css_error css__parse_mask(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	enum { MAX_LAYERS = 16, N_LISTS = 8 };
	static const enum css_properties_e ops[N_LISTS] = {
		CSS_PROP_MASK_IMAGES, CSS_PROP_MASK_POSITION,
		CSS_PROP_MASK_SIZE, CSS_PROP_MASK_REPEAT,
		CSS_PROP_MASK_ORIGIN, CSS_PROP_MASK_CLIP,
		CSS_PROP_MASK_COMPOSITE, CSS_PROP_MASK_MODE
	};
	int32_t orig_ctx = *ctx;
	const css_token *token;
	struct mask_layer layers[MAX_LAYERS];
	css_style *lists[N_LISTS];
	int n = 0, i, k;
	css_error error;
	bool first_uri_done = false;

	memset(layers, 0, sizeof(layers));
	memset(lists, 0, sizeof(lists));

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		enum flag_value flag = get_css_flag_value(c, token);

		if (flag != FLAG_VALUE__NONE) {
			parserutils_vector_iterate(vector, ctx);
			error = css_stylesheet_style_flag_value(result, flag,
					CSS_PROP_MASK_IMAGE);
			for (k = 0; k < N_LISTS && error == CSS_OK; k++)
				error = css_stylesheet_style_flag_value(result,
						flag, ops[k]);
			return error;
		}
	}

	/* Parse the layers. */
	for (;;) {
		if (n == MAX_LAYERS) {
			error = CSS_INVALID;
			goto cleanup;
		}

		error = parse_mask_layer(c, vector, ctx, &layers[n]);
		if (error != CSS_OK)
			goto cleanup;
		n++;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, ',') == false)
			break;
		parserutils_vector_iterate(vector, ctx);
	}

	/* Build the eight lists. */
	for (k = 0; k < N_LISTS; k++) {
		error = css__stylesheet_style_create(c->sheet, &lists[k]);
		if (error != CSS_OK)
			goto cleanup;
	}

	for (i = 0; i < n && error == CSS_OK; i++) {
		const struct mask_layer *l = &layers[i];
		/* position 0% 0%: HORZ_LEFT | VERT_TOP carry no words. */
		static const css_code_t none_words[1] = { 0 };

		error = layer_item(lists[0], l->image, BACKGROUND_IMAGE_NONE,
				none_words, 0);
		if (error == CSS_OK)
			error = layer_item(lists[1], l->position,
					BACKGROUND_POSITION_HORZ_LEFT |
					BACKGROUND_POSITION_VERT_TOP,
					none_words, 0);
		if (error == CSS_OK)
			error = layer_item(lists[2], l->size,
					BACKGROUND_SIZE_AUTO, none_words, 0);
		if (error == CSS_OK)
			error = layer_item(lists[3], l->repeat,
					BACKGROUND_REPEAT_REPEAT, none_words, 0);
		if (error == CSS_OK)
			error = layer_item(lists[4], l->box1, MASK_BOX_BORDER,
					none_words, 0);
		if (error == CSS_OK)
			error = layer_item(lists[5],
					l->box2 != NULL ? l->box2 : l->box1,
					MASK_BOX_BORDER, none_words, 0);
		if (error == CSS_OK)
			error = layer_item(lists[6], l->composite,
					MASK_COMPOSITE_ADD, none_words, 0);
		if (error == CSS_OK)
			error = layer_item(lists[7], l->mode,
					MASK_MODE_MATCH_SOURCE, none_words, 0);
	}
	if (error != CSS_OK)
		goto cleanup;

	/* The legacy single image for the fetch path: the first url() layer. */
	for (i = 0; i < n; i++) {
		const css_style *img = layers[i].image;

		if (img != NULL && img->used >= 2 &&
				getValue(img->bytecode[0]) ==
					BACKGROUND_IMAGE_URI) {
			error = css__stylesheet_style_appendOPV(result,
					CSS_PROP_MASK_IMAGE, 0, MASK_IMAGE_URI);
			if (error == CSS_OK)
				error = css__stylesheet_style_append(result,
						img->bytecode[1]);
			first_uri_done = true;
			break;
		}
	}
	if (error == CSS_OK && first_uri_done == false)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_MASK_IMAGE, 0, MASK_IMAGE_NONE);

	for (k = 0; k < N_LISTS && error == CSS_OK; k++)
		error = emit_list(result, ops[k], (uint32_t) n, lists[k]);

cleanup:
	for (i = 0; i < MAX_LAYERS; i++)
		mask_layer_destroy(&layers[i]);
	for (k = 0; k < N_LISTS; k++)
		if (lists[k] != NULL)
			css__stylesheet_style_destroy(lists[k]);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/* ---- clip-path -------------------------------------------------------------- */

/**
 * A <length-percentage>, appended as length + unit.
 */
static css_error parse_lp(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_style *out, bool allow_negative)
{
	css_fixed length = 0;
	uint32_t unit = 0;
	css_error error;

	error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX, &length,
			&unit);
	if (error != CSS_OK)
		return error;

	if ((unit & (UNIT_LENGTH | UNIT_PCT)) == 0)
		return CSS_INVALID;
	if (allow_negative == false && length < 0)
		return CSS_INVALID;

	return css__stylesheet_style_vappend(out, 2, length, unit);
}

/**
 * `[at <position>]?`, appended in the background-position encoding
 * (value word + words); the default is `center`.
 */
static css_error parse_shape_position(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_style *out)
{
	const css_token *token;
	bool match;

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);

	if (token != NULL && token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[AT], &match) == lwc_error_ok && match) {
		css_style *tmp;
		css_error error;

		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);

		error = css__stylesheet_style_create(c->sheet, &tmp);
		if (error != CSS_OK)
			return error;

		error = css__parse_background_position(c, vector, ctx, tmp);
		if (error == CSS_OK)
			error = append_item(out, tmp);

		css__stylesheet_style_destroy(tmp);

		return error;
	}

	return css__stylesheet_style_append(out,
			BACKGROUND_POSITION_HORZ_CENTER |
			BACKGROUND_POSITION_VERT_CENTER);
}

/**
 * <shape-radius> = <length-percentage [0,inf]> | closest-side | farthest-side
 * Appended as kind (CLIP_RADIUS_*) + length + unit.
 */
static css_error parse_shape_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_style *out,
		bool required)
{
	const css_token *token;
	bool match;
	css_error error;

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);

	if (token != NULL && token->type == CSS_TOKEN_IDENT) {
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[CLOSEST_SIDE], &match) ==
				lwc_error_ok && match) {
			parserutils_vector_iterate(vector, ctx);
			return css__stylesheet_style_vappend(out, 3,
					CLIP_RADIUS_CLOSEST_SIDE, 0, 0);
		}
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[FARTHEST_SIDE], &match) ==
				lwc_error_ok && match) {
			parserutils_vector_iterate(vector, ctx);
			return css__stylesheet_style_vappend(out, 3,
					CLIP_RADIUS_FARTHEST_SIDE, 0, 0);
		}
		if (required == false)
			return css__stylesheet_style_vappend(out, 3,
					CLIP_RADIUS_CLOSEST_SIDE, 0, 0);
		return CSS_INVALID;
	}

	if (token == NULL || token->type == CSS_TOKEN_CHAR) {
		if (required == false)
			return css__stylesheet_style_vappend(out, 3,
					CLIP_RADIUS_CLOSEST_SIDE, 0, 0);
		return CSS_INVALID;
	}

	error = css__stylesheet_style_append(out, CLIP_RADIUS_LENGTH);
	if (error != CSS_OK)
		return error;

	return parse_lp(c, vector, ctx, out, false);
}

/**
 * inset( <length-percentage>{1,4} [ round <'border-radius'> ]? )
 * Appended as four insets (TRBL, length + unit each) and eight radius
 * words (tl tr br bl, horizontal + vertical each, length + unit): 24.
 */
static css_error parse_inset(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_style *out)
{
	css_fixed v[4];
	uint32_t u[4];
	int n = 0, i;
	const css_token *token;
	bool match;
	css_error error;
	static const int expand[4][4] = {
		{ 0, 0, 0, 0 }, { 0, 1, 0, 1 }, { 0, 1, 2, 1 }, { 0, 1, 2, 3 }
	};

	while (n < 4) {
		css_fixed length = 0;
		uint32_t unit = 0;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || token->type == CSS_TOKEN_IDENT ||
				tokenIsChar(token, ')'))
			break;

		error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
				&length, &unit);
		if (error != CSS_OK)
			return CSS_INVALID;
		if ((unit & (UNIT_LENGTH | UNIT_PCT)) == 0)
			return CSS_INVALID;

		v[n] = length;
		u[n] = unit;
		n++;
	}

	if (n == 0)
		return CSS_INVALID;

	for (i = 0; i < 4; i++) {
		error = css__stylesheet_style_vappend(out, 2,
				v[expand[n - 1][i]], u[expand[n - 1][i]]);
		if (error != CSS_OK)
			return error;
	}

	/* [ round <'border-radius'> ]? */
	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);
	if (token != NULL && token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[ROUND], &match) == lwc_error_ok &&
			match) {
		css_style *tmp;
		uint32_t k;

		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);

		error = css__stylesheet_style_create(c->sheet, &tmp);
		if (error != CSS_OK)
			return error;

		/* The border-radius shorthand emits the four corners in
		 * tl, tr, br, bl order as OPV + h + hu + v + vu each. */
		error = css__parse_border_radius(c, vector, ctx, tmp);
		if (error != CSS_OK || tmp->used != 4 * 5) {
			css__stylesheet_style_destroy(tmp);
			return CSS_INVALID;
		}

		for (k = 0; k < 4 && error == CSS_OK; k++)
			error = css__stylesheet_style_vappend(out, 4,
					tmp->bytecode[k * 5 + 1],
					tmp->bytecode[k * 5 + 2],
					tmp->bytecode[k * 5 + 3],
					tmp->bytecode[k * 5 + 4]);

		css__stylesheet_style_destroy(tmp);

		return error;
	}

	for (i = 0; i < 8; i++) {
		error = css__stylesheet_style_vappend(out, 2, 0, UNIT_PX);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

/**
 * polygon( [<fill-rule>,]? [<length-percentage> <length-percentage>]# )
 * Appended as fill rule, point count, then the points (length + unit each).
 */
static css_error parse_polygon(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_style *out)
{
	const css_token *token;
	bool match;
	uint32_t rule = CLIP_FILL_NONZERO;
	css_style *pts;
	uint32_t n = 0;
	css_error error;

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);
	if (token != NULL && token->type == CSS_TOKEN_IDENT) {
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[EVENODD], &match) == lwc_error_ok &&
				match) {
			rule = CLIP_FILL_EVENODD;
		} else if (lwc_string_caseless_isequal(token->idata,
				c->strings[NONZERO], &match) != lwc_error_ok ||
				match == false) {
			return CSS_INVALID;
		}
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, ',') == false)
			return CSS_INVALID;
		parserutils_vector_iterate(vector, ctx);
	}

	error = css__stylesheet_style_create(c->sheet, &pts);
	if (error != CSS_OK)
		return error;

	for (;;) {
		consumeWhitespace(vector, ctx);
		error = parse_lp(c, vector, ctx, pts, true);
		if (error != CSS_OK)
			break;
		consumeWhitespace(vector, ctx);
		error = parse_lp(c, vector, ctx, pts, true);
		if (error != CSS_OK)
			break;
		n++;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, ',') == false)
			break;
		parserutils_vector_iterate(vector, ctx);
	}

	if (error == CSS_OK && n == 0)
		error = CSS_INVALID;

	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(out, 2, rule, n);
	if (error == CSS_OK) {
		uint32_t i;

		for (i = 0; i < pts->used && error == CSS_OK; i++)
			error = css__stylesheet_style_append(out,
					pts->bytecode[i]);
	}

	css__stylesheet_style_destroy(pts);

	return error;
}

/**
 * path( [<fill-rule>,]? <string> ): fill rule, then the string's index.
 */
static css_error parse_path(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_style *out)
{
	const css_token *token;
	bool match;
	uint32_t rule = CLIP_FILL_NONZERO;
	uint32_t snumber;
	css_error error;

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);
	if (token != NULL && token->type == CSS_TOKEN_IDENT) {
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[EVENODD], &match) == lwc_error_ok &&
				match) {
			rule = CLIP_FILL_EVENODD;
		} else if (lwc_string_caseless_isequal(token->idata,
				c->strings[NONZERO], &match) != lwc_error_ok ||
				match == false) {
			return CSS_INVALID;
		}
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, ',') == false)
			return CSS_INVALID;
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
	}

	if (token == NULL || token->type != CSS_TOKEN_STRING)
		return CSS_INVALID;

	error = css__stylesheet_string_add(c->sheet,
			lwc_string_ref(token->idata), &snumber);
	if (error != CSS_OK)
		return error;
	parserutils_vector_iterate(vector, ctx);

	return css__stylesheet_style_vappend(out, 2, rule, snumber);
}

/** Expect the closing parenthesis of a shape function. */
static css_error expect_close(const parserutils_vector *vector, int32_t *ctx)
{
	const css_token *token;

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || tokenIsChar(token, ')') == false)
		return CSS_INVALID;

	return CSS_OK;
}

css_error css__parse_clip_path(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_style *shape = NULL;
	uint16_t value = CLIP_PATH_NONE;
	uint32_t box = MASK_BOX_NONE;
	bool match;
	css_error error;
	bool have_shape = false;
	int prev_ctx;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		enum flag_value flag = get_css_flag_value(c, token);

		if (flag != FLAG_VALUE__NONE) {
			parserutils_vector_iterate(vector, ctx);
			return css_stylesheet_style_flag_value(result, flag,
					CSS_PROP_CLIP_PATH);
		}

		if (lwc_string_caseless_isequal(token->idata,
				c->strings[NONE], &match) == lwc_error_ok &&
				match) {
			parserutils_vector_iterate(vector, ctx);
			return css__stylesheet_style_appendOPV(result,
					CSS_PROP_CLIP_PATH, 0, CLIP_PATH_NONE);
		}
	}

	if (token->type == CSS_TOKEN_URI) {
		lwc_string *uri = NULL;
		uint32_t snumber;

		error = c->sheet->resolve(c->sheet->resolve_pw, c->sheet->url,
				token->idata, &uri);
		if (error != CSS_OK)
			return error;
		error = css__stylesheet_string_add(c->sheet, uri, &snumber);
		if (error != CSS_OK)
			return error;
		parserutils_vector_iterate(vector, ctx);

		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_CLIP_PATH, 0, CLIP_PATH_URI);
		if (error == CSS_OK)
			error = css__stylesheet_style_append(result, snumber);
		return error;
	}

	error = css__stylesheet_style_create(c->sheet, &shape);
	if (error != CSS_OK)
		return error;

	/* <basic-shape> || <geometry-box>, either order, each at most once. */
	do {
		prev_ctx = *ctx;
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, '!'))
			break;

		if (token->type == CSS_TOKEN_FUNCTION && have_shape == false) {
			parserutils_vector_iterate(vector, ctx);

			if (lwc_string_caseless_isequal(token->idata,
					c->strings[INSET], &match) ==
					lwc_error_ok && match) {
				value = CLIP_PATH_INSET;
				error = parse_inset(c, vector, ctx, shape);
			} else if (lwc_string_caseless_isequal(token->idata,
					c->strings[CIRCLE], &match) ==
					lwc_error_ok && match) {
				value = CLIP_PATH_CIRCLE;
				error = parse_shape_radius(c, vector, ctx, shape,
						false);
				if (error == CSS_OK)
					error = parse_shape_position(c, vector,
							ctx, shape);
			} else if (lwc_string_caseless_isequal(token->idata,
					c->strings[ELLIPSE], &match) ==
					lwc_error_ok && match) {
				value = CLIP_PATH_ELLIPSE;
				error = parse_shape_radius(c, vector, ctx, shape,
						false);
				if (error == CSS_OK) {
					/* Two radii or none: a lone second
					 * keyword defaults like the first. */
					error = parse_shape_radius(c, vector,
							ctx, shape, false);
				}
				if (error == CSS_OK)
					error = parse_shape_position(c, vector,
							ctx, shape);
			} else if (lwc_string_caseless_isequal(token->idata,
					c->strings[POLYGON], &match) ==
					lwc_error_ok && match) {
				value = CLIP_PATH_POLYGON;
				error = parse_polygon(c, vector, ctx, shape);
			} else if (lwc_string_caseless_isequal(token->idata,
					c->strings[PATH], &match) ==
					lwc_error_ok && match) {
				value = CLIP_PATH_PATH;
				error = parse_path(c, vector, ctx, shape);
			} else {
				error = CSS_INVALID;
			}

			if (error == CSS_OK)
				error = expect_close(vector, ctx);
			if (error != CSS_OK)
				goto cleanup;

			have_shape = true;
		} else if (token->type == CSS_TOKEN_IDENT &&
				box == MASK_BOX_NONE) {
			int i;

			for (i = 0; i < 7; i++) {
				if (lwc_string_caseless_isequal(token->idata,
						c->strings[box_strings[i]],
						&match) == lwc_error_ok &&
						match) {
					box = box_values[i];
					break;
				}
			}
			if (i == 7) {
				error = CSS_INVALID;
				goto cleanup;
			}
			parserutils_vector_iterate(vector, ctx);
		} else {
			error = CSS_INVALID;
			goto cleanup;
		}
	} while (*ctx != prev_ctx);

	if (have_shape == false && box == MASK_BOX_NONE) {
		error = CSS_INVALID;
		goto cleanup;
	}

	if (have_shape == false)
		value = CLIP_PATH_BOX;

	error = css__stylesheet_style_appendOPV(result, CSS_PROP_CLIP_PATH, 0,
			value);
	if (error == CSS_OK)
		error = css__stylesheet_style_append(result, box);
	if (error == CSS_OK) {
		uint32_t i;

		for (i = 0; i < shape->used && error == CSS_OK; i++)
			error = css__stylesheet_style_append(result,
					shape->bytecode[i]);
	}

cleanup:
	css__stylesheet_style_destroy(shape);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}
