/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2011 Things Made Out Of Other Things Ltd.
 * Written by James Montgomerie <jamie@th.ingsmadeoutofotherthin.gs>
 */

#include "parse/font_face.h"

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "parse/propstrings.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"
#include "select/font_face.h"
#include "utils/utils.h"

static bool font_rule_font_family_reserved(css_language *c,
		const css_token *ident)
{
	bool match;

	return (lwc_string_caseless_isequal(ident->idata, c->strings[SERIF],
			&match) == lwc_error_ok && match) ||
		(lwc_string_caseless_isequal(ident->idata,
			c->strings[SANS_SERIF], &match) == lwc_error_ok &&
			match) ||
		(lwc_string_caseless_isequal(ident->idata, c->strings[CURSIVE],
			&match) == lwc_error_ok && match) ||
		(lwc_string_caseless_isequal(ident->idata, c->strings[FANTASY],
			&match) == lwc_error_ok && match) ||
		(lwc_string_caseless_isequal(ident->idata,
			c->strings[MONOSPACE], &match) == lwc_error_ok &&
			match) ||
		(lwc_string_caseless_isequal(ident->idata, c->strings[INHERIT],
			&match) == lwc_error_ok && match) ||
		(lwc_string_caseless_isequal(ident->idata, c->strings[INITIAL],
			&match) == lwc_error_ok && match) ||
		(lwc_string_caseless_isequal(ident->idata, c->strings[DEFAULT],
			&match) == lwc_error_ok && match);
}

static css_error font_face_parse_font_family(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_font_face *font_face)
{
	css_error error;
	lwc_string *string;

	error = css__ident_list_or_string_to_string(c, vector, ctx,
				font_rule_font_family_reserved, &string);
	if (error != CSS_OK)
		return error;

	css__font_face_set_font_family(font_face, string);

	lwc_string_unref(string);

	return CSS_OK;
}

/**
 * Caseless compare of a format() hint against a literal.
 *
 * The hints this file did not originally know -- woff2 and the -variations
 * spellings -- are matched here instead of being added to the interned
 * propstrings table, which is a parallel enum and array that nothing else
 * would need them in. Case-insensitive because format() strings are, even
 * though the older comparisons below are not.
 */
static bool font_face_format_is(lwc_string *s, const char *lit)
{
	size_t len = strlen(lit);
	const char *data;
	size_t i;

	if (s == NULL || lwc_string_length(s) != len)
		return false;

	data = lwc_string_data(s);

	for (i = 0; i < len; i++) {
		char ch = data[i];

		if (ch >= 'A' && ch <= 'Z')
			ch += 'a' - 'A';
		if (ch != lit[i])
			return false;
	}

	return true;
}

/**
 * Consume a balanced run of tokens up to and including the closing ')'.
 *
 * For the parts of a src entry this engine has no use for: `tech(variations)`
 * and friends, which CSS Fonts 4 allows after format(). Dropping the whole
 * src entry over one would lose the font, and a src list whose entries are
 * all annotated that way -- which is what a variable-font bundle looks like
 * -- would leave the face with nowhere to load from at all.
 */
static css_error font_face_src_skip_function(
		const parserutils_vector *vector, int32_t *ctx)
{
	const css_token *token;
	unsigned depth = 1;

	do {
		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL)
			return CSS_INVALID;

		if (token->type == CSS_TOKEN_FUNCTION)
			depth++;
		else if (tokenIsChar(token, ')'))
			depth--;
	} while (depth > 0);

	return CSS_OK;
}

