/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 */

/**
 * \file
 * The small properties of CSS UI 3/4, Text 3, Will Change 1, Containment 2
 * and Images 3 that pages reach for constantly and that cost nothing at
 * layout time: text-overflow, outline-offset, caret-color, will-change,
 * contain, content-visibility, tab-size, image-orientation. Their computed
 * values live in the rare block (select/properties/ui.c).
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

static bool is_ident(css_language *c, const css_token *token, int string)
{
	bool match;

	return token != NULL && token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[string], &match) == lwc_error_ok &&
			match;
}

/* inherit | initial | revert | unset, whole-declaration. */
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

/* The value must be spent: nothing but `!` may follow. */
static bool at_end(const parserutils_vector *vector, int32_t ctx)
{
	const css_token *token;

	consumeWhitespace(vector, &ctx);
	token = parserutils_vector_peek(vector, ctx);
	return token == NULL || tokenIsChar(token, '!');
}

/* ---- text-overflow ------------------------------------------------------- */

/*
 * text-overflow: [ clip | ellipsis | <string> | fade | fade(<lp>) ]{1,2}
 * (CSS UI 4 section 5.1). One value applies to the end edge, the start
 * edge staying `clip`; two values are start then end.
 */
struct to_end {
	uint8_t kind;
	uint32_t string;
	css_fixed length;
	uint32_t unit;
};

static css_error parse_to_end(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		struct to_end *end)
{
	const css_token *token = parserutils_vector_peek(vector, *ctx);
	css_error error;

	if (token == NULL)
		return CSS_INVALID;

	memset(end, 0, sizeof(*end));

	if (is_ident(c, token, CLIP)) {
		parserutils_vector_iterate(vector, ctx);
		end->kind = TEXT_OVERFLOW_CLIP;
		return CSS_OK;
	}
	if (is_ident(c, token, ELLIPSIS)) {
		parserutils_vector_iterate(vector, ctx);
		end->kind = TEXT_OVERFLOW_ELLIPSIS;
		return CSS_OK;
	}
	if (is_ident(c, token, FADE)) {
		parserutils_vector_iterate(vector, ctx);
		end->kind = TEXT_OVERFLOW_FADE;
		return CSS_OK;
	}
	if (token->type == CSS_TOKEN_STRING) {
		parserutils_vector_iterate(vector, ctx);
		error = css__stylesheet_string_add(c->sheet,
				lwc_string_ref(token->idata), &end->string);
		if (error != CSS_OK)
			return error;
		end->kind = TEXT_OVERFLOW_STRING;
		return CSS_OK;
	}
	if (token->type == CSS_TOKEN_FUNCTION) {
		bool match;

		if (lwc_string_caseless_isequal(token->idata, c->strings[FADE],
				&match) != lwc_error_ok || match == false)
			return CSS_INVALID;
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
		error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
				&end->length, &end->unit);
		if (error != CSS_OK)
			return error;
		if ((end->unit & UNIT_LENGTH) == 0 && end->unit != UNIT_PCT)
			return CSS_INVALID;
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || tokenIsChar(token, ')') == false)
			return CSS_INVALID;
		end->kind = TEXT_OVERFLOW_FADE_LENGTH;
		return CSS_OK;
	}
	return CSS_INVALID;
}

static css_error emit_to_end(css_style *result, const struct to_end *end)
{
	css_error error = CSS_OK;

	if (end->kind == TEXT_OVERFLOW_STRING) {
		error = css__stylesheet_style_append(result, end->string);
	} else if (end->kind == TEXT_OVERFLOW_FADE_LENGTH) {
		error = css__stylesheet_style_vappend(result, 2, end->length,
				end->unit);
	}
	return error;
}

css_error css__parse_text_overflow(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	struct to_end a, b;
	bool two = false;
	css_error error;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_TEXT_OVERFLOW) == CSS_OK)
		return CSS_OK;

	error = parse_to_end(c, vector, ctx, &a);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}
	consumeWhitespace(vector, ctx);
	if (!at_end(vector, *ctx)) {
		error = parse_to_end(c, vector, ctx, &b);
		if (error != CSS_OK || !at_end(vector, *ctx)) {
			*ctx = orig_ctx;
			return error == CSS_OK ? CSS_INVALID : error;
		}
		two = true;
	}

	if (!two) {
		/* One value: the end edge; the start edge clips. */
		b = a;
		memset(&a, 0, sizeof(a));
		a.kind = TEXT_OVERFLOW_CLIP;
	}

	error = css__stylesheet_style_appendOPV(result, CSS_PROP_TEXT_OVERFLOW,
			0, (uint16_t) (a.kind |
				(b.kind << TEXT_OVERFLOW_END_SHIFT)));
	if (error == CSS_OK)
		error = emit_to_end(result, &a);
	if (error == CSS_OK)
		error = emit_to_end(result, &b);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/* ---- outline-offset ------------------------------------------------------ */

