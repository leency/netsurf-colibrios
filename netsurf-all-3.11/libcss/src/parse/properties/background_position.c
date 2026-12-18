/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include <assert.h>
#include <string.h>

#include <libcss/computed.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "calc.h"
#include "select/helpers.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

enum background_position_kw {
	BGPOS_KW_NONE,
	BGPOS_KW_LEFT,
	BGPOS_KW_RIGHT,
	BGPOS_KW_TOP,
	BGPOS_KW_BOTTOM,
	BGPOS_KW_CENTER
};

/**
 * Which position keyword, if any, this token is.
 */
static enum background_position_kw css__background_position_kw(
		css_language *c, const css_token *token)
{
	bool match;

	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return BGPOS_KW_NONE;

	if (lwc_string_caseless_isequal(token->idata, c->strings[LEFT],
			&match) == lwc_error_ok && match)
		return BGPOS_KW_LEFT;
	if (lwc_string_caseless_isequal(token->idata, c->strings[RIGHT],
			&match) == lwc_error_ok && match)
		return BGPOS_KW_RIGHT;
	if (lwc_string_caseless_isequal(token->idata, c->strings[TOP],
			&match) == lwc_error_ok && match)
		return BGPOS_KW_TOP;
	if (lwc_string_caseless_isequal(token->idata, c->strings[BOTTOM],
			&match) == lwc_error_ok && match)
		return BGPOS_KW_BOTTOM;
	if (lwc_string_caseless_isequal(token->idata, c->strings[CENTER],
			&match) == lwc_error_ok && match)
		return BGPOS_KW_CENTER;

	return BGPOS_KW_NONE;
}

/**
 * Does this declaration use the three- or four-value edge-offset syntax?
 *
 * Counts components without consuming anything: one and two component forms
 * stay on the original two-value path, which handles the bare-length cases
 * (`10px 20px`) the edge-offset grammar does not allow.
 */
static bool css__background_position_is_edge_offset(css_language *c,
		const parserutils_vector *vector, int32_t ctx)
{
	int count = 0;

	while (count < 4) {
		const css_token *token = parserutils_vector_peek(vector, ctx);

		if (token == NULL)
			break;
		if (token->type == CSS_TOKEN_S) {
			ctx++;
			continue;
		}
		if (css__is_calc_token(token)) {
			/* One component, however many tokens it spans.
			 * Walking into it would count `50vw` as a component
			 * of its own and put `right calc(50vw - 102px)
			 * bottom 48px` back on the two-value path, where it
			 * does not parse -- which is how www.firefox.com's
			 * diving fox lost its `bottom` anchor and was painted
			 * at 0% 0%, over the banner's heading. */
			int depth = 0;

			do {
				if (token->type == CSS_TOKEN_FUNCTION)
					depth++;
				else if (tokenIsChar(token, ')'))
					depth--;
				ctx++;
				token = parserutils_vector_peek(vector, ctx);
			} while (depth > 0 && token != NULL);

			count++;
			continue;
		}
		if (token->type == CSS_TOKEN_IDENT) {
			if (css__background_position_kw(c, token) ==
					BGPOS_KW_NONE)
				break;
		} else if (token->type != CSS_TOKEN_DIMENSION &&
				token->type != CSS_TOKEN_NUMBER &&
				token->type != CSS_TOKEN_PERCENTAGE) {
			break;
		}
		count++;
		ctx++;
	}

	return count >= 3;
}

/**
 * Turn an edge keyword plus an offset into the axis value to emit.
 *
 * `left 32px` is just the length; `right 32px` is 32px from the far edge,
 * which is the position `calc(100% - 32px)` names -- background-position
 * percentages resolve against the box minus the image, so that is the same
 * point. A percentage offset needs no expression at all: `right 20%` is 80%.
 *
 * \param far     Offset is measured from the right/bottom edge
 * \param length  In: the offset. Out: the value to emit
 * \param unit    In: the offset's unit. Out: the unit to emit
 * \return CSS_OK on success, appropriate error otherwise
 */