static css_error font_face_src_parse_format(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_font_face_format *format)
{
	bool match;
	const css_token *token;

	*format = CSS_FONT_FACE_FORMAT_UNSPECIFIED;

	/* 'format(' STRING [ ',' STRING ]* ')'
	 *
	 * 'format(' already consumed
	 */

	do {
		consumeWhitespace(vector, ctx);

		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || token->type != CSS_TOKEN_STRING)
			return CSS_INVALID;

		if (font_face_format_is(token->idata, "woff2")) {
			/* WOFF 2.0 postdates the draft the rest of this
			 * function was written against, and is what a modern
			 * src list offers first. Recognised here rather than
			 * through c->strings[] because it needs no other
			 * mention in the parser. */
			*format |= CSS_FONT_FACE_FORMAT_WOFF2;
		} else if (font_face_format_is(token->idata, "woff2-variations")) {
			*format |= CSS_FONT_FACE_FORMAT_WOFF2;
		} else if (font_face_format_is(token->idata,
				"truetype-variations") ||
			   font_face_format_is(token->idata,
				"opentype-variations")) {
			*format |= CSS_FONT_FACE_FORMAT_OPENTYPE;
		} else if (font_face_format_is(token->idata, "woff-variations")) {
			*format |= CSS_FONT_FACE_FORMAT_WOFF;
		} else if (lwc_string_isequal(token->idata,
				c->strings[WOFF], &match) == lwc_error_ok &&
				match) {
		    	*format |= CSS_FONT_FACE_FORMAT_WOFF;
		} else if ((lwc_string_isequal(token->idata,
				c->strings[TRUETYPE], &match) == lwc_error_ok &&
				match) ||
			(lwc_string_isequal(token->idata,
				c->strings[OPENTYPE], &match) == lwc_error_ok &&
				match)) {
			*format |= CSS_FONT_FACE_FORMAT_OPENTYPE;
		} else if (lwc_string_isequal(token->idata,
				c->strings[EMBEDDED_OPENTYPE],
				&match) == lwc_error_ok && match) {
			*format |= CSS_FONT_FACE_FORMAT_EMBEDDED_OPENTYPE;
		} else if (lwc_string_isequal(token->idata,
				c->strings[SVG], &match) == lwc_error_ok &&
				match) {
			*format |= CSS_FONT_FACE_FORMAT_SVG;
		} else {
			/* The spec gives a list of possible strings, which
			 * hints that unknown strings should be parse errors,
			 * but it also talks about "unknown font formats",
			 * so we treat any string we don't know not as a parse
			 * error, but as indicating an "unknown font format".
			 */
			*format |= CSS_FONT_FACE_FORMAT_UNKNOWN;
		}

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
	} while (token != NULL && tokenIsChar(token, ','));

	if (token == NULL || tokenIsChar(token, ')') == false)
		return CSS_INVALID;

	return CSS_OK;
}

static css_error font_face_src_parse_spec_or_name(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		lwc_string **location,
		css_font_face_location_type *location_type,
		css_font_face_format *format)
{
	const css_token *token;
	css_error error;
	bool match;

 	/* spec-or-name    ::= font-face-spec | font-face-name
 	 * font-face-spec  ::= URI [ 'format(' STRING [ ',' STRING ]* ')' ]?
 	 * font-face-name  ::= 'local(' ident-list-or-string ')'
 	 * ident-list-or-string ::= IDENT IDENT* | STRING
 	 */

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_URI) {
		error = c->sheet->resolve(c->sheet->resolve_pw,
				c->sheet->url, token->idata,
				location);
		if (error != CSS_OK)
			return error;

		*location_type = CSS_FONT_FACE_LOCATION_TYPE_URI;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token != NULL && token->type == CSS_TOKEN_FUNCTION &&
				lwc_string_caseless_isequal(token->idata,
				c->strings[FORMAT], &match) == lwc_error_ok &&
				match) {
			parserutils_vector_iterate(vector, ctx);

			error = font_face_src_parse_format(c, vector, ctx,
					format);
			if (error != CSS_OK) {
				lwc_string_unref(*location);
				return error;
			}

			consumeWhitespace(vector, ctx);

			token = parserutils_vector_peek(vector, *ctx);
		}

		/* Anything else the entry carries -- tech(variations) is the
		 * one in the wild -- is skipped rather than rejected. */
		while (token != NULL && token->type == CSS_TOKEN_FUNCTION) {
			parserutils_vector_iterate(vector, ctx);

			error = font_face_src_skip_function(vector, ctx);
			if (error != CSS_OK) {
				lwc_string_unref(*location);
				return error;
			}

			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
		}
	} else if (token->type == CSS_TOKEN_FUNCTION &&
			lwc_string_caseless_isequal(token->idata,
					c->strings[LOCAL],
					&match) == lwc_error_ok && match) {
		consumeWhitespace(vector, ctx);

		error = css__ident_list_or_string_to_string(
				c, vector, ctx, NULL, location);
		if (error != CSS_OK)
			return error;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || tokenIsChar(token, ')') == false) {
			lwc_string_unref(*location);
			return CSS_INVALID;
		}

		*location_type = CSS_FONT_FACE_LOCATION_TYPE_LOCAL;
	} else {
		return CSS_INVALID;
	}

	return CSS_OK;
}

