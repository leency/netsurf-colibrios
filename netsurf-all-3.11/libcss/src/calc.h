/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 *
 * The CSS math functions: calc(), min(), max() and clamp()
 * (CSS Values and Units 3 section 8, and 4 section 10).
 *
 * Values 4's other functions -- sin(), pow(), round() and the rest -- are in
 * calc.c too, but they are not part of this representation: their arguments
 * can only be numbers and angles, so each call folds to a constant while the
 * sheet is parsed and enters an expression as a plain number. See the
 * "constant math functions" section there.
 *
 * calc() alone is always a linear combination of units: addition and
 * subtraction only combine values of the same type, multiplication needs a
 * number on one side and division a number on the right, so nothing else can
 * arise. min(), max(), round(), mod(), rem() and abs() are not linear, but
 * they need only become one more kind of thing a combination is built from --
 * an "atom" is either a unit or one of those operations over sub-expressions.
 * Everything is therefore stored as a sum of (coefficient, atom) terms, which
 * is the simplified form the spec describes, extended by that one atom kind.
 *
 * clamp(a, b, c) is not stored at all: it is lowered to max(a, min(b, c)) as
 * it is parsed, which is its definition.
 *
 * An atom's unit may be relative (em, rem, vw, ...), so the sum can only be
 * collapsed to one number once the element's own font size and the viewport
 * are known. That happens where the rest of the relative-unit fixing up
 * happens: css__compute_absolute_values(). By the time a computed style is
 * handed to the client, no math function is left in it -- which is what keeps
 * all of this out of the layout code.
 *
 * A length mixed with a percentage (`calc(100% - 20px)`) cannot collapse that
 * far: the percentage resolves against a containing block layout has not
 * established yet. Such a sum is reduced as far as it goes -- every length
 * term to one number of CSS pixels -- and the (pixels, percentage) pair is
 * interned, with the computed style carrying its index under CSS_UNIT_CALC.
 * Layout finishes the job when it knows the basis, through
 * css_unit_calc_parts(); a plain percentage is exactly the same thing with a
 * zero pixel part, so the client handles the two together.
 *
 * A node cannot be treated that way: which of `min(50%, 300px)` wins is not
 * known without the basis either, and unlike a sum it does not distribute
 * over one. Such an expression is marked `needs_basis` and survives computed
 * value time intact -- css__calc_specialise() collapses only its relative
 * units, and css_unit_calc_resolve() finishes it once layout has the basis.
 */

#ifndef css_calc_h_
#define css_calc_h_

#include <stdint.h>

#include <libcss/errors.h>
#include <libcss/types.h>
#include <libcss/functypes.h>
#include <libcss/unit.h>

#include "lex/lex.h"

struct css_language;
struct css_computed_style;
struct parserutils_vector;

/** Unit marker for a bare number. */
#define CSS_CALC_NUMBER ((uint16_t) 0xff)

/** Units at or above this are references to comparison nodes. */
#define CSS_CALC_NODE_BASE ((uint16_t) 0x100)

/* Bounds on one expression. Real stylesheets use a handful of terms; these
 * are what turns a pathological input into a rejected declaration rather
 * than unbounded work. */
#define CSS_CALC_MAX_TERMS 8	/**< terms in one sub-expression */
#define CSS_CALC_MAX_POOL  64	/**< terms in the whole expression */
#define CSS_CALC_MAX_NODES 16
#define CSS_CALC_MAX_ARGS  32

/** What an expression evaluates to. */
typedef enum css_calc_type {
	CSS_CALC_TYPE_NUMBER,
	CSS_CALC_TYPE_LENGTH,
	CSS_CALC_TYPE_PCT,
	/** A length plus a percentage: `calc(100% - 20px)`. Only a plain sum
	 * can be one -- a comparison cannot be decided without the basis the
	 * percentage resolves against, which layout supplies far later. */
	CSS_CALC_TYPE_LENGTH_PCT
} css_calc_type;

/** One term: \a coeff times \a unit, where the unit may name a node. */
typedef struct css_calc_term {
	css_fixed coeff;
	uint16_t unit;
} css_calc_term;

/** A contiguous run of terms: one sub-expression. */
typedef struct css_calc_slice {
	uint16_t first;
	uint16_t count;
} css_calc_slice;

/**
 * What a node computes over its arguments.
 *
 * These are the operations that are not linear: scaling their arguments does
 * not scale the answer, so unlike a sum they cannot be reduced to a pair of
 * (pixels, percentage) and finished by layout with one multiply. Each stays
 * an atom until every argument is a number in one unit.
 *
 * MIN must be zero: a node that was never filled in reads as one.
 */
typedef enum css_calc_node_kind {
	CSS_CALC_NODE_MIN = 0,
	CSS_CALC_NODE_MAX,
	CSS_CALC_NODE_ABS,
	CSS_CALC_NODE_MOD,
	CSS_CALC_NODE_REM,
	CSS_CALC_NODE_ROUND_NEAREST,
	CSS_CALC_NODE_ROUND_UP,
	CSS_CALC_NODE_ROUND_DOWN,
	CSS_CALC_NODE_ROUND_TO_ZERO
} css_calc_node_kind;

/** One non-linear operation over one or more sub-expressions. */
typedef struct css_calc_node {
	uint8_t kind;			/**< css_calc_node_kind */
	uint8_t n_args;
	uint16_t first_arg;
} css_calc_node;

