/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 */

/**
 * \file
 * border-image and its five longhands (CSS Backgrounds 3 section 6).
 *
 * The shorthand is `<'border-image-source'> || <'border-image-slice'> [ /
 * <'border-image-width'> | / <'border-image-width'>? / <'border-image-outset'>
 * ]? || <'border-image-repeat'>`. Every longhand is stored (the rare block,
 * select/properties/border_image.c); the shorthand additionally keeps the
 * gradient index that the renderer paints across the border box, under the
 * CSS_PROP_BORDER_IMAGE opcode it always used.
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "gradient.h"
#include "parse/properties/utils.h"

static bool is_ident(css_language *c, const css_token *token, int string)
{
	bool match;

	return token != NULL && token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[string], &match) == lwc_error_ok &&
			match;
}

static css_error parse_flag(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op)
{
	const css_token *token = parserutils_vector_peek(vector, *ctx);
	enum flag_value flag_value;

	if (token == NULL)
		return CSS_INVALID;
	flag_value = get_css_flag_value(c, token);
	if (flag_value == FLAG_VALUE__NONE)
		return CSS_INVALID;
	parserutils_vector_iterate(vector, ctx);
	return css_stylesheet_style_flag_value(result, flag_value, op);
}

static bool at_end(const parserutils_vector *vector, int32_t ctx)
{
	const css_token *token;

	consumeWhitespace(vector, &ctx);
	token = parserutils_vector_peek(vector, ctx);
	return token == NULL || tokenIsChar(token, '!');
}

static bool parse_number(const css_token *token, css_fixed *out)
{
	size_t consumed = 0;

	if (token == NULL || token->type != CSS_TOKEN_NUMBER)
		return false;
	*out = css__number_from_lwc_string(token->idata, false, &consumed);
	return consumed == lwc_string_length(token->idata);
}

static bool parse_percentage(const css_token *token, css_fixed *out)
{
	size_t consumed = 0;

	if (token == NULL || token->type != CSS_TOKEN_PERCENTAGE)
		return false;
	*out = css__number_from_lwc_string(token->idata, false, &consumed);
	return consumed == lwc_string_length(token->idata);
}

/* The four sides from 1-4 values, CSS 2.1 8.3 style. */
static void spread4(css_fixed *v, uint8_t *k, int n)
{
	if (n < 2) { v[1] = v[0]; k[1] = k[0]; }
	if (n < 3) { v[2] = v[0]; k[2] = k[0]; }
	if (n < 4) { v[3] = v[1]; k[3] = k[1]; }
}

/* ---- the longhand values --------------------------------------------------
 *
 * Each parse_*_value() reads one longhand's value from the vector into a
 * struct, leaving ctx after it (or untouched on failure); each emit_*()
 * writes the struct as that longhand's bytecode. The shorthand reads the
 * same structs and emits them all.
 */

struct bi_source {
	uint16_t kind;		/* op_border_image_source */
	uint32_t word;		/* string index or gradient index */
};

struct bi_slice {
	css_fixed v[4];
	uint8_t pct[4];
	bool fill;
};

struct bi_width {
	css_fixed v[4];
	uint32_t unit[4];
	uint8_t kind[4];	/* css_border_image_width_kind_e */
};

struct bi_outset {
	css_fixed v[4];
	uint32_t unit[4];
	uint8_t number[4];
};

struct bi_repeat {
	uint8_t h, v;		/* css_border_image_repeat_value_e */
};

static css_error parse_source_value(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		struct bi_source *out)
{
	int32_t orig_ctx = *ctx;
	const css_token *token = parserutils_vector_peek(vector, *ctx);
	bool repeating = false;
	css_error error;

	if (token == NULL)
		return CSS_INVALID;
	if (is_ident(c, token, NONE)) {
		parserutils_vector_iterate(vector, ctx);
		out->kind = BORDER_IMAGE_SOURCE_NONE;
		out->word = 0;
		return CSS_OK;
	}
	if (token->type == CSS_TOKEN_URI) {
		lwc_string *uri = NULL;

		parserutils_vector_iterate(vector, ctx);
		error = c->sheet->resolve(c->sheet->resolve_pw, c->sheet->url,
				token->idata, &uri);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
		error = css__stylesheet_string_add(c->sheet, uri, &out->word);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
		out->kind = BORDER_IMAGE_SOURCE_URI;
		return CSS_OK;
	}
	if (css__gradient_is_function(token, &repeating)) {
		error = css__parse_gradient(c, vector, ctx, &out->word);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
		out->kind = BORDER_IMAGE_SOURCE_GRADIENT;
		return CSS_OK;
	}
	return CSS_INVALID;
}