static css_error font_face_parse_src(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
	     	css_font_face *font_face)
{
	int32_t orig_ctx = *ctx;
	css_error error = CSS_OK;
	const css_token *token;
	css_font_face_src *srcs = NULL, *new_srcs = NULL;
	uint32_t n_srcs = 0;

	/* src             ::= spec-or-name [ ',' spec-or-name ]*
 	 * spec-or-name    ::= font-face-spec | font-face-name
 	 * font-face-spec  ::= URI [ 'format(' STRING [ ',' STRING ]* ')' ]?
 	 * font-face-name  ::= 'local(' ident-list-or-string ')'
 	 * ident-list-or-string ::= IDENT IDENT* | STRING
 	 */

	/* Create one css_font_face_src for each consecutive location and
	 * [potentially] type pair in the comma-separated list
	 */
	do {
		lwc_string *location;
		css_font_face_location_type location_type =
				CSS_FONT_FACE_LOCATION_TYPE_UNSPECIFIED;
		css_font_face_format format =
				CSS_FONT_FACE_FORMAT_UNSPECIFIED;

		error = font_face_src_parse_spec_or_name(c, vector, ctx,
				&location, &location_type, &format);
		if (error != CSS_OK)
			goto cleanup;

		/* This will be inefficient if there are a lot of locations -
		 * probably not a problem in practice.
		 */
		new_srcs = realloc(srcs,
				(n_srcs + 1) * sizeof(css_font_face_src));
		if (new_srcs == NULL) {
			error = CSS_NOMEM;
			goto cleanup;
		}
		srcs = new_srcs;

		srcs[n_srcs].location = location;
		srcs[n_srcs].bits[0] = format << 2 | location_type;

		++n_srcs;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
	} while (token != NULL && tokenIsChar(token, ','));

	error = css__font_face_set_srcs(font_face, srcs, n_srcs);

cleanup:
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		if (srcs != NULL)
			free(srcs);
	}

	return error;
}

static css_error font_face_parse_font_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_font_face *font_face)
{
	int32_t orig_ctx = *ctx;
	css_error error = CSS_OK;
	const css_token *token;
	enum css_font_style_e style = 0;
	bool match;

	/* IDENT(normal, italic, oblique) */

	token = parserutils_vector_iterate(vector, ctx);
	if ((token == NULL) || ((token->type != CSS_TOKEN_IDENT))) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	if ((lwc_string_caseless_isequal(token->idata,
			c->strings[NORMAL], &match) == lwc_error_ok && match)) {
		style = CSS_FONT_STYLE_NORMAL;
	} else if ((lwc_string_caseless_isequal(token->idata,
			c->strings[ITALIC], &match) == lwc_error_ok && match)) {
		style = CSS_FONT_STYLE_ITALIC;
	} else if ((lwc_string_caseless_isequal(token->idata,
			c->strings[OBLIQUE], &match) == lwc_error_ok &&
			match)) {
		style = CSS_FONT_STYLE_OBLIQUE;
	} else {
		error = CSS_INVALID;
	}

	if (error == CSS_OK) {
		font_face->bits[0] = (font_face->bits[0] & 0xfc) | style;
	} else {
		*ctx = orig_ctx;
	}

	return error;
}

/** The numeric weight a css_font_weight_e stands for. */
static uint16_t font_face_weight_value(enum css_font_weight_e weight)
{
	switch (weight) {
	case CSS_FONT_WEIGHT_100: return 100;
	case CSS_FONT_WEIGHT_200: return 200;
	case CSS_FONT_WEIGHT_300: return 300;
	case CSS_FONT_WEIGHT_500: return 500;
	case CSS_FONT_WEIGHT_600: return 600;
	case CSS_FONT_WEIGHT_700:
	case CSS_FONT_WEIGHT_BOLD: return 700;
	case CSS_FONT_WEIGHT_800: return 800;
	case CSS_FONT_WEIGHT_900: return 900;
	default: return 400;
	}
}

/** The css_font_weight_e nearest \a n, for the descriptor's keyword slot.
 *
 * The slot only decides what css_font_face_font_weight() reports, which is
 * consulted when no numeric range was recorded; the exact number is kept
 * separately. Rounding to the nearest CSS 2.1 step keeps that legacy view
 * honest for a weight like 350 or 999. */