css_error css__parse_outline_offset(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_fixed length = 0;
	uint32_t unit = 0;
	css_error error;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_OUTLINE_OFFSET) ==
			CSS_OK)
		return CSS_OK;

	error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX, &length,
			&unit);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}
	/* A length, negative allowed (the outline moves inward). */
	if ((unit & UNIT_LENGTH) == 0 || !at_end(vector, *ctx)) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	error = css__stylesheet_style_appendOPV(result, CSS_PROP_OUTLINE_OFFSET,
			0, OUTLINE_OFFSET_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(result, 2, length, unit);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/* ---- caret-color --------------------------------------------------------- */

css_error css__parse_caret_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	uint16_t value = 0;
	uint32_t colour = 0;
	css_error error;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_CARET_COLOR) == CSS_OK)
		return CSS_OK;

	token = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, token, AUTO)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_CARET_COLOR, 0, CARET_COLOR_AUTO);
	}

	error = css__parse_colour_specifier(c, vector, ctx, &value, &colour);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}
	if (value == COLOR_TRANSPARENT) {
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_CARET_COLOR, 0, CARET_COLOR_TRANSPARENT);
	} else if (value == COLOR_CURRENT_COLOR) {
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_CARET_COLOR, 0,
				CARET_COLOR_CURRENT_COLOR);
	} else {
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_CARET_COLOR, 0, CARET_COLOR_SET);
		if (error == CSS_OK)
			error = css__stylesheet_style_append(result, colour);
	}
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/* ---- will-change --------------------------------------------------------- */

/*
 * will-change: auto | <animateable-feature># where a feature is
 * scroll-position | contents | <custom-ident> (CSS Will Change 1). The
 * idents that would be invalid (`will-change`, `none`, `all`, `auto`, the
 * CSS-wide keywords) are refused as the spec asks.
 */
css_error css__parse_will_change(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_error error;
	uint32_t n = 0;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_WILL_CHANGE) == CSS_OK)
		return CSS_OK;

	token = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, token, AUTO)) {
		parserutils_vector_iterate(vector, ctx);
		if (!at_end(vector, *ctx)) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_WILL_CHANGE, 0, WILL_CHANGE_AUTO);
	}

	error = css__stylesheet_style_appendOPV(result, CSS_PROP_WILL_CHANGE,
			0, WILL_CHANGE_SET);
	if (error != CSS_OK)
		goto fail;
	/* The count is patched in once the list has been walked. */
	error = css__stylesheet_style_append(result, 0);
	if (error != CSS_OK)
		goto fail;

	{
		uint32_t count_at = result->used - 1;

		for (;;) {
			uint32_t kind, snumber = 0;

			consumeWhitespace(vector, ctx);
			token = parserutils_vector_iterate(vector, ctx);
			if (token == NULL || token->type != CSS_TOKEN_IDENT) {
				error = CSS_INVALID;
				goto fail;
			}
			if (is_ident(c, token, SCROLL_POSITION)) {
				kind = WILL_CHANGE_ITEM_SCROLL_POSITION;
			} else if (is_ident(c, token, CONTENTS)) {
				kind = WILL_CHANGE_ITEM_CONTENTS;
			} else if (is_ident(c, token, WILL_CHANGE) ||
					is_ident(c, token, NONE) ||
					is_ident(c, token, ALL) ||
					is_ident(c, token, AUTO) ||
					get_css_flag_value(c, token) !=
						FLAG_VALUE__NONE) {
				error = CSS_INVALID;
				goto fail;
			} else {
				kind = WILL_CHANGE_ITEM_IDENT;
				error = css__stylesheet_string_add(c->sheet,
						lwc_string_ref(token->idata),
						&snumber);
				if (error != CSS_OK)
					goto fail;
			}
			error = css__stylesheet_style_vappend(result, 2, kind,
					snumber);
			if (error != CSS_OK)
				goto fail;
			n++;

			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
			if (token == NULL || tokenIsChar(token, '!'))
				break;
			if (tokenIsChar(token, ',') == false) {
				error = CSS_INVALID;
				goto fail;
			}
			parserutils_vector_iterate(vector, ctx);
		}
		result->bytecode[count_at] = n;
	}
	return CSS_OK;

fail:
	*ctx = orig_ctx;
	return error;
}

/* ---- contain ------------------------------------------------------------- */

/*
 * contain: none | strict | content | [ [size | inline-size] || layout ||
 * style || paint ] (CSS Containment 2 section 2). The value word carries
 * the css_contain_e bits.
 */
