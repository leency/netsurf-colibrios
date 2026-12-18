/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* CSS Fonts Module Level 3/4 -- the parse side of:
 *
 *   font-variant-ligatures   normal | none | [ <common-lig-values> ||
 *                            <discretionary-lig-values> ||
 *                            <historical-lig-values> || <contextual-alt-values> ]
 *   font-variant-numeric     normal | [ <numeric-figure-values> ||
 *                            <numeric-spacing-values> ||
 *                            <numeric-fraction-values> || ordinal || slashed-zero ]
 *   font-variant-east-asian  normal | [ <east-asian-variant-values> ||
 *                            <east-asian-width-values> || ruby ]
 *   font-variant-alternates  normal | [ stylistic(<feature-value-name>) ||
 *                            historical-forms || styleset(<feature-value-name>#) ||
 *                            character-variant(<feature-value-name>#) ||
 *                            swash(<feature-value-name>) ||
 *                            ornaments(<feature-value-name>) ||
 *                            annotation(<feature-value-name>) ]
 *   font-variant             normal | none | [ the six above's values ||
 *                            <font-variant-caps> || sub | super ||
 *                            text | emoji | unicode ]        (section 6.1)
 *   font-feature-settings    normal | <feature-tag-value>#
 *   font-variation-settings  normal | [ <string> <number> ]#
 *   font-size-adjust         none | [ ex-height | cap-height | ch-width |
 *                            ic-width | ic-height ]? [ from-font | <number> ]
 *   font-language-override   normal | <string>
 *   font-palette             normal | light | dark | <palette-identifier>
 *   font-synthesis           none | [ weight || style || small-caps ]
 *                            (a shorthand over the three longhands)
 *
 * The three keyword-set longhands (ligatures, numeric, east-asian) pack
 * their value into the OPV's value field as the bit layout of the
 * matching css_font_variant_*_e enum, so no words follow. The rest are
 * documented at their opcode enums (bytecode/opcodes.h).
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"
#include "utils/utils.h"

/* ---- shared -------------------------------------------------------------- */

static bool is_ident(css_language *c, const css_token *token, int string)
{
	bool match;

	return token != NULL && token->type == CSS_TOKEN_IDENT &&
		lwc_string_caseless_isequal(token->idata, c->strings[string],
				&match) == lwc_error_ok && match;
}

/** Like is_ident() for a FUNCTION token: does its name match? */
static bool is_function(css_language *c, const css_token *token, int string)
{
	bool match;

	return token != NULL && token->type == CSS_TOKEN_FUNCTION &&
		lwc_string_caseless_isequal(token->idata, c->strings[string],
				&match) == lwc_error_ok && match;
}

struct kw_bit;
static uint16_t bits_fields(const struct kw_bit *table, int n, uint16_t bits);

/**
 * A defaulting keyword as the whole value for `op`, or CSS_INVALID if the
 * next token is not one.
 */
static css_error parse_flag(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op)
{
	const css_token *token = parserutils_vector_peek(vector, *ctx);
	enum flag_value flag;

	if (token == NULL)
		return CSS_INVALID;

	flag = get_css_flag_value(c, token);
	if (flag == FLAG_VALUE__NONE)
		return CSS_INVALID;

	parserutils_vector_iterate(vector, ctx);

	return css_stylesheet_style_flag_value(result, flag, op);
}

/* ---- the keyword-set longhands --------------------------------------------- */

/* One alternative of a `||` group: a keyword and the bits it sets, with a
 * mask of the bits it conflicts with (a group's field). */
struct kw_bit {
	int string;
	uint16_t bits;
	uint16_t field;
};

/**
 * Parse a `||` list of keywords from `table` into a bit set, each field at
 * most once. Returns the number of keywords consumed via `*count`.
 */
static css_error parse_bits(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		const struct kw_bit *table, int n, uint16_t *bits, int *count)
{
	uint16_t seen = 0;

	*bits = 0;
	*count = 0;

	for (;;) {
		const css_token *token;
		int i;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || token->type != CSS_TOKEN_IDENT)
			break;

		for (i = 0; i < n; i++)
			if (is_ident(c, token, table[i].string))
				break;
		if (i == n)
			break;

		if (seen & table[i].field)
			return CSS_INVALID;	/* the field twice */

		seen |= table[i].field;
		*bits |= table[i].bits;
		parserutils_vector_iterate(vector, ctx);
		(*count)++;
	}

	return CSS_OK;
}

/** The fields (conflict masks) of the table entries whose bits are set. */
static uint16_t bits_fields(const struct kw_bit *table, int n, uint16_t bits)
{
	uint16_t fields = 0;
	int i;

	for (i = 0; i < n; i++)
		if (bits & table[i].bits)
			fields |= table[i].field;

	return fields;
}

static const struct kw_bit ligature_kw[] = {
	{ COMMON_LIGATURES, CSS_FONT_VARIANT_LIGATURES_COMMON, 0x3 },
	{ NO_COMMON_LIGATURES, CSS_FONT_VARIANT_LIGATURES_NO_COMMON, 0x3 },
	{ DISCRETIONARY_LIGATURES, CSS_FONT_VARIANT_LIGATURES_DISCRETIONARY,
	  0xc },
	{ NO_DISCRETIONARY_LIGATURES,
	  CSS_FONT_VARIANT_LIGATURES_NO_DISCRETIONARY, 0xc },
	{ HISTORICAL_LIGATURES, CSS_FONT_VARIANT_LIGATURES_HISTORICAL, 0x30 },
	{ NO_HISTORICAL_LIGATURES, CSS_FONT_VARIANT_LIGATURES_NO_HISTORICAL,
	  0x30 },
	{ CONTEXTUAL, CSS_FONT_VARIANT_LIGATURES_CONTEXTUAL, 0xc0 },
	{ NO_CONTEXTUAL, CSS_FONT_VARIANT_LIGATURES_NO_CONTEXTUAL, 0xc0 },
};

static const struct kw_bit numeric_kw[] = {
	{ LINING_NUMS, CSS_FONT_VARIANT_NUMERIC_LINING, 0x3 },
	{ OLDSTYLE_NUMS, CSS_FONT_VARIANT_NUMERIC_OLDSTYLE, 0x3 },
	{ PROPORTIONAL_NUMS, CSS_FONT_VARIANT_NUMERIC_PROPORTIONAL, 0xc },
	{ TABULAR_NUMS, CSS_FONT_VARIANT_NUMERIC_TABULAR, 0xc },
	{ DIAGONAL_FRACTIONS, CSS_FONT_VARIANT_NUMERIC_DIAGONAL, 0x30 },
	{ STACKED_FRACTIONS, CSS_FONT_VARIANT_NUMERIC_STACKED, 0x30 },
	{ ORDINAL, CSS_FONT_VARIANT_NUMERIC_ORDINAL, 0x40 },
	{ SLASHED_ZERO, CSS_FONT_VARIANT_NUMERIC_SLASHED_ZERO, 0x80 },
};

static const struct kw_bit east_asian_kw[] = {
	{ JIS78, CSS_FONT_VARIANT_EAST_ASIAN_JIS78, 0x7 },
	{ JIS83, CSS_FONT_VARIANT_EAST_ASIAN_JIS83, 0x7 },
	{ JIS90, CSS_FONT_VARIANT_EAST_ASIAN_JIS90, 0x7 },
	{ JIS04, CSS_FONT_VARIANT_EAST_ASIAN_JIS04, 0x7 },
	{ SIMPLIFIED, CSS_FONT_VARIANT_EAST_ASIAN_SIMPLIFIED, 0x7 },
	{ TRADITIONAL, CSS_FONT_VARIANT_EAST_ASIAN_TRADITIONAL, 0x7 },
	{ FULL_WIDTH, CSS_FONT_VARIANT_EAST_ASIAN_FULL_WIDTH, 0x18 },
	{ PROPORTIONAL_WIDTH, CSS_FONT_VARIANT_EAST_ASIAN_PROPORTIONAL_WIDTH,
	  0x18 },
	{ RUBY, CSS_FONT_VARIANT_EAST_ASIAN_RUBY, 0x20 },
};

#define N(t) ((int) (sizeof(t) / sizeof(t[0])))

/**
 * A keyword-set longhand: normal | [none] | <bits>.
 */
static css_error parse_keyword_set(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op,
		const struct kw_bit *table, int n, bool allow_none,
		uint16_t none_bits)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	uint16_t bits;
	int count;
	css_error error;

	if (parse_flag(c, vector, ctx, result, op) == CSS_OK)
		return CSS_OK;

	token = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, token, NORMAL)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result, op, 0, 0);
	}
	if (allow_none && is_ident(c, token, NONE)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result, op, 0, none_bits);
	}

	error = parse_bits(c, vector, ctx, table, n, &bits, &count);
	if (error != CSS_OK || count == 0) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	return css__stylesheet_style_appendOPV(result, op, 0, bits);
}