static enum css_font_weight_e font_face_weight_enum(int32_t n)
{
	if (n < 150) return CSS_FONT_WEIGHT_100;
	if (n < 250) return CSS_FONT_WEIGHT_200;
	if (n < 350) return CSS_FONT_WEIGHT_300;
	if (n < 450) return CSS_FONT_WEIGHT_400;
	if (n < 550) return CSS_FONT_WEIGHT_500;
	if (n < 650) return CSS_FONT_WEIGHT_600;
	if (n < 750) return CSS_FONT_WEIGHT_700;
	if (n < 850) return CSS_FONT_WEIGHT_800;
	return CSS_FONT_WEIGHT_900;
}

static css_error font_face_parse_font_weight(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_font_face *font_face)
{
	int32_t orig_ctx = *ctx;
	css_error error = CSS_OK;
	const css_token *token;
	enum css_font_weight_e weight = 0;
	uint16_t wexact = 0;
	bool match;

	/* NUMBER (1..1000) | IDENT (normal, bold) */
	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || (token->type != CSS_TOKEN_IDENT &&
			token->type != CSS_TOKEN_NUMBER)) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	if (token->type == CSS_TOKEN_NUMBER) {
		size_t consumed = 0;
		css_fixed num = css__number_from_lwc_string(token->idata,
				true, &consumed);
		/* Invalid if there are trailing characters */
		if (consumed != lwc_string_length(token->idata)) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		/* CSS Fonts 4: the descriptor takes ANY number in [1,1000],
		 * not just the nine CSS 2.1 steps the property is written
		 * with. Variable fonts declare themselves with the ends of
		 * their axis -- speedtest.net's Montserrat says
		 * `font-weight: 1 999` -- and rejecting the 1 threw the whole
		 * descriptor away, so the face registered as a single 400 and
		 * every 500/600/700 on the page drew regular. */
		int32_t n = FIXTOINT(num);

		if (n < 1 || n > 1000) {
			error = CSS_INVALID;
		} else {
			weight = font_face_weight_enum(n);
			wexact = (uint16_t) n;
		}
	} else if ((lwc_string_caseless_isequal(token->idata,
			c->strings[NORMAL], &match) == lwc_error_ok && match)) {
		weight = CSS_FONT_WEIGHT_NORMAL;
	} else if ((lwc_string_caseless_isequal(token->idata,
			c->strings[BOLD], &match) == lwc_error_ok && match)) {
		weight = CSS_FONT_WEIGHT_BOLD;
	} else {
		error = CSS_INVALID;
	}

	if (error == CSS_OK) {
		uint16_t wmin = (wexact != 0) ? wexact :
				font_face_weight_value(weight);
		uint16_t wmax = wmin;

		font_face->bits[0] = (font_face->bits[0] & 0xc3) |
				(weight << 2);

		/* CSS Fonts 4: a second number makes it a range, and one file
		 * then serves every weight in it. That is how every variable
		 * font on the web declares itself -- `font-weight: 100 900`
		 * -- and reading only the first number would have registered
		 * the face as Thin and left the page's bold text falling back
		 * to a bundled face. */
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token != NULL && token->type == CSS_TOKEN_NUMBER) {
			size_t consumed = 0;
			css_fixed num = css__number_from_lwc_string(
					token->idata, true, &consumed);

			if (consumed == lwc_string_length(token->idata)) {
				int32_t n = FIXTOINT(num);

				parserutils_vector_iterate(vector, ctx);

				if (n >= 1 && n <= 1000 &&
						(uint16_t) n >= wmin)
					wmax = (uint16_t) n;
			}
		}

		css__font_face_set_weight_range(font_face, wmin, wmax);
	} else {
		*ctx = orig_ctx;
	}

	return error;
}

/**
 * Parse a descriptor in an @font-face rule
 *
 * \param c           Parsing context
 * \param descriptor  Token for this descriptor
 * \param vector      Vector of tokens to process
 * \param ctx	      Pointer to vector iteration context
 * \param rule	      Rule to process descriptor into
 * \return CSS_OK on success,
 *         CSS_BADPARM on bad parameters,
 *         CSS_INVALID on invalid syntax,
 *         CSS_NOMEM on memory exhaustion
 */
/**
 * Parse one `U+...` token into a codepoint interval.
 *
 * The lexer has already stripped the "U+", so  text is `4??`, `460-52F` or
 * `0-10FFFF`. A `?` is a wildcard: it reads as 0 in the start and F in the
 * end, so `4??` is U+400 to U+4FF.
 */
