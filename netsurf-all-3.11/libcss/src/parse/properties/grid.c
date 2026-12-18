/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/** Is \a ch one of the whitespace characters that separate area names? */
static inline bool area_is_space(char ch)
{
	return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' ||
			ch == '\f';
}

/**
 * The <custom-ident> a <grid-line> component starts with, or NULL.
 *
 * Used to apply the shorthands' omission rules, which copy a named line
 * into the components that were left out. Peeks only: the component is
 * parsed for real by parse_grid_line().
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens
 * \param ctx     Iteration context positioned at the component
 * \return the name, or NULL if the component does not begin with one
 */
static lwc_string *component_ident(css_language *c,
		const parserutils_vector *vector, int32_t ctx)
{
	const css_token *token = parserutils_vector_peek(vector, ctx);
	bool match;
	size_t i;
	const uint32_t excluded[] = { AUTO, SPAN, NONE };

	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return NULL;

	for (i = 0; i < sizeof(excluded) / sizeof(excluded[0]); i++) {
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[excluded[i]], &match) ==
					lwc_error_ok && match)
			return NULL;
	}

	return token->idata;
}

/**
 * Append a named-line value for \a op to \a result.
 *
 * \param c       Parsing context
 * \param result  Style to append to
 * \param op      CSS_PROP_GRID_* property
 * \param v_name  opcode value for a named line
 * \param name    the name; a reference is taken
 * \return CSS_OK on success, appropriate error otherwise
 */
static css_error append_line_name(css_language *c, css_style *result,
		opcode_t op, uint16_t v_name, lwc_string *name)
{
	uint32_t snumber;
	css_error error;

	error = css__stylesheet_string_add(c->sheet, lwc_string_ref(name),
			&snumber);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_appendOPV(result, op, 0, v_name);
	if (error != CSS_OK)
		return error;

	return css__stylesheet_style_append(result, snumber);
}

/**
 * Read an <integer> that is written as a calc().
 *
 * CSS Values 3 s10.3 lets a calc() stand wherever an <integer> does, rounding
 * its result to the nearest integer. The grid grammar has two such places: the
 * span count in a <grid-line>, and the repetition count in repeat().
 *
 * uefa.com's layout grid is built out of nothing else --
 * `.pk-col { grid-column: var(--pk-col--offset) / span var(--pk-col--span) }`
 * with `--pk-col--span: calc(var(--pk-grid--columns) * 1)`, over
 * `grid-template-columns: repeat(var(--pk-grid--columns), 1fr)` -- so
 * rejecting the calc() dropped both declarations. Every item then fell into an
 * auto column of its own and the footer collapsed into two columns of
 * min-content text.
 *
 * \return true on success, with \a num set and \a ctx advanced; false
 *	   otherwise, with \a ctx untouched.
 */
static bool grid_calc_integer(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_fixed *num)
{
	const css_token *token = parserutils_vector_peek(vector, *ctx);
	css_fixed value = 0;

	if (token == NULL || token->type != CSS_TOKEN_FUNCTION)
		return false;

	if (css__parse_calc_number(c, vector, ctx, &value) != CSS_OK)
		return false;

	/* FIXTOINT floors, so adding a half rounds to nearest. */
	*num = INTTOFIX(FIXTOINT(value + F_0_5));

	return true;
}

/**
 * Parse one <grid-line> and append it to a style.
 *
 * CSS Grid 1 s8.3:
 *
 *   <grid-line> = auto | <custom-ident>
 *               | [ <integer> && <custom-ident>? ]
 *               | [ span && [ <integer> || <custom-ident> ] ]
 *
 * The integer and the name may be written in either order, and either may be
 * left out -- `grid-row: span C`, `grid-row-start: C 2` and `span 2 C` are all
 * ordinary things to write against a template whose lines are named. Rejecting
 * the combined forms (as this did) drops the whole declaration, which places
 * the item by auto-flow instead: not where the author put it, and with nothing
 * to say why.
 *
 * The name is stored as a string number; the layout engine resolves it against
 * the container's line names and grid-template-areas. Where both are given the
 * name is emitted first, then the integer.
 *
 * \param c	   Parsing context
 * \param vector   Vector of tokens to process
 * \param ctx	   Pointer to vector iteration context
 * \param result   resulting style
 * \param op	   CSS_PROP_GRID_* property to append
 * \param v_auto   opcode value for `auto`
 * \param v_set	   opcode value for an explicit line
 * \param v_span   opcode value for `span N`
 * \param v_name   opcode value for a bare name
 * \param v_name_set   opcode value for a name and a line number
 * \param v_span_name  opcode value for `span` with a name
 * \return CSS_OK on success,
 *	   CSS_NOMEM on memory exhaustion,
 *	   CSS_INVALID if the input is not valid
 */
static css_error parse_grid_line(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, opcode_t op,
		uint16_t v_auto, uint16_t v_set, uint16_t v_span,
		uint16_t v_name, uint16_t v_name_set, uint16_t v_span_name)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_error error;
	bool match;
	bool span = false;
	bool have_num = false;
	bool have_name = false;
	css_fixed num = 0;
	uint32_t snumber = 0;
	uint16_t value;
	unsigned i;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	if (token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[AUTO], &match) == lwc_error_ok &&
			match) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result, op, 0, v_auto);
	}

	if (token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[SPAN], &match) == lwc_error_ok &&
			match) {
		span = true;
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
	}

	/* At most one integer and at most one name, in either order. */
	for (i = 0; i < 2; i++) {
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL)
			break;

		if (token->type == CSS_TOKEN_FUNCTION && have_num == false &&
				grid_calc_integer(c, vector, ctx, &num)) {
			have_num = true;
			consumeWhitespace(vector, ctx);
			continue;
		}

		if (token->type == CSS_TOKEN_NUMBER && have_num == false) {
			size_t consumed;

			num = css__number_from_lwc_string(token->idata, true,
					&consumed);
			if (consumed != lwc_string_length(token->idata)) {
				/* trailing junk, or not an integer */
				*ctx = orig_ctx;
				return CSS_INVALID;
			}

			have_num = true;
			parserutils_vector_iterate(vector, ctx);
			consumeWhitespace(vector, ctx);
			continue;
		}

		if (token->type == CSS_TOKEN_IDENT && have_name == false) {
			/* `auto`, `span` and `none` are excluded from
			 * custom-ident by the grammar: they would name
			 * nothing resolvable. */
			bool reserved = false;

			if ((lwc_string_caseless_isequal(token->idata,
					c->strings[NONE], &match) ==
					lwc_error_ok && match) ||
					(lwc_string_caseless_isequal(
					token->idata, c->strings[SPAN],
					&match) == lwc_error_ok && match) ||
					(lwc_string_caseless_isequal(
					token->idata, c->strings[AUTO],
					&match) == lwc_error_ok && match))
				reserved = true;

			if (reserved) {
				*ctx = orig_ctx;
				return CSS_INVALID;
			}

			error = css__stylesheet_string_add(c->sheet,
					lwc_string_ref(token->idata), &snumber);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}

			have_name = true;
			parserutils_vector_iterate(vector, ctx);
			consumeWhitespace(vector, ctx);
			continue;
		}

		break;
	}

	if (have_num == false && have_name == false) {
		if (span == false) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		/* A bare `span` is `span 1`. */
		have_num = true;
		num = INTTOFIX(1);
	}

	if (have_num) {
		/* A span must be positive; line 0 is invalid per s8.3. */
		if (span == true && num < INTTOFIX(1)) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		if (span == false && num == 0) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
	}

	if (span)
		value = have_name ? v_span_name : v_span;
	else if (have_name)
		value = have_num ? v_name_set : v_name;
	else
		value = v_set;

	error = css__stylesheet_style_appendOPV(result, op, 0, value);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	/* Operand order matches the cascade's reads: name first, then line. */
	if (have_name) {
		error = css__stylesheet_style_append(result, snumber);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
	}

	if (have_num && value != v_name) {
		error = css__stylesheet_style_append(result, num);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
	}

	return CSS_OK;
}