css_error css__parse_font_variant_ligatures(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_keyword_set(c, vector, ctx, result,
			CSS_PROP_FONT_VARIANT_LIGATURES, ligature_kw,
			N(ligature_kw), true, CSS_FONT_VARIANT_LIGATURES_NONE);
}

css_error css__parse_font_variant_numeric(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_keyword_set(c, vector, ctx, result,
			CSS_PROP_FONT_VARIANT_NUMERIC, numeric_kw,
			N(numeric_kw), false, 0);
}

css_error css__parse_font_variant_east_asian(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_keyword_set(c, vector, ctx, result,
			CSS_PROP_FONT_VARIANT_EAST_ASIAN, east_asian_kw,
			N(east_asian_kw), false, 0);
}

/* ---- font-variant-alternates ---------------------------------------------- */

static const struct { int string; uint8_t kind; bool list; } alternate_fn[] = {
	{ STYLISTIC, CSS_FONT_ALTERNATE_STYLISTIC, false },
	{ STYLESET, CSS_FONT_ALTERNATE_STYLESET, true },
	{ CHARACTER_VARIANT, CSS_FONT_ALTERNATE_CHARACTER_VARIANT, true },
	{ SWASH, CSS_FONT_ALTERNATE_SWASH, false },
	{ ORNAMENTS, CSS_FONT_ALTERNATE_ORNAMENTS, false },
	{ ANNOTATION, CSS_FONT_ALTERNATE_ANNOTATION, false },
};

