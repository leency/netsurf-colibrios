/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 *
 * The CSS math functions: parsing, simplification and resolution.
 * See src/calc.h.
 */

#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>	/* strncasecmp */

/* <math.h> defines the SVID matherr codes as macros, one of which is OVERFLOW
 * -- also a propstring enumerator, so the headers below would not compile.
 * Nothing here uses matherr. Same reason as parse/properties/utils.c. */
#undef DOMAIN
#undef SING
#undef OVERFLOW
#undef UNDERFLOW
#undef TLOSS
#undef PLOSS

#include "calc.h"
#include "stylesheet.h"
#include "bytecode/bytecode.h"
#include "parse/language.h"
#include "parse/properties/utils.h"
#include "select/helpers.h"
#include "select/unit.h"
#include "utils/utils.h"

/******************************************************************************
 * Values under construction                                                  *
 ******************************************************************************/

/**
 * A sub-expression as the parser builds it: a linear combination over atoms,
 * plus the type every atom in it agreed on.
 */
typedef struct calc_value {
	uint32_t n;
	css_calc_type type;
	css_calc_term t[CSS_CALC_MAX_TERMS];
} calc_value;

/**
 * The expression being built. Comparison nodes and their arguments accumulate
 * here; ordinary sums live in calc_values until they become an argument or
 * the root.
 */
typedef struct calc_builder {
	css_calc calc;
	css_calc_type node_type[CSS_CALC_MAX_NODES];
} calc_builder;

/** True if the combination is a plain number. */
static bool calc_is_number(const calc_value *v)
{
	return v->type == CSS_CALC_TYPE_NUMBER;
}

/** The value of a combination known to be a constant number. */
static css_fixed calc_number(const calc_value *v)
{
	return (v->n == 0) ? 0 : v->t[0].coeff;
}

/** True if a constant number, rather than one atom times a coefficient. */
static bool calc_is_constant(const calc_value *v)
{
	return v->type == CSS_CALC_TYPE_NUMBER &&
			(v->n == 0 || (v->n == 1 &&
				v->t[0].unit == CSS_CALC_NUMBER));
}

/**
 * Add \a b to \a a, term by term.
 *
 * \param sign  1 to add, -1 to subtract
 * \return false if the types disagree or the result needs too many terms
 */
static bool calc_add(calc_value *a, const calc_value *b, int sign)
{
	uint32_t i, j;

	if (a->n == 0) {
		a->type = b->type;
	} else if (b->n != 0 && a->type != b->type) {
		/* A length and a percentage may be summed: the result waits
		 * for the basis layout will supply. Nothing else mixes. */
		if ((a->type == CSS_CALC_TYPE_LENGTH ||
				a->type == CSS_CALC_TYPE_PCT ||
				a->type == CSS_CALC_TYPE_LENGTH_PCT) &&
				(b->type == CSS_CALC_TYPE_LENGTH ||
				b->type == CSS_CALC_TYPE_PCT ||
				b->type == CSS_CALC_TYPE_LENGTH_PCT)) {
			a->type = CSS_CALC_TYPE_LENGTH_PCT;
		} else {
			return false;
		}
	}

	for (i = 0; i < b->n; i++) {
		for (j = 0; j < a->n; j++) {
			if (a->t[j].unit == b->t[i].unit) {
				a->t[j].coeff = (sign > 0) ?
					a->t[j].coeff + b->t[i].coeff :
					a->t[j].coeff - b->t[i].coeff;
				break;
			}
		}

		if (j < a->n)
			continue;

		if (a->n == CSS_CALC_MAX_TERMS)
			return false;

		a->t[a->n].unit = b->t[i].unit;
		a->t[a->n].coeff = (sign > 0) ? b->t[i].coeff :
				-b->t[i].coeff;
		a->n++;
	}

	return true;
}

/** Scale every term of \a v by \a k. */
static void calc_scale(calc_value *v, css_fixed k)
{
	uint32_t i;

	for (i = 0; i < v->n; i++)
		v->t[i].coeff = FMUL(v->t[i].coeff, k);
}

/**
 * Divide every term of \a v by the number \a d.
 *
 * Not calc_scale(v, FDIV(F_1, d)): the reciprocal is itself a css_fixed, so
 * that route rounds twice, and the first rounding is on a value near zero
 * where ten fractional bits are worth little. `calc(100% / 12)` came out as
 * 12 x 0.0830078125 = 99.609% and booking.com's twelve-column grid, whose
 * column width is `calc(100% / calc(var(--columns) / 12))`, inverted that
 * into 100.391% -- a 12-column row laid out 1000px wide in a 997px viewport,
 * i.e. a horizontal scrollbar on every page of the site.
 */
static void calc_divide(calc_value *v, css_fixed d)
{
	uint32_t i;

	for (i = 0; i < v->n; i++)
		v->t[i].coeff = FDIV(v->t[i].coeff, d);
}

/** Drop terms whose coefficient cancelled out. */
static void calc_prune(calc_value *v)
{
	uint32_t i, n = 0;

	for (i = 0; i < v->n; i++) {
		if (v->t[i].coeff == 0)
			continue;

		v->t[n++] = v->t[i];
	}

	v->n = n;
}

/**
 * Classify a unit, rejecting the ones no property here can carry.
 */
static bool calc_unit_type(uint16_t unit, css_calc_type *type)
{
	switch (unit) {
	case CSS_CALC_NUMBER:
		*type = CSS_CALC_TYPE_NUMBER;
		return true;
	case CSS_UNIT_PCT:
	case CSS_UNIT_CQW:
		/* cqw is a percentage of something other than the containing
		 * block, but it behaves as one throughout: it mixes with
		 * lengths the same way, and it is equally undecidable until
		 * layout. Which basis it wants is settled once, at computed
		 * value time, by the flag css__calc_resolve() hands back. */
		*type = CSS_CALC_TYPE_PCT;
		return true;
	case CSS_UNIT_DEG:
	case CSS_UNIT_GRAD:
	case CSS_UNIT_RAD:
	case CSS_UNIT_TURN:
	case CSS_UNIT_MS:
	case CSS_UNIT_S:
	case CSS_UNIT_HZ:
	case CSS_UNIT_KHZ:
		/* Angles, times and frequencies do not turn up in the
		 * properties this lays out with. */
		return false;
	default:
		*type = CSS_CALC_TYPE_LENGTH;
		return true;
	}
}

/** Record a sub-expression's terms in the builder, returning its slice. */
static bool calc_emit(calc_builder *b, const calc_value *v,
		css_calc_slice *slice)
{
	uint32_t i;

	if (b->calc.n_terms + v->n > CSS_CALC_MAX_POOL)
		return false;

	slice->first = b->calc.n_terms;
	slice->count = (uint16_t) v->n;

	for (i = 0; i < v->n; i++)
		b->calc.terms[b->calc.n_terms++] = v->t[i];

	return true;
}

/******************************************************************************
 * Intern table                                                               *
 ******************************************************************************/

/* Expressions are immutable, and the same one recurs across a whole design
 * system, so they are interned into one grow-only table and referred to by
 * index. The index is what travels in the bytecode, which keeps the (value,
 * unit) pair every property already stores intact.
 *
 * Nothing frees the table while a document is open: an expression is
 * referenced from stylesheet bytecode, which outlives any one selection, and
 * an index must stay valid as long as any sheet holding it can be cascaded.
 * css__calc_cleanup() exists for a client that wants to reclaim it. */

static css_calc *calc_table = NULL;
static uint32_t calc_table_count = 0;
static uint32_t calc_table_alloc = 0;

/** Compare two expressions, ignoring the unused tail of their pools. */
static bool calc_equal(const css_calc *a, const css_calc *b)
{
	return a->root.first == b->root.first &&
		a->root.count == b->root.count &&
		a->n_terms == b->n_terms &&
		a->n_nodes == b->n_nodes &&
		a->n_args == b->n_args &&
		memcmp(a->terms, b->terms,
			a->n_terms * sizeof(css_calc_term)) == 0 &&
		memcmp(a->nodes, b->nodes,
			a->n_nodes * sizeof(css_calc_node)) == 0 &&
		a->needs_basis == b->needs_basis &&
		memcmp(a->args, b->args,
			a->n_args * sizeof(css_calc_slice)) == 0;
}