#define GRID_LINE_PARSER(name, NAME)					\
css_error css__parse_##name(css_language *c,				\
		const parserutils_vector *vector, int32_t *ctx,		\
		css_style *result)					\
{									\
	int32_t orig_ctx = *ctx;					\
	const css_token *token;						\
	enum flag_value flag_value;					\
	css_error error;						\
									\
	token = parserutils_vector_peek(vector, *ctx);			\
	if (token == NULL)						\
		return CSS_INVALID;					\
									\
	flag_value = get_css_flag_value(c, token);			\
	if (flag_value != FLAG_VALUE__NONE) {				\
		error = css_stylesheet_style_flag_value(result,		\
				flag_value, CSS_PROP_##NAME);		\
		if (error == CSS_OK)					\
			parserutils_vector_iterate(vector, ctx);	\
		return error;						\
	}								\
									\
	error = parse_grid_line(c, vector, ctx, result,			\
			CSS_PROP_##NAME, NAME##_AUTO,			\
			NAME##_SET, NAME##_SPAN, NAME##_NAME,		\
			NAME##_NAME_SET, NAME##_SPAN_NAME);		\
	if (error != CSS_OK)						\
		*ctx = orig_ctx;					\
	return error;							\
}

GRID_LINE_PARSER(grid_column_start, GRID_COLUMN_START)
GRID_LINE_PARSER(grid_column_end, GRID_COLUMN_END)
GRID_LINE_PARSER(grid_row_start, GRID_ROW_START)
GRID_LINE_PARSER(grid_row_end, GRID_ROW_END)

#undef GRID_LINE_PARSER

/**
 * Parse a `grid-column` / `grid-row` shorthand.
 *
 * <grid-line> [ / <grid-line> ]?
 *
 * With the second component omitted the end line is `auto` -- which for an
 * integer start means a one-track item, exactly as CSS Grid 1 8.4 specifies
 * -- except after a <custom-ident> start, which the end line copies.
 */
static css_error parse_grid_shorthand(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result,
		opcode_t op_start, uint16_t s_auto, uint16_t s_set,
		uint16_t s_span, uint16_t s_name,
		uint16_t s_name_set, uint16_t s_span_name,
		opcode_t op_end, uint16_t e_auto, uint16_t e_set,
		uint16_t e_span, uint16_t e_name,
		uint16_t e_name_set, uint16_t e_span_name)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_style *start_style;
	css_style *end_style;
	lwc_string *start_name;
	enum flag_value flag_value;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				op_start);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_flag_value(result, flag_value,
				op_end);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);

		return error;
	}

	error = css__stylesheet_style_create(c->sheet, &start_style);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_create(c->sheet, &end_style);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(start_style);
		return error;
	}

	start_name = component_ident(c, vector, *ctx);

	error = parse_grid_line(c, vector, ctx, start_style, op_start,
			s_auto, s_set, s_span, s_name,
			s_name_set, s_span_name);
	if (error != CSS_OK)
		goto cleanup;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_peek(vector, *ctx);
	if (token != NULL && tokenIsChar(token, '/')) {
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);

		error = parse_grid_line(c, vector, ctx, end_style, op_end,
				e_auto, e_set, e_span, e_name,
				e_name_set, e_span_name);
		if (error != CSS_OK)
			goto cleanup;
	} else if (start_name != NULL) {
		/* `grid-column: foo` is `foo / foo` (CSS Grid 1 8.4). */
		error = append_line_name(c, end_style, op_end, e_name,
				start_name);
		if (error != CSS_OK)
			goto cleanup;
	} else {
		error = css__stylesheet_style_appendOPV(end_style, op_end,
				0, e_auto);
		if (error != CSS_OK)
			goto cleanup;
	}

	error = css__stylesheet_merge_style(result, start_style);
	if (error != CSS_OK)
		goto cleanup;

	error = css__stylesheet_merge_style(result, end_style);

cleanup:
	css__stylesheet_style_destroy(end_style);
	css__stylesheet_style_destroy(start_style);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

css_error css__parse_grid_column(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_grid_shorthand(c, vector, ctx, result,
			CSS_PROP_GRID_COLUMN_START, GRID_COLUMN_START_AUTO,
			GRID_COLUMN_START_SET, GRID_COLUMN_START_SPAN,
			GRID_COLUMN_START_NAME,
			GRID_COLUMN_START_NAME_SET, GRID_COLUMN_START_SPAN_NAME,
			CSS_PROP_GRID_COLUMN_END, GRID_COLUMN_END_AUTO,
			GRID_COLUMN_END_SET, GRID_COLUMN_END_SPAN,
			GRID_COLUMN_END_NAME,
			GRID_COLUMN_END_NAME_SET, GRID_COLUMN_END_SPAN_NAME);
}

css_error css__parse_grid_row(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_grid_shorthand(c, vector, ctx, result,
			CSS_PROP_GRID_ROW_START, GRID_ROW_START_AUTO,
			GRID_ROW_START_SET, GRID_ROW_START_SPAN,
			GRID_ROW_START_NAME,
			GRID_ROW_START_NAME_SET, GRID_ROW_START_SPAN_NAME,
			CSS_PROP_GRID_ROW_END, GRID_ROW_END_AUTO,
			GRID_ROW_END_SET, GRID_ROW_END_SPAN,
			GRID_ROW_END_NAME,
			GRID_ROW_END_NAME_SET, GRID_ROW_END_SPAN_NAME);
}