/**
 * A parsed, simplified math expression, interned so that identical ones --
 * design systems repeat the same expression across hundreds of rules -- are
 * stored once and compare by index.
 */
typedef struct css_calc {
	css_calc_slice root;
	/** Some comparison in here mixes lengths with percentages, so which
	 * argument wins is not known until the basis is. */
	uint8_t needs_basis;
	uint16_t n_terms;
	uint16_t n_nodes;
	uint16_t n_args;
	css_calc_term terms[CSS_CALC_MAX_POOL];
	css_calc_node nodes[CSS_CALC_MAX_NODES];
	css_calc_slice args[CSS_CALC_MAX_ARGS];
} css_calc;

/**
 * Is this token the start of a math function?
 */
bool css__is_calc_token(const css_token *token);

/**
 * Parse a math function, simplify it, and intern the result.
 *
 * The vector must be positioned on the function token, which is consumed
 * along with everything up to its closing parenthesis.
 *
 * \param c        Parsing context
 * \param vector   Token vector
 * \param ctx      Vector context, advanced past the expression
 * \param index    Updated to the interned expression's index
 * \param unit     Updated to the unit the expression evaluates to: CSS_UNIT_PCT
 *                 for a pure percentage, CSS_CALC_NUMBER for a plain number,
 *                 else a length unit
 * \param value    Updated to the value, when the expression collapsed to a
 *                 single term and needs no further resolution
 * \param resolved Updated to true when \a value/\a unit are final and \a
 *                 index is meaningless
 * \return CSS_OK on success, CSS_INVALID if the expression is malformed, of
 *         a type this cannot represent, or empty
 */
css_error css__parse_calc(struct css_language *c,
		const struct parserutils_vector *vector, int32_t *ctx,
		uint32_t *index, css_unit *unit, css_fixed *value,
		bool *resolved);

/**
 * Collapse an interned expression to a single value.
 *
 * \param index   Expression index
 * \param style   Style the value belongs to, for font-relative units
 * \param ctx     Unit conversion context, for viewport-relative units
 * \param px      Updated to the absolute part, in CSS pixels
 * \param pct     Updated to the percentage part, zero if there is none
 * \param cqw     Updated to true if that part is a container query inline
 *                unit rather than a percentage, so that the caller knows to
 *                ask layout for the inline basis
 * \return CSS_OK on success, CSS_INVALID if \a index is not known
 */
css_error css__calc_resolve(uint32_t index,
		const struct css_computed_style *style,
		const css_unit_ctx *ctx,
		css_fixed *px, css_fixed *pct, bool *cqw);

/**
 * Intern the two parts of a resolved length-percentage.
 *
 * Used at computed-value time for the one shape that cannot collapse to a
 * single value, so that layout can finish it once the basis is known.
 *
 * \param px     Absolute part, in CSS pixels
 * \param pct    Percentage part
 * \param index  Updated to the interned expression's index
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__calc_intern_pair(css_fixed px, css_fixed pct, uint32_t *index);

/**
 * Intern `100% - offset`, the expression an edge-relative offset means.
 *
 * `background-position: right 32px` is defined as putting the image 32px from
 * the right edge, which is the same position as `calc(100% - 32px)` -- the
 * percentage resolving, as background-position percentages do, against the
 * difference between the box and the image. Lowering it here is what lets the
 * four-value syntax reach layout through the existing two-length
 * representation.
 *
 * \a offset keeps its unit, so a relative one is fixed up at computed-value
 * time along with every other expression.
 *
 * \param offset  Distance from the far edge
 * \param unit    Unit of \a offset
 * \param index   Updated to the interned expression's index
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__calc_intern_edge_offset(css_fixed offset, css_unit unit,
		uint32_t *index);

/**
 * Intern `100% - <interned expression>`.
 *
 * The far-edge form of a position when the OFFSET is itself a math function:
 * `background-position: right calc(50vw - 102px)`. Only a plain sum can be
 * turned round this way -- negating a min() would have to become a max() over
 * negated arguments -- so an expression with a comparison in it is refused.
 *
 * \param src    Index of the offset expression
 * \param index  Updated to the interned result
 * \return CSS_OK, or CSS_INVALID if \a src is not a plain sum
 */
css_error css__calc_intern_edge_offset_expr(uint32_t src, uint32_t *index);

/**
 * Rewrite an expression for one element, if it cannot be reduced further.
 *
 * A comparison whose arguments mix lengths and percentages -- `min(50%,
 * 300px)` -- cannot be decided before layout, so the whole shape has to
 * survive. What it must NOT do is survive with relative units still in it:
 * one interned expression is shared by every element that uses it, and em
 * means a different number on each. So the lengths are collapsed to pixels
 * here, for this element, and the result -- percentages and comparisons
 * intact -- is interned in its own right.
 *
 * \param index      Expression to rewrite
 * \param style      Style the value belongs to
 * \param ctx        Unit conversion context
 * \param out_index  Updated to the rewritten expression, or 0 if the
 *                   expression needs no basis and should be resolved with
 *                   css__calc_resolve() instead
 * 
eturn CSS_OK on success, appropriate error otherwise
 */
css_error css__calc_specialise(uint32_t index,
		const struct css_computed_style *style,
		const css_unit_ctx *ctx, uint32_t *out_index, bool *cqw);

/**
 * Release every interned expression.
 */
void css__calc_cleanup(void);

#endif