static css_error calc_intern(const css_calc *calc, uint32_t *index)
{
	uint32_t i;

	for (i = 0; i < calc_table_count; i++) {
		if (calc_equal(&calc_table[i], calc)) {
			*index = i + 1;
			return CSS_OK;
		}
	}

	if (calc_table_count == calc_table_alloc) {
		uint32_t alloc = (calc_table_alloc == 0) ?
				16 : calc_table_alloc * 2;
		css_calc *t = realloc(calc_table, alloc * sizeof(css_calc));

		if (t == NULL)
			return CSS_NOMEM;

		calc_table = t;
		calc_table_alloc = alloc;
	}

	calc_table[calc_table_count] = *calc;

	/* One-based, so that zero can mean "none" */
	*index = ++calc_table_count;

	return CSS_OK;
}

/* exported function documented in calc.h */
void css__calc_cleanup(void)
{
	free(calc_table);
	calc_table = NULL;
	calc_table_count = calc_table_alloc = 0;
}

/******************************************************************************
 * Parsing                                                                    *
 ******************************************************************************/

static css_error calc_parse_sum(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		calc_builder *b, calc_value *result, unsigned depth);

/** Is this token the given one-character operator? */
static bool calc_is_op(const css_token *token, char op)
{
	return token != NULL && token->type == CSS_TOKEN_CHAR &&
			token->idata != NULL &&
			lwc_string_length(token->idata) == 1 &&
			lwc_string_data(token->idata)[0] == op;
}

/** Does this function token name \a name, allowing vendor prefixes? */
static bool calc_func_is(const css_token *token, const char *name)
{
	size_t len, nlen = strlen(name);
	const char *data;

	if (token == NULL || token->type != CSS_TOKEN_FUNCTION ||
			token->idata == NULL)
		return false;

	len = lwc_string_length(token->idata);
	data = lwc_string_data(token->idata);

	if (len == nlen && strncasecmp(data, name, nlen) == 0)
		return true;

	/* -webkit-calc(), -moz-calc() */
	if (len == nlen + 8 && strncasecmp(data, "-webkit-", 8) == 0 &&
			strncasecmp(data + 8, name, nlen) == 0)
		return true;

	if (len == nlen + 5 && strncasecmp(data, "-moz-", 5) == 0 &&
			strncasecmp(data + 5, name, nlen) == 0)
		return true;

	return false;
}

/** Does this token name the identifier \a name? */
static bool calc_ident_is(const css_token *token, const char *name)
{
	size_t nlen = strlen(name);

	return token != NULL && token->type == CSS_TOKEN_IDENT &&
			token->idata != NULL &&
			lwc_string_length(token->idata) == nlen &&
			strncasecmp(lwc_string_data(token->idata),
				name, nlen) == 0;
}

/******************************************************************************
 * The constant math functions                                                *
 ******************************************************************************/

/* Values 4 section 10 adds sin(), pow(), abs() and the rest to calc(). Every
 * one of them is defined over numbers and angles alone -- the spec says so,
 * because sqrt() of a length has no meaning and pow() would have to raise a
 * unit to a power -- so no argument can be a length or a percentage, and
 * nothing in one of these calls is waiting on a font size, a viewport or a
 * containing block. The whole call is therefore known while the sheet is
 * parsed, and folds here into a single number.
 *
 * That is why this is a small parser of its own rather than another operand
 * kind in calc_parse_value(): with no unit to carry it can work in `double`
 * and hand back one value, and the linear combination that does carry units
 * all the way to layout learns nothing about trigonometry.
 *
 * An angle is a value here, held in radians whichever unit it was written
 * in, because the trigonometry takes one. It is not something a caller can
 * receive: no property this file feeds carries an angle, so an expression
 * that evaluates to one is rejected at the boundary in calc_parse_value().
 *
 * round(), mod() and rem() are here too, but only in their number and angle
 * forms. `round(down, 5.5px, 5px)` has a length in it, so it needs a term
 * the cascade resolves later -- a different job, and not one this does yet.
 */

#define CALC_PI 3.14159265358979323846
#define CALC_E  2.71828182845904523536

/** Beyond this a css_fixed (22.10) cannot hold the result. */
#define CALC_CONST_MAX 2000000.0

/** How many arguments one call may take. */
#define CALC_CONST_MAX_ARGS 8

/** A folded value: a number, or an angle in radians. */
typedef struct calc_const {
	double v;
	bool angle;
} calc_const;

/** The functions folded here. min(), max() and clamp() are in the list
 * because they may appear *inside* one; at the top level they are still
 * comparison nodes, which is what lets them hold lengths. */
enum calc_fn {
	CALC_FN_NONE = 0,
	CALC_FN_SIN, CALC_FN_COS, CALC_FN_TAN,
	CALC_FN_ASIN, CALC_FN_ACOS, CALC_FN_ATAN, CALC_FN_ATAN2,
	CALC_FN_POW, CALC_FN_SQRT, CALC_FN_HYPOT, CALC_FN_LOG, CALC_FN_EXP,
	CALC_FN_ABS, CALC_FN_SIGN,
	CALC_FN_ROUND, CALC_FN_MOD, CALC_FN_REM,
	CALC_FN_MIN, CALC_FN_MAX, CALC_FN_CLAMP
};

/** Which function this token opens, or CALC_FN_NONE. */
static uint8_t calc_const_fn(const css_token *token)
{
	static const struct {
		const char *name;
		uint8_t fn;
	} fns[] = {
		{ "sin",   CALC_FN_SIN },   { "cos",   CALC_FN_COS },
		{ "tan",   CALC_FN_TAN },   { "asin",  CALC_FN_ASIN },
		{ "acos",  CALC_FN_ACOS },  { "atan",  CALC_FN_ATAN },
		{ "atan2", CALC_FN_ATAN2 }, { "pow",   CALC_FN_POW },
		{ "sqrt",  CALC_FN_SQRT },  { "hypot", CALC_FN_HYPOT },
		{ "log",   CALC_FN_LOG },   { "exp",   CALC_FN_EXP },
		{ "abs",   CALC_FN_ABS },   { "sign",  CALC_FN_SIGN },
		{ "round", CALC_FN_ROUND }, { "mod",   CALC_FN_MOD },
		{ "rem",   CALC_FN_REM },   { "min",   CALC_FN_MIN },
		{ "max",   CALC_FN_MAX },   { "clamp", CALC_FN_CLAMP }
	};
	size_t i;

	for (i = 0; i < sizeof(fns) / sizeof(fns[0]); i++) {
		if (calc_func_is(token, fns[i].name))
			return fns[i].fn;
	}

	return CALC_FN_NONE;
}

/** Radians per unit, for the four angle units. */
static bool calc_const_angle(css_unit unit, double *scale)
{
	switch (unit) {
	case CSS_UNIT_DEG:  *scale = CALC_PI / 180.0; return true;
	case CSS_UNIT_GRAD: *scale = CALC_PI / 200.0; return true;
	case CSS_UNIT_RAD:  *scale = 1.0;             return true;
	case CSS_UNIT_TURN: *scale = 2.0 * CALC_PI;   return true;
	default:            return false;
	}
}

/**
 * One numeric literal, as a double.
 *
 * It goes through the same fixed-point conversion as every other number in a
 * sheet, so an author's value means here exactly what it means anywhere else.
 */
static double calc_const_number(const css_token *token, size_t *consumed)
{
	return (double) css__number_from_lwc_string(token->idata, false,
			consumed) / (double) (1 << CSS_RADIX_POINT);
}

/** Convert a folded value to fixed point, refusing what will not fit. */
static bool calc_const_to_fixed(double v, css_fixed *out)
{
	/* NaN and the infinities are values Values 4 does define, and 22.10
	 * fixed point has nowhere to put either: refuse the declaration
	 * rather than let one through as a plausible-looking number. */
	if (v != v || v > CALC_CONST_MAX || v < -CALC_CONST_MAX)
		return false;

	/* Rounded, not truncated: sin(30deg) comes back a hair under a half,
	 * and truncating turns the exact 0.5 the author wrote into 511/1024
	 * -- which is a whole pixel out once it scales a 1000px track. */
	v *= (double) (1 << CSS_RADIX_POINT);
	*out = (css_fixed) ((v < 0.0) ? v - 0.5 : v + 0.5);

	return true;
}

static css_error calc_const_sum(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		calc_const *result, unsigned depth);

static css_error calc_const_call(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint8_t fn, calc_const *result, unsigned depth);

