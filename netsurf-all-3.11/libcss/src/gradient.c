/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

/* <gradient> values -- CSS Images 3, section 4.
 *
 * A gradient is a value of an image-valued property, and this parses it as
 * one: by the grammar, into a descriptor, interned so the computed style can
 * carry an index. See include/libcss/gradient.h for why that matters.
 *
 * The table is the calc.c pattern -- intern once, hand back a one-based index,
 * and live for the process (css__gradient_cleanup() is there for a client
 * that wants the memory back) -- and for the same reason: a descriptor is too
 * big to live in a computed style, and identical gradients are common enough
 * (a design system's one accent wash, used on forty elements) that sharing
 * them is worth the compare.
 */

#include <assert.h>
#include <string.h>

#include <libcss/gradient.h>

#include "bytecode/bytecode.h"
#include "gradient.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"
#include "select/helpers.h"
#include "parse/propstrings.h"
#include "stylesheet.h"

/******************************************************************************
 * Interning                                                                  *
 ******************************************************************************/

static css_gradient *gradient_table = NULL;
static uint32_t gradient_table_count = 0;
static uint32_t gradient_table_alloc = 0;

static bool gradient_equal(const css_gradient *a, const css_gradient *b)
{
	return memcmp(a, b, sizeof(*a)) == 0;
}

static css_error gradient_intern(const css_gradient *gradient, uint32_t *index)
{
	uint32_t i;

	for (i = 0; i < gradient_table_count; i++) {
		if (gradient_equal(&gradient_table[i], gradient)) {
			*index = i + 1;
			return CSS_OK;
		}
	}

	if (gradient_table_count == gradient_table_alloc) {
		uint32_t alloc = (gradient_table_alloc == 0) ?
				8 : gradient_table_alloc * 2;
		css_gradient *t = realloc(gradient_table,
				alloc * sizeof(css_gradient));

		if (t == NULL)
			return CSS_NOMEM;

		gradient_table = t;
		gradient_table_alloc = alloc;
	}

	gradient_table[gradient_table_count] = *gradient;

	/* One-based, so that zero can mean "no gradient". */
	*index = ++gradient_table_count;

	return CSS_OK;
}

/* exported function documented in libcss/gradient.h */
css_error css_gradient_get(uint32_t index, const css_gradient **gradient)
{
	if (gradient == NULL || index == 0 || index > gradient_table_count)
		return CSS_BADPARM;

	*gradient = &gradient_table[index - 1];

	return CSS_OK;
}

/* exported function documented in gradient.h */
void css__gradient_cleanup(void)
{
	free(gradient_table);
	gradient_table = NULL;
	gradient_table_count = gradient_table_alloc = 0;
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

/**
 * Strip a vendor prefix and the `repeating-` marker from a function name.
 *
 * `-webkit-linear-gradient` still appears in shipped stylesheets, often as the
 * only spelling; refusing it costs the page its background for no reason. The
 * legacy prefixed grammar differs in how it names its direction (the prefixed
 * form points FROM a side, the standard one TO one), which is handled where
 * the direction is read.
 *
 * \param name       Function name, without the '('
 * \param len        Its length
 * \param repeating  Updated when the name says repeating-
 * \param prefixed   Updated when a vendor prefix was stripped
 * \return The bare name, or NULL if this is not a gradient function
 */
static const char *gradient_bare_name(const char *name, size_t *len,
		bool *repeating, bool *prefixed)
{
	static const char *const prefixes[] = {
		"-webkit-", "-moz-", "-o-", "-ms-"
	};
	unsigned i;

	*repeating = false;
	*prefixed = false;

	for (i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
		size_t plen = strlen(prefixes[i]);

		if (*len > plen && strncasecmp(name, prefixes[i], plen) == 0) {
			name += plen;
			*len -= plen;
			*prefixed = true;
			break;
		}
	}

	if (*len > 10 && strncasecmp(name, "repeating-", 10) == 0) {
		name += 10;
		*len -= 10;
		*repeating = true;
	}

	if (*len == 15 && strncasecmp(name, "linear-gradient", 15) == 0)
		return name;
	if (*len == 15 && strncasecmp(name, "radial-gradient", 15) == 0)
		return name;
	if (*len == 14 && strncasecmp(name, "conic-gradient", 14) == 0)
		return name;

	return NULL;
}

/* exported function documented in gradient.h */
bool css__gradient_is_function(const css_token *token, bool *repeating)
{
	const char *name;
	size_t len;
	bool prefixed;

	if (token == NULL || token->type != CSS_TOKEN_FUNCTION)
		return false;

	name = lwc_string_data(token->idata);
	len = lwc_string_length(token->idata);

	return gradient_bare_name(name, &len, repeating, &prefixed) != NULL;
}

/**
 * Read `to <side-or-corner>` into a side.
 *
 * The two keywords may come in either order, and one alone is a side.
 */
static css_error parse_side_or_corner(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_gradient_side *side)
{
	bool top = false, bottom = false, left = false, right = false;
	unsigned i;

	for (i = 0; i < 2; i++) {
		const css_token *token;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);

		if (is_kw(c, token, TOP) && !top && !bottom)
			top = true;
		else if (is_kw(c, token, BOTTOM) && !top && !bottom)
			bottom = true;
		else if (is_kw(c, token, LEFT) && !left && !right)
			left = true;
		else if (is_kw(c, token, RIGHT) && !left && !right)
			right = true;
		else
			break;

		parserutils_vector_iterate(vector, ctx);
	}

	if (top && left)
		*side = CSS_GRADIENT_SIDE_TOP_LEFT;
	else if (top && right)
		*side = CSS_GRADIENT_SIDE_TOP_RIGHT;
	else if (bottom && left)
		*side = CSS_GRADIENT_SIDE_BOTTOM_LEFT;
	else if (bottom && right)
		*side = CSS_GRADIENT_SIDE_BOTTOM_RIGHT;
	else if (top)
		*side = CSS_GRADIENT_SIDE_TOP;
	else if (bottom)
		*side = CSS_GRADIENT_SIDE_BOTTOM;
	else if (left)
		*side = CSS_GRADIENT_SIDE_LEFT;
	else if (right)
		*side = CSS_GRADIENT_SIDE_RIGHT;
	else
		return CSS_INVALID;

	return CSS_OK;
}