static css_error css__background_position_offset(bool far,
		css_fixed *length, uint32_t *unit)
{
	uint32_t index = 0;
	css_error error;

	if (far == false)
		return CSS_OK;

	if (*unit == UNIT_PCT) {
		*length = INTTOFIX(100) - *length;
		return CSS_OK;
	}

	if (*unit == UNIT_CALC) {
		/* The offset is an expression already: `100% - <it>`. */
		error = css__calc_intern_edge_offset_expr(
				(uint32_t) *length, &index);
		if (error != CSS_OK)
			return error;

		*length = (css_fixed) index;

		return CSS_OK;
	}

	error = css__calc_intern_edge_offset(*length,
			css__to_css_unit(*unit), &index);
	if (error != CSS_OK)
		return error;

	/* The index rides in the value slot until compute time collapses it,
	 * the same way css__parse_unit_specifier() hands on a calc(). */
	*length = (css_fixed) index;
	*unit = UNIT_CALC;

	return CSS_OK;
}

/**
 * Parse the three- or four-value edge-offset syntax.
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context, advanced past the value
 * \param value   Receives the horizontal and vertical opcode values
 * \param length  Receives the lengths, where an axis needs one
 * \param unit    Receives the units, where an axis needs one
 * \return CSS_OK on success, CSS_INVALID if the input is not valid
 */
static css_error css__parse_background_position_edges(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint16_t *value, css_fixed *length, uint32_t *unit)
{
	enum background_position_kw kw[2] = { BGPOS_KW_NONE, BGPOS_KW_NONE };
	enum background_position_kw part_kw[2];
	css_fixed part_length[2] = { 0, 0 };
	uint32_t part_unit[2] = { 0, 0 };
	bool part_has_offset[2] = { false, false };
	bool has_offset[2] = { false, false };
	bool seen[2] = { false, false };
	css_error error;
	int parts = 0;
	int i;

	/* Collect the components first. `center` cannot be given an axis as
	 * it is read -- in `center left 12px` it is the vertical one, in
	 * `center top 12px` the horizontal -- so which axis is free is only
	 * known once the keyword that names its own axis has been seen. */
	while (parts < 2) {
		const css_token *token = parserutils_vector_peek(vector, *ctx);
		enum background_position_kw k =
				css__background_position_kw(c, token);

		if (k == BGPOS_KW_NONE)
			break;

		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);

		part_kw[parts] = k;

		/* An offset may follow, except after `center`. */
		token = parserutils_vector_peek(vector, *ctx);
		if (k != BGPOS_KW_CENTER && token != NULL &&
				(token->type == CSS_TOKEN_DIMENSION ||
				 token->type == CSS_TOKEN_NUMBER ||
				 token->type == CSS_TOKEN_PERCENTAGE ||
				 css__is_calc_token(token))) {
			error = css__parse_unit_specifier(c, vector, ctx,
					UNIT_PX, &part_length[parts],
					&part_unit[parts]);
			if (error != CSS_OK)
				return error;

			if (part_unit[parts] & UNIT_ANGLE ||
					part_unit[parts] & UNIT_TIME ||
					part_unit[parts] & UNIT_FREQ)
				return CSS_INVALID;

			part_has_offset[parts] = true;
			consumeWhitespace(vector, ctx);
		}

		parts++;
	}

	/* Place the components that name their own axis, then let `center`
	 * have whatever is left. */
	for (i = 0; i < parts; i++) {
		int axis;

		if (part_kw[i] == BGPOS_KW_CENTER)
			continue;

		axis = (part_kw[i] == BGPOS_KW_LEFT ||
				part_kw[i] == BGPOS_KW_RIGHT) ? 0 : 1;

		if (seen[axis])
			return CSS_INVALID;

		seen[axis] = true;
		kw[axis] = part_kw[i];
		has_offset[axis] = part_has_offset[i];
		length[axis] = part_length[i];
		unit[axis] = part_unit[i];
	}

	for (i = 0; i < parts; i++) {
		int axis;

		if (part_kw[i] != BGPOS_KW_CENTER)
			continue;

		if (seen[0] == false)
			axis = 0;
		else if (seen[1] == false)
			axis = 1;
		else
			return CSS_INVALID;

		seen[axis] = true;
		kw[axis] = BGPOS_KW_CENTER;
	}

	/* Both axes must have been named: a lone `right 32px` is the
	 * two-value grammar's business, and this path is only entered with
	 * three or more components. */
	if (seen[0] == false || seen[1] == false)
		return CSS_INVALID;

	for (i = 0; i < 2; i++) {
		bool far = (kw[i] == BGPOS_KW_RIGHT || kw[i] == BGPOS_KW_BOTTOM);

		/* A zero offset is the edge itself, so keep the keyword rather
		 * than build an expression for `100% - 0`. */
		if (has_offset[i] && length[i] == 0)
			has_offset[i] = false;

		if (has_offset[i] == false) {
			switch (kw[i]) {
			case BGPOS_KW_LEFT:
				value[i] = BACKGROUND_POSITION_HORZ_LEFT;
				break;
			case BGPOS_KW_RIGHT:
				value[i] = BACKGROUND_POSITION_HORZ_RIGHT;
				break;
			case BGPOS_KW_TOP:
				value[i] = BACKGROUND_POSITION_VERT_TOP;
				break;
			case BGPOS_KW_BOTTOM:
				value[i] = BACKGROUND_POSITION_VERT_BOTTOM;
				break;
			default:
				value[i] = (i == 0) ?
						BACKGROUND_POSITION_HORZ_CENTER :
						BACKGROUND_POSITION_VERT_CENTER;
				break;
			}
			continue;
		}

		error = css__background_position_offset(far, &length[i],
				&unit[i]);
		if (error != CSS_OK)
			return error;

		value[i] = (i == 0) ? BACKGROUND_POSITION_HORZ_SET :
				BACKGROUND_POSITION_VERT_SET;
	}

	return CSS_OK;
}