/**
 * Fold an operand whose first token has already been taken: a call to one of
 * the functions above, or one of the two named numbers.
 */
static css_error calc_const_operand(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		const css_token *token, calc_const *result, unsigned depth)
{
	uint8_t fn = calc_const_fn(token);

	if (fn != CALC_FN_NONE)
		return calc_const_call(c, vector, ctx, fn, result, depth);

	result->angle = false;

	/* `infinity`, `-infinity` and `NaN` are not here for the reason
	 * calc_const_to_fixed() gives. */
	if (calc_ident_is(token, "e"))
		result->v = CALC_E;
	else if (calc_ident_is(token, "pi"))
		result->v = CALC_PI;
	else
		return CSS_INVALID;

	return CSS_OK;
}

/** Parse one constant operand: a number, an angle, a name, a call, or `(`. */
static css_error calc_const_value(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		calc_const *result, unsigned depth)
{
	const css_token *token;
	size_t consumed = 0;
	css_error error;

	if (depth > 12)
		return CSS_INVALID;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (calc_is_op(token, '(') || calc_func_is(token, "calc")) {
		error = calc_const_sum(c, vector, ctx, result, depth + 1);
		if (error != CSS_OK)
			return error;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (!calc_is_op(token, ')'))
			return CSS_INVALID;

		return CSS_OK;
	}

	if (token->type == CSS_TOKEN_FUNCTION ||
			token->type == CSS_TOKEN_IDENT) {
		return calc_const_operand(c, vector, ctx, token, result,
				depth + 1);
	}

	result->angle = false;

	if (token->type == CSS_TOKEN_NUMBER) {
		result->v = calc_const_number(token, &consumed);
		return CSS_OK;
	}

	if (token->type == CSS_TOKEN_DIMENSION) {
		uint32_t unit = CSS_UNIT_PX;
		double scale, num = calc_const_number(token, &consumed);

		error = css__parse_unit_keyword(
				lwc_string_data(token->idata) + consumed,
				lwc_string_length(token->idata) - consumed,
				&unit);
		if (error != CSS_OK)
			return error;

		/* A length here is not a mistake in the sheet, it is one of
		 * the forms this does not do yet: `round(down, 5.5px, 5px)`
		 * has to survive as a term, not fold. */
		if (!calc_const_angle(css__to_css_unit(unit), &scale))
			return CSS_INVALID;

		result->angle = true;
		result->v = num * scale;

		return CSS_OK;
	}

	return CSS_INVALID;
}

/** Parse a constant product: operands joined by `*` or `/`. */
static css_error calc_const_product(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		calc_const *result, unsigned depth)
{
	css_error error;

	error = calc_const_value(c, vector, ctx, result, depth);
	if (error != CSS_OK)
		return error;

	while (true) {
		const css_token *token;
		calc_const rhs;
		int32_t peek_ctx = *ctx;
		bool divide;

		consumeWhitespace(vector, &peek_ctx);

		token = parserutils_vector_peek(vector, peek_ctx);
		if (!calc_is_op(token, '*') && !calc_is_op(token, '/'))
			break;

		divide = calc_is_op(token, '/');
		*ctx = peek_ctx;
		(void) parserutils_vector_iterate(vector, ctx);

		error = calc_const_value(c, vector, ctx, &rhs, depth);
		if (error != CSS_OK)
			return error;

		if (divide) {
			/* As in calc() proper: the divisor is a number. */
			if (rhs.angle || rhs.v == 0.0)
				return CSS_INVALID;

			result->v /= rhs.v;
		} else if (result->angle && rhs.angle) {
			/* An angle times an angle is not a thing. */
			return CSS_INVALID;
		} else {
			result->v *= rhs.v;
			result->angle = result->angle || rhs.angle;
		}
	}

	return CSS_OK;
}

/** Parse a constant sum: products joined by `+` or `-`. */
static css_error calc_const_sum(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		calc_const *result, unsigned depth)
{
	css_error error;

	error = calc_const_product(c, vector, ctx, result, depth);
	if (error != CSS_OK)
		return error;

	while (true) {
		const css_token *token;
		calc_const rhs;
		int32_t peek_ctx = *ctx;
		bool had_space;
		int sign;

		token = parserutils_vector_peek(vector, peek_ctx);
		had_space = token != NULL && token->type == CSS_TOKEN_S;
		consumeWhitespace(vector, &peek_ctx);

		token = parserutils_vector_peek(vector, peek_ctx);
		if (calc_is_op(token, '+')) {
			sign = 1;
		} else if (calc_is_op(token, '-')) {
			sign = -1;
		} else {
			break;
		}

		/* Whitespace on both sides, as everywhere else in a math
		 * expression, so that a sign is never read as an operator. */
		if (had_space == false)
			return CSS_INVALID;

		*ctx = peek_ctx;
		(void) parserutils_vector_iterate(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || token->type != CSS_TOKEN_S)
			return CSS_INVALID;

		error = calc_const_product(c, vector, ctx, &rhs, depth);
		if (error != CSS_OK)
			return error;

		if (result->angle != rhs.angle)
			return CSS_INVALID;

		result->v += (sign > 0) ? rhs.v : -rhs.v;
	}

	return CSS_OK;
}

/**
 * Fold one call, the function token consumed and its closing parenthesis
 * consumed here.
 */