static bool font_face_parse_urange(lwc_string *text, uint32_t *start,
		uint32_t *end)
{
	const char *d;
	size_t len, i, dash = 0;
	uint32_t lo = 0, hi = 0;
	bool wild = false;

	if (text == NULL)
		return false;

	d = lwc_string_data(text);
	len = lwc_string_length(text);
	if (len == 0 || len > 13)
		return false;

	for (i = 0; i < len; i++) {
		if (d[i] == '-') {
			if (dash != 0 || i == 0 || i + 1 == len || wild)
				return false;
			dash = i;
		}
	}

	for (i = 0; i < (dash != 0 ? dash : len); i++) {
		char ch = d[i];
		uint32_t v;

		if (ch == '?') {
			wild = true;
			lo = lo * 16;
			hi = hi * 16 + 15;
			continue;
		}
		if (wild)
			return false;	/* `4?0` is not a range */
		if (ch >= '0' && ch <= '9')
			v = (uint32_t) (ch - '0');
		else if (ch >= 'a' && ch <= 'f')
			v = (uint32_t) (ch - 'a') + 10;
		else if (ch >= 'A' && ch <= 'F')
			v = (uint32_t) (ch - 'A') + 10;
		else
			return false;
		lo = lo * 16 + v;
		hi = hi * 16 + v;
	}

	if (dash != 0) {
		hi = 0;
		for (i = dash + 1; i < len; i++) {
			char ch = d[i];
			uint32_t v;

			if (ch >= '0' && ch <= '9')
				v = (uint32_t) (ch - '0');
			else if (ch >= 'a' && ch <= 'f')
				v = (uint32_t) (ch - 'a') + 10;
			else if (ch >= 'A' && ch <= 'F')
				v = (uint32_t) (ch - 'A') + 10;
			else
				return false;
			hi = hi * 16 + v;
		}
	}

	if (hi < lo || lo > 0x10FFFF)
		return false;

	if (hi > 0x10FFFF)
		hi = 0x10FFFF;

	*start = lo;
	*end = hi;

	return true;
}

/**
 * unicode-range: <urange> [ ',' <urange> ]*
 *
 * A font served as unicode-range subsets declares one @font-face per subset,
 * identical in family, weight and style. Without this descriptor they are
 * indistinguishable, and only the first is ever used -- for Inter as Next.js
 * emits it that is the Cyrillic-ext slice, so every latin character on the
 * page falls back.
 */
static css_error font_face_parse_unicode_range(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_font_face *font_face)
{
	int32_t orig_ctx = *ctx;
	uint32_t *ranges = NULL, *grown;
	uint32_t n = 0;
	const css_token *token;
	css_error error = CSS_OK;

	UNUSED(c);

	do {
		uint32_t start, end;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || token->type != CSS_TOKEN_UNICODE_RANGE ||
		    font_face_parse_urange(token->idata, &start, &end) ==
				false) {
			error = CSS_INVALID;
			goto cleanup;
		}

		grown = realloc(ranges, (n + 1) * 2 * sizeof(*ranges));
		if (grown == NULL) {
			error = CSS_NOMEM;
			goto cleanup;
		}
		ranges = grown;
		ranges[n * 2] = start;
		ranges[n * 2 + 1] = end;
		n++;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
	} while (token != NULL && tokenIsChar(token, ','));

	if (token != NULL) {
		error = CSS_INVALID;	/* trailing junk */
		goto cleanup;
	}

	return css__font_face_set_unicode_ranges(font_face, ranges, n);

cleanup:
	*ctx = orig_ctx;
	free(ranges);

	return error;
}

/* ---- CSS Fonts 4 descriptors ---------------------------------------------- */

/**
 * font-stretch: <font-stretch-absolute>{1,2}, a keyword or a percentage
 * (a range for variable fonts). The property parser knows the keywords.
 */
static css_error font_face_parse_font_stretch(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_font_face *font_face)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_style *tmp;
	css_error error;
	int n = 0;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		error = css__stylesheet_style_create(c->sheet, &tmp);
		if (error != CSS_OK)
			return error;
		error = css__parse_font_stretch(c, vector, ctx, tmp);
		if (error == CSS_OK && tmp->used > 0)
			font_face->stretch = (uint8_t) getValue(tmp->bytecode[0]);
		css__stylesheet_style_destroy(tmp);
		if (error != CSS_OK)
			*ctx = orig_ctx;
		return error;
	}

	while (n < 2) {
		css_fixed value;
		size_t consumed = 0;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || token->type != CSS_TOKEN_PERCENTAGE)
			break;
		value = css__number_from_lwc_string(token->idata, false,
				&consumed);
		if (value < 0) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		parserutils_vector_iterate(vector, ctx);
		n++;
	}

	if (n == 0) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	return CSS_OK;
}

