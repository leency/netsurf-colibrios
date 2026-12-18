/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

#include <assert.h>
#include <string.h>

#include <libcss/computed.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/**
 * Description of one transform function's argument list.
 *
 * `min`/`max` differ where the shorthand forms of a function drop trailing
 * arguments -- translate(x) means translate(x, 0), scale(s) means
 * scale(s, s). Filling those in is left to the consumer of the computed
 * value, which knows the defaults; the parser records only what was written,
 * so the stored value keeps saying what the stylesheet said.
 */
struct transform_fn {
	uint16_t name;		/**< Index into css_language::strings */
	uint8_t type;		/**< css_transform_function_e */
	uint8_t min;		/**< Fewest arguments accepted */
	uint8_t max;		/**< Most arguments accepted */
	uint8_t arg;		/**< What the arguments are: TF_* below */
	uint8_t axis;		/**< 0 = both, 1 = X only, 2 = Y only,
				 *   3 = neither (a Z-axis function, kept so
				 *   the declaration parses),
				 *   4 = a 3D triple whose Z is dropped,
				 *   5 = matrix3d(), folded onto matrix() */
	uint8_t ident_one;	/**< Omitted argument is 1, not 0 */
};

/* What one function's arguments are, which decides how they are read: a bare
 * <number> cannot go through css__parse_unit_specifier(), because that is a
 * length parser and rejects any non-zero number without a unit. */
#define TF_NUMBER  0
#define TF_LENGTH  1
#define TF_ANGLE   2
/* rotate3d(<number>, <number>, <number>, <angle>): the axis vector is three
 * plain numbers and only the last argument is an angle, so the kind has to be
 * decided per argument rather than per function. */
#define TF_AXIS_ANGLE 3

/* Fold codes for struct transform_fn::axis beyond the single-axis spellings. */
#define TF_FOLD_DROP_Z   4
#define TF_FOLD_MATRIX3D 5

/* Largest argument list the parser READS, which is matrix3d()'s sixteen. More
 * than any item it emits (CSS_TRANSFORM_MAX_ARGS): the 3D forms are folded
 * onto their 2D equivalents before they are stored. */
#define TF_MAX_PARSE_ARGS 16

static const struct transform_fn transform_fns[] = {
	{ MATRIX,     CSS_TRANSFORM_FN_MATRIX,    6, 6, TF_NUMBER, 0, 0 },
	{ TRANSLATE,  CSS_TRANSFORM_FN_TRANSLATE, 1, 2, TF_LENGTH, 0, 0 },
	{ TRANSLATEX, CSS_TRANSFORM_FN_TRANSLATE, 1, 1, TF_LENGTH, 1, 0 },
	{ TRANSLATEY, CSS_TRANSFORM_FN_TRANSLATE, 1, 1, TF_LENGTH, 2, 0 },
	/* The 3D spellings are read for their X and Y only: there is no depth
	 * to render into, but they are what a page reaches for to ask a
	 * compositor for a layer, and rejecting them threw away the whole
	 * declaration -- including the translation that positioned the box. */
	{ TRANSLATE3D, CSS_TRANSFORM_FN_TRANSLATE, 3, 3, TF_LENGTH, 0, 0 },
	{ TRANSLATEZ, CSS_TRANSFORM_FN_TRANSLATE, 1, 1, TF_LENGTH, 3, 0 },
	{ SCALE,      CSS_TRANSFORM_FN_SCALE,     1, 2, TF_NUMBER, 0, 1 },
	{ SCALEX,     CSS_TRANSFORM_FN_SCALE,     1, 1, TF_NUMBER, 1, 1 },
	{ SCALEY,     CSS_TRANSFORM_FN_SCALE,     1, 1, TF_NUMBER, 2, 1 },
	{ ROTATE,     CSS_TRANSFORM_FN_ROTATE,    1, 1, TF_ANGLE,  0, 0 },
	/* rotateZ() is rotate() spelled for a 3D reader; rotate3d() is too
	 * whenever its axis is one of the three. Both are what a page writes
	 * when it wants a compositor layer, and neither parsed -- so a rule
	 * like `translate(-50%,-50%) rotateZ(45deg)` lost its translate as
	 * well and the box did not even land in the right place. */
	{ ROTATEZ,    CSS_TRANSFORM_FN_ROTATE,    1, 1, TF_ANGLE,  0, 0 },
	{ ROTATEX,    CSS_TRANSFORM_FN_ROTATE_X,  1, 1, TF_ANGLE,  0, 0 },
	{ ROTATEY,    CSS_TRANSFORM_FN_ROTATE_Y,  1, 1, TF_ANGLE,  0, 0 },
	{ ROTATE3D,   CSS_TRANSFORM_FN_ROTATE, 4, 4, TF_AXIS_ANGLE, 0, 0 },
	{ SCALE3D,    CSS_TRANSFORM_FN_SCALE,     3, 3, TF_NUMBER,
						TF_FOLD_DROP_Z, 1 },
	{ SCALEZ,     CSS_TRANSFORM_FN_SCALE,     1, 1, TF_NUMBER, 3, 1 },
	{ MATRIX3D,   CSS_TRANSFORM_FN_MATRIX,  16, 16, TF_NUMBER,
						TF_FOLD_MATRIX3D, 0 },
	{ SKEW,       CSS_TRANSFORM_FN_SKEW,      1, 2, TF_ANGLE,  0, 0 },
	{ SKEWX,      CSS_TRANSFORM_FN_SKEW,      1, 1, TF_ANGLE,  1, 0 },
	{ SKEWY,      CSS_TRANSFORM_FN_SKEW,      1, 1, TF_ANGLE,  2, 0 },
	/* Stored, never acted on: see CSS_TRANSFORM_FN_PERSPECTIVE. It has to
	 * PARSE, or the functions beside it in the list go down with it. */
	{ PERSPECTIVE, CSS_TRANSFORM_FN_PERSPECTIVE, 1, 1, TF_LENGTH, 0, 0 }
};