/* [<number [0,inf]> | <percentage [0,inf]>]{1,4} && fill? */
static css_error parse_slice_value(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		struct bi_slice *out)
{
	int32_t orig_ctx = *ctx;
	int n = 0;

	memset(out, 0, sizeof(*out));
	for (;;) {
		const css_token *token;
		css_fixed v;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL)
			break;
		if (is_ident(c, token, FILL)) {
			if (out->fill)
				break;
			out->fill = true;
			parserutils_vector_iterate(vector, ctx);
			continue;
		}
		if (n == 4)
			break;
		if (parse_number(token, &v)) {
			out->pct[n] = 0;
		} else if (parse_percentage(token, &v)) {
			out->pct[n] = 1;
		} else {
			break;
		}
		if (v < 0)
			break;
		parserutils_vector_iterate(vector, ctx);
		out->v[n++] = v;
	}
	if (n == 0) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}
	spread4(out->v, out->pct, n);
	return CSS_OK;
}

/* [ <length-percentage [0,inf]> | <number [0,inf]> | auto ]{1,4} */
static css_error parse_width_value(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		struct bi_width *out)
{
	int32_t orig_ctx = *ctx;
	int n = 0;

	memset(out, 0, sizeof(*out));
	while (n < 4) {
		const css_token *token;
		css_fixed v;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL)
			break;
		if (is_ident(c, token, AUTO)) {
			parserutils_vector_iterate(vector, ctx);
			out->kind[n] = CSS_BORDER_IMAGE_WIDTH_AUTO;
			out->unit[n] = UNIT_PX;
		} else if (parse_number(token, &v)) {
			if (v < 0)
				break;
			parserutils_vector_iterate(vector, ctx);
			out->kind[n] = CSS_BORDER_IMAGE_WIDTH_NUMBER;
			out->v[n] = v;
			out->unit[n] = UNIT_PX;
		} else {
			int32_t save = *ctx;
			uint32_t unit = 0;

			if (css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
					&v, &unit) != CSS_OK) {
				*ctx = save;
				break;
			}
			if (((unit & UNIT_LENGTH) == 0 && unit != UNIT_PCT) ||
					v < 0) {
				*ctx = save;
				break;
			}
			out->kind[n] = CSS_BORDER_IMAGE_WIDTH_LENGTH;
			out->v[n] = v;
			out->unit[n] = unit;
		}
		n++;
	}
	if (n == 0) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}
	spread4(out->v, out->kind, n);
	if (n < 2) out->unit[1] = out->unit[0];
	if (n < 3) out->unit[2] = out->unit[0];
	if (n < 4) out->unit[3] = out->unit[1];
	return CSS_OK;
}

/* [ <length [0,inf]> | <number [0,inf]> ]{1,4} */
static css_error parse_outset_value(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		struct bi_outset *out)
{
	int32_t orig_ctx = *ctx;
	int n = 0;

	memset(out, 0, sizeof(*out));
	while (n < 4) {
		const css_token *token;
		css_fixed v;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL)
			break;
		if (parse_number(token, &v)) {
			if (v < 0)
				break;
			parserutils_vector_iterate(vector, ctx);
			out->number[n] = 1;
			out->v[n] = v;
			out->unit[n] = UNIT_PX;
		} else {
			int32_t save = *ctx;
			uint32_t unit = 0;

			if (css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
					&v, &unit) != CSS_OK) {
				*ctx = save;
				break;
			}
			if ((unit & UNIT_LENGTH) == 0 || v < 0) {
				*ctx = save;
				break;
			}
			out->number[n] = 0;
			out->v[n] = v;
			out->unit[n] = unit;
		}
		n++;
	}
	if (n == 0) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}
	spread4(out->v, out->number, n);
	if (n < 2) out->unit[1] = out->unit[0];
	if (n < 3) out->unit[2] = out->unit[0];
	if (n < 4) out->unit[3] = out->unit[1];
	return CSS_OK;
}

static bool repeat_keyword(css_language *c, const css_token *token,
		uint8_t *out)
{
	if (is_ident(c, token, STRETCH))
		*out = CSS_BORDER_IMAGE_REPEAT_STRETCH;
	else if (is_ident(c, token, REPEAT))
		*out = CSS_BORDER_IMAGE_REPEAT_REPEAT;
	else if (is_ident(c, token, ROUND))
		*out = CSS_BORDER_IMAGE_REPEAT_ROUND;
	else if (is_ident(c, token, SPACE))
		*out = CSS_BORDER_IMAGE_REPEAT_SPACE;
	else
		return false;
	return true;
}