/**
 * Parse the value into `out` as: flags, n, then per function: kind, count,
 * count string indices. Returns the number of components seen.
 */
static css_error parse_alternates_body(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *out, int *components)
{
	uint32_t flags = 0, n = 0;
	uint8_t seen = 0;
	css_style *fns;
	css_error error;

	*components = 0;

	error = css__stylesheet_style_create(c->sheet, &fns);
	if (error != CSS_OK)
		return error;

	for (;;) {
		const css_token *token;
		int i;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL)
			break;

		if (is_ident(c, token, HISTORICAL_FORMS)) {
			if (flags & 1) {
				error = CSS_INVALID;
				break;
			}
			flags |= 1;
			parserutils_vector_iterate(vector, ctx);
			(*components)++;
			continue;
		}

		if (token->type != CSS_TOKEN_FUNCTION)
			break;

		for (i = 0; i < N(alternate_fn); i++)
			if (is_function(c, token, alternate_fn[i].string))
				break;
		if (i == N(alternate_fn))
			break;

		if (seen & (1u << i)) {
			error = CSS_INVALID;
			break;
		}
		seen |= (uint8_t) (1u << i);
		parserutils_vector_iterate(vector, ctx);

		/* <feature-value-name># -- one, or a comma list for the
		 * two that take several. */
		{
			uint32_t count = 0;
			css_style *names;

			error = css__stylesheet_style_create(c->sheet, &names);
			if (error != CSS_OK)
				break;

			for (;;) {
				uint32_t snumber;

				consumeWhitespace(vector, ctx);
				token = parserutils_vector_peek(vector, *ctx);
				if (token == NULL ||
						token->type != CSS_TOKEN_IDENT) {
					error = CSS_INVALID;
					break;
				}
				error = css__stylesheet_string_add(c->sheet,
						lwc_string_ref(token->idata),
						&snumber);
				if (error != CSS_OK)
					break;
				error = css__stylesheet_style_append(names,
						snumber);
				if (error != CSS_OK)
					break;
				parserutils_vector_iterate(vector, ctx);
				count++;

				consumeWhitespace(vector, ctx);
				token = parserutils_vector_peek(vector, *ctx);
				if (token != NULL && tokenIsChar(token, ',') &&
						alternate_fn[i].list) {
					parserutils_vector_iterate(vector, ctx);
					continue;
				}
				break;
			}

			if (error == CSS_OK) {
				consumeWhitespace(vector, ctx);
				token = parserutils_vector_iterate(vector, ctx);
				if (token == NULL ||
						tokenIsChar(token, ')') == false)
					error = CSS_INVALID;
			}

			if (error == CSS_OK)
				error = css__stylesheet_style_vappend(fns, 2,
						(uint32_t) alternate_fn[i].kind,
						count);
			if (error == CSS_OK) {
				uint32_t k;

				for (k = 0; k < names->used && error == CSS_OK;
						k++)
					error = css__stylesheet_style_append(fns,
							names->bytecode[k]);
			}

			css__stylesheet_style_destroy(names);

			if (error != CSS_OK)
				break;

			n++;
			(*components)++;
		}
	}

	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(out, 2, flags, n);
	if (error == CSS_OK) {
		uint32_t k;

		for (k = 0; k < fns->used && error == CSS_OK; k++)
			error = css__stylesheet_style_append(out, fns->bytecode[k]);
	}

	css__stylesheet_style_destroy(fns);

	return error;
}