css_error css__parse_contain(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	uint16_t bits = 0;
	int count = 0;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_CONTAIN) == CSS_OK)
		return CSS_OK;

	token = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, token, NONE) || is_ident(c, token, STRICT) ||
			is_ident(c, token, CONTENT)) {
		if (is_ident(c, token, NONE))
			bits = CSS_CONTAIN_NONE;
		else if (is_ident(c, token, STRICT))
			bits = CSS_CONTAIN_SIZE | CSS_CONTAIN_LAYOUT |
					CSS_CONTAIN_STYLE | CSS_CONTAIN_PAINT;
		else
			bits = CSS_CONTAIN_LAYOUT | CSS_CONTAIN_STYLE |
					CSS_CONTAIN_PAINT;
		parserutils_vector_iterate(vector, ctx);
		if (!at_end(vector, *ctx)) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		return css__stylesheet_style_appendOPV(result, CSS_PROP_CONTAIN,
				0, bits);
	}

	for (;;) {
		uint16_t bit, group;

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, '!'))
			break;
		if (is_ident(c, token, SIZE)) {
			bit = CSS_CONTAIN_SIZE;
			group = CSS_CONTAIN_SIZE | CSS_CONTAIN_INLINE_SIZE;
		} else if (is_ident(c, token, INLINE_SIZE)) {
			bit = CSS_CONTAIN_INLINE_SIZE;
			group = CSS_CONTAIN_SIZE | CSS_CONTAIN_INLINE_SIZE;
		} else if (is_ident(c, token, LAYOUT)) {
			bit = group = CSS_CONTAIN_LAYOUT;
		} else if (is_ident(c, token, STYLE)) {
			bit = group = CSS_CONTAIN_STYLE;
		} else if (is_ident(c, token, PAINT)) {
			bit = group = CSS_CONTAIN_PAINT;
		} else {
			break;
		}
		/* Each keyword (and the size pair) may appear once. */
		if (bits & group)
			break;
		bits |= bit;
		count++;
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
	}

	if (count == 0 || !at_end(vector, *ctx)) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}
	return css__stylesheet_style_appendOPV(result, CSS_PROP_CONTAIN, 0,
			bits);
}

/* ---- content-visibility -------------------------------------------------- */

css_error css__parse_content_visibility(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	uint16_t value;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_CONTENT_VISIBILITY) ==
			CSS_OK)
		return CSS_OK;

	token = parserutils_vector_iterate(vector, ctx);
	if (is_ident(c, token, VISIBLE))
		value = CONTENT_VISIBILITY_VISIBLE;
	else if (is_ident(c, token, AUTO))
		value = CONTENT_VISIBILITY_AUTO;
	else if (is_ident(c, token, HIDDEN))
		value = CONTENT_VISIBILITY_HIDDEN;
	else {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}
	if (!at_end(vector, *ctx)) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}
	return css__stylesheet_style_appendOPV(result,
			CSS_PROP_CONTENT_VISIBILITY, 0, value);
}

/* ---- tab-size ------------------------------------------------------------ */

/* tab-size: <number [0,inf]> | <length [0,inf]> (CSS Text 3 section 3.2). */
css_error css__parse_tab_size(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_error error;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_TAB_SIZE) == CSS_OK)
		return CSS_OK;

	token = parserutils_vector_peek(vector, *ctx);
	if (token != NULL && token->type == CSS_TOKEN_NUMBER) {
		size_t consumed = 0;
		css_fixed num = css__number_from_lwc_string(token->idata, false,
				&consumed);

		if (consumed != lwc_string_length(token->idata) || num < 0) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		parserutils_vector_iterate(vector, ctx);
		if (!at_end(vector, *ctx)) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_TAB_SIZE, 0, TAB_SIZE_NUMBER);
		if (error == CSS_OK)
			error = css__stylesheet_style_append(result, num);
	} else {
		css_fixed length = 0;
		uint32_t unit = 0;

		error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
				&length, &unit);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
		if ((unit & UNIT_LENGTH) == 0 || length < 0 ||
				!at_end(vector, *ctx)) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_TAB_SIZE, 0, TAB_SIZE_LENGTH);
		if (error == CSS_OK)
			error = css__stylesheet_style_vappend(result, 2, length,
					unit);
	}
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/* ---- image-orientation --------------------------------------------------- */

/* image-orientation: from-image | none | [ <angle> || flip ] (Images 3). */
css_error css__parse_image_orientation(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_fixed angle = 0;
	uint32_t unit = UNIT_DEG;
	bool have_angle = false, flip = false;
	css_error error;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_IMAGE_ORIENTATION) ==
			CSS_OK)
		return CSS_OK;

	token = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, token, FROM_IMAGE) || is_ident(c, token, NONE)) {
		uint16_t v = is_ident(c, token, NONE) ? IMAGE_ORIENTATION_NONE :
				IMAGE_ORIENTATION_FROM_IMAGE;

		parserutils_vector_iterate(vector, ctx);
		if (!at_end(vector, *ctx)) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_IMAGE_ORIENTATION, 0, v);
	}

	for (;;) {
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, '!'))
			break;
		if (is_ident(c, token, FLIP)) {
			if (flip)
				break;
			flip = true;
			parserutils_vector_iterate(vector, ctx);
		} else if (!have_angle) {
			error = css__parse_unit_specifier(c, vector, ctx,
					UNIT_DEG, &angle, &unit);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}
			if ((unit & UNIT_ANGLE) == 0 && angle != 0)
				break;
			if ((unit & UNIT_ANGLE) == 0)
				unit = UNIT_DEG;
			have_angle = true;
		} else {
			break;
		}
		consumeWhitespace(vector, ctx);
	}

	if ((!have_angle && !flip) || !at_end(vector, *ctx)) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_IMAGE_ORIENTATION, 0, flip ?
				IMAGE_ORIENTATION_ANGLE_FLIP :
				IMAGE_ORIENTATION_ANGLE);
	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(result, 2, angle, unit);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}