/**
 * Parse background-position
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
static css_error css__parse_position_pair(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, uint16_t prop)
{
	int32_t orig_ctx = *ctx;
	css_error error;
	const css_token *token;
	uint8_t flags = 0;
	uint16_t value[2] = { 0 };
	css_fixed length[2] = { 0 };
	uint32_t unit[2] = { 0 };
	bool match;

	/* [length | percentage | IDENT(left, right, top, bottom, center)]{1,2}
	 * | IDENT(inherit) */
	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	if (token->type == CSS_TOKEN_IDENT &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[INHERIT],
			&match) == lwc_error_ok && match)) {
		parserutils_vector_iterate(vector, ctx);
		flags = FLAG_INHERIT;
	} else if (token->type == CSS_TOKEN_IDENT &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[INITIAL],
			&match) == lwc_error_ok && match)) {
		parserutils_vector_iterate(vector, ctx);
		flags = FLAG_INITIAL;
	} else if (token->type == CSS_TOKEN_IDENT &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[REVERT],
			&match) == lwc_error_ok && match)) {
		parserutils_vector_iterate(vector, ctx);
		flags = FLAG_REVERT;
	} else if (token->type == CSS_TOKEN_IDENT &&
			(lwc_string_caseless_isequal(
			token->idata, c->strings[UNSET],
			&match) == lwc_error_ok && match)) {
		parserutils_vector_iterate(vector, ctx);
		flags = FLAG_UNSET;
	} else if (css__background_position_is_edge_offset(c, vector, *ctx)) {
		/* [left|center|right] <length-percentage>? &&
		 * [top|center|bottom] <length-percentage>?  (CSS Backgrounds 3
		 * section 3.6). The two-value grammar below cannot carry an
		 * offset alongside a keyword, so such a declaration used to be
		 * rejected outright and the property stayed at its initial 0%
		 * 0%. sublimetext.com places its decorative watermark with
		 * `background-position: right 32px bottom 0`, which put it in
		 * the opposite corner. */
		error = css__parse_background_position_edges(c, vector, ctx,
				value, length, unit);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
	} else {
		int i;

		for (i = 0; i < 2; i++) {
			token = parserutils_vector_peek(vector, *ctx);
			if (token == NULL)
				break;

			if (token->type == CSS_TOKEN_IDENT) {
				if ((lwc_string_caseless_isequal(
						token->idata, c->strings[LEFT],
						&match) == lwc_error_ok &&
						match)) {
					value[i] =
						BACKGROUND_POSITION_HORZ_LEFT;
				} else if ((lwc_string_caseless_isequal(
						token->idata, c->strings[RIGHT],
						&match) == lwc_error_ok &&
						match)) {
					value[i] =
						BACKGROUND_POSITION_HORZ_RIGHT;
				} else if ((lwc_string_caseless_isequal(
						token->idata, c->strings[TOP],
						&match) == lwc_error_ok &&
						match)) {
					value[i] = BACKGROUND_POSITION_VERT_TOP;
				} else if ((lwc_string_caseless_isequal(
						token->idata,
						c->strings[BOTTOM],
						&match) == lwc_error_ok &&
						match)) {
					value[i] =
						BACKGROUND_POSITION_VERT_BOTTOM;
				} else if ((lwc_string_caseless_isequal(
						token->idata,
						c->strings[CENTER],
						&match) == lwc_error_ok &&
						match)) {
					/* We'll fix this up later */
					value[i] =
						BACKGROUND_POSITION_VERT_CENTER;
				} else if (i == 1) {
					/* Second pass, so ignore this one */
					break;
				} else {
					/* First pass, so invalid */
					*ctx = orig_ctx;
					return CSS_INVALID;
				}

				parserutils_vector_iterate(vector, ctx);
			} else if (token->type == CSS_TOKEN_DIMENSION ||
					token->type == CSS_TOKEN_NUMBER ||
					token->type == CSS_TOKEN_PERCENTAGE ||
					css__is_calc_token(token)) {
				error = css__parse_unit_specifier(c, vector, ctx,
						UNIT_PX, &length[i], &unit[i]);
				if (error != CSS_OK) {
					*ctx = orig_ctx;
					return error;
				}

				if (unit[i] & UNIT_ANGLE ||
						unit[i] & UNIT_TIME ||
						unit[i] & UNIT_FREQ) {
					*ctx = orig_ctx;
					return CSS_INVALID;
				}

				/* We'll fix this up later, too */
				value[i] = BACKGROUND_POSITION_VERT_SET;
			} else {
				if (i == 1) {
					/* Second pass, so ignore */
					break;
				} else {
					/* First pass, so invalid */
					*ctx = orig_ctx;
					return CSS_INVALID;
				}
			}

			consumeWhitespace(vector, ctx);
		}

		assert(i != 0);

		/* Now, sort out the mess we've got */
		if (i == 1) {
			assert(BACKGROUND_POSITION_VERT_CENTER ==
					BACKGROUND_POSITION_HORZ_CENTER);

			/* Only one value, so the other is center */
			switch (value[0]) {
			case BACKGROUND_POSITION_HORZ_LEFT:
			case BACKGROUND_POSITION_HORZ_RIGHT:
			case BACKGROUND_POSITION_VERT_CENTER:
			case BACKGROUND_POSITION_VERT_TOP:
			case BACKGROUND_POSITION_VERT_BOTTOM:
				break;
			case BACKGROUND_POSITION_VERT_SET:
				value[0] = BACKGROUND_POSITION_HORZ_SET;
				break;
			}

			value[1] = BACKGROUND_POSITION_VERT_CENTER;
		} else if (value[0] != BACKGROUND_POSITION_VERT_SET &&
				value[1] != BACKGROUND_POSITION_VERT_SET) {
			/* Two keywords. Verify the axes differ */
			if (((value[0] & 0xf) != 0 && (value[1] & 0xf) != 0) ||
					((value[0] & 0xf0) != 0 &&
						(value[1] & 0xf0) != 0)) {
				*ctx = orig_ctx;
				return CSS_INVALID;
			}
		} else {
			/* One or two non-keywords. First is horizontal */
			if (value[0] == BACKGROUND_POSITION_VERT_SET)
				value[0] = BACKGROUND_POSITION_HORZ_SET;

			/* Verify the axes differ */
			if (((value[0] & 0xf) != 0 && (value[1] & 0xf) != 0) ||
					((value[0] & 0xf0) != 0 &&
						(value[1] & 0xf0) != 0)) {
				*ctx = orig_ctx;
				return CSS_INVALID;
			}
		}
	}

	error = css__stylesheet_style_appendOPV(result, prop, flags,
					       value[0] | value[1]);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	if ((flags & FLAG_INHERIT) == false) {
		if (value[0] == BACKGROUND_POSITION_HORZ_SET) {
			error = css__stylesheet_style_append(result, length[0]);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}

			error = css__stylesheet_style_append(result, unit[0]);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}
		}
		if (value[1] == BACKGROUND_POSITION_VERT_SET) {
			error = css__stylesheet_style_append(result, length[1]);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}

			error = css__stylesheet_style_append(result, unit[1]);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}
		}
	}

	return CSS_OK;
}