css_error css__parse_font_variant_alternates(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_style *body;
	int components;
	css_error error;

	if (parse_flag(c, vector, ctx, result,
			CSS_PROP_FONT_VARIANT_ALTERNATES) == CSS_OK)
		return CSS_OK;

	token = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, token, NORMAL)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_VARIANT_ALTERNATES, 0,
				FONT_VARIANT_ALTERNATES_NORMAL);
	}

	error = css__stylesheet_style_create(c->sheet, &body);
	if (error != CSS_OK)
		return error;

	error = parse_alternates_body(c, vector, ctx, body, &components);
	if (error == CSS_OK && components == 0)
		error = CSS_INVALID;

	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_VARIANT_ALTERNATES, 0,
				FONT_VARIANT_ALTERNATES_SET);
	if (error == CSS_OK) {
		uint32_t k;

		for (k = 0; k < body->used && error == CSS_OK; k++)
			error = css__stylesheet_style_append(result,
					body->bytecode[k]);
	}

	css__stylesheet_style_destroy(body);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/* ---- OpenType settings ------------------------------------------------------ */

/**
 * A 4-character ASCII tag string, packed big-endian into a word.
 */
static bool tag_of(const css_token *token, uint32_t *tag)
{
	const char *s;
	size_t i;

	if (token->type != CSS_TOKEN_STRING || lwc_string_length(token->idata) != 4)
		return false;

	s = lwc_string_data(token->idata);
	for (i = 0; i < 4; i++)
		if ((unsigned char) s[i] < 0x20 || (unsigned char) s[i] > 0x7e)
			return false;

	*tag = ((uint32_t) (unsigned char) s[0] << 24) |
	       ((uint32_t) (unsigned char) s[1] << 16) |
	       ((uint32_t) (unsigned char) s[2] << 8) |
	       (uint32_t) (unsigned char) s[3];

	return true;
}

/**
 * <feature-tag-value># or [ <string> <number> ]#: normal, or SET then n and
 * n (tag, value) pairs. Feature values are integers (on = 1, off = 0,
 * default 1); variation values are <number>s kept as css_fixed.
 */