/** font-display: auto | block | swap | fallback | optional */
static css_error font_face_parse_font_display(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_font_face *font_face)
{
	static const int keywords[] = { AUTO, BLOCK, SWAP, FALLBACK, OPTIONAL };
	const css_token *token;
	bool match;
	int i;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return CSS_INVALID;

	for (i = 0; i < 5; i++) {
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[keywords[i]], &match) ==
				lwc_error_ok && match) {
			parserutils_vector_iterate(vector, ctx);
			font_face->display = (uint8_t) i;
			return CSS_OK;
		}
	}

	return CSS_INVALID;
}

/**
 * A descriptor whose grammar is a property's: parse with the property's
 * parser into a scratch style and keep only the fact that it parsed.
 */
static css_error font_face_parse_via_property(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_error (*parse)(css_language *, const parserutils_vector *,
				int32_t *, css_style *))
{
	int32_t orig_ctx = *ctx;
	css_style *tmp;
	css_error error;

	error = css__stylesheet_style_create(c->sheet, &tmp);
	if (error != CSS_OK)
		return error;

	error = parse(c, vector, ctx, tmp);
	css__stylesheet_style_destroy(tmp);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/** ascent-override, descent-override, line-gap-override: normal | <pct> */
static css_error font_face_parse_metric_override(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_fixed *out)
{
	const css_token *token;
	bool match;
	size_t consumed = 0;
	css_fixed value;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[NORMAL], &match) != lwc_error_ok ||
				match == false)
			return CSS_INVALID;
		parserutils_vector_iterate(vector, ctx);
		*out = -1;
		return CSS_OK;
	}

	if (token->type != CSS_TOKEN_PERCENTAGE)
		return CSS_INVALID;

	value = css__number_from_lwc_string(token->idata, false, &consumed);
	if (value < 0)
		return CSS_INVALID;

	parserutils_vector_iterate(vector, ctx);
	*out = value;

	return CSS_OK;
}

/** size-adjust: <percentage [0,inf]> */
static css_error font_face_parse_size_adjust(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_fixed *out)
{
	const css_token *token;
	size_t consumed = 0;
	css_fixed value;

	UNUSED(c);

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL || token->type != CSS_TOKEN_PERCENTAGE)
		return CSS_INVALID;

	value = css__number_from_lwc_string(token->idata, false, &consumed);
	if (value < 0)
		return CSS_INVALID;

	parserutils_vector_iterate(vector, ctx);
	*out = value;

	return CSS_OK;
}

/** font-named-instance: auto | <string> */
static css_error font_face_parse_named_instance(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_font_face *font_face)
{
	const css_token *token;
	bool match;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[AUTO], &match) != lwc_error_ok ||
				match == false)
			return CSS_INVALID;
		parserutils_vector_iterate(vector, ctx);
		if (font_face->named_instance != NULL)
			lwc_string_unref(font_face->named_instance);
		font_face->named_instance = NULL;
		return CSS_OK;
	}

	if (token->type != CSS_TOKEN_STRING)
		return CSS_INVALID;

	parserutils_vector_iterate(vector, ctx);
	if (font_face->named_instance != NULL)
		lwc_string_unref(font_face->named_instance);
	font_face->named_instance = lwc_string_ref(token->idata);

	return CSS_OK;
}