#define N_TRANSFORM_FNS \
		(sizeof(transform_fns) / sizeof(transform_fns[0]))


/**
 * Look up a FUNCTION token against the transform function table.
 */
static const struct transform_fn *transform_fn_lookup(css_language *c,
		const css_token *token)
{
	size_t i;

	for (i = 0; i < N_TRANSFORM_FNS; i++) {
		bool match = false;

		if (lwc_string_caseless_isequal(token->idata,
				c->strings[transform_fns[i].name],
				&match) == lwc_error_ok && match)
			return &transform_fns[i];
	}

	return NULL;
}


/**
 * Append one already-normalised function to the bytecode.
 */
static css_error transform_emit(css_style *result, uint32_t type,
		const css_fixed *args, const uint32_t *units, uint8_t n)
{
	css_error error;
	uint8_t i;

	error = css__stylesheet_style_append(result, type);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_append(result, n);
	if (error != CSS_OK)
		return error;

	for (i = 0; i < n; i++) {
		error = css__stylesheet_style_append(result, args[i]);
		if (error != CSS_OK)
			return error;

		error = css__stylesheet_style_append(result, units[i]);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}


/** transform_emit() for a one-argument function. */
static css_error transform_emit1(css_style *result, uint32_t type,
		css_fixed a, uint32_t ua)
{
	return transform_emit(result, type, &a, &ua, 1);
}


/** transform_emit() for a two-argument function. */
static css_error transform_emit2(css_style *result, uint32_t type,
		css_fixed a, css_fixed b, uint32_t unit)
{
	css_fixed args[2];
	uint32_t units[2];

	args[0] = a;
	args[1] = b;
	units[0] = units[1] = unit;

	return transform_emit(result, type, args, units, 2);
}


/**
 * hypot() for 22.10 fixed point, without leaving the integers.
 *
 * a and b are the value scaled by 1024, so a*a + b*b is the squared length
 * scaled by 1024*1024 and its integer square root is the length scaled by
 * 1024 again -- which is the answer, in the same fixed point. The product
 * needs 64 bits: css_multiply_fixed() would saturate silently.
 */
static css_fixed transform_fixed_hypot(css_fixed a, css_fixed b)
{
	uint64_t s = (uint64_t) ((int64_t) a * a + (int64_t) b * b);
	uint64_t r = 0;
	uint64_t bit = (uint64_t) 1 << 62;

	while (bit > s)
		bit >>= 2;

	while (bit != 0) {
		if (s >= r + bit) {
			s -= r + bit;
			r = (r >> 1) + bit;
		} else {
			r >>= 1;
		}
		bit >>= 2;
	}

	return (css_fixed) r;
}


/**
 * Store `matrix(a, b, c, d, e, f)` as the named functions it is made of.
 *
 * Nothing downstream reads a raw matrix -- the computed value is a list of
 * named functions -- so a matrix that IS a translation, a scale or a quarter
 * turn has to be written out as one. This is not a niche spelling: every JS
 * animation library (GSAP, framer-motion, jQuery) and everything that round-
 * trips a style through `getComputedStyle().transform` emits matrix() and
 * nothing else, so a panel animated into place stayed wherever layout had
 * left it.
 *
 * CSS's matrix(a,b,c,d,e,f) is the affine map
 *
 *      x' = a*x + c*y + e
 *      y' = b*x + d*y + f
 *
 * so (e,f) is a translation whatever else is going on, and the 2x2 part is
 * decomposed as far as the vocabulary reaches:
 *
 *  - b == c == 0 is a pure scale, sign included (a negative one is a mirror,
 *    and a mirror on both axes is the half turn rotate(180deg) folds to).
 *  - a == d and b == -c is a rotation times a uniform scale. The scale is
 *    always recovered; the rotation only where it is a quarter turn, which is
 *    all this port paints anyway.
 *  - anything else has a shear in it, and half a transform puts content
 *    somewhere it belongs in no rendering, so the linear part is dropped.
 */
static css_error transform_emit_matrix(css_style *result, const css_fixed *m)
{
	const css_fixed a = m[0], b = m[1], c = m[2], d = m[3];
	css_error error;

	error = transform_emit2(result, CSS_TRANSFORM_FN_TRANSLATE,
			m[4], m[5], UNIT_PX);
	if (error != CSS_OK)
		return error;

	if (b == 0 && c == 0)
		return transform_emit2(result, CSS_TRANSFORM_FN_SCALE,
				a, d, UNIT_PX);

	if (a == d && b == -c) {
		css_fixed k = transform_fixed_hypot(a, b);

		if (a == 0) {
			/* matrix(0, k, -k, 0) is rotate(90deg) at scale k;
			 * the other sign is the three-quarter turn. */
			error = transform_emit1(result,
					CSS_TRANSFORM_FN_ROTATE,
					INTTOFIX(b > 0 ? 90 : 270), UNIT_DEG);
			if (error != CSS_OK)
				return error;
		}

		if (k != INTTOFIX(1))
			return transform_emit2(result,
					CSS_TRANSFORM_FN_SCALE,
					k, k, UNIT_PX);
	}

	return CSS_OK;
}


/**
 * Fold `matrix3d()` onto matrix() where it is a 2D transform in disguise.
 *
 * The sixteen numbers are column-major, so a plane map occupies m11 m12 /
 * m21 m22 / m41 m42 and every other cell holds the identity's. Anything with
 * real depth in it is dropped -- there is no third dimension to render into
 * -- but it still has to PARSE, or its neighbours in the list go down with it.
 */
static css_error transform_emit_matrix3d(css_style *result,
		const css_fixed *m)
{
	static const uint8_t flat[] = { 2, 3, 6, 7, 8, 9, 11, 14 };
	static const uint8_t unit[] = { 10, 15 };
	css_fixed m2d[6];
	size_t i;

	for (i = 0; i < sizeof(flat) / sizeof(flat[0]); i++) {
		if (m[flat[i]] != 0)
			return CSS_OK;
	}

	for (i = 0; i < sizeof(unit) / sizeof(unit[0]); i++) {
		if (m[unit[i]] != INTTOFIX(1))
			return CSS_OK;
	}

	m2d[0] = m[0];  m2d[1] = m[1];
	m2d[2] = m[4];  m2d[3] = m[5];
	m2d[4] = m[12]; m2d[5] = m[13];

	return transform_emit_matrix(result, m2d);
}


/**
 * Store `rotate3d(x, y, z, <angle>)` as the axis rotation it is.
 *
 * Only a turn about one of the three axes has a name in the stored
 * vocabulary. An oblique one is dropped rather than approximated -- and
 * dropping the ITEM is not dropping the declaration, which is the whole
 * point: `perspective(800px) rotate3d(1, 1, 0, 20deg) translateY(-8px)` keeps
 * its translation.
 *
 * A negative component reverses the turn.
 */
static css_error transform_emit_rotate3d(css_style *result,
		const css_fixed *args, const uint32_t *units)
{
	const css_fixed x = args[0], y = args[1], z = args[2];
	css_fixed angle = args[3];
	uint32_t type;

	if (x == 0 && y == 0 && z != 0) {
		type = CSS_TRANSFORM_FN_ROTATE;
		if (z < 0)
			angle = -angle;
	} else if (y == 0 && z == 0 && x != 0) {
		type = CSS_TRANSFORM_FN_ROTATE_X;
		if (x < 0)
			angle = -angle;
	} else if (x == 0 && z == 0 && y != 0) {
		type = CSS_TRANSFORM_FN_ROTATE_Y;
		if (y < 0)
			angle = -angle;
	} else {
		return CSS_OK;
	}

	return transform_emit1(result, type, angle, units[3]);
}


/**
 * Parse one function's arguments and append it to the bytecode.
 *
 * The single-axis spellings (translateX, skewY, ...) are stored as their
 * two-argument parent with the unused axis written as an explicit zero, so
 * a consumer only has to understand five functions rather than eleven.
 */
static css_error transform_parse_fn(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, const struct transform_fn *fn)
{
	css_fixed args[TF_MAX_PARSE_ARGS];
	uint32_t units[TF_MAX_PARSE_ARGS];
	uint8_t n = 0;
	css_error error;
	const css_token *token;
	bool match;

	do {
		/* rotate3d() mixes the two kinds, so the decision is made per
		 * argument: its first three are the axis vector. */
		uint8_t kind = fn->arg == TF_AXIS_ANGLE ?
				(n < 3 ? TF_NUMBER : TF_ANGLE) : fn->arg;

		consumeWhitespace(vector, ctx);

		if (n == fn->max)
			return CSS_INVALID;

		if (kind == TF_NUMBER) {
			size_t consumed = 0;

			/* scale(calc(...)): a scale factor computed from
			 * custom properties is how a scroll-driven effect
			 * writes its resting state -- paypal.com's home page
			 * sizes its phone mock-up with
			 * `scale(calc(var(--progress, 0) * (1 - .35) + .35))`.
			 * Rejecting it does not fall back to the plain
			 * `scale(.77)` the sheet declares just above: a
			 * declaration that fails after var() substitution is
			 * invalid at computed-value time, which is `unset`,
			 * not "ignored" -- so the whole transform went to
			 * `none` and a 1253x1422 white panel painted over the
			 * hero at full size. */
			if (css__parse_calc_number(c, vector, ctx,
					&args[n]) != CSS_OK) {
				token = parserutils_vector_iterate(vector,
						ctx);
				if (token == NULL ||
						token->type != CSS_TOKEN_NUMBER)
					return CSS_INVALID;

				args[n] = css__number_from_lwc_string(
						token->idata, false, &consumed);
				if (consumed !=
						lwc_string_length(token->idata))
					return CSS_INVALID;
			}

			/* Numbers are unitless; UNIT_PX is the neutral tag
			 * the computed value carries for them. */
			units[n] = UNIT_PX;
		} else if (fn->type == CSS_TRANSFORM_FN_PERSPECTIVE &&
				(token = parserutils_vector_peek(vector, *ctx))
					!= NULL &&
				token->type == CSS_TOKEN_IDENT &&
				lwc_string_caseless_isequal(token->idata,
					c->strings[NONE], &match) ==
					lwc_error_ok && match) {
			/* perspective(none) (CSS Transforms 2 section 8): no
			 * perspective at all, i.e. the identity. A length
			 * here is non-negative, so -1 is free to mean none. */
			parserutils_vector_iterate(vector, ctx);
			args[n] = INTTOFIX(-1);
			units[n] = UNIT_PX;
		} else {
			error = css__parse_unit_specifier(c, vector, ctx,
					UNIT_PX, &args[n], &units[n]);
			if (error != CSS_OK)
				return error;

			if (kind == TF_ANGLE) {
				if ((units[n] & UNIT_ANGLE) == 0 &&
						args[n] != 0)
					return CSS_INVALID;
			} else if ((units[n] & UNIT_LENGTH) == 0 &&
					units[n] != UNIT_PCT &&
					units[n] != UNIT_CALC &&
					args[n] != 0) {
				return CSS_INVALID;
			}
		}

		n++;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL)
			return CSS_INVALID;

		if (!tokenIsChar(token, ','))
			break;

		parserutils_vector_iterate(vector, ctx);
	} while (true);

	if (n < fn->min)
		return CSS_INVALID;

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || !tokenIsChar(token, ')'))
		return CSS_INVALID;

	/* The forms with no 2D equivalent of their own are rewritten into one
	 * here, before the canonical argument count is worked out: they emit
	 * whatever list of plain functions says the same thing, which may be
	 * several items or none at all. */
	if (fn->arg == TF_AXIS_ANGLE)
		return transform_emit_rotate3d(result, args, units);

	if (fn->axis == TF_FOLD_MATRIX3D)
		return transform_emit_matrix3d(result, args);

	if (fn->type == CSS_TRANSFORM_FN_MATRIX)
		return transform_emit_matrix(result, args);

	/* Normalise to the canonical argument count, so a consumer never has
	 * to know which shorthand was written: translate(x) is translate(x,0),
	 * scale(s) is scale(s,s), scaleY(s) is scale(1,s), and so on. The
	 * omitted argument is the function's identity -- 1 for scale, 0 for
	 * everything else. */
	{
		css_fixed ident = fn->ident_one ? INTTOFIX(1) : 0;

		if (fn->axis == TF_FOLD_DROP_Z) {
			/* scale3d(x, y, z): the plane part, as written. */
			n = 2;
		} else if (fn->axis == 3) {
			/* A Z translation moves nothing in two dimensions. */
			args[0] = ident;
			units[0] = UNIT_PX;
			args[1] = ident;
			units[1] = UNIT_PX;
			n = 2;
		} else if (fn->axis == 2) {
			args[1] = args[0];
			units[1] = units[0];
			args[0] = ident;
			units[0] = UNIT_PX;
			n = 2;
		} else if (fn->axis == 1) {
			args[1] = ident;
			units[1] = UNIT_PX;
			n = 2;
		} else if (n == 1 && fn->max == 2) {
			/* scale(s) repeats its argument; the others pad. */
			args[1] = fn->ident_one ? args[0] : ident;
			units[1] = fn->ident_one ? units[0] : UNIT_PX;
			n = 2;
		}
	}

	return transform_emit(result, fn->type, args, units, n);
}