/** One longhand `grid-area` expands into, in shorthand order. */
struct grid_area_side {
	opcode_t op;
	uint16_t v_auto;
	uint16_t v_set;
	uint16_t v_span;
	uint16_t v_name;
	uint16_t v_name_set;
	uint16_t v_span_name;
};

/**
 * Parse the `grid-area` shorthand.
 *
 * <grid-line> [ / <grid-line> ]{0,3}
 *
 * The components are row-start / column-start / row-end / column-end
 * (CSS Grid 1 8.4). An omitted component copies the corresponding start
 * line when that line is a <custom-ident> -- so the one-value form
 * `grid-area: heading` names all four sides of the area -- and is `auto`
 * otherwise. Verified against Chrome: `grid-area: 2 / 3` computes row-start
 * 2, column-start 3, both end lines `auto`.
 */
css_error css__parse_grid_area(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	static const struct grid_area_side sides[4] = {
		{ CSS_PROP_GRID_ROW_START, GRID_ROW_START_AUTO,
		  GRID_ROW_START_SET, GRID_ROW_START_SPAN,
		  GRID_ROW_START_NAME,
		  GRID_ROW_START_NAME_SET, GRID_ROW_START_SPAN_NAME },
		{ CSS_PROP_GRID_COLUMN_START, GRID_COLUMN_START_AUTO,
		  GRID_COLUMN_START_SET, GRID_COLUMN_START_SPAN,
		  GRID_COLUMN_START_NAME,
		  GRID_COLUMN_START_NAME_SET, GRID_COLUMN_START_SPAN_NAME },
		{ CSS_PROP_GRID_ROW_END, GRID_ROW_END_AUTO,
		  GRID_ROW_END_SET, GRID_ROW_END_SPAN,
		  GRID_ROW_END_NAME,
		  GRID_ROW_END_NAME_SET, GRID_ROW_END_SPAN_NAME },
		{ CSS_PROP_GRID_COLUMN_END, GRID_COLUMN_END_AUTO,
		  GRID_COLUMN_END_SET, GRID_COLUMN_END_SPAN,
		  GRID_COLUMN_END_NAME,
		  GRID_COLUMN_END_NAME_SET, GRID_COLUMN_END_SPAN_NAME }
	};
	int32_t orig_ctx = *ctx;
	css_style *styles[4] = { NULL, NULL, NULL, NULL };
	lwc_string *nm[4] = { NULL, NULL, NULL, NULL };
	const css_token *token;
	enum flag_value flag_value;
	css_error error;
	unsigned int i;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		for (i = 0; i < 4; i++) {
			error = css_stylesheet_style_flag_value(result,
					flag_value, sides[i].op);
			if (error != CSS_OK)
				return error;
		}

		parserutils_vector_iterate(vector, ctx);

		return CSS_OK;
	}

	for (i = 0; i < 4; i++) {
		error = css__stylesheet_style_create(c->sheet, &styles[i]);
		if (error != CSS_OK)
			goto cleanup;
	}

	for (i = 0; i < 4; i++) {
		if (i > 0) {
			/* each further component is introduced by a '/' */
			consumeWhitespace(vector, ctx);

			token = parserutils_vector_peek(vector, *ctx);
			if (token == NULL || tokenIsChar(token, '/') == false)
				break;

			parserutils_vector_iterate(vector, ctx);
			consumeWhitespace(vector, ctx);
		}

		nm[i] = component_ident(c, vector, *ctx);

		error = parse_grid_line(c, vector, ctx, styles[i],
				sides[i].op, sides[i].v_auto, sides[i].v_set,
				sides[i].v_span, sides[i].v_name,
				sides[i].v_name_set, sides[i].v_span_name);
		if (error != CSS_OK)
			goto cleanup;
	}

	/* An omitted component copies the line it pairs with when that is a
	 * <custom-ident> -- which is how `grid-area: heading` names all four
	 * sides of an area -- and is `auto` otherwise. */
	for (; i < 4; i++) {
		lwc_string *from = (i == 3) ? nm[1] : nm[0];

		/* Record what was filled in: column-end copies column-start,
		 * which one line up may itself have copied row-start. */
		nm[i] = from;

		if (from != NULL) {
			error = append_line_name(c, styles[i], sides[i].op,
					sides[i].v_name, from);
		} else {
			error = css__stylesheet_style_appendOPV(styles[i],
					sides[i].op, 0, sides[i].v_auto);
		}
		if (error != CSS_OK)
			goto cleanup;
	}

	for (i = 0; i < 4; i++) {
		error = css__stylesheet_merge_style(result, styles[i]);
		if (error != CSS_OK)
			goto cleanup;
	}

cleanup:
	for (i = 0; i < 4; i++) {
		if (styles[i] != NULL)
			css__stylesheet_style_destroy(styles[i]);
	}

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/*
 * Track list parsing (CSS Grid 1 7.2).
 *
 * A parsed track is held in its minmax() normal form before being emitted
 * as bytecode; see enum op_grid_template for the wire format.
 */

/** Upper bound on tracks in one list, counting repeat() expansion. Real
 * pages declare a handful; the cap only exists so `repeat(100000, 1fr)`
 * cannot make the machine allocate in earnest. */
#define GRID_TRACK_LIMIT 512

struct grid_track_tmp {
	uint8_t min_type;		/**< css_grid_track_type_e */
	uint8_t max_type;
	uint8_t repeat;			/**< css_grid_track_repeat_e */
	css_fixed min_value;
	uint32_t min_unit;		/**< parse-side unit */
	css_fixed max_value;
	uint32_t max_unit;
	uint32_t name;			/**< line name before this track,
					 *   as a string number; 0 = none */
};

/** Longest name group kept, in bytes. Real pages name a line four times at
 * most; the cap only bounds the stack buffer below. */
#define GRID_LINE_NAMES_LIMIT 256

/**
 * Read a bracketed line-name group: `[ <custom-ident>* ]`.
 *
 * A line may be given several names -- theguardian.com writes
 * `[content-start main-column-start]` on every line of its front grid, and
 * places items against both. The computed value has one string slot per
 * line, so the whole group is interned as one space-separated string and
 * consumers match it a token at a time (see grid_name_matches() in
 * NetSurf's layout_grid.c). Names past the byte limit are dropped, and so is
 * a group that names nothing: a name group must never invalidate the
 * surrounding track list.
 *
 * \param snumber  updated with the group's string number, 0 if there is none
 */