static css_error calc_const_call(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint8_t fn, calc_const *result, unsigned depth)
{
	calc_const a[CALC_CONST_MAX_ARGS];
	const css_token *token;
	unsigned n = 0, i;
	int strategy = 0;	/* 0 nearest, 1 up, 2 down, 3 to-zero */
	double step = 1.0;
	css_error error;

	if (depth > 12)
		return CSS_INVALID;

	if (fn == CALC_FN_ROUND) {
		/* round( <strategy>?, A, B? ): the keyword, when it is there,
		 * is not one of the arguments. */
		int32_t peek_ctx = *ctx;

		consumeWhitespace(vector, &peek_ctx);
		token = parserutils_vector_peek(vector, peek_ctx);

		if (calc_ident_is(token, "nearest") ||
				calc_ident_is(token, "up") ||
				calc_ident_is(token, "down") ||
				calc_ident_is(token, "to-zero")) {
			strategy = calc_ident_is(token, "up") ? 1 :
					calc_ident_is(token, "down") ? 2 :
					calc_ident_is(token, "to-zero") ? 3 : 0;

			*ctx = peek_ctx;
			(void) parserutils_vector_iterate(vector, ctx);

			consumeWhitespace(vector, ctx);
			token = parserutils_vector_iterate(vector, ctx);
			if (!calc_is_op(token, ','))
				return CSS_INVALID;
		}
	}

	while (n < CALC_CONST_MAX_ARGS) {
		error = calc_const_sum(c, vector, ctx, &a[n], depth + 1);
		if (error != CSS_OK)
			return error;

		n++;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);

		if (!calc_is_op(token, ','))
			break;

		(void) parserutils_vector_iterate(vector, ctx);
	}

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_iterate(vector, ctx);
	if (!calc_is_op(token, ')'))
		return CSS_INVALID;

	/* Every one of these but sign() and the trigonometry carries its
	 * arguments' type out, so the arguments have to agree on one. */
	for (i = 1; i < n; i++) {
		if (a[i].angle != a[0].angle)
			return CSS_INVALID;
	}

	result->angle = a[0].angle;

	switch (fn) {
	case CALC_FN_SIN:
	case CALC_FN_COS:
	case CALC_FN_TAN:
		/* A bare number is radians, which is what an angle became on
		 * the way in, so there is nothing left to convert. */
		if (n != 1)
			return CSS_INVALID;

		result->angle = false;
		result->v = (fn == CALC_FN_SIN) ? sin(a[0].v) :
				(fn == CALC_FN_COS) ? cos(a[0].v) :
				tan(a[0].v);
		break;

	case CALC_FN_ASIN:
	case CALC_FN_ACOS:
	case CALC_FN_ATAN:
		if (n != 1 || a[0].angle)
			return CSS_INVALID;

		result->angle = true;
		result->v = (fn == CALC_FN_ASIN) ? asin(a[0].v) :
				(fn == CALC_FN_ACOS) ? acos(a[0].v) :
				atan(a[0].v);
		break;

	case CALC_FN_ATAN2:
		if (n != 2)
			return CSS_INVALID;

		result->angle = true;
		result->v = atan2(a[0].v, a[1].v);
		break;

	case CALC_FN_POW:
		if (n != 2 || a[0].angle)
			return CSS_INVALID;

		result->v = pow(a[0].v, a[1].v);
		break;

	case CALC_FN_SQRT:
		if (n != 1 || a[0].angle || a[0].v < 0.0)
			return CSS_INVALID;

		result->v = sqrt(a[0].v);
		break;

	case CALC_FN_EXP:
		if (n != 1 || a[0].angle)
			return CSS_INVALID;

		result->v = exp(a[0].v);
		break;

	case CALC_FN_LOG:
		/* log(x) is natural; log(x, b) is to base b. */
		if (n < 1 || n > 2 || a[0].angle || a[0].v <= 0.0)
			return CSS_INVALID;

		result->v = log(a[0].v);

		if (n == 2) {
			if (a[1].v <= 0.0 || a[1].v == 1.0)
				return CSS_INVALID;

			result->v /= log(a[1].v);
		}
		break;

	case CALC_FN_HYPOT:
		if (n < 1)
			return CSS_INVALID;

		result->v = 0.0;
		for (i = 0; i < n; i++)
			result->v += a[i].v * a[i].v;

		result->v = sqrt(result->v);
		break;

	case CALC_FN_ABS:
		if (n != 1)
			return CSS_INVALID;

		result->v = (a[0].v < 0.0) ? -a[0].v : a[0].v;
		break;

	case CALC_FN_SIGN:
		if (n != 1)
			return CSS_INVALID;

		result->angle = false;
		result->v = (a[0].v > 0.0) ? 1.0 :
				(a[0].v < 0.0) ? -1.0 : 0.0;
		break;

	case CALC_FN_MIN:
	case CALC_FN_MAX:
		if (n < 1)
			return CSS_INVALID;

		result->v = a[0].v;
		for (i = 1; i < n; i++) {
			if ((fn == CALC_FN_MAX) ? (a[i].v > result->v) :
					(a[i].v < result->v))
				result->v = a[i].v;
		}
		break;

	case CALC_FN_CLAMP:
		if (n != 3)
			return CSS_INVALID;

		result->v = (a[1].v < a[0].v) ? a[0].v :
				(a[1].v > a[2].v) ? a[2].v : a[1].v;
		break;

	case CALC_FN_MOD:
	case CALC_FN_REM:
		if (n != 2 || a[1].v == 0.0)
			return CSS_INVALID;

		result->v = fmod(a[0].v, a[1].v);

		/* rem() takes the sign of the dividend, which is what fmod()
		 * gives; mod() takes the divisor's. */
		if (fn == CALC_FN_MOD && result->v != 0.0 &&
				(result->v < 0.0) != (a[1].v < 0.0))
			result->v += a[1].v;
		break;

	case CALC_FN_ROUND:
		if (n < 1 || n > 2)
			return CSS_INVALID;

		if (n == 2) {
			if (a[1].v == 0.0)
				return CSS_INVALID;

			step = a[1].v;
		}

		result->v = a[0].v / step;
		result->v = (strategy == 1) ? ceil(result->v) :
				(strategy == 2) ? floor(result->v) :
				(strategy == 3) ? ((result->v < 0.0) ?
					ceil(result->v) : floor(result->v)) :
				floor(result->v + 0.5);
		result->v *= step;
		break;

	default:
		return CSS_INVALID;
	}

	/* An infinity is left alone here -- tan(90deg) is one, and
	 * `sin(atan(tan(90deg)))` is a perfectly good 1 -- but a NaN can only
	 * come from an argument outside a function's domain, and nothing
	 * downstream would make sense of it. */
	if (result->v != result->v)
		return CSS_INVALID;

	return CSS_OK;
}

/* exported function documented in calc.h */
bool css__is_calc_token(const css_token *token)
{
	return calc_func_is(token, "calc") ||
			calc_const_fn(token) != CALC_FN_NONE;
}

/**
 * Build a node from arguments already recorded in the builder.
 *
 * \param first_arg  Index of the first argument slice
 * \param n_args     Number of arguments
 * \param kind       Operation the node performs
 * \param type       Type the arguments agreed on
 * \param result     Receives a combination of just this node
 */
static css_error calc_make_node(calc_builder *b, uint16_t first_arg,
		uint8_t n_args, uint8_t kind, css_calc_type type,
		calc_value *result)
{
	if (b->calc.n_nodes == CSS_CALC_MAX_NODES)
		return CSS_INVALID;

	b->calc.nodes[b->calc.n_nodes].kind = kind;
	b->calc.nodes[b->calc.n_nodes].n_args = n_args;
	b->calc.nodes[b->calc.n_nodes].first_arg = first_arg;
	b->node_type[b->calc.n_nodes] = type;

	/* One type alone is decidable at computed-value time: every one of
	 * these operations commutes with a positive scale, so min(50%, 25%)
	 * is 25% and mod(50%, 20%) is 10% whatever the basis turns out to be,
	 * and the answer can be handed back in the same bucket the arguments
	 * arrived in. Only a mixture has to wait for layout. */
	if (type == CSS_CALC_TYPE_LENGTH_PCT)
		b->calc.needs_basis = 1;

	memset(result, 0, sizeof(*result));
	result->n = 1;
	result->type = type;
	result->t[0].coeff = F_1;
	result->t[0].unit = CSS_CALC_NODE_BASE + b->calc.n_nodes;

	b->calc.n_nodes++;

	return CSS_OK;
}

/**
 * Parse the comma-separated arguments of min(), max() or clamp().
 *
 * \param n_wanted  Exact argument count required, or 0 for "two or more"
 * \param first_arg Receives the index of the first argument slice
 * \param n_args    Receives the argument count
 * \param type      Receives the type the arguments agreed on
 */
static css_error calc_parse_args(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		calc_builder *b, unsigned n_wanted, uint16_t *first_arg,
		uint8_t *n_args, css_calc_type *type, unsigned depth)
{
	const css_token *token;
	css_calc_slice mine[CSS_CALC_MAX_ARGS];
	unsigned count = 0, i;
	css_error error;

	/* The node reads its arguments as one contiguous run of args[], but
	 * any argument may itself contain a math function whose own arguments
	 * are recorded while it is parsed -- in the middle of ours, if it is
	 * not the first. So ours are held here and appended together at the
	 * end. Recording each as it came split them: chatgpt.com's button
	 * overhang, max(0px, calc((max(max(44px, 2.75rem), 2rem) - 2rem) / 2)),
	 * compared 0px with the inner 44px and came out 44 instead of 6, and
	 * every message action drew on top of its neighbour. */
	*first_arg = 0;

	for (count = 0; count < CSS_CALC_MAX_ARGS; ) {
		calc_value arg;
		css_calc_slice slice;

		memset(&arg, 0, sizeof(arg));

		error = calc_parse_sum(c, vector, ctx, b, &arg, depth + 1);
		if (error != CSS_OK)
			return error;

		calc_prune(&arg);

		/* A comparison may mix lengths and percentages between its
		 * arguments, and each argument may be a length-percentage
		 * itself: which one wins simply is not known until the basis
		 * is, so the whole comparison waits for layout. */
		if (count == 0) {
			*type = arg.type;
		} else if (arg.n != 0 && arg.type != *type) {
			if ((*type == CSS_CALC_TYPE_LENGTH ||
					*type == CSS_CALC_TYPE_PCT ||
					*type == CSS_CALC_TYPE_LENGTH_PCT) &&
					(arg.type == CSS_CALC_TYPE_LENGTH ||
					arg.type == CSS_CALC_TYPE_PCT ||
					arg.type == CSS_CALC_TYPE_LENGTH_PCT)) {
				*type = CSS_CALC_TYPE_LENGTH_PCT;
			} else {
				return CSS_INVALID;
			}
		}

		if (!calc_emit(b, &arg, &slice))
			return CSS_INVALID;

		mine[count++] = slice;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);

		if (calc_is_op(token, ',')) {
			(void) parserutils_vector_iterate(vector, ctx);
			continue;
		}

		break;
	}

	if (n_wanted != 0 && count != n_wanted)
		return CSS_INVALID;

	if (n_wanted == 0 && count < 2)
		return CSS_INVALID;

	if (b->calc.n_args + count > CSS_CALC_MAX_ARGS)
		return CSS_INVALID;

	*first_arg = b->calc.n_args;
	for (i = 0; i < count; i++)
		b->calc.args[b->calc.n_args++] = mine[i];

	*n_args = (uint8_t) count;

	return CSS_OK;
}

