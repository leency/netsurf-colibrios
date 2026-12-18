/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

/**
 * @supports conditions -- CSS Conditional Rules Level 3, section 5.
 *
 *   supports-condition  = not <supports-in-parens>
 *                       | <supports-in-parens> [ and <supports-in-parens> ]*
 *                       | <supports-in-parens> [ or  <supports-in-parens> ]*
 *   supports-in-parens  = ( <supports-condition> )
 *                       | <supports-feature>
 *                       | <general-enclosed>
 *   supports-feature    = <supports-decl> | <supports-selector-fn>
 *   supports-decl       = ( <declaration> )
 *   supports-selector-fn= selector( <complex-selector> )
 *   general-enclosed    = <function-token> <any-value> )
 *                       | ( <any-value> )
 *
 * A <general-enclosed> is *syntactically valid* and evaluates to false: that
 * is what lets a sheet name conditions this engine has never heard of without
 * invalidating the rule.  CSS_INVALID is reserved for preludes that really do
 * not parse (a bare `and`, mixed `and`/`or` without parentheses, unbalanced
 * brackets); those make the whole @supports rule invalid, contents included.
 *
 * The condition is evaluated as it is parsed.  Nothing here depends on the
 * document or the media, so the answer is computed once per rule at parse
 * time and never revisited -- see css_rule_supports.
 */

#include <assert.h>
#include <string.h>

#include "parse/supports.h"
#include "parse/propstrings.h"
#include "stylesheet.h"

/** Bound on nesting, so a pathological sheet cannot exhaust the C stack. */
#define MAX_DEPTH 32

static css_error parse_condition(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		unsigned depth, bool *result);

/**
 * Is a token of the given type, spelling the given interned keyword?
 *
 * The comparison is case-insensitive, as CSS requires of keywords.  The type
 * matters: `and` is an operator, `and(...)` a function, and the two must not
 * be confused for one another.
 */
static inline bool token_is(css_language *c, const css_token *token,
		css_token_type type, int id)
{
	bool match = false;

	return token != NULL && token->type == type &&
			lwc_string_caseless_isequal(token->idata,
					c->strings[id], &match) ==
					lwc_error_ok && match;
}

/** Is a token the given keyword, as an identifier? */
#define is_keyword(c, token, id) 		token_is((c), (token), CSS_TOKEN_IDENT, (id))

/**
 * Consume tokens up to and including the ')' closing the block we are in
 *
 * \param vector  Vector of tokens
 * \param ctx	  Iteration context, positioned after the opening '(' or
 *		  function token; left after the matching ')'
 * \return CSS_OK on success, CSS_INVALID if the brackets do not balance
 */
static css_error skip_to_close(const parserutils_vector *vector, int32_t *ctx)
{
	const css_token *token;
	unsigned depth = 1;

	while ((token = parserutils_vector_iterate(vector, ctx)) != NULL) {
		if (token->type == CSS_TOKEN_FUNCTION ||
				tokenIsChar(token, '(')) {
			depth++;
		} else if (tokenIsChar(token, ')')) {
			if (--depth == 0)
				return CSS_OK;
		}
	}

	return CSS_INVALID;
}

/**
 * Copy a range of tokens into a vector of their own
 *
 * The property and selector parsers want a vector that ends where the value
 * ends, which the prelude's does not: it runs on to the closing bracket and
 * whatever follows.
 *
 * \param vector  Vector to copy from
 * \param start	  Index of first token to copy
 * \param end	  Index one past the last token to copy
 * \param out	  Pointer to location to receive the new vector
 * \return CSS_OK on success, CSS_NOMEM on memory exhaustion
 */