static css_error parse_line_names(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint32_t *snumber)
{
	const css_token *token;
	char buf[GRID_LINE_NAMES_LIMIT];
	size_t len = 0;
	lwc_string *names;
	css_error error;

	*snumber = 0;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL || tokenIsChar(token, '[') == false)
		return CSS_OK;

	parserutils_vector_iterate(vector, ctx);

	do {
		token = parserutils_vector_iterate(vector, ctx);

		if (token != NULL && token->type == CSS_TOKEN_IDENT) {
			size_t n = lwc_string_length(token->idata);

			if (len + (len != 0) + n <= sizeof(buf)) {
				if (len != 0)
					buf[len++] = ' ';
				memcpy(buf + len, lwc_string_data(token->idata),
						n);
				len += n;
			}
		}
	} while (token != NULL && tokenIsChar(token, ']') == false);

	consumeWhitespace(vector, ctx);

	if (len == 0)
		return CSS_OK;

	if (lwc_intern_string(buf, len, &names) != lwc_error_ok)
		return CSS_NOMEM;

	error = css__stylesheet_string_add(c->sheet, names, snumber);
	if (error != CSS_OK) {
		lwc_string_unref(names);
		return error;
	}

	return CSS_OK;
}

/**
 * Parse one <track-breadth>:
 * <length-percentage> | <flex> | auto | min-content | max-content
 *
 * \param in_minmax  breadth appears inside minmax(): <flex> only valid as max
 */
static css_error parse_track_breadth(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint8_t *type, css_fixed *value, uint32_t *unit)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_error error;
	bool match;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[AUTO], &match) == lwc_error_ok &&
				match) {
			parserutils_vector_iterate(vector, ctx);
			*type = CSS_GRID_TRACK_AUTO;
			return CSS_OK;
		}
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[MIN_CONTENT], &match) ==
				lwc_error_ok && match) {
			parserutils_vector_iterate(vector, ctx);
			*type = CSS_GRID_TRACK_MIN_CONTENT;
			return CSS_OK;
		}
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[MAX_CONTENT], &match) ==
				lwc_error_ok && match) {
			parserutils_vector_iterate(vector, ctx);
			*type = CSS_GRID_TRACK_MAX_CONTENT;
			return CSS_OK;
		}
		return CSS_INVALID;
	}

	error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
			value, unit);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	if (*unit == UNIT_GRID_FR) {
		if (*value < 0) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		*type = CSS_GRID_TRACK_FR;
		return CSS_OK;
	}

	if ((*unit & UNIT_LENGTH) == 0 && (*unit & UNIT_PCT) == 0) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}
	if (*unit == UNIT_CALC) {
		/* The expression index travels in the value slot, exactly as
		 * it does for width/height; css__compute_absolute_values()
		 * resolves it per element and layout finishes any leftover
		 * percentage. brave.com's page gutters are
		 * `minmax(0, calc((100% - var(--layout-max-width)) / 2))`
		 * and dropping the declaration cost the whole track list. */
		*type = CSS_GRID_TRACK_LENGTH;
		return CSS_OK;
	}
	if (*value < 0) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	*type = CSS_GRID_TRACK_LENGTH;
	return CSS_OK;
}

/**
 * Parse one <track-size>, filling \a t in minmax() normal form:
 *
 * <track-breadth>
 *	| minmax( <track-breadth> , <track-breadth> )
 *	| fit-content( <length-percentage> )
 */
static css_error parse_track_size(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		struct grid_track_tmp *t)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_error error;
	bool match;

	memset(t, 0, sizeof(*t));

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_FUNCTION &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[MINMAX], &match) == lwc_error_ok &&
			match) {
		parserutils_vector_iterate(vector, ctx);

		error = parse_track_breadth(c, vector, ctx, &t->min_type,
				&t->min_value, &t->min_unit);
		if (error != CSS_OK)
			goto invalid;

		/* <flex> is only valid as the max of a minmax() */
		if (t->min_type == CSS_GRID_TRACK_FR)
			goto invalid;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || tokenIsChar(token, ',') == false)
			goto invalid;

		error = parse_track_breadth(c, vector, ctx, &t->max_type,
				&t->max_value, &t->max_unit);
		if (error != CSS_OK)
			goto invalid;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || tokenIsChar(token, ')') == false)
			goto invalid;

		return CSS_OK;
	}

	if (token->type == CSS_TOKEN_FUNCTION &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[FIT_CONTENT], &match) ==
				lwc_error_ok && match) {
		parserutils_vector_iterate(vector, ctx);

		error = parse_track_breadth(c, vector, ctx, &t->max_type,
				&t->max_value, &t->max_unit);
		if (error != CSS_OK || t->max_type != CSS_GRID_TRACK_LENGTH)
			goto invalid;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || tokenIsChar(token, ')') == false)
			goto invalid;

		/* fit-content(l) ~ minmax(auto, l); the max-content clamp is
		 * applied by the layout engine. */
		t->min_type = CSS_GRID_TRACK_AUTO;
		return CSS_OK;
	}

	/* Plain <track-breadth>: normalise to minmax() form */
	error = parse_track_breadth(c, vector, ctx, &t->min_type,
			&t->min_value, &t->min_unit);
	if (error != CSS_OK)
		goto invalid;

	if (t->min_type == CSS_GRID_TRACK_FR) {
		/* <flex> alone = minmax(auto, <flex>) */
		t->max_type = CSS_GRID_TRACK_FR;
		t->max_value = t->min_value;
		t->max_unit = t->min_unit;
		t->min_type = CSS_GRID_TRACK_AUTO;
		t->min_value = 0;
		t->min_unit = UNIT_PX;
	} else {
		t->max_type = t->min_type;
		t->max_value = t->min_value;
		t->max_unit = t->min_unit;
	}

	return CSS_OK;

invalid:
	*ctx = orig_ctx;
	return CSS_INVALID;
}

/**
 * Append one breadth's operands to the style.
 */
static css_error append_breadth(css_style *result, uint8_t type,
		css_fixed value, uint32_t unit)
{
	css_error error;

	switch (type) {
	case CSS_GRID_TRACK_LENGTH:
		error = css__stylesheet_style_append(result,
				(css_code_t) value);
		if (error != CSS_OK)
			return error;
		return css__stylesheet_style_append(result, (css_code_t) unit);
	case CSS_GRID_TRACK_FR:
		return css__stylesheet_style_append(result,
				(css_code_t) value);
	default:
		return CSS_OK;
	}
}

/**
 * Parse a whole track list and emit it to \a result.
 *
 * \param allow_repeat  accept repeat() (grid-template-*); the grid-auto-*
 *			properties take a plain <track-size>+ list
 */