/**
 * Parse round(), mod(), rem(), abs() or sign() over arguments that are not
 * all constant -- a length or a percentage is in there somewhere.
 *
 * The first four become nodes, exactly as min() and max() do: the operation
 * is not linear, so it has to survive as an atom until its arguments are
 * numbers in one unit.
 *
 * abs() and sign() usually do not need one. A single term is a coefficient
 * times a unit, and every CSS unit scales by a positive amount -- a
 * percentage included, since what it resolves against is a length -- so the
 * sign is the coefficient's and both answers are known right here. Only a
 * sum of unlike units is undecided, and there sign() has to give up: what it
 * returns is a NUMBER, and a term carries either a unit or a node, never a
 * unit multiplied by one, so `1px * sign(100% - 20px)` has nowhere to live.
 *
 * \param fn  Which function, as calc_const_fn() names it
 */
static css_error calc_parse_length_fn(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		calc_builder *b, uint8_t fn, calc_value *result,
		unsigned depth)
{
	const css_token *token;
	uint16_t first_arg;
	uint8_t n_args, kind;
	css_calc_type type;
	css_error error;

	if (fn == CALC_FN_ABS || fn == CALC_FN_SIGN) {
		calc_value arg;
		css_calc_slice slice;

		memset(&arg, 0, sizeof(arg));

		error = calc_parse_sum(c, vector, ctx, b, &arg, depth + 1);
		if (error != CSS_OK)
			return error;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (!calc_is_op(token, ')'))
			return CSS_INVALID;

		calc_prune(&arg);

		if (arg.n == 0 || (arg.n == 1 &&
				arg.t[0].unit < CSS_CALC_NODE_BASE)) {
			css_fixed k = (arg.n == 0) ? 0 : arg.t[0].coeff;

			if (fn == CALC_FN_SIGN) {
				memset(result, 0, sizeof(*result));
				result->n = 1;
				result->type = CSS_CALC_TYPE_NUMBER;
				result->t[0].unit = CSS_CALC_NUMBER;
				result->t[0].coeff = (k > 0) ? F_1 :
						(k < 0) ? -F_1 : 0;
				return CSS_OK;
			}

			*result = arg;
			if (k < 0)
				result->t[0].coeff = -k;

			return CSS_OK;
		}

		if (fn == CALC_FN_SIGN)
			return CSS_INVALID;

		if (b->calc.n_args == CSS_CALC_MAX_ARGS)
			return CSS_INVALID;

		if (!calc_emit(b, &arg, &slice))
			return CSS_INVALID;

		first_arg = b->calc.n_args;
		b->calc.args[b->calc.n_args++] = slice;

		return calc_make_node(b, first_arg, 1, CSS_CALC_NODE_ABS,
				arg.type, result);
	}

	kind = (fn == CALC_FN_MOD) ? CSS_CALC_NODE_MOD :
			(fn == CALC_FN_REM) ? CSS_CALC_NODE_REM :
			CSS_CALC_NODE_ROUND_NEAREST;

	if (fn == CALC_FN_ROUND) {
		/* round( <strategy>?, A, B ): the keyword, when it is there,
		 * is not one of the arguments. B is required here -- the
		 * spec's default of 1 has no meaning for a length whose unit
		 * is not settled until the cascade runs. */
		int32_t peek_ctx = *ctx;

		consumeWhitespace(vector, &peek_ctx);
		token = parserutils_vector_peek(vector, peek_ctx);

		if (calc_ident_is(token, "nearest") ||
				calc_ident_is(token, "up") ||
				calc_ident_is(token, "down") ||
				calc_ident_is(token, "to-zero")) {
			kind = calc_ident_is(token, "up") ?
					CSS_CALC_NODE_ROUND_UP :
				calc_ident_is(token, "down") ?
					CSS_CALC_NODE_ROUND_DOWN :
				calc_ident_is(token, "to-zero") ?
					CSS_CALC_NODE_ROUND_TO_ZERO :
					CSS_CALC_NODE_ROUND_NEAREST;

			*ctx = peek_ctx;
			(void) parserutils_vector_iterate(vector, ctx);

			consumeWhitespace(vector, ctx);
			token = parserutils_vector_iterate(vector, ctx);
			if (!calc_is_op(token, ','))
				return CSS_INVALID;
		}
	}

	error = calc_parse_args(c, vector, ctx, b, 2, &first_arg, &n_args,
			&type, depth);
	if (error != CSS_OK)
		return error;

	token = parserutils_vector_iterate(vector, ctx);
	if (!calc_is_op(token, ')'))
		return CSS_INVALID;

	return calc_make_node(b, first_arg, n_args, kind, type, result);
}

/**
 * Parse one operand: a number, a dimension, a percentage, a parenthesised
 * sum, or a nested math function.
 */
static css_error calc_parse_value(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		calc_builder *b, calc_value *result, unsigned depth)
{
	const css_token *token;
	size_t consumed = 0;
	css_calc_type type;
	css_error error;

	if (depth > 12)
		return CSS_INVALID;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (calc_is_op(token, '(') || calc_func_is(token, "calc")) {
		error = calc_parse_sum(c, vector, ctx, b, result, depth + 1);
		if (error != CSS_OK)
			return error;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (!calc_is_op(token, ')'))
			return CSS_INVALID;

		return CSS_OK;
	}

	if (calc_func_is(token, "min") || calc_func_is(token, "max")) {
		uint8_t kind = calc_func_is(token, "max") ?
				CSS_CALC_NODE_MAX : CSS_CALC_NODE_MIN;
		uint16_t first_arg;
		uint8_t n_args;

		error = calc_parse_args(c, vector, ctx, b, 0, &first_arg,
				&n_args, &type, depth);
		if (error != CSS_OK)
			return error;

		token = parserutils_vector_iterate(vector, ctx);
		if (!calc_is_op(token, ')'))
			return CSS_INVALID;

		return calc_make_node(b, first_arg, n_args, kind, type,
				result);
	}

	if (calc_func_is(token, "clamp")) {
		/* clamp(a, b, c) is max(a, min(b, c)) */
		uint16_t first_arg;
		uint8_t n_args;
		uint16_t inner_arg;
		calc_value inner;
		css_calc_slice slice;

		error = calc_parse_args(c, vector, ctx, b, 3, &first_arg,
				&n_args, &type, depth);
		if (error != CSS_OK)
			return error;

		token = parserutils_vector_iterate(vector, ctx);
		if (!calc_is_op(token, ')'))
			return CSS_INVALID;

		/* min() over the second and third arguments */
		error = calc_make_node(b, (uint16_t) (first_arg + 1), 2,
				CSS_CALC_NODE_MIN, type, &inner);
		if (error != CSS_OK)
			return error;

		/* max() over the first argument and that */
		if (b->calc.n_args == CSS_CALC_MAX_ARGS)
			return CSS_INVALID;

		inner_arg = b->calc.n_args;
		b->calc.args[b->calc.n_args++] = b->calc.args[first_arg];

		if (b->calc.n_args == CSS_CALC_MAX_ARGS)
			return CSS_INVALID;

		if (!calc_emit(b, &inner, &slice))
			return CSS_INVALID;

		b->calc.args[b->calc.n_args++] = slice;

		return calc_make_node(b, inner_arg, 2, CSS_CALC_NODE_MAX,
				type, result);
	}

	if (token->type == CSS_TOKEN_FUNCTION ||
			token->type == CSS_TOKEN_IDENT) {
		/* Everything else a math expression can hold folds to a
		 * constant, given constant arguments: the Values 4 functions
		 * and their two named numbers. Try that first -- it is the
		 * common case, and the only one the trigonometry has. */
		int32_t save_ctx = *ctx;
		calc_const k;
		css_fixed f;

		error = calc_const_operand(c, vector, ctx, token, &k,
				depth + 1);
		if (error == CSS_OK) {
			/* An angle is not a term this can carry: the
			 * trigonometry takes one, but no property downstream
			 * holds one. */
			if (k.angle || !calc_const_to_fixed(k.v, &f))
				return CSS_INVALID;

			memset(result, 0, sizeof(*result));
			result->n = 1;
			result->type = CSS_CALC_TYPE_NUMBER;
			result->t[0].coeff = f;
			result->t[0].unit = CSS_CALC_NUMBER;

			return CSS_OK;
		}

		/* Not constant. Five of them still mean something over a
		 * length, because they hand their arguments' unit back out --
		 * so they go on being an atom of the combination instead. The
		 * constant parser touches nothing but its own ctx, so
		 * rewinding that is the whole of the backtrack. */
		switch (calc_const_fn(token)) {
		case CALC_FN_ROUND:
		case CALC_FN_MOD:
		case CALC_FN_REM:
		case CALC_FN_ABS:
		case CALC_FN_SIGN:
			*ctx = save_ctx;
			return calc_parse_length_fn(c, vector, ctx, b,
					calc_const_fn(token), result, depth);
		default:
			return error;
		}
	}

	if (token->type != CSS_TOKEN_NUMBER &&
			token->type != CSS_TOKEN_DIMENSION &&
			token->type != CSS_TOKEN_PERCENTAGE)
		return CSS_INVALID;

	memset(result, 0, sizeof(*result));
	result->n = 1;
	result->t[0].coeff = css__number_from_lwc_string(token->idata,
			false, &consumed);

	if (token->type == CSS_TOKEN_NUMBER) {
		result->t[0].unit = CSS_CALC_NUMBER;
	} else if (token->type == CSS_TOKEN_PERCENTAGE) {
		result->t[0].unit = CSS_UNIT_PCT;
	} else {
		uint32_t unit = CSS_UNIT_PX;

		error = css__parse_unit_keyword(
				lwc_string_data(token->idata) + consumed,
				lwc_string_length(token->idata) - consumed,
				&unit);
		if (error != CSS_OK)
			return error;

		result->t[0].unit = css__to_css_unit(unit);
	}

	if (!calc_unit_type(result->t[0].unit, &result->type))
		return CSS_INVALID;

	return CSS_OK;
}