/* [ stretch | repeat | round | space ]{1,2} */
static css_error parse_repeat_value(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		struct bi_repeat *out)
{
	const css_token *token;

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);
	if (!repeat_keyword(c, token, &out->h))
		return CSS_INVALID;
	parserutils_vector_iterate(vector, ctx);
	out->v = out->h;
	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);
	if (repeat_keyword(c, token, &out->v))
		parserutils_vector_iterate(vector, ctx);
	return CSS_OK;
}

/* ---- emitters ------------------------------------------------------------- */

static css_error emit_source(css_style *result, const struct bi_source *s)
{
	css_error error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_BORDER_IMAGE_SOURCE, 0, s->kind);

	if (error == CSS_OK && s->kind != BORDER_IMAGE_SOURCE_NONE)
		error = css__stylesheet_style_append(result, s->word);
	return error;
}

static css_error emit_slice(css_style *result, const struct bi_slice *s)
{
	css_error error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_BORDER_IMAGE_SLICE, 0,
			(uint16_t) (BORDER_IMAGE_SLICE_SET |
				(s->fill ? BORDER_IMAGE_SLICE_FILL : 0)));
	int i;

	for (i = 0; error == CSS_OK && i < 4; i++)
		error = css__stylesheet_style_vappend(result, 2, s->v[i],
				(uint32_t) s->pct[i]);
	return error;
}

static css_error emit_width(css_style *result, const struct bi_width *w)
{
	css_error error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_BORDER_IMAGE_WIDTH, 0, BORDER_IMAGE_WIDTH_SET);
	int i;

	for (i = 0; error == CSS_OK && i < 4; i++)
		error = css__stylesheet_style_vappend(result, 3,
				(uint32_t) w->kind[i], w->v[i], w->unit[i]);
	return error;
}

static css_error emit_outset(css_style *result, const struct bi_outset *o)
{
	css_error error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_BORDER_IMAGE_OUTSET, 0, BORDER_IMAGE_OUTSET_SET);
	int i;

	for (i = 0; error == CSS_OK && i < 4; i++)
		error = css__stylesheet_style_vappend(result, 3,
				(uint32_t) o->number[i], o->v[i], o->unit[i]);
	return error;
}

static css_error emit_repeat(css_style *result, const struct bi_repeat *r)
{
	return css__stylesheet_style_appendOPV(result,
			CSS_PROP_BORDER_IMAGE_REPEAT, 0,
			(uint16_t) (r->h | (r->v << 2)));
}

/* The renderer's gradient slot: the shorthand's own opcode. */
static css_error emit_gradient(css_style *result, const struct bi_source *s)
{
	css_error error;

	if (s->kind == BORDER_IMAGE_SOURCE_GRADIENT) {
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_BORDER_IMAGE, 0, BORDER_IMAGE_GRADIENT);
		if (error == CSS_OK)
			error = css__stylesheet_style_append(result, s->word);
	} else {
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_BORDER_IMAGE, 0, BORDER_IMAGE_NONE);
	}
	return error;
}

/* ---- the longhands --------------------------------------------------------- */

#define LONGHAND(ident, OP, type, parse, emit)				\
css_error css__parse_##ident(css_language *c,				\
		const parserutils_vector *vector, int32_t *ctx,		\
		css_style *result)						\
{									\
	int32_t orig_ctx = *ctx;					\
	type v;								\
	css_error error;						\
									\
	if (parse_flag(c, vector, ctx, result, OP) == CSS_OK)		\
		return CSS_OK;						\
	error = parse(c, vector, ctx, &v);				\
	if (error == CSS_OK && !at_end(vector, *ctx))			\
		error = CSS_INVALID;					\
	if (error == CSS_OK)						\
		error = emit(result, &v);				\
	if (error != CSS_OK)						\
		*ctx = orig_ctx;					\
	return error;							\
}

LONGHAND(border_image_source, CSS_PROP_BORDER_IMAGE_SOURCE, struct bi_source,
		parse_source_value, emit_source)
LONGHAND(border_image_slice, CSS_PROP_BORDER_IMAGE_SLICE, struct bi_slice,
		parse_slice_value, emit_slice)
LONGHAND(border_image_width, CSS_PROP_BORDER_IMAGE_WIDTH, struct bi_width,
		parse_width_value, emit_width)