static css_error parse_track_list(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, opcode_t op, bool allow_repeat)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag_value;
	struct grid_track_tmp tracks[GRID_TRACK_LIMIT];
	size_t n_tracks = 0;
	bool have_auto_repeat = false;
	uint32_t pending_name = 0;	/**< name of the line not yet placed
					 *   before a track; what is left over
					 *   at the end names the last line */
	css_error error;
	bool match;
	size_t i;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				op);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);
		return error;
	}

	if (token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[NONE], &match) == lwc_error_ok &&
			match) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result, op, 0,
				GRID_TEMPLATE_NONE);
	}

	while (true) {
		error = parse_line_names(c, vector, ctx, &pending_name);
		if (error != CSS_OK)
			goto invalid;

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL)
			break;

		if (allow_repeat &&
				token->type == CSS_TOKEN_FUNCTION &&
				lwc_string_caseless_isequal(token->idata,
					c->strings[REPEAT], &match) ==
					lwc_error_ok && match) {
			size_t group_start = n_tracks;
			uint8_t repeat_mode = CSS_GRID_TRACK_REPEAT_NONE;
			int32_t count = 1;

			parserutils_vector_iterate(vector, ctx);
			consumeWhitespace(vector, ctx);

			token = parserutils_vector_peek(vector, *ctx);
			if (token == NULL)
				goto invalid;

			if (token->type == CSS_TOKEN_FUNCTION) {
				css_fixed num = 0;

				if (grid_calc_integer(c, vector, ctx,
						&num) == false)
					goto invalid;
				count = FIXTOINT(num);
				if (count < 1)
					goto invalid;
				goto have_count;
			}

			parserutils_vector_iterate(vector, ctx);

			if (token->type == CSS_TOKEN_IDENT &&
					lwc_string_caseless_isequal(
						token->idata,
						c->strings[AUTO_FILL],
						&match) == lwc_error_ok &&
					match) {
				repeat_mode = CSS_GRID_TRACK_REPEAT_AUTO_FILL;
			} else if (token->type == CSS_TOKEN_IDENT &&
					lwc_string_caseless_isequal(
						token->idata,
						c->strings[AUTO_FIT],
						&match) == lwc_error_ok &&
					match) {
				repeat_mode = CSS_GRID_TRACK_REPEAT_AUTO_FIT;
			} else if (token->type == CSS_TOKEN_NUMBER) {
				size_t consumed;
				css_fixed num;

				num = css__number_from_lwc_string(
						token->idata, true, &consumed);
				if (consumed !=
					lwc_string_length(token->idata))
					goto invalid;
				count = FIXTOINT(num);
				if (count < 1)
					goto invalid;
			} else {
				goto invalid;
			}

		have_count:
			if (repeat_mode != CSS_GRID_TRACK_REPEAT_NONE) {
				/* CSS Grid 1 7.2.3: at most one auto-repeat
				 * per track list. */
				if (have_auto_repeat)
					goto invalid;
				have_auto_repeat = true;
			}

			consumeWhitespace(vector, ctx);
			token = parserutils_vector_iterate(vector, ctx);
			if (token == NULL || tokenIsChar(token, ',') == false)
				goto invalid;
			consumeWhitespace(vector, ctx);

			/* the repeated group: <track-size>+. Names inside the
			 * group are read and dropped: one repeated name would
			 * land on every repetition, which is not what the
			 * spec's numbered duplicates mean. */
			while (true) {
				uint32_t ignored;

				error = parse_line_names(c, vector, ctx,
						&ignored);
				if (error != CSS_OK)
					goto invalid;

				token = parserutils_vector_peek(vector, *ctx);
				if (token != NULL &&
						tokenIsChar(token, ')'))
					break;

				if (n_tracks >= GRID_TRACK_LIMIT)
					goto invalid;

				error = parse_track_size(c, vector, ctx,
						&tracks[n_tracks]);
				if (error != CSS_OK)
					goto invalid;

				tracks[n_tracks].repeat = repeat_mode;
				if (n_tracks == group_start) {
					tracks[n_tracks].name = pending_name;
					pending_name = 0;
				}
				n_tracks++;

				consumeWhitespace(vector, ctx);
			}

			/* consume ')' */
			parserutils_vector_iterate(vector, ctx);

			if (n_tracks == group_start)
				goto invalid;	/* empty repeat() */

			/* expand an integer repetition in place */
			if (repeat_mode == CSS_GRID_TRACK_REPEAT_NONE &&
					count > 1) {
				size_t group_len = n_tracks - group_start;
				int32_t rep;

				for (rep = 1; rep < count; rep++) {
					if (n_tracks + group_len >
							GRID_TRACK_LIMIT)
						break;	/* clamp, keep list */
					memcpy(&tracks[n_tracks],
						&tracks[group_start],
						group_len * sizeof(tracks[0]));
					/* the name before the repeat() names
					 * one line, not every repetition:
					 * duplicating it makes every named
					 * lookup resolve to the wrong track. */
					tracks[n_tracks].name = 0;
					n_tracks += group_len;
				}
			}
		} else {
			if (n_tracks >= GRID_TRACK_LIMIT)
				goto invalid;

			error = parse_track_size(c, vector, ctx,
					&tracks[n_tracks]);
			if (error != CSS_OK) {
				/* not a track: end of list, and whatever
				 * name group was just read names the last
				 * line rather than a track. */
				break;
			}
			tracks[n_tracks].name = pending_name;
			pending_name = 0;
			n_tracks++;
		}

		consumeWhitespace(vector, ctx);
	}

	if (n_tracks == 0)
		goto invalid;

	error = css__stylesheet_style_appendOPV(result, op, 0,
			GRID_TEMPLATE_SET);
	if (error != CSS_OK)
		goto invalid;

	for (i = 0; i < n_tracks; i++) {
		const struct grid_track_tmp *t = &tracks[i];
		css_code_t head = t->min_type |
				((css_code_t) t->max_type << 8) |
				((css_code_t) t->repeat << 16) |
				(t->name != 0 ? GRID_TRACK_HAS_NAME : 0);

		error = css__stylesheet_style_append(result, head);
		if (error != CSS_OK)
			goto invalid;

		if (t->name != 0) {
			error = css__stylesheet_style_append(result,
					(css_code_t) t->name);
			if (error != CSS_OK)
				goto invalid;
		}

		error = append_breadth(result, t->min_type, t->min_value,
				t->min_unit);
		if (error != CSS_OK)
			goto invalid;

		error = append_breadth(result, t->max_type, t->max_value,
				t->max_unit);
		if (error != CSS_OK)
			goto invalid;
	}

	/* list terminator, then the name of the line after the last track
	 * (0 = none), which has no head word of its own to ride on */
	error = css__stylesheet_style_append(result, 0);
	if (error != CSS_OK)
		goto invalid;

	error = css__stylesheet_style_append(result,
			(css_code_t) pending_name);
	if (error != CSS_OK)
		goto invalid;

	return CSS_OK;