/**
 * Parse a product: values joined by `*` or `/`.
 *
 * One side of a multiplication must be a number, and the divisor must be,
 * which is what keeps every expression a linear combination.
 */
static css_error calc_parse_product(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		calc_builder *b, calc_value *result, unsigned depth)
{
	css_error error;

	error = calc_parse_value(c, vector, ctx, b, result, depth);
	if (error != CSS_OK)
		return error;

	while (true) {
		const css_token *token;
		calc_value rhs;
		int32_t peek_ctx = *ctx;
		bool divide;

		/* Look past any whitespace without consuming it: if this is
		 * not our operator, the sum above still needs to see it --
		 * whitespace is what tells `+` apart from the sign of the
		 * next value. */
		consumeWhitespace(vector, &peek_ctx);

		token = parserutils_vector_peek(vector, peek_ctx);
		if (!calc_is_op(token, '*') && !calc_is_op(token, '/'))
			break;

		divide = calc_is_op(token, '/');
		*ctx = peek_ctx;
		(void) parserutils_vector_iterate(vector, ctx);

		memset(&rhs, 0, sizeof(rhs));
		error = calc_parse_value(c, vector, ctx, b, &rhs, depth);
		if (error != CSS_OK)
			return error;

		if (divide) {
			css_fixed d;

			if (!calc_is_constant(&rhs))
				return CSS_INVALID;

			d = calc_number(&rhs);
			if (d == 0)
				return CSS_INVALID;

			calc_divide(result, d);
		} else if (calc_is_constant(&rhs)) {
			calc_scale(result, calc_number(&rhs));
		} else if (calc_is_constant(result)) {
			css_fixed k = calc_number(result);

			*result = rhs;
			calc_scale(result, k);
		} else {
			/* dimension * dimension */
			return CSS_INVALID;
		}
	}

	return CSS_OK;
}

/**
 * Parse a sum: products joined by `+` or `-`.
 *
 * CSS requires whitespace around these two, precisely so that the lexer's
 * `+5px` cannot be mistaken for an operator followed by a value.
 */
static css_error calc_parse_sum(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		calc_builder *b, calc_value *result, unsigned depth)
{
	css_error error;

	error = calc_parse_product(c, vector, ctx, b, result, depth);
	if (error != CSS_OK)
		return error;

	while (true) {
		const css_token *token;
		calc_value rhs;
		int32_t peek_ctx = *ctx;
		bool had_space;
		int sign;

		token = parserutils_vector_peek(vector, peek_ctx);
		had_space = token != NULL && token->type == CSS_TOKEN_S;
		consumeWhitespace(vector, &peek_ctx);

		token = parserutils_vector_peek(vector, peek_ctx);
		if (calc_is_op(token, '+')) {
			sign = 1;
		} else if (calc_is_op(token, '-')) {
			sign = -1;
		} else {
			break;
		}

		/* CSS requires whitespace on both sides of these two, so that
		 * the sign of a value can never be read as an operator. */
		if (had_space == false)
			return CSS_INVALID;

		*ctx = peek_ctx;
		(void) parserutils_vector_iterate(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || token->type != CSS_TOKEN_S)
			return CSS_INVALID;	/* `1px +2px` is malformed */

		memset(&rhs, 0, sizeof(rhs));
		error = calc_parse_product(c, vector, ctx, b, &rhs, depth);
		if (error != CSS_OK)
			return error;

		if (!calc_add(result, &rhs, sign))
			return CSS_INVALID;
	}

	return CSS_OK;
}

/* exported function documented in calc.h */
css_error css__parse_calc(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint32_t *index, css_unit *unit, css_fixed *value,
		bool *resolved)
{
	int32_t orig_ctx = *ctx;
	calc_builder b;
	calc_value v;
	css_error error;

	if (!css__is_calc_token(parserutils_vector_peek(vector, *ctx))) {
		return CSS_INVALID;
	}

	memset(&b, 0, sizeof(b));
	memset(&v, 0, sizeof(v));

	/* The outermost function is parsed as an operand, so that min(), max()
	 * and clamp() need no special case here and calc() consumes its own
	 * closing parenthesis. */
	error = calc_parse_value(c, vector, ctx, &b, &v, 0);
	if (error != CSS_OK)
		goto invalid;

	calc_prune(&v);

	if (v.n == 0) {
		/* Everything cancelled: a zero of whatever type is wanted.
		 * A NUMBER zero stays a number -- `opacity: calc(x * 0)`
		 * reported as 0px was refused by css__parse_calc_number(). */
		*resolved = true;
		*value = 0;
		*unit = (v.type == CSS_CALC_TYPE_NUMBER) ?
				(css_unit) CSS_CALC_NUMBER : CSS_UNIT_PX;
		return CSS_OK;
	}

	if (v.n == 1 && (v.t[0].unit == CSS_UNIT_PX ||
			v.t[0].unit == CSS_UNIT_PCT ||
			v.t[0].unit == CSS_UNIT_CQW ||
			v.t[0].unit == CSS_CALC_NUMBER) &&
			v.type != CSS_CALC_TYPE_LENGTH_PCT) {
		/* Nothing left to resolve: hand back a plain value */
		*resolved = true;
		*value = v.t[0].coeff;
		*unit = (v.t[0].unit == CSS_CALC_NUMBER) ?
				(css_unit) CSS_CALC_NUMBER :
				(css_unit) v.t[0].unit;
		return CSS_OK;
	}

	if (!calc_emit(&b, &v, &b.calc.root)) {
		error = CSS_INVALID;
		goto invalid;
	}

	*resolved = false;
	*unit = CSS_UNIT_CALC;

	return calc_intern(&b.calc, index);

invalid:
	*ctx = orig_ctx;
	return error;
}

/******************************************************************************
 * Resolution                                                                 *
 ******************************************************************************/

/**
 * Evaluate one sub-expression.
 *
 * \param pct  Receives the percentage part of the result
 * \param cqw  Set to true if any of that part came from a cqw term
 */
static css_fixed calc_eval(const css_calc *calc, css_calc_slice slice,
		const css_computed_style *style, const css_unit_ctx *ctx,
		css_fixed *pct, bool *cqw, unsigned depth);

/** The whole part of a fixed-point number, towards negative infinity. */
static css_fixed calc_floor(css_fixed v)
{
	return v & ~(css_fixed) ((1 << CSS_RADIX_POINT) - 1);
}

/** ...towards positive infinity. */
static css_fixed calc_ceil(css_fixed v)
{
	return calc_floor(v + (css_fixed) ((1 << CSS_RADIX_POINT) - 1));
}