static css_error copy_tokens(const parserutils_vector *vector,
		int32_t start, int32_t end, parserutils_vector **out)
{
	parserutils_vector *copy;
	int32_t i;

	if (parserutils_vector_create(sizeof(css_token),
			(end - start) > 0 ? (end - start) : 1,
			&copy) != PARSERUTILS_OK)
		return CSS_NOMEM;

	for (i = start; i < end; i++) {
		const css_token *token = parserutils_vector_peek(vector, i);

		if (token == NULL)
			break;

		/* The tokens are borrowed: this vector does not outlive the
		 * one it is copied from, so their strings need no reference. */
		if (parserutils_vector_append(copy,
				(css_token *) token) != PARSERUTILS_OK) {
			parserutils_vector_destroy(copy);
			return CSS_NOMEM;
		}
	}

	*out = copy;

	return CSS_OK;
}

/**
 * Evaluate `( <declaration> )`
 *
 * \param c	  Parsing context
 * \param vector  Vector of tokens
 * \param ctx	  Iteration context, positioned after the opening '('; left
 *		  after the matching ')'
 * \param result  Pointer to location to receive the test's value
 * \return CSS_OK on success, CSS_INVALID if this is not a declaration at all
 *	   (the caller then retries it as <general-enclosed>)
 */
static css_error parse_declaration(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, bool *result)
{
	parserutils_vector *value = NULL;
	const css_token *property;
	const css_token *token;
	int32_t start, close;
	css_error error;

	consumeWhitespace(vector, ctx);

	property = parserutils_vector_iterate(vector, ctx);
	if (property == NULL || property->type != CSS_TOKEN_IDENT)
		return CSS_INVALID;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || tokenIsChar(token, ':') == false)
		return CSS_INVALID;

	consumeWhitespace(vector, ctx);

	/* Find the end of the value */
	start = *ctx;
	error = skip_to_close(vector, ctx);
	if (error != CSS_OK)
		return error;
	close = *ctx - 1;

	if (close <= start) {
		/* `(color:)` -- a declaration with no value is not supported,
		 * but it is a perfectly good <general-enclosed>. */
		*result = false;
		return CSS_OK;
	}

	error = copy_tokens(vector, start, close, &value);
	if (error != CSS_OK)
		return error;

	error = css__language_test_declaration(c, property, value, result);

	parserutils_vector_destroy(value);

	return error;
}

/**
 * Evaluate `selector( <complex-selector> )`
 *
 * \param c	  Parsing context
 * \param vector  Vector of tokens
 * \param ctx	  Iteration context, positioned after the function token; left
 *		  after the matching ')'
 * \param result  Pointer to location to receive the test's value
 * \return CSS_OK on success, appropriate error otherwise
 */
static css_error parse_selector_fn(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, bool *result)
{
	parserutils_vector *selector = NULL;
	int32_t start, close;
	css_error error;

	start = *ctx;

	error = skip_to_close(vector, ctx);
	if (error != CSS_OK)
		return error;
	close = *ctx - 1;

	if (close <= start) {
		*result = false;
		return CSS_OK;
	}

	error = copy_tokens(vector, start, close, &selector);
	if (error != CSS_OK)
		return error;

	error = css__language_test_selector(c, selector, result);

	parserutils_vector_destroy(selector);

	return error;
}

/**
 * Parse and evaluate a <supports-in-parens>
 *
 * \param c	  Parsing context
 * \param vector  Vector of tokens
 * \param ctx	  Iteration context
 * \param depth	  Current nesting depth
 * \param result  Pointer to location to receive the value
 * \return CSS_OK on success, appropriate error otherwise
 */