invalid:
	*ctx = orig_ctx;
	return CSS_INVALID;
}

css_error css__parse_grid_template_columns(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_track_list(c, vector, ctx, result,
			CSS_PROP_GRID_TEMPLATE_COLUMNS, true);
}

css_error css__parse_grid_template_rows(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_track_list(c, vector, ctx, result,
			CSS_PROP_GRID_TEMPLATE_ROWS, true);
}

css_error css__parse_grid_auto_columns(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_track_list(c, vector, ctx, result,
			CSS_PROP_GRID_AUTO_COLUMNS, false);
}

css_error css__parse_grid_auto_rows(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_track_list(c, vector, ctx, result,
			CSS_PROP_GRID_AUTO_ROWS, false);
}

/** Append the tokens [\a from, \a to) of \a vector to \a out. */
static css_error grid_copy_tokens(const parserutils_vector *vector,
		int32_t from, int32_t to, parserutils_vector *out)
{
	while (from < to) {
		const css_token *token = parserutils_vector_iterate(vector,
				&from);

		if (token == NULL)
			break;
		if (parserutils_vector_append(out, (void *) token) !=
				PARSERUTILS_OK)
			return CSS_NOMEM;
	}

	return CSS_OK;
}

/**
 * The areas form of grid-template:
 *
 *   [ <line-names>? <string> <track-size>? <line-names>? ]+
 *   [ / <explicit-track-list> ]?
 *
 * Each string is a row of grid-template-areas and the size after it is that
 * row's track (auto when omitted). The strings and the row sizes are copied
 * out into two token vectors of their own and handed to the longhand parsers,
 * so the bytecode is exactly what the longhands would have written.
 *
 * open.spotify.com lays out its whole player this way, minified to
 * `"left-sidebar main-view right-sidebar"1fr"now-playing-bar ..."/auto 1fr`.
 * Dropped, every region fell into one auto-placed column and the main view
 * sat, zero-height, under the 630px library sidebar: a black page.
 *
 * Where a row's trailing names meet the next row's leading names they name
 * one line; only the first group is kept.
 *
 * \return CSS_INVALID with the cursor untouched when the value is not this
 *         form, so the caller can try the track-list form
 */
static css_error parse_grid_template_areas_form(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	parserutils_vector *strings = NULL, *sizes = NULL;
	css_style *areas_style = NULL, *rows_style = NULL, *cols_style = NULL;
	const css_token *token;
	css_token auto_token;
	bool trailing_names = false;
	size_t n_rows = 0;
	int32_t sub_ctx;
	css_error error;

	if (parserutils_vector_create(sizeof(css_token), 8, &strings) !=
			PARSERUTILS_OK ||
			parserutils_vector_create(sizeof(css_token), 16,
				&sizes) != PARSERUTILS_OK) {
		error = CSS_NOMEM;
		goto cleanup;
	}

	memset(&auto_token, 0, sizeof(auto_token));
	auto_token.type = CSS_TOKEN_IDENT;
	auto_token.idata = c->strings[AUTO];
	auto_token.data.data = (uint8_t *) lwc_string_data(c->strings[AUTO]);
	auto_token.data.len = lwc_string_length(c->strings[AUTO]);

	while (true) {
		struct grid_track_tmp track;
		uint32_t ignored;
		int32_t start = *ctx;
		bool leading;

		error = parse_line_names(c, vector, ctx, &ignored);
		if (error != CSS_OK)
			goto cleanup;
		leading = (*ctx != start);
		if (leading && trailing_names == false) {
			error = grid_copy_tokens(vector, start, *ctx, sizes);
			if (error != CSS_OK)
				goto cleanup;
		}
		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || token->type != CSS_TOKEN_STRING) {
			if (leading || n_rows == 0) {
				error = CSS_INVALID;
				goto cleanup;
			}
			*ctx = start;
			break;
		}

		error = grid_copy_tokens(vector, *ctx, *ctx + 1, strings);
		if (error != CSS_OK)
			goto cleanup;
		parserutils_vector_iterate(vector, ctx);
		n_rows++;
		consumeWhitespace(vector, ctx);

		start = *ctx;
		if (parse_track_size(c, vector, ctx, &track) == CSS_OK) {
			error = grid_copy_tokens(vector, start, *ctx, sizes);
		} else {
			*ctx = start;
			error = parserutils_vector_append(sizes, &auto_token) ==
					PARSERUTILS_OK ? CSS_OK : CSS_NOMEM;
		}
		if (error != CSS_OK)
			goto cleanup;
		consumeWhitespace(vector, ctx);

		start = *ctx;
		error = parse_line_names(c, vector, ctx, &ignored);
		if (error != CSS_OK)
			goto cleanup;
		trailing_names = (*ctx != start);
		if (trailing_names) {
			error = grid_copy_tokens(vector, start, *ctx, sizes);
			if (error != CSS_OK)
				goto cleanup;
		}
		consumeWhitespace(vector, ctx);
	}

	error = css__stylesheet_style_create(c->sheet, &areas_style);
	if (error != CSS_OK)
		goto cleanup;
	error = css__stylesheet_style_create(c->sheet, &rows_style);
	if (error != CSS_OK)
		goto cleanup;
	error = css__stylesheet_style_create(c->sheet, &cols_style);
	if (error != CSS_OK)
		goto cleanup;

	sub_ctx = 0;
	error = css__parse_grid_template_areas(c, strings, &sub_ctx,
			areas_style);
	if (error != CSS_OK)
		goto cleanup;

	sub_ctx = 0;
	error = parse_track_list(c, sizes, &sub_ctx, rows_style,
			CSS_PROP_GRID_TEMPLATE_ROWS, false);
	if (error != CSS_OK)
		goto cleanup;

	token = parserutils_vector_peek(vector, *ctx);
	if (token != NULL && tokenIsChar(token, '/')) {
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
		error = parse_track_list(c, vector, ctx, cols_style,
				CSS_PROP_GRID_TEMPLATE_COLUMNS, true);
	} else {
		error = css__stylesheet_style_appendOPV(cols_style,
				CSS_PROP_GRID_TEMPLATE_COLUMNS, 0,
				GRID_TEMPLATE_NONE);
	}
	if (error != CSS_OK)
		goto cleanup;

	error = css__stylesheet_merge_style(result, areas_style);
	if (error != CSS_OK)
		goto cleanup;
	error = css__stylesheet_merge_style(result, rows_style);
	if (error != CSS_OK)
		goto cleanup;
	error = css__stylesheet_merge_style(result, cols_style);