static css_error parse_settings(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op, bool variation)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_style *entries;
	uint32_t n = 0;
	css_error error;

	if (parse_flag(c, vector, ctx, result, op) == CSS_OK)
		return CSS_OK;

	token = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, token, NORMAL)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result, op, 0,
				FONT_SETTINGS_NORMAL);
	}

	error = css__stylesheet_style_create(c->sheet, &entries);
	if (error != CSS_OK)
		return error;

	for (;;) {
		uint32_t tag;
		css_fixed value;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || tag_of(token, &tag) == false) {
			error = CSS_INVALID;
			break;
		}

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);

		if (variation) {
			/* The number is required. */
			if (token == NULL || token->type != CSS_TOKEN_NUMBER) {
				error = CSS_INVALID;
				break;
			}
			value = css__number_from_lwc_string(token->idata,
					false, &(size_t){0});
			parserutils_vector_iterate(vector, ctx);
		} else if (token != NULL && token->type == CSS_TOKEN_NUMBER) {
			size_t consumed = 0;

			value = css__number_from_lwc_string(token->idata,
					true, &consumed);
			if (consumed != lwc_string_length(token->idata) ||
					value < 0) {
				error = CSS_INVALID;
				break;
			}
			parserutils_vector_iterate(vector, ctx);
		} else if (is_ident(c, token, ON)) {
			value = INTTOFIX(1);
			parserutils_vector_iterate(vector, ctx);
		} else if (is_ident(c, token, OFF)) {
			value = INTTOFIX(0);
			parserutils_vector_iterate(vector, ctx);
		} else {
			value = INTTOFIX(1);
		}

		error = css__stylesheet_style_vappend(entries, 2, tag,
				(uint32_t) value);
		if (error != CSS_OK)
			break;
		n++;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, ',') == false)
			break;
		parserutils_vector_iterate(vector, ctx);
	}

	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result, op, 0,
				FONT_SETTINGS_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_append(result, n);
	if (error == CSS_OK) {
		uint32_t k;

		for (k = 0; k < entries->used && error == CSS_OK; k++)
			error = css__stylesheet_style_append(result,
					entries->bytecode[k]);
	}

	css__stylesheet_style_destroy(entries);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

css_error css__parse_font_feature_settings(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_settings(c, vector, ctx, result,
			CSS_PROP_FONT_FEATURE_SETTINGS, false);
}

css_error css__parse_font_variation_settings(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_settings(c, vector, ctx, result,
			CSS_PROP_FONT_VARIATION_SETTINGS, true);
}

/* ---- font-size-adjust ------------------------------------------------------- */

css_error css__parse_font_size_adjust(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	uint16_t metric = CSS_FONT_SIZE_ADJUST_EX_HEIGHT;
	static const int metric_kw[] = { EX_HEIGHT, CAP_HEIGHT, CH_WIDTH,
			IC_WIDTH, IC_HEIGHT };
	int i;
	css_error error;

	if (parse_flag(c, vector, ctx, result,
			CSS_PROP_FONT_SIZE_ADJUST) == CSS_OK)
		return CSS_OK;

	token = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, token, NONE)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_SIZE_ADJUST, 0,
				FONT_SIZE_ADJUST_NONE);
	}

	for (i = 0; i < 5; i++) {
		if (is_ident(c, token, metric_kw[i])) {
			metric = (uint16_t) i;
			parserutils_vector_iterate(vector, ctx);
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
			break;
		}
	}

	if (is_ident(c, token, FROM_FONT)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_SIZE_ADJUST, 0,
				FONT_SIZE_ADJUST_SET | FONT_SIZE_ADJUST_FROM_FONT |
				metric);
	}

	if (token != NULL && token->type == CSS_TOKEN_NUMBER) {
		size_t consumed = 0;
		css_fixed value = css__number_from_lwc_string(token->idata,
				false, &consumed);

		if (consumed != lwc_string_length(token->idata) || value < 0) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		parserutils_vector_iterate(vector, ctx);

		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_SIZE_ADJUST, 0,
				FONT_SIZE_ADJUST_SET | metric);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
		return css__stylesheet_style_append(result, (uint32_t) value);
	}

	*ctx = orig_ctx;
	return CSS_INVALID;
}