/** The side a prefixed gradient points AT, given the side it comes FROM. */
static css_gradient_side side_opposite(css_gradient_side side)
{
	switch (side) {
	case CSS_GRADIENT_SIDE_TOP:		return CSS_GRADIENT_SIDE_BOTTOM;
	case CSS_GRADIENT_SIDE_BOTTOM:		return CSS_GRADIENT_SIDE_TOP;
	case CSS_GRADIENT_SIDE_LEFT:		return CSS_GRADIENT_SIDE_RIGHT;
	case CSS_GRADIENT_SIDE_RIGHT:		return CSS_GRADIENT_SIDE_LEFT;
	case CSS_GRADIENT_SIDE_TOP_LEFT:	return CSS_GRADIENT_SIDE_BOTTOM_RIGHT;
	case CSS_GRADIENT_SIDE_TOP_RIGHT:	return CSS_GRADIENT_SIDE_BOTTOM_LEFT;
	case CSS_GRADIENT_SIDE_BOTTOM_LEFT:	return CSS_GRADIENT_SIDE_TOP_RIGHT;
	case CSS_GRADIENT_SIDE_BOTTOM_RIGHT:	return CSS_GRADIENT_SIDE_TOP_LEFT;
	default:				return side;
	}
}

/** A <position>: one or two components, keywords or lengths. */
static css_error parse_position(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_gradient *g)
{
	unsigned i;

	g->pos_x = INTTOFIX(50);
	g->pos_x_unit = CSS_UNIT_PCT;
	g->pos_y = INTTOFIX(50);
	g->pos_y_unit = CSS_UNIT_PCT;

	for (i = 0; i < 2; i++) {
		const css_token *token;
		css_fixed length = 0;
		uint32_t unit = 0;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL)
			break;

		if (is_kw(c, token, LEFT)) {
			g->pos_x = 0; g->pos_x_unit = CSS_UNIT_PCT;
		} else if (is_kw(c, token, RIGHT)) {
			g->pos_x = INTTOFIX(100); g->pos_x_unit = CSS_UNIT_PCT;
		} else if (is_kw(c, token, TOP)) {
			g->pos_y = 0; g->pos_y_unit = CSS_UNIT_PCT;
		} else if (is_kw(c, token, BOTTOM)) {
			g->pos_y = INTTOFIX(100); g->pos_y_unit = CSS_UNIT_PCT;
		} else if (is_kw(c, token, CENTER)) {
			/* Already the default on both axes. */
		} else {
			css_error error;

			if (token->type != CSS_TOKEN_DIMENSION &&
					token->type != CSS_TOKEN_NUMBER &&
					token->type != CSS_TOKEN_PERCENTAGE)
				break;

			error = css__parse_unit_specifier(c, vector, ctx,
					UNIT_PX, &length, &unit);
			if (error != CSS_OK)
				return error;

			if (i == 0) {
				g->pos_x = length;
				g->pos_x_unit = css__to_css_unit(unit);
			} else {
				g->pos_y = length;
				g->pos_y_unit = css__to_css_unit(unit);
			}

			g->has_position = true;
			continue;
		}

		g->has_position = true;
		parserutils_vector_iterate(vector, ctx);
	}

	return CSS_OK;
}