/* One layer's worth of background-position. The `background` shorthand and
 * mask-position split their own lists, so this is what they call. */
css_error css__parse_background_position(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return css__parse_position_pair(c, vector, ctx, result,
			CSS_PROP_BACKGROUND_POSITION);
}

/**
 * Parse the background-position property: a comma-separated list, one
 * position per background layer (CSS Backgrounds 3 section 3.6).
 *
 * The first position is the property proper -- what layer 0 uses, and what
 * everything predating layers reads -- and the rest go out as per-layer
 * overrides. A layer the list is too short to reach keeps falling back to
 * layer 0's position rather than cycling the list, which agrees with the
 * spec whenever the list has one entry and differs only for the layers a
 * longer-but-still-short list would wrap onto.
 *
 * The list used to be rejected outright, taking the whole declaration with
 * it and leaving every layer at whatever a preceding single-valued rule
 * said. discord.com paints its hero as two backgrounds on one div --
 * `background-position: 86% 90%, 50%` over a base rule's `50%` -- so the
 * character meant to stand at the right of the phone was drawn centred over
 * the monitor, at the size its own dropped `background-size` list left it.
 */
css_error css__parse_background_position_prop(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_error error;

	error = css__parse_background_position(c, vector, ctx, result);
	if (error != CSS_OK)
		return error;

	error = css__parse_background_layer_tail(c, vector, ctx, result,
			CSS_BG_LAYER_POSITION,
			css__parse_background_position);
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/* `transform-origin` shares background-position's grammar and encoding; the
 * rarely-written third (z) component is not accepted. */
css_error css__parse_transform_origin(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return css__parse_position_pair(c, vector, ctx, result,
			CSS_PROP_TRANSFORM_ORIGIN);
}

/* `perspective-origin` (CSS Transforms 2 section 12) is a <position>
 * too, encoded as background-position is. */
css_error css__parse_perspective_origin(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return css__parse_position_pair(c, vector, ctx, result,
			CSS_PROP_PERSPECTIVE_ORIGIN);
}

/**
 * Parse object-position
 *
 * Same `<position>` grammar as background-position, and the same job: it says
 * which part of the picture is kept when `object-fit: cover` crops it. Without
 * it every cropped image is centred, and a design that means to show the top
 * of something -- Tailwind's `object-top` on a phone mock-up, a portrait
 * cropped to a square avatar -- loses the part that mattered.
 */
css_error css__parse_object_position(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return css__parse_position_pair(c, vector, ctx, result,
			CSS_PROP_OBJECT_POSITION);
}

/**
 * Parse one axis of background-position
 *
 * `background-position-x` and `-y` are the longhands the shorthand above
 * expands to (CSS Backgrounds 4 section 3.6). They exist because an author
 * wants to move a sprite along one axis and leave the other where the
 * stylesheet put it -- `background-position-x: right 20px` over a rule that
 * already set the vertical half -- and because a script animating a sprite
 * sheet writes one axis per frame.
 *
 * Only the single-layer grammar is accepted, because that is all the computed
 * style can hold: it carries one horizontal and one vertical value, not a list
 * of them. A comma list is refused outright rather than silently taking its
 * first layer, which matches `background-position` itself.
 *
 * \param c        Parsing context
 * \param vector   Vector of tokens to process
 * \param ctx      Pointer to vector iteration context
 * \param result   resulting style
 * \param horz     Parsing the horizontal axis
 * \return CSS_OK on success,
 *	   CSS_NOMEM on memory exhaustion,
 *	   CSS_INVALID if the input is not valid
 */
static css_error css__parse_background_position_axis(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, bool horz)
{
	int32_t orig_ctx = *ctx;
	const opcode_t op = horz ? CSS_PROP_BACKGROUND_POSITION_X :
				   CSS_PROP_BACKGROUND_POSITION_Y;
	const css_token *token;
	enum background_position_kw kw;
	enum flag_value flag_value;
	css_fixed length = 0;
	uint32_t unit = 0;
	uint16_t value;
	bool far = false;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value, op);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);
		return error;
	}

	kw = css__background_position_kw(c, token);

	/* An edge keyword must belong to the axis being set: `left` names no
	 * vertical position, and taking it would place the image somewhere the
	 * author did not ask for. */
	if (kw != BGPOS_KW_NONE && kw != BGPOS_KW_CENTER) {
		bool kw_horz = (kw == BGPOS_KW_LEFT || kw == BGPOS_KW_RIGHT);

		if (kw_horz != horz) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
	}

	if (kw != BGPOS_KW_NONE) {
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);

		far = (kw == BGPOS_KW_RIGHT || kw == BGPOS_KW_BOTTOM);

		token = parserutils_vector_peek(vector, *ctx);
		if (kw == BGPOS_KW_CENTER || token == NULL ||
				tokenIsChar(token, ',')) {
			/* A bare keyword. `center` is 50% on either axis;
			 * left/top are 0% and right/bottom 100%. */
			if (kw == BGPOS_KW_CENTER)
				value = horz ?
					BACKGROUND_POSITION_HORZ_CENTER :
					BACKGROUND_POSITION_VERT_CENTER;
			else if (kw == BGPOS_KW_LEFT)
				value = BACKGROUND_POSITION_HORZ_LEFT;
			else if (kw == BGPOS_KW_RIGHT)
				value = BACKGROUND_POSITION_HORZ_RIGHT;
			else if (kw == BGPOS_KW_TOP)
				value = BACKGROUND_POSITION_VERT_TOP;
			else
				value = BACKGROUND_POSITION_VERT_BOTTOM;

			error = css__stylesheet_style_appendOPV(result, op, 0,
					value);
			if (error != CSS_OK)
				*ctx = orig_ctx;
			return error;
		}
	}

	/* A length or percentage, possibly measured from the far edge. */
	error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
			&length, &unit);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	if ((unit & UNIT_ANGLE) || (unit & UNIT_TIME) ||
			(unit & UNIT_FREQ)) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	error = css__background_position_offset(far, &length, &unit);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	value = horz ? BACKGROUND_POSITION_HORZ_SET :
		       BACKGROUND_POSITION_VERT_SET;

	error = css__stylesheet_style_appendOPV(result, op, 0, value);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	error = css__stylesheet_style_append(result, length);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	error = css__stylesheet_style_append(result, unit);
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/* exported functions documented in parse/properties/properties.h */
css_error css__parse_background_position_x(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return css__parse_background_position_axis(c, vector, ctx, result,
			true);
}

css_error css__parse_background_position_y(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return css__parse_background_position_axis(c, vector, ctx, result,
			false);
}