/* ---- font-language-override, font-palette ----------------------------------- */

css_error css__parse_font_language_override(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	const css_token *token;
	uint32_t snumber;
	css_error error;

	if (parse_flag(c, vector, ctx, result,
			CSS_PROP_FONT_LANGUAGE_OVERRIDE) == CSS_OK)
		return CSS_OK;

	token = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, token, NORMAL)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_LANGUAGE_OVERRIDE, 0,
				FONT_LANGUAGE_OVERRIDE_NORMAL);
	}

	if (token == NULL || token->type != CSS_TOKEN_STRING)
		return CSS_INVALID;

	error = css__stylesheet_string_add(c->sheet,
			lwc_string_ref(token->idata), &snumber);
	if (error != CSS_OK)
		return error;
	parserutils_vector_iterate(vector, ctx);

	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_FONT_LANGUAGE_OVERRIDE, 0,
			FONT_LANGUAGE_OVERRIDE_SET);
	if (error != CSS_OK)
		return error;

	return css__stylesheet_style_append(result, snumber);
}

css_error css__parse_font_palette(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	const css_token *token;
	uint32_t snumber;
	css_error error;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_FONT_PALETTE) ==
			CSS_OK)
		return CSS_OK;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return CSS_INVALID;

	if (is_ident(c, token, NORMAL)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_PALETTE, 0, FONT_PALETTE_NORMAL);
	}
	if (is_ident(c, token, LIGHT)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_PALETTE, 0, FONT_PALETTE_LIGHT);
	}
	if (is_ident(c, token, DARK)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_PALETTE, 0, FONT_PALETTE_DARK);
	}

	/* <palette-identifier> = <dashed-ident> */
	if (lwc_string_length(token->idata) < 3 ||
			lwc_string_data(token->idata)[0] != '-' ||
			lwc_string_data(token->idata)[1] != '-')
		return CSS_INVALID;

	error = css__stylesheet_string_add(c->sheet,
			lwc_string_ref(token->idata), &snumber);
	if (error != CSS_OK)
		return error;
	parserutils_vector_iterate(vector, ctx);

	error = css__stylesheet_style_appendOPV(result, CSS_PROP_FONT_PALETTE,
			0, FONT_PALETTE_SET);
	if (error != CSS_OK)
		return error;

	return css__stylesheet_style_append(result, snumber);
}

/* ---- font-synthesis --------------------------------------------------------- */

css_error css__parse_font_synthesis(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	bool weight = false, style = false, small_caps = false;
	int count = 0;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	{
		enum flag_value flag = get_css_flag_value(c, token);

		if (flag != FLAG_VALUE__NONE) {
			parserutils_vector_iterate(vector, ctx);
			error = css_stylesheet_style_flag_value(result, flag,
					CSS_PROP_FONT_SYNTHESIS_WEIGHT);
			if (error == CSS_OK)
				error = css_stylesheet_style_flag_value(result,
						flag, CSS_PROP_FONT_SYNTHESIS_STYLE);
			if (error == CSS_OK)
				error = css_stylesheet_style_flag_value(result,
						flag,
						CSS_PROP_FONT_SYNTHESIS_SMALL_CAPS);
			return error;
		}
	}

	if (is_ident(c, token, NONE)) {
		parserutils_vector_iterate(vector, ctx);
	} else {
		for (;;) {
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
			if (is_ident(c, token, WEIGHT) && !weight)
				weight = true;
			else if (is_ident(c, token, STYLE) && !style)
				style = true;
			else if (is_ident(c, token, SMALL_CAPS) && !small_caps)
				small_caps = true;
			else
				break;
			parserutils_vector_iterate(vector, ctx);
			count++;
		}

		if (count == 0) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
	}

	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_FONT_SYNTHESIS_WEIGHT, 0, weight ?
			FONT_SYNTHESIS_WEIGHT_AUTO : FONT_SYNTHESIS_WEIGHT_NONE);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_SYNTHESIS_STYLE, 0, style ?
				FONT_SYNTHESIS_STYLE_AUTO :
				FONT_SYNTHESIS_STYLE_NONE);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_SYNTHESIS_SMALL_CAPS, 0, small_caps ?
				FONT_SYNTHESIS_SMALL_CAPS_AUTO :
				FONT_SYNTHESIS_SMALL_CAPS_NONE);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/* ---- the font-variant shorthand ------------------------------------------- */