/**
 * Read the colour stop list, up to the closing bracket.
 *
 * A stop is `<color> <length-percentage>{0,2}`; the two-position form is
 * shorthand for the same colour twice. A bare position with no colour is a
 * colour hint, which says where the midpoint of the previous transition falls;
 * it is kept as a stop with no colour of its own so a renderer that
 * understands hints can use it and one that does not can skip it.
 */
static css_error parse_stops(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_gradient *g)
{
	while (true) {
		const css_token *token;
		css_gradient_stop stop;
		uint16_t cvalue = 0;
		uint32_t colour = 0;
		css_error error;
		unsigned n_pos;

		memset(&stop, 0, sizeof(stop));

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL)
			return CSS_INVALID;

		if (tokenIsChar(token, ')'))
			break;

		if (tokenIsChar(token, ',')) {
			parserutils_vector_iterate(vector, ctx);
			continue;
		}

		/* A colour, unless this is a bare-position hint. */
		if (token->type == CSS_TOKEN_DIMENSION ||
				token->type == CSS_TOKEN_PERCENTAGE ||
				token->type == CSS_TOKEN_NUMBER) {
			stop.is_hint = true;
		} else {
			error = css__parse_colour_specifier(c, vector, ctx,
					&cvalue, &colour);
			if (error != CSS_OK)
				return error;
			stop.color = colour;
		}

		/* Zero, one or two positions. */
		for (n_pos = 0; n_pos < 2; n_pos++) {
			css_fixed length = 0;
			uint32_t unit = 0;

			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
			if (token == NULL)
				return CSS_INVALID;

			if (token->type != CSS_TOKEN_DIMENSION &&
					token->type != CSS_TOKEN_PERCENTAGE &&
					token->type != CSS_TOKEN_NUMBER)
				break;

			error = css__parse_unit_specifier(c, vector, ctx,
					UNIT_PCT, &length, &unit);
			if (error != CSS_OK)
				return error;

			if (g->n_stops >= CSS_GRADIENT_MAX_STOPS)
				return CSS_INVALID;

			stop.has_position = true;
			stop.position = length;
			stop.unit = css__to_css_unit(unit);

			if (n_pos == 0) {
				g->stops[g->n_stops++] = stop;
			} else {
				/* `red 20% 40%` is two stops of one colour. */
				g->stops[g->n_stops++] = stop;
			}
		}

		if (n_pos == 0) {
			if (g->n_stops >= CSS_GRADIENT_MAX_STOPS)
				return CSS_INVALID;
			g->stops[g->n_stops++] = stop;
		}
	}

	/* A gradient needs somewhere to go. */
	if (g->n_stops < 2)
		return CSS_INVALID;

	return CSS_OK;
}