LONGHAND(border_image_outset, CSS_PROP_BORDER_IMAGE_OUTSET, struct bi_outset,
		parse_outset_value, emit_outset)
LONGHAND(border_image_repeat, CSS_PROP_BORDER_IMAGE_REPEAT, struct bi_repeat,
		parse_repeat_value, emit_repeat)

/* ---- the shorthand -------------------------------------------------------- */

/* exported interface documented in parse/properties/properties.h */
css_error css__parse_border_image(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag_value;
	struct bi_source source = { BORDER_IMAGE_SOURCE_NONE, 0 };
	struct bi_slice slice;
	struct bi_width width;
	struct bi_outset outset;
	struct bi_repeat repeat = { CSS_BORDER_IMAGE_REPEAT_STRETCH,
			CSS_BORDER_IMAGE_REPEAT_STRETCH };
	bool saw_source = false, saw_slice = false, saw_repeat = false;
	bool progressed;
	css_error error;
	int i;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		static const enum css_properties_e ops[] = {
			CSS_PROP_BORDER_IMAGE, CSS_PROP_BORDER_IMAGE_SOURCE,
			CSS_PROP_BORDER_IMAGE_SLICE, CSS_PROP_BORDER_IMAGE_WIDTH,
			CSS_PROP_BORDER_IMAGE_OUTSET, CSS_PROP_BORDER_IMAGE_REPEAT
		};
		size_t k;

		parserutils_vector_iterate(vector, ctx);
		for (k = 0; k < sizeof(ops) / sizeof(ops[0]); k++) {
			error = css_stylesheet_style_flag_value(result,
					flag_value, ops[k]);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}
		}
		return CSS_OK;
	}

	/* The initial values: slice 100%, width 1, outset 0. */
	memset(&slice, 0, sizeof(slice));
	memset(&width, 0, sizeof(width));
	memset(&outset, 0, sizeof(outset));
	for (i = 0; i < 4; i++) {
		slice.v[i] = INTTOFIX(100);
		slice.pct[i] = 1;
		width.kind[i] = CSS_BORDER_IMAGE_WIDTH_NUMBER;
		width.v[i] = F_1;
		width.unit[i] = UNIT_PX;
		outset.number[i] = 1;
		outset.unit[i] = UNIT_PX;
	}

	do {
		progressed = false;
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, '!'))
			break;

		if (!saw_slice && (token->type == CSS_TOKEN_NUMBER ||
				token->type == CSS_TOKEN_PERCENTAGE ||
				is_ident(c, token, FILL))) {
			error = parse_slice_value(c, vector, ctx, &slice);
			if (error != CSS_OK)
				goto fail;
			saw_slice = true;
			progressed = true;
			/* [ / width ]? [ / outset ]? follow the slice */
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
			if (token != NULL && tokenIsChar(token, '/')) {
				parserutils_vector_iterate(vector, ctx);
				consumeWhitespace(vector, ctx);
				token = parserutils_vector_peek(vector, *ctx);
				if (token != NULL && !tokenIsChar(token, '/')) {
					error = parse_width_value(c, vector, ctx,
							&width);
					if (error != CSS_OK)
						goto fail;
				}
				consumeWhitespace(vector, ctx);
				token = parserutils_vector_peek(vector, *ctx);
				if (token != NULL && tokenIsChar(token, '/')) {
					parserutils_vector_iterate(vector, ctx);
					error = parse_outset_value(c, vector,
							ctx, &outset);
					if (error != CSS_OK)
						goto fail;
				}
			}
		} else if (!saw_repeat &&
				parse_repeat_value(c, vector, ctx, &repeat) ==
					CSS_OK) {
			saw_repeat = true;
			progressed = true;
		} else if (!saw_source &&
				parse_source_value(c, vector, ctx, &source) ==
					CSS_OK) {
			saw_source = true;
			progressed = true;
		}
	} while (progressed);

	if ((!saw_source && !saw_slice && !saw_repeat) || !at_end(vector, *ctx)) {
		error = CSS_INVALID;
		goto fail;
	}

	error = emit_gradient(result, &source);
	if (error == CSS_OK)
		error = emit_source(result, &source);
	if (error == CSS_OK)
		error = emit_slice(result, &slice);
	if (error == CSS_OK)
		error = emit_width(result, &width);
	if (error == CSS_OK)
		error = emit_outset(result, &outset);
	if (error == CSS_OK)
		error = emit_repeat(result, &repeat);
	if (error == CSS_OK)
		return CSS_OK;
fail:
	*ctx = orig_ctx;
	return error;
}