static css_error parse_in_parens(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		unsigned depth, bool *result)
{
	const css_token *token;
	int32_t open;
	css_error error;

	if (depth > MAX_DEPTH)
		return CSS_INVALID;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_FUNCTION) {
		open = *ctx;

		if (token_is(c, token, CSS_TOKEN_FUNCTION, LIBCSS_SELECTOR)) {
			error = parse_selector_fn(c, vector, ctx, result);
			if (error != CSS_INVALID)
				return error;

			*ctx = open;
		}

		/* <general-enclosed>: syntactically fine, evaluates false. */
		*result = false;

		return skip_to_close(vector, ctx);
	}

	if (tokenIsChar(token, '(') == false)
		return CSS_INVALID;

	open = *ctx;

	/* A declaration is by far the commonest thing to find here, and it is
	 * cheap to recognise: IDENT ws ':'.  Checking for it up front keeps
	 * the parse linear -- no speculative descent, no backtracking. */
	{
		int32_t peek = *ctx;

		consumeWhitespace(vector, &peek);
		token = parserutils_vector_iterate(vector, &peek);

		if (token != NULL && token->type == CSS_TOKEN_IDENT) {
			consumeWhitespace(vector, &peek);
			token = parserutils_vector_peek(vector, peek);

			if (tokenIsChar(token, ':')) {
				error = parse_declaration(c, vector, ctx,
						result);
				if (error != CSS_INVALID)
					return error;

				/* Not a declaration after all */
				*ctx = open;
				*result = false;
				return skip_to_close(vector, ctx);
			}
		}
	}

	/* `( <supports-condition> )` */
	error = parse_condition(c, vector, ctx, depth + 1, result);
	if (error == CSS_OK) {
		consumeWhitespace(vector, ctx);

		token = parserutils_vector_iterate(vector, ctx);
		if (tokenIsChar(token, ')'))
			return CSS_OK;
	} else if (error != CSS_INVALID) {
		return error;
	}

	/* <general-enclosed> */
	*ctx = open;
	*result = false;

	return skip_to_close(vector, ctx);
}

/**
 * Parse and evaluate a <supports-condition>
 *
 * \param c	  Parsing context
 * \param vector  Vector of tokens
 * \param ctx	  Iteration context
 * \param depth	  Current nesting depth
 * \param result  Pointer to location to receive the value
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error parse_condition(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, unsigned depth, bool *result)
{
	const css_token *token;
	enum { NONE, AND_OP, OR_OP } op = NONE;
	css_error error;
	bool value;

	if (depth > MAX_DEPTH)
		return CSS_INVALID;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_peek(vector, *ctx);

	if (is_keyword(c, token, NOT)) {
		parserutils_vector_iterate(vector, ctx);

		error = parse_in_parens(c, vector, ctx, depth + 1, &value);
		if (error != CSS_OK)
			return error;

		/* `not <in-parens>` stands alone: a following and/or needs
		 * parentheses, and the caller will reject it. */
		*result = !value;

		return CSS_OK;
	}

	error = parse_in_parens(c, vector, ctx, depth + 1, &value);
	if (error != CSS_OK)
		return error;

	while (true) {
		int32_t save = *ctx;
		bool rhs;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);

		if (is_keyword(c, token, AND)) {
			if (op == OR_OP)
				return CSS_INVALID;
			op = AND_OP;
		} else if (is_keyword(c, token, OR)) {
			if (op == AND_OP)
				return CSS_INVALID;
			op = OR_OP;
		} else {
			/* End of this condition */
			*ctx = save;
			break;
		}

		parserutils_vector_iterate(vector, ctx);

		/* Both operands are always parsed, short-circuit or not: an
		 * operand that does not parse invalidates the rule. */
		error = parse_in_parens(c, vector, ctx, depth + 1, &rhs);
		if (error != CSS_OK)
			return error;

		value = (op == AND_OP) ? (value && rhs) : (value || rhs);
	}

	*result = value;

	return CSS_OK;
}

/* Documented in supports.h */
css_error css__parse_supports_condition(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, bool *result)
{
	css_error error;

	assert(c != NULL && vector != NULL && ctx != NULL && result != NULL);

	error = parse_condition(c, vector, ctx, 0, result);
	if (error != CSS_OK)
		return error;

	/* Anything left over is junk, and junk invalidates the rule */
	consumeWhitespace(vector, ctx);
	if (parserutils_vector_peek(vector, *ctx) != NULL)
		return CSS_INVALID;

	return CSS_OK;
}