cleanup:
	if (areas_style != NULL)
		css__stylesheet_style_destroy(areas_style);
	if (rows_style != NULL)
		css__stylesheet_style_destroy(rows_style);
	if (cols_style != NULL)
		css__stylesheet_style_destroy(cols_style);
	if (strings != NULL)
		parserutils_vector_destroy(strings);
	if (sizes != NULL)
		parserutils_vector_destroy(sizes);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/**
 * grid-template shorthand: none
 *	| <'grid-template-rows'> / <'grid-template-columns'>
 *	| the areas form, see parse_grid_template_areas_form()
 */
css_error css__parse_grid_template(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_style *rows_style;
	css_style *cols_style;
	enum flag_value flag_value;
	css_error error;
	bool match;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_GRID_TEMPLATE_ROWS);
		if (error != CSS_OK)
			return error;
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_GRID_TEMPLATE_COLUMNS);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);
		return error;
	}

	if (token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[NONE], &match) == lwc_error_ok &&
			match) {
		parserutils_vector_iterate(vector, ctx);
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_GRID_TEMPLATE_ROWS, 0,
				GRID_TEMPLATE_NONE);
		if (error != CSS_OK)
			return error;
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_GRID_TEMPLATE_COLUMNS, 0,
				GRID_TEMPLATE_NONE);
	}

	if (token->type == CSS_TOKEN_STRING || tokenIsChar(token, '[')) {
		/* `[a] 100px / auto` is still the track-list form: the
		 * areas parser gives it back untouched */
		error = parse_grid_template_areas_form(c, vector, ctx, result);
		if (error != CSS_INVALID)
			return error;
	}

	error = css__stylesheet_style_create(c->sheet, &rows_style);
	if (error != CSS_OK)
		return error;
	error = css__stylesheet_style_create(c->sheet, &cols_style);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(rows_style);
		return error;
	}

	error = parse_track_list(c, vector, ctx, rows_style,
			CSS_PROP_GRID_TEMPLATE_ROWS, true);
	if (error != CSS_OK)
		goto cleanup;

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || tokenIsChar(token, '/') == false) {
		error = CSS_INVALID;
		goto cleanup;
	}
	consumeWhitespace(vector, ctx);

	error = parse_track_list(c, vector, ctx, cols_style,
			CSS_PROP_GRID_TEMPLATE_COLUMNS, true);
	if (error != CSS_OK)
		goto cleanup;

	error = css__stylesheet_merge_style(result, rows_style);
	if (error != CSS_OK)
		goto cleanup;
	error = css__stylesheet_merge_style(result, cols_style);

cleanup:
	css__stylesheet_style_destroy(rows_style);
	css__stylesheet_style_destroy(cols_style);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/**
 * Consume `auto-flow || dense` at the cursor.
 *
 * \return true if an `auto-flow` was there (and consumed, together with a
 *         `dense` on either side of it); the cursor is untouched otherwise.
 */
static bool parse_grid_auto_flow_kw(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, bool *dense)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	bool flow = false;
	bool match;

	*dense = false;

	while ((token = parserutils_vector_peek(vector, *ctx)) != NULL &&
			token->type == CSS_TOKEN_IDENT) {
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[AUTO_FLOW], &match) ==
				lwc_error_ok && match && flow == false) {
			flow = true;
		} else if (lwc_string_caseless_isequal(token->idata,
				c->strings[DENSE], &match) == lwc_error_ok &&
				match && *dense == false) {
			*dense = true;
		} else {
			break;
		}
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
	}

	if (flow == false) {
		*ctx = orig_ctx;
		return false;
	}

	return true;
}

/**
 * grid: <'grid-template'>
 *     | <'grid-template-rows'> / [ auto-flow && dense? ] <'grid-auto-columns'>?
 *     | [ auto-flow && dense? ] <'grid-auto-rows'>? / <'grid-template-columns'>
 *
 * The shorthand nobody had written: `grid` fell through to the generic
 * "unknown property" path, so `grid: auto-flow 40px / 1fr 1fr` was dropped
 * whole and the container was left with no track list at all.
 *
 * Only the longhands each form actually names are written. The spec resets
 * the rest to their initial values; leaving that out is the same hole every
 * other shorthand here has, and closing it needs a reset facility this
 * parser does not have.
 */
css_error css__parse_grid(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_style *side_style;
	enum flag_value flag_value;
	css_error error;
	bool dense = false;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_GRID_TEMPLATE_ROWS);
		if (error != CSS_OK)
			return error;
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_GRID_TEMPLATE_COLUMNS);
		if (error != CSS_OK)
			return error;
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_GRID_AUTO_FLOW);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);
		return error;
	}

	/* Form 3: the row-flow one, `auto-flow` leading. */
	if (parse_grid_auto_flow_kw(c, vector, ctx, &dense)) {
		error = css__stylesheet_style_create(c->sheet, &side_style);
		if (error != CSS_OK)
			goto invalid;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token != NULL && tokenIsChar(token, '/') == false) {
			/* the optional <'grid-auto-rows'> */
			error = parse_track_list(c, vector, ctx, side_style,
					CSS_PROP_GRID_AUTO_ROWS, false);
			if (error != CSS_OK)
				goto cleanup;
			consumeWhitespace(vector, ctx);
		}

		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || tokenIsChar(token, '/') == false) {
			error = CSS_INVALID;
			goto cleanup;
		}
		consumeWhitespace(vector, ctx);

		error = parse_track_list(c, vector, ctx, side_style,
				CSS_PROP_GRID_TEMPLATE_COLUMNS, true);
		if (error != CSS_OK)
			goto cleanup;

		error = css__stylesheet_style_appendOPV(side_style,
				CSS_PROP_GRID_TEMPLATE_ROWS, 0,
				GRID_TEMPLATE_NONE);
		if (error != CSS_OK)
			goto cleanup;

		error = css__stylesheet_style_appendOPV(side_style,
				CSS_PROP_GRID_AUTO_FLOW, 0,
				dense ? GRID_AUTO_FLOW_ROW_DENSE :
					GRID_AUTO_FLOW_ROW);
		if (error != CSS_OK)
			goto cleanup;

		error = css__stylesheet_merge_style(result, side_style);
		goto cleanup;
	}

	/* Form 2: `<'grid-template-rows'> / auto-flow ...`. Both this and the
	 * plain grid-template start with a track list, so it is parsed once
	 * and what follows the slash decides which form it was. */
	{
		int32_t probe = *ctx;

		error = css__stylesheet_style_create(c->sheet, &side_style);
		if (error != CSS_OK)
			goto invalid;

		error = parse_track_list(c, vector, &probe, side_style,
				CSS_PROP_GRID_TEMPLATE_ROWS, true);
		if (error == CSS_OK) {
			consumeWhitespace(vector, &probe);
			token = parserutils_vector_iterate(vector, &probe);
			if (token != NULL && tokenIsChar(token, '/')) {
				consumeWhitespace(vector, &probe);
				if (parse_grid_auto_flow_kw(c, vector, &probe,
						&dense)) {
					*ctx = probe;

					consumeWhitespace(vector, ctx);
					if (parserutils_vector_peek(vector,
							*ctx) != NULL) {
						error = parse_track_list(c,
							vector, ctx,
							side_style,
							CSS_PROP_GRID_AUTO_COLUMNS,
							false);
						if (error != CSS_OK)
							goto cleanup;
					}

					error = css__stylesheet_style_appendOPV(
						side_style,
						CSS_PROP_GRID_TEMPLATE_COLUMNS,
						0, GRID_TEMPLATE_NONE);
					if (error != CSS_OK)
						goto cleanup;

					error = css__stylesheet_style_appendOPV(
						side_style,
						CSS_PROP_GRID_AUTO_FLOW, 0,
						dense ?
						GRID_AUTO_FLOW_COLUMN_DENSE :
						GRID_AUTO_FLOW_COLUMN);
					if (error != CSS_OK)
						goto cleanup;

					error = css__stylesheet_merge_style(
							result, side_style);
					goto cleanup;
				}
			}
		}

		css__stylesheet_style_destroy(side_style);
	}

	/* Form 1: whatever grid-template accepts. */
	*ctx = orig_ctx;
	return css__parse_grid_template(c, vector, ctx, result);