/**
 * Parse transform
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param result  Pointer to location to receive resulting style
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion,
 *         CSS_INVALID if the input is not valid
 *
 * Post condition: \a *ctx is updated with the next token to process
 *                 If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_transform(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_error error;
	const css_token *token;
	enum flag_value flag_value;
	bool match;
	bool first = true;

	/* none | <transform-function>+ */
	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);

	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_TRANSFORM);
		if (error != CSS_OK)
			*ctx = orig_ctx;
		return error;
	}

	if ((token->type == CSS_TOKEN_IDENT) &&
	    (lwc_string_caseless_isequal(token->idata, c->strings[NONE],
			&match) == lwc_error_ok && match)) {
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_TRANSFORM, 0, TRANSFORM_NONE);
		if (error != CSS_OK)
			*ctx = orig_ctx;
		return error;
	}

	while (token != NULL && token->type == CSS_TOKEN_FUNCTION) {
		const struct transform_fn *fn = transform_fn_lookup(c, token);

		if (fn == NULL) {
			/* An unknown function makes the whole declaration
			 * invalid, per the spec: a partially applied
			 * transform is worse than none at all. */
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		if (first) {
			error = css__stylesheet_style_appendOPV(result,
					CSS_PROP_TRANSFORM, 0, TRANSFORM_SET);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}
			first = false;
		}

		error = transform_parse_fn(c, vector, ctx, result, fn);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || token->type != CSS_TOKEN_FUNCTION)
			break;

		token = parserutils_vector_iterate(vector, ctx);
	}

	if (first) {
		/* Nothing matched at all. */
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	error = css__stylesheet_style_append(result, CSS_TRANSFORM_FN_END);
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}