css_error css__parse_font_descriptor(css_language *c,
		const css_token *descriptor, const parserutils_vector *vector,
		int32_t *ctx, css_rule_font_face *rule)
{
	css_font_face *font_face = rule->font_face;
	css_error error;
	bool match;

	if (font_face == NULL) {
		error = css__font_face_create(&font_face);
		if (error != CSS_OK) {
			return error;
		}

		rule->font_face = font_face;
	}

	/* Which descriptor, and its bit in set_mask once it parses. */
	{
		static const struct {
			int string;
			uint32_t bit;
		} table[] = {
			{ FONT_FAMILY, CSS_FONT_FACE_DESC_FONT_FAMILY },
			{ SRC, CSS_FONT_FACE_DESC_SRC },
			{ FONT_STYLE, CSS_FONT_FACE_DESC_FONT_STYLE },
			{ FONT_WEIGHT, CSS_FONT_FACE_DESC_FONT_WEIGHT },
			{ UNICODE_RANGE, CSS_FONT_FACE_DESC_UNICODE_RANGE },
			{ FONT_STRETCH, CSS_FONT_FACE_DESC_FONT_STRETCH },
			{ FONT_DISPLAY, CSS_FONT_FACE_DESC_FONT_DISPLAY },
			{ FONT_FEATURE_SETTINGS,
			  CSS_FONT_FACE_DESC_FONT_FEATURE_SETTINGS },
			{ FONT_VARIATION_SETTINGS,
			  CSS_FONT_FACE_DESC_FONT_VARIATION_SETTINGS },
			{ ASCENT_OVERRIDE, CSS_FONT_FACE_DESC_ASCENT_OVERRIDE },
			{ DESCENT_OVERRIDE, CSS_FONT_FACE_DESC_DESCENT_OVERRIDE },
			{ LINE_GAP_OVERRIDE,
			  CSS_FONT_FACE_DESC_LINE_GAP_OVERRIDE },
			{ SIZE_ADJUST, CSS_FONT_FACE_DESC_SIZE_ADJUST },
			{ FONT_NAMED_INSTANCE,
			  CSS_FONT_FACE_DESC_FONT_NAMED_INSTANCE },
		};
		size_t i;

		for (i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
			if (lwc_string_caseless_isequal(descriptor->idata,
					c->strings[table[i].string], &match) ==
					lwc_error_ok && match)
				break;
		}
		if (i == sizeof(table) / sizeof(table[0]))
			return CSS_INVALID;

		switch (table[i].bit) {
		case CSS_FONT_FACE_DESC_FONT_FAMILY:
			error = font_face_parse_font_family(c, vector, ctx,
					font_face);
			break;
		case CSS_FONT_FACE_DESC_SRC:
			error = font_face_parse_src(c, vector, ctx, font_face);
			break;
		case CSS_FONT_FACE_DESC_FONT_STYLE:
			error = font_face_parse_font_style(c, vector, ctx,
					font_face);
			break;
		case CSS_FONT_FACE_DESC_FONT_WEIGHT:
			error = font_face_parse_font_weight(c, vector, ctx,
					font_face);
			break;
		case CSS_FONT_FACE_DESC_UNICODE_RANGE:
			error = font_face_parse_unicode_range(c, vector, ctx,
					font_face);
			break;
		case CSS_FONT_FACE_DESC_FONT_STRETCH:
			error = font_face_parse_font_stretch(c, vector, ctx,
					font_face);
			break;
		case CSS_FONT_FACE_DESC_FONT_DISPLAY:
			error = font_face_parse_font_display(c, vector, ctx,
					font_face);
			break;
		case CSS_FONT_FACE_DESC_FONT_FEATURE_SETTINGS:
			error = font_face_parse_via_property(c, vector, ctx,
					css__parse_font_feature_settings);
			break;
		case CSS_FONT_FACE_DESC_FONT_VARIATION_SETTINGS:
			error = font_face_parse_via_property(c, vector, ctx,
					css__parse_font_variation_settings);
			break;
		case CSS_FONT_FACE_DESC_ASCENT_OVERRIDE:
			error = font_face_parse_metric_override(c, vector, ctx,
					&font_face->ascent_override);
			break;
		case CSS_FONT_FACE_DESC_DESCENT_OVERRIDE:
			error = font_face_parse_metric_override(c, vector, ctx,
					&font_face->descent_override);
			break;
		case CSS_FONT_FACE_DESC_LINE_GAP_OVERRIDE:
			error = font_face_parse_metric_override(c, vector, ctx,
					&font_face->line_gap_override);
			break;
		case CSS_FONT_FACE_DESC_SIZE_ADJUST:
			error = font_face_parse_size_adjust(c, vector, ctx,
					&font_face->size_adjust);
			break;
		case CSS_FONT_FACE_DESC_FONT_NAMED_INSTANCE:
			error = font_face_parse_named_instance(c, vector, ctx,
					font_face);
			break;
		default:
			error = CSS_INVALID;
			break;
		}

		if (error == CSS_OK)
			font_face->set_mask |= table[i].bit;

		return error;
	}
}