cleanup:
	css__stylesheet_style_destroy(side_style);
invalid:
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/**
 * grid-auto-flow: [ row | column ] || dense
 */
css_error css__parse_grid_auto_flow(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag_value;
	bool row = false, column = false, dense = false;
	css_error error;
	bool match;
	uint16_t value;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_GRID_AUTO_FLOW);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);
		return error;
	}

	while ((token = parserutils_vector_peek(vector, *ctx)) != NULL &&
			token->type == CSS_TOKEN_IDENT) {
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[ROW], &match) == lwc_error_ok &&
				match && row == false && column == false) {
			row = true;
		} else if (lwc_string_caseless_isequal(token->idata,
				c->strings[COLUMN], &match) == lwc_error_ok &&
				match && row == false && column == false) {
			column = true;
		} else if (lwc_string_caseless_isequal(token->idata,
				c->strings[DENSE], &match) == lwc_error_ok &&
				match && dense == false) {
			dense = true;
		} else {
			break;
		}
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
	}

	if (row == false && column == false && dense == false) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	if (column)
		value = dense ? GRID_AUTO_FLOW_COLUMN_DENSE :
				GRID_AUTO_FLOW_COLUMN;
	else
		value = dense ? GRID_AUTO_FLOW_ROW_DENSE :
				GRID_AUTO_FLOW_ROW;

	return css__stylesheet_style_appendOPV(result,
			CSS_PROP_GRID_AUTO_FLOW, 0, value);
}

/**
 * grid-template-areas: none | <string>+
 *
 * Each string is one row of the grid, and the whitespace-separated words in
 * it name the area each cell belongs to (`.` is a null cell). All rows must
 * hold the same number of cells, or the declaration is invalid.
 *
 * The bytecode is the row count, the column count, then n_rows * n_cols
 * string numbers in row-major order, 0 for a null cell.
 *
 * The areas' rectangularity (CSS Grid 1 7.3) is not checked: an item naming
 * a non-rectangular area is placed in the bounding box of the cells that
 * name it, which is what an author writing one would see anyway.
 */
css_error css__parse_grid_template_areas(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag_value;
	css_error error;
	uint32_t *cells = NULL;
	size_t n_cells = 0, n_rows = 0, n_cols = 0, i;
	bool match;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_GRID_TEMPLATE_AREAS);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);
		return error;
	}

	if (token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[NONE], &match) == lwc_error_ok &&
			match) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_GRID_TEMPLATE_AREAS, 0,
				GRID_TEMPLATE_AREAS_NONE);
	}

	while (token != NULL && token->type == CSS_TOKEN_STRING) {
		const char *p = lwc_string_data(token->idata);
		size_t len = lwc_string_length(token->idata);
		size_t row_cols = 0;
		size_t at = 0;

		parserutils_vector_iterate(vector, ctx);

		while (at < len) {
			size_t start;
			uint32_t snumber = 0;

			while (at < len && area_is_space(p[at]))
				at++;
			if (at == len)
				break;

			start = at;
			while (at < len && area_is_space(p[at]) == false)
				at++;

			if (at - start != 1 || p[start] != '.') {
				lwc_string *name;

				if (lwc_intern_string(p + start, at - start,
						&name) != lwc_error_ok) {
					error = CSS_NOMEM;
					goto cleanup;
				}

				error = css__stylesheet_string_add(c->sheet,
						name, &snumber);
				if (error != CSS_OK)
					goto cleanup;
			}

			{
				uint32_t *temp = realloc(cells,
						(n_cells + 1) *
						sizeof(*cells));

				if (temp == NULL) {
					error = CSS_NOMEM;
					goto cleanup;
				}
				cells = temp;
			}
			cells[n_cells++] = snumber;
			row_cols++;
		}

		if (row_cols == 0) {
			/* an empty string names no cells: invalid */
			error = CSS_INVALID;
			goto cleanup;
		}

		if (n_rows == 0)
			n_cols = row_cols;
		else if (row_cols != n_cols) {
			error = CSS_INVALID;
			goto cleanup;
		}
		n_rows++;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
	}

	if (n_rows == 0) {
		error = CSS_INVALID;
		goto cleanup;
	}

	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_GRID_TEMPLATE_AREAS, 0,
			GRID_TEMPLATE_AREAS_SET);
	if (error != CSS_OK)
		goto cleanup;

	error = css__stylesheet_style_append(result, (css_code_t) n_rows);
	if (error != CSS_OK)
		goto cleanup;

	error = css__stylesheet_style_append(result, (css_code_t) n_cols);
	if (error != CSS_OK)
		goto cleanup;

	for (i = 0; i < n_cells; i++) {
		error = css__stylesheet_style_append(result,
				(css_code_t) cells[i]);
		if (error != CSS_OK)
			goto cleanup;
	}

	free(cells);

	return CSS_OK;

cleanup:
	free(cells);
	*ctx = orig_ctx;

	return error;
}