/**
 * CSS Fonts 4 section 6.1. Resets every sub-property, then takes the
 * components in any order. `normal` and `none` are whole values (none:
 * ligatures none, the rest normal). The legacy two-valued font-variant
 * property is kept in step for the small-caps case the renderer draws.
 */
css_error css__parse_font_variant(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	uint16_t lig = 0, num = 0, ea = 0;
	uint16_t caps = FONT_VARIANT_CAPS_NORMAL;
	uint16_t position = FONT_VARIANT_POSITION_NORMAL;
	uint16_t emoji = FONT_VARIANT_EMOJI_NORMAL;
	bool have_caps = false, have_position = false, have_emoji = false;
	css_style *alternates = NULL;
	int alt_components = 0;
	int count = 0;
	css_error error;
	static const struct { int string; uint16_t value; } caps_kw[] = {
		{ SMALL_CAPS, FONT_VARIANT_CAPS_SMALL_CAPS },
		{ ALL_SMALL_CAPS, FONT_VARIANT_CAPS_ALL_SMALL_CAPS },
		{ PETITE_CAPS, FONT_VARIANT_CAPS_PETITE_CAPS },
		{ ALL_PETITE_CAPS, FONT_VARIANT_CAPS_ALL_PETITE_CAPS },
		{ UNICASE, FONT_VARIANT_CAPS_UNICASE },
		{ TITLING_CAPS, FONT_VARIANT_CAPS_TITLING_CAPS },
	};

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	{
		enum flag_value flag = get_css_flag_value(c, token);

		if (flag != FLAG_VALUE__NONE) {
			static const enum css_properties_e ops[] = {
				CSS_PROP_FONT_VARIANT,
				CSS_PROP_FONT_VARIANT_CAPS,
				CSS_PROP_FONT_VARIANT_LIGATURES,
				CSS_PROP_FONT_VARIANT_NUMERIC,
				CSS_PROP_FONT_VARIANT_EAST_ASIAN,
				CSS_PROP_FONT_VARIANT_ALTERNATES,
				CSS_PROP_FONT_VARIANT_POSITION,
				CSS_PROP_FONT_VARIANT_EMOJI,
			};
			int i;

			parserutils_vector_iterate(vector, ctx);
			for (i = 0; i < 8; i++) {
				error = css_stylesheet_style_flag_value(result,
						flag, ops[i]);
				if (error != CSS_OK)
					return error;
			}
			return CSS_OK;
		}
	}

	if (is_ident(c, token, NORMAL)) {
		parserutils_vector_iterate(vector, ctx);
	} else if (is_ident(c, token, NONE)) {
		parserutils_vector_iterate(vector, ctx);
		lig = CSS_FONT_VARIANT_LIGATURES_NONE;
	} else {
		for (;;) {
			uint16_t bits;
			int n, i;

			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
			if (token == NULL || tokenIsChar(token, '!'))
				break;

			/* Each keyword-set group takes what it recognises;
			 * a group's field twice is invalid. */
			error = parse_bits(c, vector, ctx, ligature_kw,
					N(ligature_kw), &bits, &n);
			if (error != CSS_OK)
				goto invalid;
			if (n > 0) {
				if ((lig & 0xff) & bits_fields(ligature_kw,
						N(ligature_kw), bits))
					goto invalid;
				lig |= bits;
				count += n;
				continue;
			}

			error = parse_bits(c, vector, ctx, numeric_kw,
					N(numeric_kw), &bits, &n);
			if (error != CSS_OK)
				goto invalid;
			if (n > 0) {
				if (num & bits_fields(numeric_kw, N(numeric_kw),
						bits))
					goto invalid;
				num |= bits;
				count += n;
				continue;
			}

			error = parse_bits(c, vector, ctx, east_asian_kw,
					N(east_asian_kw), &bits, &n);
			if (error != CSS_OK)
				goto invalid;
			if (n > 0) {
				if (ea & bits_fields(east_asian_kw,
						N(east_asian_kw), bits))
					goto invalid;
				ea |= bits;
				count += n;
				continue;
			}

			for (i = 0; i < N(caps_kw); i++) {
				if (is_ident(c, token, caps_kw[i].string)) {
					if (have_caps)
						goto invalid;
					have_caps = true;
					caps = caps_kw[i].value;
					break;
				}
			}
			if (i < N(caps_kw)) {
				parserutils_vector_iterate(vector, ctx);
				count++;
				continue;
			}

			if (is_ident(c, token, SUB) || is_ident(c, token, SUPER)) {
				if (have_position)
					goto invalid;
				have_position = true;
				position = is_ident(c, token, SUB) ?
						FONT_VARIANT_POSITION_SUB :
						FONT_VARIANT_POSITION_SUPER;
				parserutils_vector_iterate(vector, ctx);
				count++;
				continue;
			}

			if (is_ident(c, token, LIBCSS_TEXT) ||
					is_ident(c, token, EMOJI) ||
					is_ident(c, token, UNICODE)) {
				if (have_emoji)
					goto invalid;
				have_emoji = true;
				emoji = is_ident(c, token, LIBCSS_TEXT) ?
						FONT_VARIANT_EMOJI_TEXT :
					is_ident(c, token, EMOJI) ?
						FONT_VARIANT_EMOJI_EMOJI :
						FONT_VARIANT_EMOJI_UNICODE;
				parserutils_vector_iterate(vector, ctx);
				count++;
				continue;
			}

			/* The alternates: functions and historical-forms. */
			if (token->type == CSS_TOKEN_FUNCTION ||
					is_ident(c, token, HISTORICAL_FORMS)) {
				int comps;

				if (alternates != NULL)
					goto invalid;
				error = css__stylesheet_style_create(c->sheet,
						&alternates);
				if (error != CSS_OK)
					goto cleanup;
				error = parse_alternates_body(c, vector, ctx,
						alternates, &comps);
				if (error != CSS_OK || comps == 0)
					goto invalid;
				alt_components = comps;
				count += comps;
				continue;
			}

			break;
		}

		if (count == 0)
			goto invalid;
	}

	/* Emit every longhand, reset or set. */
	error = css__stylesheet_style_appendOPV(result, CSS_PROP_FONT_VARIANT,
			0, caps == FONT_VARIANT_CAPS_SMALL_CAPS ?
			FONT_VARIANT_SMALL_CAPS : FONT_VARIANT_NORMAL);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_VARIANT_CAPS, 0, caps);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_VARIANT_LIGATURES, 0, lig);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_VARIANT_NUMERIC, 0, num);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_VARIANT_EAST_ASIAN, 0, ea);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_VARIANT_POSITION, 0, position);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_FONT_VARIANT_EMOJI, 0, emoji);
	if (error == CSS_OK) {
		if (alternates != NULL && alt_components > 0) {
			uint32_t k;

			error = css__stylesheet_style_appendOPV(result,
					CSS_PROP_FONT_VARIANT_ALTERNATES, 0,
					FONT_VARIANT_ALTERNATES_SET);
			for (k = 0; k < alternates->used && error == CSS_OK; k++)
				error = css__stylesheet_style_append(result,
						alternates->bytecode[k]);
		} else {
			error = css__stylesheet_style_appendOPV(result,
					CSS_PROP_FONT_VARIANT_ALTERNATES, 0,
					FONT_VARIANT_ALTERNATES_NORMAL);
		}
	}

	goto cleanup;

invalid:
	error = CSS_INVALID;

cleanup:
	if (alternates != NULL)
		css__stylesheet_style_destroy(alternates);
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}