/* exported function documented in gradient.h */
css_error css__parse_gradient(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint32_t *index)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	const char *name;
	size_t len;
	bool repeating = false, prefixed = false;
	css_gradient g;
	css_error error;

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || token->type != CSS_TOKEN_FUNCTION) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	name = lwc_string_data(token->idata);
	len = lwc_string_length(token->idata);
	name = gradient_bare_name(name, &len, &repeating, &prefixed);
	if (name == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	memset(&g, 0, sizeof(g));
	g.repeating = repeating;
	g.pos_x = INTTOFIX(50);
	g.pos_x_unit = CSS_UNIT_PCT;
	g.pos_y = INTTOFIX(50);
	g.pos_y_unit = CSS_UNIT_PCT;

	if (len == 15 && strncasecmp(name, "linear-gradient", 15) == 0) {
		g.kind = CSS_GRADIENT_LINEAR;
		/* CSS Images 3: the initial direction is `to bottom`. */
		g.side = CSS_GRADIENT_SIDE_BOTTOM;
	} else if (len == 15 && strncasecmp(name, "radial-gradient", 15) == 0) {
		g.kind = CSS_GRADIENT_RADIAL;
		g.shape = CSS_GRADIENT_SHAPE_ELLIPSE;
		g.extent = CSS_GRADIENT_EXTENT_FARTHEST_CORNER;
	} else {
		g.kind = CSS_GRADIENT_CONIC;
	}

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	/* ---- the bit before the stops, which every kind spells its own way */
	if (g.kind == CSS_GRADIENT_LINEAR) {
		if (is_kw(c, token, TO_KW)) {
			parserutils_vector_iterate(vector, ctx);
			error = parse_side_or_corner(c, vector, ctx, &g.side);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}
		} else if (token->type == CSS_TOKEN_DIMENSION ||
				token->type == CSS_TOKEN_NUMBER) {
			css_fixed length = 0;
			uint32_t unit = 0;

			error = css__parse_unit_specifier(c, vector, ctx,
					UNIT_DEG, &length, &unit);
			if (error != CSS_OK || (unit & UNIT_ANGLE) == 0) {
				*ctx = orig_ctx;
				return CSS_INVALID;
			}

			g.angle = length;
			g.side = CSS_GRADIENT_SIDE_NONE;
		} else if (prefixed) {
			/* The legacy prefixed grammar names the side the
			 * gradient comes FROM, with no `to`. */
			css_gradient_side from = CSS_GRADIENT_SIDE_NONE;

			if (parse_side_or_corner(c, vector, ctx, &from) ==
					CSS_OK)
				g.side = side_opposite(from);
		}
	} else if (g.kind == CSS_GRADIENT_RADIAL) {
		unsigned i;

		for (i = 0; i < 3; i++) {
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
			if (token == NULL)
				break;

			if (is_kw(c, token, CIRCLE)) {
				g.shape = CSS_GRADIENT_SHAPE_CIRCLE;
			} else if (is_kw(c, token, ELLIPSE)) {
				g.shape = CSS_GRADIENT_SHAPE_ELLIPSE;
			} else if (is_kw(c, token, CLOSEST_SIDE)) {
				g.extent = CSS_GRADIENT_EXTENT_CLOSEST_SIDE;
			} else if (is_kw(c, token, CLOSEST_CORNER)) {
				g.extent = CSS_GRADIENT_EXTENT_CLOSEST_CORNER;
			} else if (is_kw(c, token, FARTHEST_SIDE)) {
				g.extent = CSS_GRADIENT_EXTENT_FARTHEST_SIDE;
			} else if (is_kw(c, token, FARTHEST_CORNER)) {
				g.extent = CSS_GRADIENT_EXTENT_FARTHEST_CORNER;
			} else if (token->type == CSS_TOKEN_DIMENSION ||
					token->type == CSS_TOKEN_PERCENTAGE) {
				css_fixed length = 0;
				uint32_t unit = 0;

				error = css__parse_unit_specifier(c, vector,
						ctx, UNIT_PX, &length, &unit);
				if (error != CSS_OK) {
					*ctx = orig_ctx;
					return error;
				}

				if (g.extent != CSS_GRADIENT_EXTENT_LENGTH) {
					g.extent = CSS_GRADIENT_EXTENT_LENGTH;
					g.size_a = length;
					g.size_a_unit = css__to_css_unit(unit);
					/* A circle has one radius. */
					g.size_b = length;
					g.size_b_unit = g.size_a_unit;
				} else {
					g.size_b = length;
					g.size_b_unit = css__to_css_unit(unit);
				}
				continue;
			} else {
				break;
			}

			parserutils_vector_iterate(vector, ctx);
		}

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (is_kw(c, token, AT_KW)) {
			parserutils_vector_iterate(vector, ctx);
			error = parse_position(c, vector, ctx, &g);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}
		}
	} else {
		if (is_kw(c, token, FROM_KW)) {
			css_fixed length = 0;
			uint32_t unit = 0;

			parserutils_vector_iterate(vector, ctx);
			consumeWhitespace(vector, ctx);

			error = css__parse_unit_specifier(c, vector, ctx,
					UNIT_DEG, &length, &unit);
			if (error != CSS_OK || (unit & UNIT_ANGLE) == 0) {
				*ctx = orig_ctx;
				return CSS_INVALID;
			}

			g.angle = length;
		}

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (is_kw(c, token, AT_KW)) {
			parserutils_vector_iterate(vector, ctx);
			error = parse_position(c, vector, ctx, &g);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}
		}
	}

	/* ---- `in <colour-space>`, CSS Images 4.
	 *
	 * Which space the intermediate colours are mixed in changes only those
	 * colours, never whether the value is a gradient or where it goes, so
	 * the space is consumed and the stops are interpolated in sRGB. A
	 * declaration is not worth dropping over it. */
	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);
	if (is_kw(c, token, IN_KW)) {
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);

		/* The space, plus an optional `shorter/longer/... hue`. */
		while (true) {
			token = parserutils_vector_peek(vector, *ctx);
			if (token == NULL || token->type != CSS_TOKEN_IDENT)
				break;
			parserutils_vector_iterate(vector, ctx);
			consumeWhitespace(vector, ctx);
		}
	}

	/* A direction, a shape or a colour space is followed by a comma; a
	 * gradient that begins with its stops is not. */
	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);
	if (tokenIsChar(token, ','))
		parserutils_vector_iterate(vector, ctx);

	error = parse_stops(c, vector, ctx, &g);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || tokenIsChar(token, ')') == false) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	error = gradient_intern(&g, index);
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}