/** ...towards zero. */
static css_fixed calc_trunc(css_fixed v)
{
	return (v < 0) ? -calc_floor(-v) : calc_floor(v);
}

/**
 * Apply a node's operation, its arguments now all numbers in one unit.
 *
 * The quotients below go through FDIV, so they are themselves only good to
 * 1/1024 -- which matters solely for an argument within that of a whole
 * multiple of the step, where the answer may land on the wrong side.
 *
 * \param v  One value per argument
 * \param n  Number of arguments
 */
static css_fixed calc_apply(uint8_t kind, const css_fixed *v, uint8_t n)
{
	css_fixed a = (n > 0) ? v[0] : 0;
	css_fixed b = (n > 1) ? v[1] : 0;
	css_fixed q;
	uint8_t i;

	switch (kind) {
	case CSS_CALC_NODE_MIN:
	case CSS_CALC_NODE_MAX:
		for (i = 1; i < n; i++) {
			if ((kind == CSS_CALC_NODE_MAX) ? (v[i] > a) :
					(v[i] < a))
				a = v[i];
		}
		return a;

	case CSS_CALC_NODE_ABS:
		return (a < 0) ? -a : a;

	case CSS_CALC_NODE_MOD:
	case CSS_CALC_NODE_REM:
		if (b == 0)
			return 0;

		/* The truncating remainder takes the sign of the dividend,
		 * which is what rem() wants; mod() wants the divisor's. */
		q = a - FMUL(calc_trunc(FDIV(a, b)), b);

		if (kind == CSS_CALC_NODE_MOD && q != 0 &&
				((q < 0) != (b < 0)))
			q += b;

		return q;

	default:
		if (b == 0)
			return 0;

		q = FDIV(a, b);
		q = (kind == CSS_CALC_NODE_ROUND_UP) ? calc_ceil(q) :
			(kind == CSS_CALC_NODE_ROUND_DOWN) ? calc_floor(q) :
			(kind == CSS_CALC_NODE_ROUND_TO_ZERO) ?
				calc_trunc(q) :
				calc_floor(q + (F_1 / 2));

		return FMUL(q, b);
	}
}

/** Evaluate one node. */
static css_fixed calc_eval_node(const css_calc *calc, uint16_t node,
		const css_computed_style *style, const css_unit_ctx *ctx,
		css_fixed *pct, bool *cqw, unsigned depth)
{
	const css_calc_node *n = &calc->nodes[node];
	css_fixed v[CSS_CALC_MAX_ARGS];
	css_fixed best = 0, best_pct = 0;
	bool is_pct = false;
	uint8_t i;

	for (i = 0; i < n->n_args; i++) {
		css_fixed arg_pct = 0;
		css_fixed len = calc_eval(calc, calc->args[n->first_arg + i],
				style, ctx, &arg_pct, cqw, depth + 1);

		/* Arguments are all of one type (the parser saw to that), so
		 * comparing them is comparing like with like whether they are
		 * lengths or percentages. */
		if (i == 0 || ((n->kind == CSS_CALC_NODE_MAX) ?
				(len + arg_pct > best + best_pct) :
				(len + arg_pct < best + best_pct))) {
			best = len;
			best_pct = arg_pct;
		}

		v[i] = len + arg_pct;

		if (arg_pct != 0)
			is_pct = true;
	}

	/* A comparison picks one argument whole, so its two parts travel on
	 * together. */
	if (n->kind == CSS_CALC_NODE_MIN || n->kind == CSS_CALC_NODE_MAX) {
		*pct += best_pct;
		return best;
	}

	/* The rest need their arguments to be numbers in one unit, and they
	 * are: an argument mixing a length with a percentage would have set
	 * needs_basis, and this is not the path such an expression takes. So
	 * the answer goes back into whichever bucket they arrived in. */
	best = calc_apply(n->kind, v, n->n_args);

	if (is_pct) {
		*pct += best;
		return 0;
	}

	return best;
}

static css_fixed calc_eval(const css_calc *calc, css_calc_slice slice,
		const css_computed_style *style, const css_unit_ctx *ctx,
		css_fixed *pct, bool *cqw, unsigned depth)
{
	css_fixed total = 0;
	uint16_t i;

	if (depth > CSS_CALC_MAX_NODES)
		return 0;

	for (i = 0; i < slice.count; i++) {
		const css_calc_term *t = &calc->terms[slice.first + i];

		if (t->unit >= CSS_CALC_NODE_BASE) {
			css_fixed node_pct = 0;
			css_fixed v = calc_eval_node(calc,
					t->unit - CSS_CALC_NODE_BASE,
					style, ctx, &node_pct, cqw, depth);

			total += FMUL(t->coeff, v);
			*pct += FMUL(t->coeff, node_pct);
			continue;
		}

		if (t->unit == CSS_UNIT_CQW) {
			/* Same bucket as a percentage -- the two never turn up
			 * in one expression in practice, and the flag is what
			 * decides the basis for the whole of it. */
			*pct += t->coeff;
			*cqw = true;
			continue;
		}

		if (t->unit == CSS_UNIT_PCT) {
			/* Kept apart from the pixels: what it is worth is
			 * whatever layout ends up measuring it against. */
			*pct += t->coeff;
			continue;
		}

		if (t->unit == CSS_CALC_NUMBER) {
			/* Only ever alone: a number cannot be summed with a
			 * dimension. */
			total += t->coeff;
			continue;
		}

		total += css_unit_len2css_px_precise(style, ctx, t->coeff,
				(css_unit) t->unit);
	}

	return total;
}

/* exported function documented in calc.h */
css_error css__calc_resolve(uint32_t index,
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		css_fixed *px, css_fixed *pct, bool *cqw)
{
	const css_calc *calc;

	if (index == 0 || index > calc_table_count)
		return CSS_INVALID;

	calc = &calc_table[index - 1];

	*pct = 0;
	*cqw = false;
	*px = calc_eval(calc, calc->root, style, ctx, pct, cqw, 0);

	return CSS_OK;
}

/* exported function documented in calc.h */
css_error css__calc_intern_pair(css_fixed px, css_fixed pct, uint32_t *index)
{
	css_calc calc;

	memset(&calc, 0, sizeof(calc));

	calc.terms[0].coeff = px;
	calc.terms[0].unit = CSS_UNIT_PX;
	calc.terms[1].coeff = pct;
	calc.terms[1].unit = CSS_UNIT_PCT;
	calc.n_terms = 2;
	calc.root.first = 0;
	calc.root.count = 2;

	return calc_intern(&calc, index);
}

/* exported function documented in calc.h */
css_error css__calc_intern_edge_offset(css_fixed offset, css_unit unit,
		uint32_t *index)
{
	css_calc calc;

	memset(&calc, 0, sizeof(calc));

	/* 100% - offset */
	calc.terms[0].coeff = INTTOFIX(100);
	calc.terms[0].unit = CSS_UNIT_PCT;
	calc.terms[1].coeff = -offset;
	calc.terms[1].unit = (uint16_t) unit;
	calc.n_terms = 2;
	calc.root.first = 0;
	calc.root.count = 2;

	return calc_intern(&calc, index);
}

/* exported function documented in calc.h */
css_error css__calc_intern_edge_offset_expr(uint32_t src, uint32_t *index)
{
	const css_calc *in;
	css_calc calc;
	uint16_t i;

	/* Indices are one-based, so that zero can mean "none". */
	if (src == 0 || src > calc_table_count)
		return CSS_INVALID;

	in = &calc_table[src - 1];

	/* A plain sum only: a comparison would have to become the opposite
	 * comparison over negated arguments. Only the ROOT slice is copied --
	 * the pool may hold terms the root does not span. */
	if (in->n_nodes != 0 || in->root.count == 0 ||
			(uint32_t) in->root.count + 1 > CSS_CALC_MAX_POOL)
		return CSS_INVALID;

	memset(&calc, 0, sizeof(calc));

	calc.terms[0].coeff = INTTOFIX(100);
	calc.terms[0].unit = CSS_UNIT_PCT;

	for (i = 0; i < in->root.count; i++) {
		const css_calc_term *t = &in->terms[in->root.first + i];

		if (t->unit >= CSS_CALC_NODE_BASE)
			return CSS_INVALID;

		calc.terms[i + 1].coeff = -t->coeff;
		calc.terms[i + 1].unit = t->unit;
	}

	calc.n_terms = in->root.count + 1;
	calc.root.first = 0;
	calc.root.count = calc.n_terms;

	return calc_intern(&calc, index);
}

