/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

/* <shadow> lists -- CSS Backgrounds 3, section 5.
 *
 * `box-shadow: <offset-x> <offset-y> <blur>? <spread>? <color>? inset?`, comma
 * separated. The pieces may be written in any order except the lengths, which
 * are positional, and the colour may sit before or after them.
 *
 * Interned by the calc.c/gradient.c pattern -- one-based index, deduplicated,
 * alive for the process -- for the same two reasons: the descriptor is far too
 * big to sit in a computed style, and one elevation shared across a design
 * system's forty cards is one entry rather than forty.
 */

#include <assert.h>
#include <string.h>

#include <libcss/shadow.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "shadow.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"
#include "select/helpers.h"
#include "parse/propstrings.h"
#include "stylesheet.h"

/******************************************************************************
 * Interning                                                                  *
 ******************************************************************************/

static css_shadow_list *shadow_table = NULL;
static uint32_t shadow_table_count = 0;
static uint32_t shadow_table_alloc = 0;

static css_error shadow_intern(const css_shadow_list *list, uint32_t *index)
{
	uint32_t i;

	for (i = 0; i < shadow_table_count; i++) {
		if (memcmp(&shadow_table[i], list, sizeof(*list)) == 0) {
			*index = i + 1;
			return CSS_OK;
		}
	}

	if (shadow_table_count == shadow_table_alloc) {
		uint32_t alloc = (shadow_table_alloc == 0) ?
				8 : shadow_table_alloc * 2;
		css_shadow_list *t = realloc(shadow_table,
				alloc * sizeof(css_shadow_list));

		if (t == NULL)
			return CSS_NOMEM;

		shadow_table = t;
		shadow_table_alloc = alloc;
	}

	shadow_table[shadow_table_count] = *list;

	/* One-based, so that zero can mean `none`. */
	*index = ++shadow_table_count;

	return CSS_OK;
}

/* exported function documented in libcss/shadow.h */
css_error css_shadow_get(uint32_t index, const css_shadow_list **list)
{
	if (list == NULL || index == 0 || index > shadow_table_count)
		return CSS_BADPARM;

	*list = &shadow_table[index - 1];

	return CSS_OK;
}

/* exported function documented in shadow.h */
void css__shadow_cleanup(void)
{
	free(shadow_table);
	shadow_table = NULL;
	shadow_table_count = shadow_table_alloc = 0;
}

/******************************************************************************
 * Parsing                                                                    *
 ******************************************************************************/

/** Is this token the given interned keyword? */
static bool is_kw(css_language *c, const css_token *token, int id)
{
	bool match = false;

	return token != NULL && token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
					c->strings[id], &match) ==
					lwc_error_ok && match;
}

/** Could a length start here? */
static bool starts_length(const css_token *token)
{
	return token != NULL && (token->type == CSS_TOKEN_DIMENSION ||
			token->type == CSS_TOKEN_NUMBER ||
			token->type == CSS_TOKEN_FUNCTION);
}

/**
 * Parse one <shadow>, up to the comma or the end of the value.
 *
 * \return CSS_OK, or CSS_INVALID with *ctx unmoved
 */
static css_error parse_one(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_shadow *shadow)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	unsigned n_lengths = 0;
	bool seen_colour = false;

	memset(shadow, 0, sizeof(*shadow));

	while (true) {
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);

		if (token == NULL || tokenIsChar(token, ','))
			break;

		if (is_kw(c, token, INSET)) {
			if (shadow->inset) {
				*ctx = orig_ctx;
				return CSS_INVALID;
			}
			parserutils_vector_iterate(vector, ctx);
			shadow->inset = true;
			continue;
		}

		if (starts_length(token) && n_lengths < 4) {
			css_fixed length = 0;
			uint32_t unit = 0;
			css_error error;

			error = css__parse_unit_specifier(c, vector, ctx,
					UNIT_PX, &length, &unit);
			if (error != CSS_OK) {
				/* Not a length after all: a colour function,
				 * say, which the colour branch below takes. */
				if (token->type != CSS_TOKEN_FUNCTION) {
					*ctx = orig_ctx;
					return error;
				}
			} else {
				/* Percentages and unresolved calc() have no
				 * meaning here; both would have to be
				 * resolved against something a shadow has
				 * no relationship to. */
				if (unit == UNIT_PCT || unit == UNIT_CALC) {
					*ctx = orig_ctx;
					return CSS_INVALID;
				}

				switch (n_lengths) {
				case 0:
					shadow->x = length;
					shadow->x_unit =
							css__to_css_unit(unit);
					break;
				case 1:
					shadow->y = length;
					shadow->y_unit =
							css__to_css_unit(unit);
					break;
				case 2:
					/* A negative blur is invalid. */
					if (length < 0) {
						*ctx = orig_ctx;
						return CSS_INVALID;
					}
					shadow->blur = length;
					shadow->blur_unit =
							css__to_css_unit(unit);
					break;
				default:
					shadow->spread = length;
					shadow->spread_unit =
							css__to_css_unit(unit);
					break;
				}

				n_lengths++;
				continue;
			}
		}

		/* Anything else has to be the colour. */
		if (seen_colour == false) {
			uint16_t cvalue = 0;
			uint32_t colour = 0;
			css_error error;

			error = css__parse_colour_specifier(c, vector, ctx,
					&cvalue, &colour);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}

			seen_colour = true;

			/* `currentColor` is not a colour yet: it is whatever
			 * the element's `color` computes to, which is exactly
			 * what a shadow with no colour at all takes. */
			if (cvalue != COLOR_CURRENT_COLOR) {
				shadow->has_color = true;
				shadow->color = colour;
			}
			continue;
		}

		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	/* The two offsets are the only required part. */
	if (n_lengths < 2) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	return CSS_OK;
}

/* exported function documented in shadow.h */
css_error css__parse_shadow_list(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint32_t *index)
{
	int32_t orig_ctx = *ctx;
	css_shadow_list list;
	css_error error;

	memset(&list, 0, sizeof(list));

	while (true) {
		const css_token *token;

		if (list.n_shadows >= CSS_SHADOW_MAX) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		error = parse_one(c, vector, ctx,
				&list.shadows[list.n_shadows]);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		list.n_shadows++;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, ',') == false)
			break;

		parserutils_vector_iterate(vector, ctx);
	}

	error = shadow_intern(&list, index);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	return CSS_OK;
}