/**
 * Does this expression need the percentage basis before it can be evaluated?
 *
 * Only a comparison does: a sum distributes over its terms, so a length plus
 * a percentage reduces to one of each and layout finishes it with a single
 * multiply. Which argument a min() or max() picks, though, is not knowable
 * until the percentage is worth something.
 */
static bool calc_needs_basis(const css_calc *calc)
{
	return calc->needs_basis != 0;
}

/**
 * Rewrite one sub-expression with every length term collapsed to pixels.
 *
 * \param out    Expression being built
 * \param slice  Sub-expression to rewrite
 * 
eturn the rewritten slice
 */
static css_calc_slice calc_specialise_slice(const css_calc *calc,
		css_calc_slice slice, const css_computed_style *style,
		const css_unit_ctx *ctx, css_calc *out, bool *ok, bool *cqw);

/** Rewrite one comparison node, returning its index in  out. */
static uint16_t calc_specialise_node(const css_calc *calc, uint16_t node,
		const css_computed_style *style, const css_unit_ctx *ctx,
		css_calc *out, bool *ok, bool *cqw)
{
	const css_calc_node *n = &calc->nodes[node];
	uint16_t first_arg = out->n_args;
	uint16_t self;
	uint8_t i;

	if (out->n_nodes == CSS_CALC_MAX_NODES ||
			out->n_args + n->n_args > CSS_CALC_MAX_ARGS) {
		*ok = false;
		return 0;
	}

	/* Reserve our argument slots before recursing: a nested comparison
	 * takes slots of its own, and ours must stay contiguous. */
	out->n_args += n->n_args;

	for (i = 0; i < n->n_args; i++) {
		out->args[first_arg + i] = calc_specialise_slice(calc,
				calc->args[n->first_arg + i], style, ctx,
				out, ok, cqw);
	}

	self = out->n_nodes++;
	out->nodes[self].kind = n->kind;
	out->nodes[self].n_args = n->n_args;
	out->nodes[self].first_arg = first_arg;

	return self;
}

static css_calc_slice calc_specialise_slice(const css_calc *calc,
		css_calc_slice slice, const css_computed_style *style,
		const css_unit_ctx *ctx, css_calc *out, bool *ok, bool *cqw)
{
	css_calc_slice result = { 0, 0 };
	css_fixed px = 0, pct = 0;
	uint16_t nodes[CSS_CALC_MAX_NODES];
	css_fixed node_coeff[CSS_CALC_MAX_NODES];
	uint16_t n_nodes = 0, i;

	for (i = 0; i < slice.count; i++) {
		const css_calc_term *t = &calc->terms[slice.first + i];

		if (t->unit >= CSS_CALC_NODE_BASE) {
			if (n_nodes == CSS_CALC_MAX_NODES) {
				*ok = false;
				return result;
			}

			node_coeff[n_nodes] = t->coeff;
			nodes[n_nodes] = calc_specialise_node(calc,
					t->unit - CSS_CALC_NODE_BASE,
					style, ctx, out, ok, cqw);
			n_nodes++;
			continue;
		}

		if (t->unit == CSS_UNIT_CQW) {
			/* Rewritten as a percentage: what survives here is the
			 * shape, and the basis it wants travels beside it on
			 * the unit the caller ends up with. */
			pct += t->coeff;
			*cqw = true;
			continue;
		}

		if (t->unit == CSS_UNIT_PCT) {
			pct += t->coeff;
			continue;
		}

		if (t->unit == CSS_CALC_NUMBER) {
			px += t->coeff;
			continue;
		}

		px += css_unit_len2css_px_precise(style, ctx, t->coeff,
				(css_unit) t->unit);
	}

	result.first = out->n_terms;

	if (px != 0 || (pct == 0 && n_nodes == 0)) {
		if (out->n_terms == CSS_CALC_MAX_POOL) {
			*ok = false;
			return result;
		}
		out->terms[out->n_terms].coeff = px;
		out->terms[out->n_terms].unit = CSS_UNIT_PX;
		out->n_terms++;
		result.count++;
	}

	if (pct != 0) {
		if (out->n_terms == CSS_CALC_MAX_POOL) {
			*ok = false;
			return result;
		}
		out->terms[out->n_terms].coeff = pct;
		out->terms[out->n_terms].unit = CSS_UNIT_PCT;
		out->n_terms++;
		result.count++;
	}

	for (i = 0; i < n_nodes; i++) {
		if (out->n_terms == CSS_CALC_MAX_POOL) {
			*ok = false;
			return result;
		}
		out->terms[out->n_terms].coeff = node_coeff[i];
		out->terms[out->n_terms].unit = CSS_CALC_NODE_BASE + nodes[i];
		out->n_terms++;
		result.count++;
	}

	return result;
}

/* exported function documented in calc.h */
css_error css__calc_specialise(uint32_t index,
		const css_computed_style *style, const css_unit_ctx *ctx,
		uint32_t *out_index, bool *cqw)
{
	const css_calc *calc;
	css_calc out;
	bool ok = true;

	*cqw = false;

	if (index == 0 || index > calc_table_count)
		return CSS_INVALID;

	calc = &calc_table[index - 1];

	if (calc_needs_basis(calc) == false) {
		*out_index = 0;
		return CSS_OK;
	}

	memset(&out, 0, sizeof(out));
	out.needs_basis = 1;
	out.root = calc_specialise_slice(calc, calc->root, style, ctx,
			&out, &ok, cqw);

	if (ok == false)
		return CSS_INVALID;

	return calc_intern(&out, out_index);
}

/**
 * Evaluate a specialised expression against a known basis.
 */
static css_fixed calc_eval_basis(const css_calc *calc, css_calc_slice slice,
		css_fixed basis, unsigned depth);

static css_fixed calc_eval_basis_node(const css_calc *calc, uint16_t node,
		css_fixed basis, unsigned depth)
{
	const css_calc_node *n = &calc->nodes[node];
	css_fixed v[CSS_CALC_MAX_ARGS];
	uint8_t i;

	/* Everything is a plain number of pixels by now, so every kind of
	 * node is the same one arithmetic. */
	for (i = 0; i < n->n_args; i++) {
		v[i] = calc_eval_basis(calc, calc->args[n->first_arg + i],
				basis, depth + 1);
	}

	return calc_apply(n->kind, v, n->n_args);
}

static css_fixed calc_eval_basis(const css_calc *calc, css_calc_slice slice,
		css_fixed basis, unsigned depth)
{
	css_fixed total = 0;
	uint16_t i;

	if (depth > CSS_CALC_MAX_NODES)
		return 0;

	for (i = 0; i < slice.count; i++) {
		const css_calc_term *t = &calc->terms[slice.first + i];

		if (t->unit >= CSS_CALC_NODE_BASE) {
			total += FMUL(t->coeff, calc_eval_basis_node(calc,
					t->unit - CSS_CALC_NODE_BASE, basis,
					depth));
		} else if (t->unit == CSS_UNIT_PCT) {
			total += FDIV(FMUL(t->coeff, basis), F_100);
		} else {
			total += t->coeff;
		}
	}

	return total;
}

/* Exported function, documented in include/libcss/unit.h */
css_error css_unit_calc_resolve(css_fixed value, css_fixed basis,
		css_fixed *result)
{
	uint32_t i = (uint32_t) value;

	if (i == 0 || i > calc_table_count)
		return CSS_INVALID;

	*result = calc_eval_basis(&calc_table[i - 1],
			calc_table[i - 1].root, basis, 0);

	return CSS_OK;
}

/* Exported function, documented in include/libcss/unit.h */
css_error css_unit_calc_parts(css_fixed index, css_fixed *px, css_fixed *pct)
{
	const css_calc *calc;
	uint32_t i = (uint32_t) index;

	if (i == 0 || i > calc_table_count)
		return CSS_INVALID;

	calc = &calc_table[i - 1];

	/* Everything a computed style still carries is the pair interned by
	 * css__calc_intern_pair(). */
	if (calc->n_terms != 2 || calc->terms[0].unit != CSS_UNIT_PX ||
			calc->terms[1].unit != CSS_UNIT_PCT)
		return CSS_INVALID;

	*px = calc->terms[0].coeff;
	*pct = calc->terms[1].coeff;

	return CSS_OK;
}
