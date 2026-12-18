/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2008 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include <assert.h>
#include <string.h>

#include <parserutils/utils/stack.h>

#include <libcss/fpmath.h>

#include "stylesheet.h"
#include "customprop.h"
#include "lex/lex.h"
#include "parse/font_face.h"
#include "parse/important.h"
#include "parse/language.h"
#include "parse/mq.h"
#include "parse/parse.h"
#include "parse/propstrings.h"
#include "parse/supports.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

#include "utils/parserutilserror.h"
#include "utils/utils.h"

typedef struct context_entry {
	css_parser_event type;		/**< Type of entry */
	void *data;			/**< Data for context */
} context_entry;

/* Event handlers */
static css_error language_handle_event(css_parser_event type,
		const parserutils_vector *tokens, void *pw);
static css_error handleStartStylesheet(css_language *c,
		const parserutils_vector *vector);
static css_error handleEndStylesheet(css_language *c,
		const parserutils_vector *vector);
static css_error handleStartRuleset(css_language *c,
		const parserutils_vector *vector);
static css_error handleEndRuleset(css_language *c,
		const parserutils_vector *vector);
static css_error handleStartAtRule(css_language *c,
		const parserutils_vector *vector);
static css_error handleEndAtRule(css_language *c,
		const parserutils_vector *vector);
static css_error handleStartBlock(css_language *c,
		const parserutils_vector *vector);
static css_error handleEndBlock(css_language *c,
		const parserutils_vector *vector);
static css_error handleBlockContent(css_language *c,
		const parserutils_vector *vector);
static css_error handleEndBlockContent(css_language *c,
		const parserutils_vector *vector);
static css_error handleDeclaration(css_language *c,
		const parserutils_vector *vector);

/* At-rule parsing */
static css_error addNamespace(css_language *c,
		lwc_string *prefix, lwc_string *uri);
static css_error lookupNamespace(css_language *c,
		lwc_string *prefix, lwc_string **uri);

/* Selector list parsing */
static css_error parseClass(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector_detail *specific);
static css_error parseAttrib(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector_detail *specific);
static css_error parseNth(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector_detail_value *value);
static css_error parsePseudo(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		bool in_not, css_selector_detail *specific);
static css_error parseSpecific(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		bool in_not, css_selector_detail *specific);
static css_error parseAppendSpecific(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector **parent);
static css_error parseSelectorSpecifics(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector **parent);
static css_error parseTypeSelector(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_qname *qname);
static css_error parseSimpleSelector(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector **result);
static css_error parseCombinator(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_combinator *result);
static css_error parseSelector(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector **result);
static css_error parseSelectorList(css_language *c,
		const parserutils_vector *vector, css_rule *rule);
static css_error parseSelectorFnArg(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		bool forgiving, bool relative, css_selector_list **result);

/* Declaration parsing */
static css_error parseProperty(css_language *c,
		const css_token *property, const parserutils_vector *vector,
		int32_t *ctx, css_rule *rule);

/**
 * Create a CSS language parser
 *
 * \param sheet	    The stylesheet object to parse for
 * \param parser    The core parser object to use
 * \param language  Pointer to location to receive parser object
 * \return CSS_OK on success,
 *	   CSS_BADPARM on bad parameters,
 *	   CSS_NOMEM on memory exhaustion
 */
css_error css__language_create(css_stylesheet *sheet, css_parser *parser,
		void **language)
{
	css_language *c;
	css_parser_optparams params;
	parserutils_error perror;
	css_error error;

	if (sheet == NULL || parser == NULL || language == NULL)
		return CSS_BADPARM;

	c = malloc(sizeof(css_language));
	if (c == NULL)
		return CSS_NOMEM;

	perror = parserutils_stack_create(sizeof(context_entry),
			STACK_CHUNK, &c->context);
	if (perror != PARSERUTILS_OK) {
		free(c);
		return css_error_from_parserutils_error(perror);
	}

	params.event_handler.handler = language_handle_event;
	params.event_handler.pw = c;
	error = css__parser_setopt(parser, CSS_PARSER_EVENT_HANDLER, &params);
	if (error != CSS_OK) {
		parserutils_stack_destroy(c->context);
		free(c);
		return error;
	}

	c->sheet = sheet;
	c->state = CHARSET_PERMITTED;
	c->selector_test = false;
	c->sel_fn_depth = 0;
	c->sel_has_depth = 0;
	c->default_namespace = NULL;
	c->namespaces = NULL;
	c->num_namespaces = 0;
	c->strings = sheet->propstrings;

	*language = c;

	return CSS_OK;
}

/**
 * Destroy a CSS language parser
 *
 * \param language  The parser to destroy
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__language_destroy(css_language *language)
{
	uint32_t i;

	if (language == NULL)
		return CSS_BADPARM;

	if (language->default_namespace != NULL)
		lwc_string_unref(language->default_namespace);

	if (language->namespaces != NULL) {
		for (i = 0; i < language->num_namespaces; i++) {
			lwc_string_unref(language->namespaces[i].prefix);
			lwc_string_unref(language->namespaces[i].uri);
		}

		free(language->namespaces);
	}

	parserutils_stack_destroy(language->context);

	free(language);

	return CSS_OK;
}

/**
 * Handler for core parser events
 *
 * \param type	  The event type
 * \param tokens  Vector of tokens read since last event, or NULL
 * \param pw	  Pointer to handler context
 * \return CSS_OK on success, CSS_INVALID to indicate parse error,
 *	   appropriate error otherwise.
 */
css_error language_handle_event(css_parser_event type,
		const parserutils_vector *tokens, void *pw)
{
	css_language *language = (css_language *) pw;

	switch (type) {
	case CSS_PARSER_START_STYLESHEET:
		return handleStartStylesheet(language, tokens);
	case CSS_PARSER_END_STYLESHEET:
		return handleEndStylesheet(language, tokens);
	case CSS_PARSER_START_RULESET:
		return handleStartRuleset(language, tokens);
	case CSS_PARSER_END_RULESET:
		return handleEndRuleset(language, tokens);
	case CSS_PARSER_START_ATRULE:
		return handleStartAtRule(language, tokens);
	case CSS_PARSER_END_ATRULE:
		return handleEndAtRule(language, tokens);
	case CSS_PARSER_START_BLOCK:
		return handleStartBlock(language, tokens);
	case CSS_PARSER_END_BLOCK:
		return handleEndBlock(language, tokens);
	case CSS_PARSER_BLOCK_CONTENT:
		return handleBlockContent(language, tokens);
	case CSS_PARSER_END_BLOCK_CONTENT:
		return handleEndBlockContent(language, tokens);
	case CSS_PARSER_DECLARATION:
		return handleDeclaration(language, tokens);
	}

	return CSS_OK;
}

/******************************************************************************
 * Parser stages							      *
 ******************************************************************************/

css_error handleStartStylesheet(css_language *c,
		const parserutils_vector *vector)
{
	parserutils_error perror;
	context_entry entry = { CSS_PARSER_START_STYLESHEET, NULL };

	UNUSED(vector);

	assert(c != NULL);

	perror = parserutils_stack_push(c->context, (void *) &entry);
	if (perror != PARSERUTILS_OK) {
		return css_error_from_parserutils_error(perror);
	}

	return CSS_OK;
}

css_error handleEndStylesheet(css_language *c, const parserutils_vector *vector)
{
	parserutils_error perror;
	context_entry *entry;

	UNUSED(vector);

	assert(c != NULL);

	entry = parserutils_stack_get_current(c->context);
	if (entry == NULL || entry->type != CSS_PARSER_START_STYLESHEET)
		return CSS_INVALID;

	perror = parserutils_stack_pop(c->context, NULL);
	if (perror != PARSERUTILS_OK) {
		return css_error_from_parserutils_error(perror);
	}

	return CSS_OK;
}

css_error handleStartRuleset(css_language *c, const parserutils_vector *vector)
{
	parserutils_error perror;
	css_error error;
	context_entry entry = { CSS_PARSER_START_RULESET, NULL };
	context_entry *cur;
	css_rule *parent_rule = NULL;
	css_rule *rule = NULL;

	assert(c != NULL);

	/* Retrieve parent rule from stack, if any */
	cur = parserutils_stack_get_current(c->context);
	if (cur != NULL && cur->type != CSS_PARSER_START_STYLESHEET)
		parent_rule = cur->data;

	error = css__stylesheet_rule_create(c->sheet, CSS_RULE_SELECTOR, &rule);
	if (error != CSS_OK)
		return error;

	if (vector != NULL) {
		/* Parse selectors, if there are any */
		error = parseSelectorList(c, vector, rule);
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			return error;
		}
	}

	entry.data = rule;

	perror = parserutils_stack_push(c->context, (void *) &entry);
	if (perror != PARSERUTILS_OK) {
		css__stylesheet_rule_destroy(c->sheet, rule);
		return css_error_from_parserutils_error(perror);
	}

	error = css__stylesheet_add_rule(c->sheet, rule, parent_rule);
	if (error != CSS_OK) {
		parserutils_stack_pop(c->context, NULL);
		css__stylesheet_rule_destroy(c->sheet, rule);
		return error;
	}

	/* Flag that we've had a valid rule, so @import/@namespace/@charset
	 * have no effect. */
	c->state = HAD_RULE;

	/* Rule is now owned by the sheet, so no need to destroy it */

	return CSS_OK;
}

/**
 * Start one keyframe block inside an @keyframes rule.
 *
 * The block's "selector" is a keyframe-selector list --
 * `from | to | <percentage>`, comma separated -- so this stands in for
 * handleStartRuleset when the enclosing rule is @keyframes. Offsets are
 * normalised to a fraction so `from`, `0%` and `0` all compare equal.
 *
 * An unparseable selector drops the block and nothing else: per spec an
 * invalid keyframe selector invalidates its own block, not the @keyframes
 * rule around it.
 */
static css_error handleStartKeyframe(css_language *c,
		const parserutils_vector *vector, css_rule *parent_rule)
{
	parserutils_error perror;
	context_entry entry = { CSS_PARSER_START_RULESET, NULL };
	css_fixed *offsets = NULL;
	uint32_t n_offsets = 0;
	css_rule *rule = NULL;
	css_error error;
	int32_t ctx = 0;

	if (vector == NULL)
		return CSS_INVALID;

	do {
		const css_token *token;
		css_fixed offset;
		css_fixed *temp;
		bool match = false;

		consumeWhitespace(vector, &ctx);

		token = parserutils_vector_iterate(vector, &ctx);
		if (token == NULL) {
			free(offsets);
			return CSS_INVALID;
		}

		if (token->type == CSS_TOKEN_IDENT &&
				lwc_string_caseless_isequal(token->idata,
					c->strings[FROM_KW], &match) ==
					lwc_error_ok && match) {
			offset = 0;
		} else if (token->type == CSS_TOKEN_IDENT &&
				lwc_string_caseless_isequal(token->idata,
					c->strings[TO_KW], &match) ==
					lwc_error_ok && match) {
			offset = INTTOFIX(1);
		} else if (token->type == CSS_TOKEN_PERCENTAGE) {
			size_t consumed = 0;
			css_fixed pct;

			pct = css__number_from_lwc_string(token->idata, false,
					&consumed);
			if (consumed != lwc_string_length(token->idata)) {
				free(offsets);
				return CSS_INVALID;
			}

			/* Outside 0%..100% the block is invalid, not clamped. */
			if (pct < 0 || pct > INTTOFIX(100)) {
				free(offsets);
				return CSS_INVALID;
			}

			offset = FDIV(pct, INTTOFIX(100));
		} else {
			free(offsets);
			return CSS_INVALID;
		}

		temp = realloc(offsets, (n_offsets + 1) * sizeof(*offsets));
		if (temp == NULL) {
			free(offsets);
			return CSS_NOMEM;
		}
		offsets = temp;
		offsets[n_offsets++] = offset;

		consumeWhitespace(vector, &ctx);

		token = parserutils_vector_peek(vector, ctx);
		if (token == NULL)
			break;

		if (!tokenIsChar(token, ',')) {
			free(offsets);
			return CSS_INVALID;
		}

		parserutils_vector_iterate(vector, &ctx);
	} while (true);

	error = css__stylesheet_rule_create(c->sheet, CSS_RULE_KEYFRAME, &rule);
	if (error != CSS_OK) {
		free(offsets);
		return error;
	}

	error = css__stylesheet_rule_set_keyframe_offsets(c->sheet, rule,
			offsets, n_offsets);
	if (error != CSS_OK) {
		css__stylesheet_rule_destroy(c->sheet, rule);
		free(offsets);
		return error;
	}

	entry.data = rule;

	perror = parserutils_stack_push(c->context, (void *) &entry);
	if (perror != PARSERUTILS_OK) {
		css__stylesheet_rule_destroy(c->sheet, rule);
		return css_error_from_parserutils_error(perror);
	}

	error = css__stylesheet_add_rule(c->sheet, rule, parent_rule);
	if (error != CSS_OK) {
		parserutils_stack_pop(c->context, NULL);
		css__stylesheet_rule_destroy(c->sheet, rule);
		return error;
	}

	return CSS_OK;
}

css_error handleEndRuleset(css_language *c, const parserutils_vector *vector)
{
	parserutils_error perror;
	context_entry *entry;

	UNUSED(vector);

	assert(c != NULL);

	entry = parserutils_stack_get_current(c->context);
	if (entry == NULL || entry->type != CSS_PARSER_START_RULESET)
		return CSS_INVALID;

	perror = parserutils_stack_pop(c->context, NULL);
	if (perror != PARSERUTILS_OK) {
		return css_error_from_parserutils_error(perror);
	}

	return CSS_OK;
}

css_error handleStartAtRule(css_language *c, const parserutils_vector *vector)
{
	parserutils_error perror;
	context_entry entry = { CSS_PARSER_START_ATRULE, NULL };
	context_entry *cur;
	const css_token *token = NULL;
	const css_token *atkeyword = NULL;
	css_rule *parent_rule = NULL;
	int32_t ctx = 0;
	bool match = false;
	css_rule *rule;
	css_error error;

	/* vector contains: ATKEYWORD ws any0 */

	assert(c != NULL);

	/* Retrieve parent rule from stack, if any: an at-rule nested inside a
	 * conditional group rule belongs to that rule, not to the sheet. */
	cur = parserutils_stack_get_current(c->context);
	if (cur != NULL && cur->type != CSS_PARSER_START_STYLESHEET)
		parent_rule = cur->data;

	if (parent_rule != NULL && parent_rule->type != CSS_RULE_MEDIA &&
			parent_rule->type != CSS_RULE_SUPPORTS)
		return CSS_INVALID;

	/* Inside an @supports whose condition failed there is nothing to
	 * build: let the core parser skip the rule, block and all. */
	if (parent_rule != NULL && parent_rule->type == CSS_RULE_SUPPORTS &&
			((css_rule_supports *) parent_rule)->matched == false)
		return CSS_INVALID;

	atkeyword = parserutils_vector_iterate(vector, &ctx);

	consumeWhitespace(vector, &ctx);

	/* We now have an ATKEYWORD and the context for the start of any0, if
	 * there is one */
	assert(atkeyword != NULL && atkeyword->type == CSS_TOKEN_ATKEYWORD);

	if (lwc_string_caseless_isequal(atkeyword->idata, c->strings[CHARSET],
			&match) == lwc_error_ok && match) {
		if (parent_rule == NULL && c->state == CHARSET_PERMITTED) {
			const css_token *charset;

			/* any0 = STRING */
			if (ctx == 0)
				return CSS_INVALID;

			charset = parserutils_vector_iterate(vector, &ctx);
			if (charset == NULL ||
					charset->type != CSS_TOKEN_STRING)
				return CSS_INVALID;

			token = parserutils_vector_iterate(vector, &ctx);
			if (token != NULL)
				return CSS_INVALID;

			error = css__stylesheet_rule_create(c->sheet,
					CSS_RULE_CHARSET, &rule);
			if (error != CSS_OK)
				return error;

			error = css__stylesheet_rule_set_charset(c->sheet, rule,
					charset->idata);
			if (error != CSS_OK) {
				css__stylesheet_rule_destroy(c->sheet, rule);
				return error;
			}

			error = css__stylesheet_add_rule(c->sheet, rule, NULL);
			if (error != CSS_OK) {
				css__stylesheet_rule_destroy(c->sheet, rule);
				return error;
			}

			/* Rule is now owned by the sheet,
			 * so no need to destroy it */

			c->state = IMPORT_PERMITTED;
		} else {
			return CSS_INVALID;
		}
	} else if (lwc_string_caseless_isequal(atkeyword->idata,
			c->strings[LIBCSS_IMPORT], &match) == lwc_error_ok &&
			match) {
		if (parent_rule == NULL && c->state <= IMPORT_PERMITTED) {
			lwc_string *url;
			css_mq_query *media = NULL;

			/* any0 = (STRING | URI) ws (media query)? */
			const css_token *uri =
				parserutils_vector_iterate(vector, &ctx);
			if (uri == NULL || (uri->type != CSS_TOKEN_STRING &&
					uri->type != CSS_TOKEN_URI))
				return CSS_INVALID;

			consumeWhitespace(vector, &ctx);

			/* Parse media list */
			error = css__mq_parse_media_list(
					c->strings, vector, &ctx, &media);
			if (error == CSS_NOMEM) {
				return error;
			} else if (media == NULL) {
				/* Fall back to default media: "all". */
				media = calloc(1, sizeof(*media));
				if (media == NULL) {
					return CSS_NOMEM;
				}
				media->type = CSS_MEDIA_ALL;
			}

			/* Create rule */
			error = css__stylesheet_rule_create(c->sheet,
					CSS_RULE_IMPORT, &rule);
			if (error != CSS_OK) {
				css__mq_query_destroy(media);
				return error;
			}

			/* Resolve import URI */
			error = c->sheet->resolve(c->sheet->resolve_pw,
					c->sheet->url,
					uri->idata, &url);
			if (error != CSS_OK) {
				css__stylesheet_rule_destroy(c->sheet, rule);
				css__mq_query_destroy(media);
				return error;
			}

			/* Inform rule of it */
			error = css__stylesheet_rule_set_nascent_import(c->sheet,
					rule, url, media);
			if (error != CSS_OK) {
				lwc_string_unref(url);
				css__stylesheet_rule_destroy(c->sheet, rule);
				css__mq_query_destroy(media);
				return error;
			}

			/* Inform client of need for import */
			if (c->sheet->import != NULL) {
				error = c->sheet->import(c->sheet->import_pw,
						c->sheet, url);
				if (error != CSS_OK) {
					lwc_string_unref(url);
					css__stylesheet_rule_destroy(c->sheet,
							rule);
					return error;
				}
			}

			/* No longer care about url */
			lwc_string_unref(url);

			/* Add rule to sheet */
			error = css__stylesheet_add_rule(c->sheet, rule, NULL);
			if (error != CSS_OK) {
				css__stylesheet_rule_destroy(c->sheet, rule);
				return error;
			}

			/* Rule is now owned by the sheet,
			 * so no need to destroy it */

			c->state = IMPORT_PERMITTED;
		} else {
			return CSS_INVALID;
		}
	} else if (lwc_string_caseless_isequal(atkeyword->idata,
			c->strings[NAMESPACE], &match) == lwc_error_ok &&
			match) {
		if (parent_rule == NULL && c->state <= NAMESPACE_PERMITTED) {
			lwc_string *prefix = NULL;

			/* any0 = (IDENT ws)? (STRING | URI) ws */

			token = parserutils_vector_iterate(vector, &ctx);
			if (token == NULL)
				return CSS_INVALID;

			if (token->type == CSS_TOKEN_IDENT) {
				prefix = token->idata;

				consumeWhitespace(vector, &ctx);

				token = parserutils_vector_iterate(vector,
						&ctx);
			}

			if (token == NULL || (token->type != CSS_TOKEN_STRING &&
					token->type != CSS_TOKEN_URI)) {
				return CSS_INVALID;
			}

			consumeWhitespace(vector, &ctx);

			error = addNamespace(c, prefix, token->idata);
			if (error != CSS_OK)
				return error;

			c->state = NAMESPACE_PERMITTED;

			/* Namespaces are special, and do not generate rules */
			return CSS_OK;
		} else {
			return CSS_INVALID;
		}
	} else if (lwc_string_caseless_isequal(atkeyword->idata, c->strings[MEDIA],
			&match) == lwc_error_ok && match) {
		css_mq_query *media = NULL;

		/* any0 = media query */
		error = css__mq_parse_media_list(
				c->strings, vector, &ctx, &media);
		if (error != CSS_OK)
			return error;

		error = css__stylesheet_rule_create(c->sheet,
				CSS_RULE_MEDIA, &rule);
		if (error != CSS_OK) {
			css__mq_query_destroy(media);
			return error;
		}

		error = css__stylesheet_rule_set_media(c->sheet, rule, media);
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			css__mq_query_destroy(media);
			return error;
		}

		error = css__stylesheet_add_rule(c->sheet, rule, parent_rule);
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			return error;
		}

		/* Rule is now owned by the sheet,
		 * so no need to destroy it */

		c->state = HAD_RULE;
	} else if (lwc_string_caseless_isequal(atkeyword->idata,
			c->strings[SUPPORTS], &match) == lwc_error_ok &&
			match) {
		bool matched = false;

		/* any0 = supports condition
		 *
		 * What the engine supports cannot change while the sheet is
		 * live, so the condition is evaluated here, once, and the
		 * answer stored on the rule.  Selection never re-tests it. */
		error = css__parse_supports_condition(c, vector, &ctx,
				&matched);
		if (error != CSS_OK)
			return error;

		error = css__stylesheet_rule_create(c->sheet,
				CSS_RULE_SUPPORTS, &rule);
		if (error != CSS_OK)
			return error;

		error = css__stylesheet_rule_set_supports(c->sheet, rule,
				matched);
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			return error;
		}

		error = css__stylesheet_add_rule(c->sheet, rule, parent_rule);
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			return error;
		}

		/* Rule is now owned by the sheet,
		 * so no need to destroy it */

		c->state = HAD_RULE;
	} else if (lwc_string_caseless_isequal(atkeyword->idata,
			c->strings[FONT_FACE], &match) == lwc_error_ok &&
			match) {
		error = css__stylesheet_rule_create(c->sheet,
				CSS_RULE_FONT_FACE, &rule);
		if (error != CSS_OK)
			return error;

		consumeWhitespace(vector, &ctx);

		error = css__stylesheet_add_rule(c->sheet, rule, parent_rule);
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			return error;
		}

		/* Rule is now owned by the sheet,
		 * so no need to destroy it */

		c->state = HAD_RULE;
	} else if (lwc_string_caseless_isequal(atkeyword->idata, c->strings[PAGE],
			&match) == lwc_error_ok && match) {
		const css_token *token;

		/* any0 = (':' IDENT)? ws */

		error = css__stylesheet_rule_create(c->sheet,
				CSS_RULE_PAGE, &rule);
		if (error != CSS_OK)
			return error;

		consumeWhitespace(vector, &ctx);

		token = parserutils_vector_peek(vector, ctx);
		if (token != NULL) {
			css_selector *sel = NULL;

			error = parseSelector(c, vector, &ctx, &sel);
			if (error != CSS_OK) {
				css__stylesheet_rule_destroy(c->sheet, rule);
				return error;
			}

			error = css__stylesheet_rule_set_page_selector(c->sheet,
					rule, sel);
			if (error != CSS_OK) {
				css__stylesheet_selector_destroy(c->sheet, sel);
				css__stylesheet_rule_destroy(c->sheet, rule);
				return error;
			}
		}

		error = css__stylesheet_add_rule(c->sheet, rule, parent_rule);
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			return error;
		}

		/* Rule is now owned by the sheet,
		 * so no need to destroy it */

		c->state = HAD_RULE;
	} else if (lwc_string_caseless_isequal(atkeyword->idata,
			c->strings[LAYER], &match) == lwc_error_ok && match) {
		css_mq_query *all;

		/* @layer, as a grouping rule whose media is `all`: the block's
		 * rules cascade in source order relative to each other, so
		 * inter-layer order is source order (which is what Tailwind
		 * emits: theme/base/components/utilities). The one piece of
		 * layer priority that IS implemented is the important one --
		 * every rule inside a layer loses to every unlayered rule of
		 * the same origin, whatever the specificities (CSS Cascade 5
		 * 6.1) -- via the `is_layer` flag below; see
		 * css__selector_rank().
		 *
		 * Dropping the block instead -- the behaviour every unknown
		 * at-rule gets -- is what a Tailwind v4 site cannot survive:
		 * it emits `@layer utilities { ... }` around essentially its
		 * whole stylesheet (99% of olx.ua's 124 KiB main.css), so the
		 * page arrives with content and no layout at all.
		 *
		 * The statement form (`@layer a, b;`, which only declares an
		 * order) yields an empty rule, which is inert. */
		all = calloc(1, sizeof(*all));
		if (all == NULL)
			return CSS_NOMEM;
		all->type = CSS_MEDIA_ALL;

		error = css__stylesheet_rule_create(c->sheet,
				CSS_RULE_MEDIA, &rule);
		if (error != CSS_OK) {
			css__mq_query_destroy(all);
			return error;
		}

		error = css__stylesheet_rule_set_media(c->sheet, rule, all);
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			css__mq_query_destroy(all);
			return error;
		}

		((css_rule_media *) rule)->is_layer = true;

		/* The prelude names the layer, and the name is what orders it.
		 *
		 *   @layer components { ... }   one name, this block's layer
		 *   @layer { ... }              anonymous: its own layer, here
		 *   @layer a, b, c;             an ORDER declaration and nothing
		 *                               else -- the block is empty, but
		 *                               registering the names in order is
		 *                               the whole point of the statement
		 *
		 * A dotted `@layer a.b` names a sub-layer; it sorts inside a's
		 * band, so the leading segment is the one that matters and the
		 * rest is skipped. css__layer_ordinal() keeps the registry.
		 *
		 * A prelude we cannot read leaves layer_ord at 0, which is
		 * CSS_LAYER_UNLAYERED -- and an unlayered stamp is not applied at
		 * all, so the rules inside behave exactly as they did before
		 * layers were ordered. */
		{
			uint32_t ord = CSS_LAYER_UNLAYERED;
			bool first = true;

			consumeWhitespace(vector, &ctx);

			for (;;) {
				const css_token *nm;
				uint32_t this_ord;

				nm = parserutils_vector_iterate(vector, &ctx);
				if (nm == NULL || nm->type != CSS_TOKEN_IDENT)
					break;

				this_ord = css__layer_ordinal(nm->idata);
				if (first) {
					ord = this_ord;
					first = false;
				}

				/* Skip `.sub` segments of this name, then look
				 * for the comma that starts the next one. */
				for (;;) {
					consumeWhitespace(vector, &ctx);
					nm = parserutils_vector_peek(vector, ctx);
					if (nm == NULL || !tokenIsChar(nm, '.'))
						break;
					parserutils_vector_iterate(vector, &ctx);
					consumeWhitespace(vector, &ctx);
					nm = parserutils_vector_iterate(vector, &ctx);
					if (nm == NULL ||
							nm->type != CSS_TOKEN_IDENT)
						break;
				}

				nm = parserutils_vector_peek(vector, ctx);
				if (nm == NULL || !tokenIsChar(nm, ','))
					break;
				parserutils_vector_iterate(vector, &ctx);
				consumeWhitespace(vector, &ctx);
			}

			if (first) {
				/* `@layer { ... }` -- anonymous, its own layer. */
				ord = css__layer_ordinal(NULL);
			}

			((css_rule_media *) rule)->layer_ord = ord;
		}

		error = css__stylesheet_add_rule(c->sheet, rule, parent_rule);
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			return error;
		}

		/* Rule is now owned by the sheet,
		 * so no need to destroy it */

		c->state = HAD_RULE;
	} else if ((lwc_string_caseless_isequal(atkeyword->idata,
			c->strings[KEYFRAMES], &match) == lwc_error_ok &&
			match) ||
		   (lwc_string_caseless_isequal(atkeyword->idata,
			c->strings[WEBKIT_KEYFRAMES], &match) ==
			lwc_error_ok && match) ||
		   (lwc_string_caseless_isequal(atkeyword->idata,
			c->strings[MOZ_KEYFRAMES], &match) ==
			lwc_error_ok && match)) {
		/* any0 = <keyframes-name> = <custom-ident> | <string> */
		const css_token *name;

		consumeWhitespace(vector, &ctx);

		name = parserutils_vector_iterate(vector, &ctx);
		if (name == NULL || (name->type != CSS_TOKEN_IDENT &&
				name->type != CSS_TOKEN_STRING))
			return CSS_INVALID;

		/* A <custom-ident> excludes the CSS-wide keywords, and a
		 * rule named `none` could never be referenced. */
		if (name->type == CSS_TOKEN_IDENT &&
				(get_css_flag_value(c, name) !=
					FLAG_VALUE__NONE ||
				 (lwc_string_caseless_isequal(name->idata,
					c->strings[NONE], &match) ==
					lwc_error_ok && match)))
			return CSS_INVALID;

		consumeWhitespace(vector, &ctx);

		if (parserutils_vector_peek(vector, ctx) != NULL)
			return CSS_INVALID;

		error = css__stylesheet_rule_create(c->sheet,
				CSS_RULE_KEYFRAMES, &rule);
		if (error != CSS_OK)
			return error;

		error = css__stylesheet_rule_set_keyframes_name(c->sheet, rule,
				lwc_string_ref(name->idata));
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			return error;
		}

		error = css__stylesheet_add_rule(c->sheet, rule, parent_rule);
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			return error;
		}

		/* Rule is now owned by the sheet,
		 * so no need to destroy it */

		c->state = HAD_RULE;
	} else {
		return CSS_INVALID;
	}

	entry.data = rule;

	perror = parserutils_stack_push(c->context, (void *) &entry);
	if (perror != PARSERUTILS_OK) {
		return css_error_from_parserutils_error(perror);
	}

	return CSS_OK;
}

css_error handleEndAtRule(css_language *c, const parserutils_vector *vector)
{
	parserutils_error perror;
	context_entry *entry;

	UNUSED(vector);

	assert(c != NULL);

	entry = parserutils_stack_get_current(c->context);
	if (entry == NULL || entry->type != CSS_PARSER_START_ATRULE)
		return CSS_INVALID;

	perror = parserutils_stack_pop(c->context, NULL);
	if (perror != PARSERUTILS_OK) {
		return css_error_from_parserutils_error(perror);
	}

	return CSS_OK;
}

css_error handleStartBlock(css_language *c, const parserutils_vector *vector)
{
	parserutils_error perror;
	context_entry entry = { CSS_PARSER_START_BLOCK, NULL };
	context_entry *cur;

	UNUSED(vector);

	/* If the current item on the stack isn't a block,
	 * then clone its data field. This ensures that the relevant rule
	 * is available when parsing the block contents. */
	cur = parserutils_stack_get_current(c->context);
	if (cur != NULL && cur->type != CSS_PARSER_START_BLOCK)
		entry.data = cur->data;

	perror = parserutils_stack_push(c->context, (void *) &entry);
	if (perror != PARSERUTILS_OK) {
		return css_error_from_parserutils_error(perror);
	}

	return CSS_OK;
}

css_error handleEndBlock(css_language *c, const parserutils_vector *vector)
{
	parserutils_error perror;
	context_entry *entry;
	css_rule *rule;

	entry = parserutils_stack_get_current(c->context);
	if (entry == NULL || entry->type != CSS_PARSER_START_BLOCK)
		return CSS_INVALID;

	rule = entry->data;

	perror = parserutils_stack_pop(c->context, NULL);
	if (perror != PARSERUTILS_OK) {
		return css_error_from_parserutils_error(perror);
	}

	/* If the block we just popped off the stack was associated with a
	 * non-block stack entry, and that entry is not a top-level statement,
	 * then report the end of that entry, too. */
	if (rule != NULL && rule->ptype != CSS_RULE_PARENT_STYLESHEET) {
		if (rule->type == CSS_RULE_SELECTOR ||
				rule->type == CSS_RULE_KEYFRAME)
			return handleEndRuleset(c, vector);
	}

	return CSS_OK;
}

css_error handleBlockContent(css_language *c, const parserutils_vector *vector)
{
	context_entry *entry;
	css_rule *rule;

	/* Block content comprises either declarations (if the current block is
	 * associated with @page, @font-face or a selector), or rulesets (if the
	 * current block is associated with @media). */

	entry = parserutils_stack_get_current(c->context);
	if (entry == NULL || entry->data == NULL)
		return CSS_INVALID;

	rule = entry->data;
	if (rule == NULL || (rule->type != CSS_RULE_SELECTOR &&
			rule->type != CSS_RULE_PAGE &&
			rule->type != CSS_RULE_MEDIA &&
			rule->type != CSS_RULE_SUPPORTS &&
			rule->type != CSS_RULE_FONT_FACE &&
			rule->type != CSS_RULE_KEYFRAMES &&
			rule->type != CSS_RULE_KEYFRAME))
		return CSS_INVALID;

	if (rule->type == CSS_RULE_SUPPORTS &&
			((css_rule_supports *) rule)->matched == false) {
		/* The condition came out false: everything the block holds is
		 * dropped as it arrives, so no selector, style or rule is
		 * ever built for it. */
		return CSS_OK;
	}

	if (rule->type == CSS_RULE_MEDIA || rule->type == CSS_RULE_SUPPORTS) {
		/* Expect rulesets */
		return handleStartRuleset(c, vector);
	} else if (rule->type == CSS_RULE_KEYFRAMES) {
		/* Expect keyframe blocks, whose selector is an offset list
		 * rather than anything the selector parser would recognise. */
		return handleStartKeyframe(c, vector, rule);
	} else {
		/* Expect declarations */
		return handleDeclaration(c, vector);
	}

	return CSS_OK;
}

css_error handleEndBlockContent(css_language *c, const parserutils_vector *vector)
{
	context_entry *entry;
	parserutils_error perror;
	css_error ret;

	/* First we call handleBlockContent() to deal with any intermediate
	 * tokens we have left
	 */
	ret = handleBlockContent(c, vector);
	if (ret != CSS_OK) {
		return ret;
	}

	/* Our goal here is to ensure that the language parse stack is in the
	 * right state.  We've encountered the end of a BlockContent such as
	 * @media ... { ... }
	 * and we need to ensure that the language stack reflects the end of
	 * that block, not any unfinished business within it such as
	 * @media ... { d }
	 */

	entry = parserutils_stack_get_current(c->context);
	while (entry != NULL && entry->type != CSS_PARSER_START_BLOCK) {
		perror = parserutils_stack_pop(c->context, NULL);
		if (perror != PARSERUTILS_OK) {
			return css_error_from_parserutils_error(perror);
		}
		entry = parserutils_stack_get_current(c->context);
	}

	return CSS_OK;
}

css_error handleDeclaration(css_language *c, const parserutils_vector *vector)
{
	css_error error;
	const css_token *token, *ident;
	int32_t ctx = 0;
	context_entry *entry;
	css_rule *rule;

	/* Locations where declarations are permitted:
	 *
	 * + In @page
	 * + In @font-face
	 * + In ruleset
	 */
	entry = parserutils_stack_get_current(c->context);
	if (entry == NULL || entry->data == NULL)
		return CSS_INVALID;

	rule = entry->data;
	if (rule == NULL || (rule->type != CSS_RULE_SELECTOR &&
				rule->type != CSS_RULE_PAGE &&
				rule->type != CSS_RULE_FONT_FACE &&
				rule->type != CSS_RULE_KEYFRAME))
		return CSS_INVALID;

	/* Strip any leading whitespace (can happen if in nested block) */
	consumeWhitespace(vector, &ctx);

	/* IDENT ws ':' ws value
	 *
	 * In CSS 2.1, value is any1, so '{' or ATKEYWORD => parse error
	 */
	ident = parserutils_vector_iterate(vector, &ctx);
	if (ident == NULL || ident->type != CSS_TOKEN_IDENT)
		return CSS_INVALID;

	consumeWhitespace(vector, &ctx);

	token = parserutils_vector_iterate(vector, &ctx);
	if (token == NULL || tokenIsChar(token, ':') == false)
		return CSS_INVALID;

	consumeWhitespace(vector, &ctx);

	if (rule->type == CSS_RULE_FONT_FACE) {
		css_rule_font_face * ff_rule = (css_rule_font_face *) rule;
		error = css__parse_font_descriptor(
				c, ident, vector, &ctx, ff_rule);
	} else {
		error = parseProperty(c, ident, vector, &ctx, rule);
	}
	if (error != CSS_OK)
		return error;

	return CSS_OK;
}

/* ASCII case-insensitive compare of an lwc string against a literal. */
static bool lwc_is(lwc_string *s, const char *lit, size_t n)
{
	const char *d;
	size_t i;

	if (s == NULL || lwc_string_length(s) != n)
		return false;

	d = lwc_string_data(s);
	for (i = 0; i < n; i++) {
		char a = d[i], b = lit[i];

		if (a >= 'A' && a <= 'Z')
			a += 'a' - 'A';
		if (a != b)
			return false;
	}

	return true;
}

/* Documented in language.h */
css_error css__language_test_declaration(css_language *c,
		const css_token *property, const parserutils_vector *value,
		bool *result)
{
	css_rule *rule = NULL;
	int32_t ctx = 0;
	css_error error;

	assert(c != NULL && property != NULL && value != NULL);

	if (property->idata == NULL)
		return CSS_INVALID;

	/* A custom property has no grammar, so any value it can be given is
	 * one this engine supports. */
	if (lwc_string_length(property->idata) > 2 &&
			strncmp(lwc_string_data(property->idata), "--", 2) ==
			0) {
		*result = true;
		return CSS_OK;
	}

	/* `all` is the shorthand that resets every property, and libcss has no
	 * parser for it -- so the generic path below answers "unsupported" for
	 * every value, including the CSS-wide keywords that are the only thing
	 * it accepts.
	 *
	 * That wrong answer is not academic. `@supports not (all: revert-layer)`
	 * is THE cascade-layer feature test, and www.firefox.com wraps its whole
	 * pre-layer fallback in one: 15 KB of UNLAYERED rules, `body{width:700px}`
	 * among them, which outrank every @layer in the sheet that is meant to
	 * win. Claiming we had no layers laid the entire page out as a 700px
	 * column centred in the window. We do implement @layer, so yes is the
	 * honest answer, and `revert-layer` is accepted here for that reason
	 * alongside the level 3 keywords.
	 *
	 * A value that is not a single CSS-wide keyword is still a no: `all`
	 * accepts nothing else. */
	if (lwc_is(property->idata, "all", 3)) {
		const css_token *v;
		int32_t vctx = 0;

		*result = false;

		consumeWhitespace(value, &vctx);
		v = parserutils_vector_iterate(value, &vctx);
		consumeWhitespace(value, &vctx);

		if (v != NULL && v->type == CSS_TOKEN_IDENT &&
				parserutils_vector_peek(value, vctx) == NULL) {
			*result = lwc_is(v->idata, "initial", 7) ||
				  lwc_is(v->idata, "inherit", 7) ||
				  lwc_is(v->idata, "unset", 5) ||
				  lwc_is(v->idata, "revert", 6) ||
				  lwc_is(v->idata, "revert-layer", 12);
		}

		return CSS_OK;
	}

	/* `container-type` has no libcss parser either: container queries are
	 * answered by the sheet rewriter (customprops.c unwraps `@container`
	 * blocks against the layout), never by the cascade. So the generic
	 * path says "unsupported" for a feature we do implement.
	 *
	 * chatgpt.com puts its whole single-row composer -- the textarea on the
	 * same line as "+" and the send button -- inside
	 * `@supports (field-sizing:content) and (container-type:inline-size)
	 * and (width:1cqi)`. With that false the form fell back to its grid
	 * layout, which the site's own script keeps flipping into the two-row
	 * `data-expanded` shape, and the taller composer covered the "ChatGPT
	 * is AI and can make mistakes." line under it.
	 *
	 * Yes for the keywords the property accepts (a list of them, as in
	 * `inline-size scroll-state`) and for a lone CSS-wide keyword; no
	 * otherwise.
	 *
	 * Except `size`. What a page guards with it is the BLOCK-axis units,
	 * and those are not implemented: cqh/cqb are the viewport's height
	 * (css__parse_unit_keyword()). OverlayScrollbars moves its handle with
	 * `translateY(calc(p * 100cqh + p * -100%))` inside
	 * `@supports (container-type:size)`, and 100cqh read as 637px instead
	 * of the 475px track put open.spotify.com's handle 160px below the end
	 * of its track at the bottom of the page. Its fallback outside the
	 * block, `top: calc(p * 100%)`, is exact here. */
	if (lwc_is(property->idata, "container-type", 14)) {
		const css_token *v;
		int32_t vctx = 0;
		int n = 0;

		*result = false;

		consumeWhitespace(value, &vctx);
		while ((v = parserutils_vector_iterate(value, &vctx)) != NULL) {
			if (v->type != CSS_TOKEN_IDENT)
				return CSS_OK;
			if (lwc_is(v->idata, "normal", 6) ||
					lwc_is(v->idata, "inline-size", 11) ||
					lwc_is(v->idata, "scroll-state", 12)) {
				n++;
			} else if (n == 0 && (lwc_is(v->idata, "initial", 7) ||
					lwc_is(v->idata, "inherit", 7) ||
					lwc_is(v->idata, "unset", 5) ||
					lwc_is(v->idata, "revert", 6) ||
					lwc_is(v->idata, "revert-layer", 12))) {
				consumeWhitespace(value, &vctx);
				*result = parserutils_vector_peek(value,
						vctx) == NULL;
				return CSS_OK;
			} else {
				return CSS_OK;
			}
			consumeWhitespace(value, &vctx);
		}

		*result = n > 0;
		return CSS_OK;
	}

	/* var() is substituted per element, long after this point: whether
	 * the result parses cannot be known here.  The declaration's syntax
	 * is valid, which is what the test asks about. */
	if (css__custom_value_has_var(value, ctx)) {
		*result = true;
		return CSS_OK;
	}

	/* Otherwise parse it for real, into a rule that is then thrown away.
	 * "Supported" means precisely "this engine can parse it", so running
	 * the property's own parser is both the cheapest test and the only
	 * one that cannot drift out of step with what the engine accepts. */
	error = css__stylesheet_rule_create(c->sheet, CSS_RULE_SELECTOR, &rule);
	if (error != CSS_OK)
		return error;

	error = parseProperty(c, property, value, &ctx, rule);

	css__stylesheet_rule_destroy(c->sheet, rule);

	if (error != CSS_OK && error != CSS_INVALID)
		return error;

	*result = (error == CSS_OK);

	return CSS_OK;
}

/* Documented in language.h */
css_error css__language_test_selector(css_language *c,
		const parserutils_vector *vector, bool *result)
{
	css_selector *selector = NULL;
	int32_t ctx = 0;
	css_error error;

	assert(c != NULL && vector != NULL);

	c->selector_test = true;
	error = parseSelector(c, vector, &ctx, &selector);
	c->selector_test = false;

	if (error == CSS_OK) {
		/* The whole thing must be a selector, and only a selector */
		consumeWhitespace(vector, &ctx);
		if (parserutils_vector_peek(vector, ctx) != NULL)
			error = CSS_INVALID;
	}

	if (selector != NULL)
		css__stylesheet_selector_destroy(c->sheet, selector);

	if (error != CSS_OK && error != CSS_INVALID)
		return error;

	*result = (error == CSS_OK);

	return CSS_OK;
}

/******************************************************************************
 * At-rule parsing functions						      *
 ******************************************************************************/

/**
 * Add a namespace mapping
 *
 * \param c       Parsing context to add to
 * \param prefix  Namespace prefix, or NULL for default namespace
 * \param uri     Namespace URI
 * \return CSS_OK on success, CSS_NOMEM on memory exhaustion.
 */
css_error addNamespace(css_language *c, lwc_string *prefix, lwc_string *uri)
{
	if (prefix == NULL) {
		/* Replace default namespace */
		if (c->default_namespace != NULL)
			lwc_string_unref(c->default_namespace);

		/* Special case: if new namespace uri is "", use NULL */
		if (lwc_string_length(uri) == 0)
			c->default_namespace = NULL;
		else
			c->default_namespace = lwc_string_ref(uri);
	} else {
		/* Replace, or add mapping */
		bool match;
		uint32_t idx;

		for (idx = 0; idx < c->num_namespaces; idx++) {
			if (lwc_string_isequal(c->namespaces[idx].prefix,
					prefix, &match) == lwc_error_ok &&
					match)
				break;
		}

		if (idx == c->num_namespaces) {
			/* Not found, create a new mapping */
			css_namespace *ns = realloc(c->namespaces,
					sizeof(css_namespace) *
						(c->num_namespaces + 1));

			if (ns == NULL)
				return CSS_NOMEM;

			ns[idx].prefix = lwc_string_ref(prefix);
			ns[idx].uri = NULL;

			c->namespaces = ns;
			c->num_namespaces++;
		}

		/* Replace namespace URI */
		if (c->namespaces[idx].uri != NULL)
			lwc_string_unref(c->namespaces[idx].uri);

		/* Special case: if new namespace uri is "", use NULL */
		if (lwc_string_length(uri) == 0)
			c->namespaces[idx].uri = NULL;
		else
			c->namespaces[idx].uri = lwc_string_ref(uri);
	}

	return CSS_OK;
}

/**
 * Look up a namespace prefix
 *
 * \param c       Language parser context
 * \param prefix  Namespace prefix to find, or NULL for none
 * \param uri     Pointer to location to receive namespace URI
 * \return CSS_OK on success, CSS_INVALID if prefix is not found
 */
css_error lookupNamespace(css_language *c, lwc_string *prefix, lwc_string **uri)
{
	uint32_t idx;
	bool match;

	if (prefix == NULL) {
		*uri = NULL;
	} else {
		for (idx = 0; idx < c->num_namespaces; idx++) {
			if (lwc_string_isequal(c->namespaces[idx].prefix,
					prefix, &match) == lwc_error_ok &&
					match)
				break;
		}

		if (idx == c->num_namespaces)
			return CSS_INVALID;

		*uri = c->namespaces[idx].uri;
	}

	return CSS_OK;
}

/******************************************************************************
 * Selector list parsing functions					      *
 ******************************************************************************/

css_error parseClass(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_selector_detail *specific)
{
	css_qname qname;
	css_selector_detail_value detail_value;
	const css_token *token;

	/* class     -> '.' IDENT */
	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || tokenIsChar(token, '.') == false)
		return CSS_INVALID;

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return CSS_INVALID;

	detail_value.string = NULL;

	qname.ns = NULL;
	qname.name = token->idata;

	/* Ensure lwc insensitive string is available for class names */
	if (qname.name->insensitive == NULL &&
			lwc__intern_caseless_string(qname.name) != lwc_error_ok)
		return CSS_NOMEM;

	return css__stylesheet_selector_detail_init(c->sheet,
			CSS_SELECTOR_CLASS, &qname, detail_value,
			CSS_SELECTOR_DETAIL_VALUE_STRING, false, specific);
}

css_error parseAttrib(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_selector_detail *specific)
{
	css_qname qname;
	css_selector_detail_value detail_value;
	const css_token *token, *value = NULL;
	css_selector_type type = CSS_SELECTOR_ATTRIBUTE;
	css_error error;
	lwc_string *prefix = NULL;

	/* attrib    -> '[' ws namespace_prefix? IDENT ws [
	 *		       [ '=' |
	 *		         INCLUDES |
	 *		         DASHMATCH |
	 *		         PREFIXMATCH |
	 *		         SUFFIXMATCH |
	 *		         SUBSTRINGMATCH
	 *		       ] ws
	 *		       [ IDENT | STRING ] ws ]? ']'
	 * namespace_prefix -> [ IDENT | '*' ]? '|'
	 */
	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || tokenIsChar(token, '[') == false)
		return CSS_INVALID;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || (token->type != CSS_TOKEN_IDENT &&
			tokenIsChar(token, '*') == false &&
			tokenIsChar(token, '|') == false))
		return CSS_INVALID;

	if (tokenIsChar(token, '|')) {
		token = parserutils_vector_iterate(vector, ctx);
	} else {
		const css_token *temp;

		temp = parserutils_vector_peek(vector, *ctx);
		if (temp != NULL && tokenIsChar(temp, '|')) {
			prefix = token->idata;

			parserutils_vector_iterate(vector, ctx);

			token = parserutils_vector_iterate(vector, ctx);
		}
	}

	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return CSS_INVALID;

	error = lookupNamespace(c, prefix, &qname.ns);
	if (error != CSS_OK)
		return error;

	qname.name = token->idata;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (tokenIsChar(token, ']') == false) {
		if (tokenIsChar(token, '='))
			type = CSS_SELECTOR_ATTRIBUTE_EQUAL;
		else if (token->type == CSS_TOKEN_INCLUDES)
			type = CSS_SELECTOR_ATTRIBUTE_INCLUDES;
		else if (token->type == CSS_TOKEN_DASHMATCH)
			type = CSS_SELECTOR_ATTRIBUTE_DASHMATCH;
		else if (token->type == CSS_TOKEN_PREFIXMATCH)
			type = CSS_SELECTOR_ATTRIBUTE_PREFIX;
		else if (token->type == CSS_TOKEN_SUFFIXMATCH)
			type = CSS_SELECTOR_ATTRIBUTE_SUFFIX;
		else if (token->type == CSS_TOKEN_SUBSTRINGMATCH)
			type = CSS_SELECTOR_ATTRIBUTE_SUBSTRING;
		else
			return CSS_INVALID;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || (token->type != CSS_TOKEN_IDENT &&
				token->type != CSS_TOKEN_STRING))
			return CSS_INVALID;

		value = token;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || tokenIsChar(token, ']') == false)
			return CSS_INVALID;
	}

	detail_value.string = value != NULL ? value->idata : NULL;

	return css__stylesheet_selector_detail_init(c->sheet, type,
			&qname, detail_value,
			CSS_SELECTOR_DETAIL_VALUE_STRING, false, specific);
}

css_error parseNth(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector_detail_value *value)
{
	const css_token *token;
	bool match;

	/* nth -> [ DIMENSION | IDENT ] ws [ [ CHAR ws ]? NUMBER ws ]?
	 *        (e.g. DIMENSION: 2n-1, 2n- 1, 2n -1, 2n - 1)
	 *        (e.g. IDENT: -n-1, -n- 1, -n -1, -n - 1)
	 *     -> NUMBER ws
	 *     -> IDENT(odd) ws
	 *     -> IDENT(even) ws
	 */

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || (token->type != CSS_TOKEN_IDENT &&
			token->type != CSS_TOKEN_NUMBER &&
			token->type != CSS_TOKEN_DIMENSION))
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[ODD], &match) == lwc_error_ok &&
			match) {
		/* Odd */
		value->nth.a = 2;
		value->nth.b = 1;
	} else if (token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[EVEN], &match) == lwc_error_ok &&
			match) {
		/* Even */
		value->nth.a = 2;
		value->nth.b = 0;
	} else if (token->type == CSS_TOKEN_NUMBER) {
		size_t consumed = 0;
		css_fixed val = 0;

		val = css__number_from_lwc_string(token->idata,
				true, &consumed);
		if (consumed != lwc_string_length(token->idata))
			return CSS_INVALID;

		value->nth.a = 0;
		value->nth.b = FIXTOINT(val);
	} else {
		/* [ DIMENSION | IDENT ] ws [ [ CHAR ws ]? NUMBER ws ]?
		 *
		 * (e.g. DIMENSION: 2n-1, 2n- 1, 2n -1, 2n - 1)
		 * (e.g. IDENT: n, -n-1, -n- 1, -n -1, -n - 1)
		 */
		size_t consumed = 0, len;
		const char *data;
		css_fixed a = 0, b = 0;
		int sign = 1;
		bool had_sign = false, had_b = false;

		len = lwc_string_length(token->idata);
		data = lwc_string_data(token->idata);

		/* Compute a */
		if (token->type == CSS_TOKEN_IDENT) {
			if (len < 2) {
				if (data[0] != 'n' && data[0] != 'N')
					return CSS_INVALID;

				/* n */
				a = INTTOFIX(1);

				data += 1;
				len -= 1;
			} else {
				if (data[0] != '-' ||
					(data[1] != 'n' && data[1] != 'N'))
					return CSS_INVALID;

				/* -n */
				a = INTTOFIX(-1);

				data += 2;
				len -= 2;
			}

			if (len > 0) {
				if (data[0] != '-')
					return CSS_INVALID;

				/* -n- */
				sign = -1;
				had_sign = true;

				if (len > 1) {
					/* Reject additional sign */
					if (data[1] == '-' || data[1] == '+')
						return CSS_INVALID;

					/* -n-b */
					b = css__number_from_string(
						(const uint8_t *) data + 1,
						len - 1,
						true,
						&consumed);
					if (consumed != len - 1)
						return CSS_INVALID;

					had_b = true;
				}
			}
		} else {
			/* 2n */
			a = css__number_from_lwc_string(token->idata,
					true, &consumed);
			if (consumed == 0 || (data[consumed] != 'n' &&
					data[consumed] != 'N'))
				return CSS_INVALID;

			if (len - (++consumed) > 0) {
				if (data[consumed] != '-')
					return CSS_INVALID;

				/* 2n- */
				sign = -1;
				had_sign = true;

				if (len - (++consumed) > 0) {
					size_t bstart;

					/* Reject additional sign */
					if (data[consumed] == '-' ||
							data[consumed] == '+')
						return CSS_INVALID;

					/* 2n-b */
					bstart = consumed;

					b = css__number_from_string(
						(const uint8_t *) data + bstart,
						len - bstart,
						true,
						&consumed);
					if (consumed != len - bstart)
						return CSS_INVALID;

					had_b = true;
				}
			}
		}

		if (had_b == false) {
			consumeWhitespace(vector, ctx);

			/* Look for optional b : [ [ CHAR ws ]? NUMBER ws ]? */
			token = parserutils_vector_peek(vector, *ctx);

			if (had_sign == false && token != NULL &&
					(tokenIsChar(token, '-') ||
					tokenIsChar(token, '+'))) {
				parserutils_vector_iterate(vector, ctx);

				had_sign = true;

				if (tokenIsChar(token, '-'))
					sign = -1;

				consumeWhitespace(vector, ctx);

				token = parserutils_vector_peek(vector, *ctx);
			}

			/* Expect NUMBER */
			if (token != NULL && token->type == CSS_TOKEN_NUMBER) {
				parserutils_vector_iterate(vector, ctx);

				/* If we've already seen a sign, ensure one
				 * does not occur at the start of this token
				 */
				if (had_sign && lwc_string_length(
						token->idata) > 0) {
					data = lwc_string_data(token->idata);

					if (data[0] == '-' || data[0] == '+')
						return CSS_INVALID;
				}

				b = css__number_from_lwc_string(token->idata,
						true, &consumed);
				if (consumed != lwc_string_length(token->idata))
					return CSS_INVALID;
			}
		}

		value->nth.a = FIXTOINT(a);
		value->nth.b = FIXTOINT(b) * sign;
	}

	consumeWhitespace(vector, ctx);

	return CSS_OK;
}

/**
 * Is this pseudo name one the web platform defines but this engine can never
 * match?  Selectors from CSS Scoping (`:host`, `:host()`, `:host-context()`,
 * `::slotted()`, `::part()`) are VALID everywhere -- a browser parses them and
 * simply never matches them outside a shadow tree, which for an engine with no
 * shadow DOM means never.  Selectors 4 additionally requires that unknown
 * `-webkit-` prefixed pseudo-elements be treated as valid-but-matching-nothing
 * (the carve-out exists because dropping the whole rule broke the web); the
 * other vendor prefixes get the same treatment here for the same reason.
 * A short list of standardised UI states the engine has no notion of rounds it
 * out.
 *
 * Rejecting these at parse time discarded the ENTIRE rule, selector list and
 * all: Tailwind v4 declares a site's design tokens as one `:host,:root{...}`
 * rule, so olx.ua lost its whole palette and the masthead rendered unstyled.
 * The selection side needs no changes -- match_detail() already resolves an
 * unrecognised pseudo name to "no match".
 *
 * Truly unknown pseudos still invalidate the rule, as Selectors requires.
 */
static bool pseudoNeverMatches(lwc_string *name)
{
	static const char *never[] = {
		/* CSS Scoping: `::part()` is real (see parsePart), the
		 * rest of the shadow selectors are still textual rewrites
		 * done by the client before the sheet reaches us. */
		"host", "host-context", "slotted",
		/* `:defined` used to sit here on the theory that custom
		 * elements never upgrade. They do now, and ibm.com hides its
		 * masthead behind `c4d-masthead-container:not(:defined)`, so
		 * it is a real pseudo-class answered by the client
		 * (CSS_NODE_STATE_DEFINED). */
		/* UI states the engine does not have */
		"fullscreen", "modal", "picture-in-picture",
		"autofill",
		/* Pseudo-elements the engine cannot style */
		"selection", "marker", "backdrop",
		"file-selector-button", "target-text",
		"spelling-error", "grammar-error", "cue",
	};
	const char *data = lwc_string_data(name);
	size_t len = lwc_string_length(name);
	size_t i;

	/* Vendor-prefixed pseudo: `::-webkit-scrollbar` and kin */
	if (len > 1 && data[0] == '-')
		return true;

	for (i = 0; i < N_ELEMENTS(never); i++) {
		if (len == strlen(never[i]) &&
				strncasecmp(data, never[i], len) == 0)
			return true;
	}

	return false;
}

css_error parsePseudo(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, bool in_not, css_selector_detail *specific)
{
	static const struct
	{
		int index;
		css_selector_type type;
	} pseudo_lut[] = {
		{ FIRST_CHILD, CSS_SELECTOR_PSEUDO_CLASS },
		{ LINK, CSS_SELECTOR_PSEUDO_CLASS },
		{ VISITED, CSS_SELECTOR_PSEUDO_CLASS },
		{ HOVER, CSS_SELECTOR_PSEUDO_CLASS },
		{ ACTIVE, CSS_SELECTOR_PSEUDO_CLASS },
		{ FOCUS, CSS_SELECTOR_PSEUDO_CLASS },
		{ LANG, CSS_SELECTOR_PSEUDO_CLASS },
		{ LEFT, CSS_SELECTOR_PSEUDO_CLASS },
		{ RIGHT, CSS_SELECTOR_PSEUDO_CLASS },
		{ FIRST, CSS_SELECTOR_PSEUDO_CLASS },
		{ ROOT, CSS_SELECTOR_PSEUDO_CLASS },
		{ NTH_CHILD, CSS_SELECTOR_PSEUDO_CLASS },
		{ NTH_LAST_CHILD, CSS_SELECTOR_PSEUDO_CLASS },
		{ NTH_OF_TYPE, CSS_SELECTOR_PSEUDO_CLASS },
		{ NTH_LAST_OF_TYPE, CSS_SELECTOR_PSEUDO_CLASS },
		{ LAST_CHILD, CSS_SELECTOR_PSEUDO_CLASS },
		{ FIRST_OF_TYPE, CSS_SELECTOR_PSEUDO_CLASS },
		{ LAST_OF_TYPE, CSS_SELECTOR_PSEUDO_CLASS },
		{ ONLY_CHILD, CSS_SELECTOR_PSEUDO_CLASS },
		{ ONLY_OF_TYPE, CSS_SELECTOR_PSEUDO_CLASS },
		{ EMPTY, CSS_SELECTOR_PSEUDO_CLASS },
		{ TARGET, CSS_SELECTOR_PSEUDO_CLASS },
		{ ENABLED, CSS_SELECTOR_PSEUDO_CLASS },
		{ DISABLED, CSS_SELECTOR_PSEUDO_CLASS },
		{ CHECKED, CSS_SELECTOR_PSEUDO_CLASS },
		{ NOT, CSS_SELECTOR_PSEUDO_CLASS },
		{ IS, CSS_SELECTOR_PSEUDO_CLASS },
		{ WHERE, CSS_SELECTOR_PSEUDO_CLASS },
		{ MATCHES, CSS_SELECTOR_PSEUDO_CLASS },
		{ ANY, CSS_SELECTOR_PSEUDO_CLASS },
		{ HAS, CSS_SELECTOR_PSEUDO_CLASS },

		{ ANY_LINK, CSS_SELECTOR_PSEUDO_CLASS },
		{ SCOPE, CSS_SELECTOR_PSEUDO_CLASS },
		{ DEFAULT, CSS_SELECTOR_PSEUDO_CLASS },
		{ INDETERMINATE, CSS_SELECTOR_PSEUDO_CLASS },
		{ PLACEHOLDER_SHOWN, CSS_SELECTOR_PSEUDO_CLASS },
		{ REQUIRED, CSS_SELECTOR_PSEUDO_CLASS },
		{ OPTIONAL, CSS_SELECTOR_PSEUDO_CLASS },
		{ READ_ONLY, CSS_SELECTOR_PSEUDO_CLASS },
		{ READ_WRITE, CSS_SELECTOR_PSEUDO_CLASS },
		{ VALID, CSS_SELECTOR_PSEUDO_CLASS },
		{ INVALID, CSS_SELECTOR_PSEUDO_CLASS },
		{ IN_RANGE, CSS_SELECTOR_PSEUDO_CLASS },
		{ OUT_OF_RANGE, CSS_SELECTOR_PSEUDO_CLASS },
		{ USER_VALID, CSS_SELECTOR_PSEUDO_CLASS },
		{ USER_INVALID, CSS_SELECTOR_PSEUDO_CLASS },
		{ OPEN, CSS_SELECTOR_PSEUDO_CLASS },
		{ FOCUS_WITHIN, CSS_SELECTOR_PSEUDO_CLASS },
		{ FOCUS_VISIBLE, CSS_SELECTOR_PSEUDO_CLASS },
		{ DIR, CSS_SELECTOR_PSEUDO_CLASS },
		{ DEFINED, CSS_SELECTOR_PSEUDO_CLASS },
		{ POPOVER_OPEN, CSS_SELECTOR_PSEUDO_CLASS },

		{ FIRST_LINE, CSS_SELECTOR_PSEUDO_ELEMENT },
		{ FIRST_LETTER, CSS_SELECTOR_PSEUDO_ELEMENT },
		{ BEFORE, CSS_SELECTOR_PSEUDO_ELEMENT },
		{ AFTER, CSS_SELECTOR_PSEUDO_ELEMENT },
		{ PLACEHOLDER, CSS_SELECTOR_PSEUDO_ELEMENT }
	};
	css_selector_detail_value detail_value;
	css_selector_detail_value_type value_type =
			CSS_SELECTOR_DETAIL_VALUE_STRING;
	css_qname qname;
	const css_token *token;
	bool match = false, require_element = false, negate = false;
	uint32_t lut_idx;
	css_selector_type type = CSS_SELECTOR_PSEUDO_CLASS;/* GCC's braindead */
	css_error error;

	/* pseudo    -> ':' ':'? [ IDENT | FUNCTION ws any1 ws ')' ] */

	detail_value.string = NULL;

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || tokenIsChar(token, ':') == false)
		return CSS_INVALID;

	/* Optional second colon before pseudo element names */
	token = parserutils_vector_iterate(vector, ctx);
	if (token != NULL && tokenIsChar(token, ':')) {
		/* If present, we require a pseudo element */
		require_element = true;

		/* Consume subsequent token */
		token = parserutils_vector_iterate(vector, ctx);
	}

	/* Expect IDENT or FUNCTION */
	if (token == NULL || (token->type != CSS_TOKEN_IDENT &&
			token->type != CSS_TOKEN_FUNCTION))
		return CSS_INVALID;

	qname.ns = NULL;
	qname.name = token->idata;

	/* Search lut for selector type */
	for (lut_idx = 0; lut_idx < N_ELEMENTS(pseudo_lut); lut_idx++) {
		if ((lwc_string_caseless_isequal(qname.name,
				c->strings[pseudo_lut[lut_idx].index],
				&match) == lwc_error_ok) && match) {
			type = pseudo_lut[lut_idx].type;

			/* Pseudo names are ASCII case-insensitive, but
			 * selection compares the interned name by POINTER,
			 * so the detail has to carry the canonical string
			 * rather than whatever case the author wrote.
			 * `:HOVER` used to reach match_detail() as a name
			 * equal to none of the ones it tests, and so matched
			 * nothing at all. */
			qname.name = c->strings[pseudo_lut[lut_idx].index];
			break;
		}
	}

	/* Not found: valid-but-never-matching, or invalid */
	if (lut_idx == N_ELEMENTS(pseudo_lut)) {
		if (pseudoNeverMatches(qname.name) == false)
			return CSS_INVALID;

		/* Answering an @supports selector() test: a pseudo the engine
		 * keeps only to swallow the selector is not support. */
		if (c->selector_test)
			return CSS_INVALID;

		/* Skip any functional arguments: `:host(.foo)`,
		 * `::part(label)`.  The name alone identifies the detail; the
		 * argument cannot make an unmatchable selector match. */
		if (token->type == CSS_TOKEN_FUNCTION) {
			int depth = 1;

			while (depth > 0) {
				token = parserutils_vector_iterate(vector,
						ctx);
				if (token == NULL)
					return CSS_INVALID;

				if (token->type == CSS_TOKEN_FUNCTION ||
						tokenIsChar(token, '('))
					depth++;
				else if (tokenIsChar(token, ')'))
					depth--;
			}
		}

		return css__stylesheet_selector_detail_init(c->sheet,
				require_element ?
					CSS_SELECTOR_PSEUDO_ELEMENT :
					CSS_SELECTOR_PSEUDO_CLASS,
				&qname, detail_value,
				CSS_SELECTOR_DETAIL_VALUE_STRING,
				negate, specific);
	}

	/* Required a pseudo element, but didn't find one: invalid */
	if (require_element && type != CSS_SELECTOR_PSEUDO_ELEMENT)
		return CSS_INVALID;

	/* :not() and pseudo elements are not permitted in :not(). Neither is
	 * a selector list, whose ownership is tied to the detail reaching a
	 * selector -- which the :not() path does not do. */
	if (in_not && (type == CSS_SELECTOR_PSEUDO_ELEMENT ||
			pseudo_lut[lut_idx].index == NOT ||
			pseudo_lut[lut_idx].index == IS ||
			pseudo_lut[lut_idx].index == WHERE ||
			pseudo_lut[lut_idx].index == MATCHES ||
			pseudo_lut[lut_idx].index == ANY ||
			pseudo_lut[lut_idx].index == HAS))
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_FUNCTION) {
		int fun_type = pseudo_lut[lut_idx].index;

		consumeWhitespace(vector, ctx);

		if (fun_type == LANG || fun_type == DIR) {
			/* IDENT */
			token = parserutils_vector_iterate(vector, ctx);
			if (token == NULL || token->type != CSS_TOKEN_IDENT)
				return CSS_INVALID;

			detail_value.string = token->idata;
			value_type = CSS_SELECTOR_DETAIL_VALUE_STRING;

			consumeWhitespace(vector, ctx);
		} else if (fun_type == IS || fun_type == WHERE ||
				fun_type == MATCHES || fun_type == ANY) {
			/* selector_list */
			css_selector_list *list = NULL;

			error = parseSelectorFnArg(c, vector, ctx, true,
					false, &list);
			if (error != CSS_OK)
				return error;

			/* `:where()` is `:is()` with its specificity
			 * forgotten (Selectors 4 17.2). */
			if (fun_type == WHERE)
				list->specificity = 0;

			detail_value.selectors = list;
			value_type = CSS_SELECTOR_DETAIL_VALUE_SELECTORS;
		} else if (fun_type == HAS) {
			/* relative_selector_list
			 *
			 * Each alternative may open with a combinator, which
			 * relates it to the element under test rather than to
			 * a preceding compound: `:has(> .a)`, `:has(+ .b)`.
			 * With none, the relation is "descendant".
			 *
			 * `:has()` inside `:has()` is invalid (Selectors 4
			 * 4.5); so is `:has()` inside a pseudo the engine
			 * cannot resolve, but that is already the case for
			 * everything the `never matches` list swallows. */
			css_selector_list *list = NULL;

			if (c->sel_has_depth > 0)
				return CSS_INVALID;

			c->sel_has_depth++;
			error = parseSelectorFnArg(c, vector, ctx, true,
					true, &list);
			c->sel_has_depth--;
			if (error != CSS_OK)
				return error;

			/* An argument list that came out empty -- every
			 * alternative used something unimplemented -- can
			 * never match, and `:has()` is not forgiving about
			 * that: keeping it as "matches nothing" is right,
			 * and match_has() gives exactly that. */

			/* Name it from the propstrings rather than from the
			 * token, so that `:HAS()` is still the pointer the
			 * matcher compares against. */
			qname.ns = NULL;
			qname.name = c->strings[HAS];

			detail_value.selectors = list;
			value_type = CSS_SELECTOR_DETAIL_VALUE_SELECTORS;
		} else if (fun_type == NTH_CHILD ||
				fun_type == NTH_LAST_CHILD ||
				fun_type == NTH_OF_TYPE ||
				fun_type == NTH_LAST_OF_TYPE) {
			/* an + b */
			error = parseNth(c, vector, ctx, &detail_value);
			if (error != CSS_OK)
				return error;

			value_type = CSS_SELECTOR_DETAIL_VALUE_NTH;
		} else if (fun_type == NOT) {
			/* type_selector | specific | selector_list
			 *
			 * A single simple selector keeps the original
			 * representation -- a negated detail of its own type,
			 * which the matcher and the selector hash both have
			 * paths for. Anything longer becomes a selector list:
			 * `body:not(.a.b):not(.c.d)` guards are in front of
			 * most of cnn.com's layout rules, and dropping those
			 * rules loses the whole page. */
			int32_t not_start = *ctx;
			bool simple = false;

			token = parserutils_vector_peek(vector, *ctx);
			if (token == NULL)
				return CSS_INVALID;

			if (token->type == CSS_TOKEN_IDENT ||
					tokenIsChar(token, '*') ||
					tokenIsChar(token, '|')) {
				/* Have type selector */
				error = parseTypeSelector(c, vector, ctx,
						&qname);
				if (error == CSS_OK) {
					type = CSS_SELECTOR_ELEMENT;

					/* Ensure lwc insensitive string is
					 * available for element names */
					if (qname.name->insensitive == NULL &&
							lwc__intern_caseless_string(
							qname.name) != lwc_error_ok)
						return CSS_NOMEM;

					detail_value.string = NULL;
					value_type =
						CSS_SELECTOR_DETAIL_VALUE_STRING;
					simple = true;
				}
			} else {
				/* specific */
				css_selector_detail det;

				error = parseSpecific(c, vector, ctx, true,
						&det);
				if (error == CSS_OK) {
					qname = det.qname;
					type = det.type;
					detail_value = det.value;
					value_type = det.value_type;
					simple = true;
				}
			}

			if (error != CSS_OK && error != CSS_INVALID)
				return error;

			negate = true;

			if (simple) {
				consumeWhitespace(vector, ctx);
				token = parserutils_vector_peek(vector, *ctx);
				simple = token != NULL &&
						tokenIsChar(token, ')');
			}

			if (simple == false) {
				/* Not one simple selector after all */
				css_selector_list *list = NULL;

				*ctx = not_start;

				/* Unlike `:is()`, `:not()` is not forgiving:
				 * an argument the engine cannot parse must
				 * invalidate the selector rather than be
				 * quietly ignored, which would turn the guard
				 * inside out and apply the rule everywhere. */
				error = parseSelectorFnArg(c, vector, ctx,
						false, false, &list);
				if (error != CSS_OK)
					return error;

				/* `:not()` takes a complex-selector-list, and
				 * a pseudo-ELEMENT is not one -- Chrome drops
				 * `E:not(:first-line)` and `E:not(::before)`
				 * whole. parsePseudo() enforces that for the
				 * single-selector path through its in_not
				 * flag, but this fallback (which exists so a
				 * COMPOUND argument like `:not(.a.b)` parses)
				 * goes through the general selector parser,
				 * which has no idea it is inside a :not().
				 * Without this the rule survived and applied
				 * where the author excluded it. */
				if (list != NULL) {
					uint32_t si;

					for (si = 0; si < list->n_selectors;
							si++) {
						const css_selector *sel =
							list->selectors[si];

						for (; sel != NULL;
								sel = sel->combinator) {
							const css_selector_detail *d =
								&sel->data;

							for (;; d++) {
								if (d->type == CSS_SELECTOR_PSEUDO_ELEMENT)
									return CSS_INVALID;
								if (d->next == 0)
									break;
							}
						}
					}
				}

				type = CSS_SELECTOR_PSEUDO_CLASS;
				qname.ns = NULL;
				qname.name = c->strings[NOT];
				detail_value.selectors = list;
				value_type =
					CSS_SELECTOR_DETAIL_VALUE_SELECTORS;
			}
		}

		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || tokenIsChar(token, ')') == false)
			return CSS_INVALID;
	}

	return css__stylesheet_selector_detail_init(c->sheet,
			type, &qname, detail_value, value_type,
			negate, specific);
}

css_error parseSpecific(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		bool in_not, css_selector_detail *specific)
{
	css_error error;
	const css_token *token;

	/* specific  -> [ HASH | class | attrib | pseudo ] */

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_HASH) {
		css_qname qname;
		css_selector_detail_value detail_value;

		detail_value.string = NULL;

		qname.ns = NULL;
		qname.name = token->idata;

		/* Ensure lwc insensitive string is available for id names */
		if (qname.name->insensitive == NULL &&
				lwc__intern_caseless_string(
				qname.name) != lwc_error_ok)
			return CSS_NOMEM;

		error = css__stylesheet_selector_detail_init(c->sheet,
				CSS_SELECTOR_ID, &qname, detail_value,
				CSS_SELECTOR_DETAIL_VALUE_STRING, false,
				specific);
		if (error != CSS_OK)
			return error;

		parserutils_vector_iterate(vector, ctx);
	} else if (tokenIsChar(token, '.')) {
		error = parseClass(c, vector, ctx, specific);
		if (error != CSS_OK)
			return error;
	} else if (tokenIsChar(token, '[')) {
		error = parseAttrib(c, vector, ctx, specific);
		if (error != CSS_OK)
			return error;
	} else if (tokenIsChar(token, ':')) {
		error = parsePseudo(c, vector, ctx, in_not, specific);
		if (error != CSS_OK)
			return error;
	} else {
		return CSS_INVALID;
	}

	return CSS_OK;
}

css_error parseAppendSpecific(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector **parent)
{
	css_error error;
	css_selector_detail specific;

	error = parseSpecific(c, vector, ctx, false, &specific);
	if (error != CSS_OK)
		return error;

	return css__stylesheet_selector_append_specific(c->sheet, parent,
			&specific);
}

/**
 * Do the tokens at \a ctx open a `::part(` step?
 *
 * `::part()` reads like a specific -- no whitespace separates it from the
 * compound to its left -- but it is a combinator: what follows it is matched
 * against an element in another tree. Both parseSelectorSpecifics(), which
 * would otherwise swallow it, and parseSelector(), which has to act on it,
 * need to recognise it without consuming anything.
 */
static bool isPart(css_language *c, const parserutils_vector *vector,
		int32_t ctx)
{
	const css_token *token;
	bool match = false;

	token = parserutils_vector_peek(vector, ctx);
	if (token == NULL || tokenIsChar(token, ':') == false)
		return false;

	token = parserutils_vector_peek(vector, ctx + 1);
	if (token == NULL || tokenIsChar(token, ':') == false)
		return false;

	token = parserutils_vector_peek(vector, ctx + 2);
	if (token == NULL || token->type != CSS_TOKEN_FUNCTION)
		return false;

	return lwc_string_caseless_isequal(token->idata, c->strings[PART],
			&match) == lwc_error_ok && match;
}

/**
 * Parse a `::part( <ident>+ )` step and the specifics that follow it.
 *
 * The result is a fresh compound whose subject is an element of a shadow
 * tree: universal, plus one PSEUDO_PART detail per name in the argument
 * (`part` is a token list, so `::part(a b)` requires both). Trailing
 * pseudo-classes -- `::part(x):hover` -- belong to that element and so are
 * parsed straight onto it.
 *
 * The caller joins it to the preceding compound with CSS_COMBINATOR_PART,
 * which is what makes the left-hand side match the shadow host.
 */
static css_error parsePart(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_selector **result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_selector *selector = NULL;
	css_qname qname;
	unsigned int names = 0;
	css_error error;

	/* ':' ':' FUNCTION -- isPart() has already vouched for all three */
	parserutils_vector_iterate(vector, ctx);
	parserutils_vector_iterate(vector, ctx);
	parserutils_vector_iterate(vector, ctx);

	qname.ns = (c->default_namespace == NULL) ?
			c->strings[UNIVERSAL] : c->default_namespace;
	qname.name = c->strings[UNIVERSAL];

	error = css__stylesheet_selector_create(c->sheet, &qname, &selector);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	for (;;) {
		css_selector_detail detail;
		css_selector_detail_value nothing;
		css_qname part;

		nothing.string = NULL;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL) {
			error = CSS_INVALID;
			goto fail;
		}

		if (tokenIsChar(token, ')')) {
			/* `::part()` with no name matches nothing, which is
			 * not the same as matching everything: reject it. */
			if (names == 0) {
				error = CSS_INVALID;
				goto fail;
			}
			break;
		}

		if (token->type != CSS_TOKEN_IDENT) {
			error = CSS_INVALID;
			goto fail;
		}

		part.ns = NULL;
		part.name = token->idata;

		error = css__stylesheet_selector_detail_init(c->sheet,
				CSS_SELECTOR_PSEUDO_PART, &part, nothing,
				CSS_SELECTOR_DETAIL_VALUE_STRING,
				false, &detail);
		if (error != CSS_OK)
			goto fail;

		error = css__stylesheet_selector_append_specific(c->sheet,
				&selector, &detail);
		if (error != CSS_OK)
			goto fail;

		names++;
	}

	error = parseSelectorSpecifics(c, vector, ctx, &selector);
	if (error != CSS_OK)
		goto fail;

	*result = selector;

	return CSS_OK;

fail:
	css__stylesheet_selector_destroy(c->sheet, selector);
	*ctx = orig_ctx;
	return error;
}

css_error parseSelectorSpecifics(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector **parent)
{
	css_error error;
	const css_token *token;

	/* specifics -> specific* */
	while ((token = parserutils_vector_peek(vector, *ctx)) != NULL &&
			token->type != CSS_TOKEN_S &&
			tokenIsChar(token, '+') == false &&
			tokenIsChar(token, '>') == false &&
			tokenIsChar(token, '~') == false &&
			tokenIsChar(token, ',') == false &&
			isPart(c, vector, *ctx) == false &&
			!(c->sel_fn_depth > 0 && tokenIsChar(token, ')'))) {
		error = parseAppendSpecific(c, vector, ctx, parent);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

css_error parseTypeSelector(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_qname *qname)
{
	const css_token *token;
	css_error error;
	lwc_string *prefix = NULL;

	/* type_selector    -> namespace_prefix? element_name
	 * namespace_prefix -> [ IDENT | '*' ]? '|'
	 * element_name	    -> IDENT | '*'
	 */

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (tokenIsChar(token, '|') == false) {
		prefix = token->idata;

		parserutils_vector_iterate(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
	}

	if (token != NULL && tokenIsChar(token, '|')) {
		/* Have namespace prefix */
		parserutils_vector_iterate(vector, ctx);

		/* Expect element_name */
		token = parserutils_vector_iterate(vector, ctx);

		if (token == NULL || (token->type != CSS_TOKEN_IDENT &&
				tokenIsChar(token, '*') == false)) {
			return CSS_INVALID;
		}

		error = lookupNamespace(c, prefix, &qname->ns);
		if (error != CSS_OK)
			return error;

		qname->name = token->idata;
	} else {
		/* No namespace prefix */
		if (c->default_namespace == NULL) {
			qname->ns = c->strings[UNIVERSAL];
		} else {
			qname->ns = c->default_namespace;
		}

		qname->name = prefix;
	}

	/* Ensure lwc insensitive string is available for element names */
	if (qname->name->insensitive == NULL &&
			lwc__intern_caseless_string(
			qname->name) != lwc_error_ok)
		return CSS_NOMEM;

	return CSS_OK;
}

css_error parseSimpleSelector(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector **result)
{
	int32_t orig_ctx = *ctx;
	css_error error;
	const css_token *token;
	css_selector *selector;
	css_qname qname;

	/* simple_selector  -> type_selector specifics
	 *		    -> specific specifics
	 */

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (isPart(c, vector, *ctx)) {
		/* A selector may open with `::part()`, in which case the host
		 * it reaches through is unconstrained. Return the implied
		 * universal compound and let parseSelector() take the step:
		 * going through the specific path instead would hand the
		 * `::part(` to parsePseudo, which cannot make a combinator. */
		if (c->default_namespace == NULL)
			qname.ns = c->strings[UNIVERSAL];
		else
			qname.ns = c->default_namespace;

		qname.name = c->strings[UNIVERSAL];

		error = css__stylesheet_selector_create(c->sheet,
				&qname, &selector);
		if (error != CSS_OK)
			return error;

		*result = selector;

		return CSS_OK;
	}

	if (token->type == CSS_TOKEN_IDENT || tokenIsChar(token, '*') ||
			tokenIsChar(token, '|')) {
		/* Have type selector */
		error = parseTypeSelector(c, vector, ctx, &qname);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		error = css__stylesheet_selector_create(c->sheet,
				&qname, &selector);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
	} else {
		/* Universal selector */
		if (c->default_namespace == NULL)
			qname.ns = c->strings[UNIVERSAL];
		else
			qname.ns = c->default_namespace;

		qname.name = c->strings[UNIVERSAL];

		error = css__stylesheet_selector_create(c->sheet,
				&qname, &selector);
		if (error != CSS_OK)
			return error;

		/* Ensure we have at least one specific selector */
		error = parseAppendSpecific(c, vector, ctx, &selector);
		if (error != CSS_OK) {
			css__stylesheet_selector_destroy(c->sheet, selector);
			return error;
		}
	}

	error = parseSelectorSpecifics(c, vector, ctx, &selector);
	if (error != CSS_OK) {
		css__stylesheet_selector_destroy(c->sheet, selector);
		return error;
	}

	*result = selector;

	return CSS_OK;
}

css_error parseCombinator(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_combinator *result)
{
	const css_token *token;
	css_combinator comb = CSS_COMBINATOR_NONE;

	/* combinator	   -> ws '+' ws | ws '>' ws | ws '~' ws | ws1 */

	UNUSED(c);

	while ((token = parserutils_vector_peek(vector, *ctx)) != NULL) {
		if (tokenIsChar(token, '+'))
			comb = CSS_COMBINATOR_SIBLING;
		else if (tokenIsChar(token, '>'))
			comb = CSS_COMBINATOR_PARENT;
		else if (tokenIsChar(token, '~'))
			comb = CSS_COMBINATOR_GENERIC_SIBLING;
		else if (token->type == CSS_TOKEN_S)
			comb = CSS_COMBINATOR_ANCESTOR;
		else
			break;

		parserutils_vector_iterate(vector, ctx);

		/* If we've seen a '+', '>', or '~', we're done. */
		if (comb != CSS_COMBINATOR_ANCESTOR)
			break;
	}

	/* No valid combinator found */
	if (comb == CSS_COMBINATOR_NONE)
		return CSS_INVALID;

	/* Consume any trailing whitespace */
	consumeWhitespace(vector, ctx);

	*result = comb;

	return CSS_OK;
}

css_error parseSelector(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_selector **result)
{
	css_error error;
	const css_token *token = NULL;
	css_selector *selector = NULL;

	/* selector -> simple_selector [ combinator simple_selector ]* ws
	 *
	 * Note, however, that, as combinator can be wholly whitespace,
	 * there's an ambiguity as to whether "ws" has been reached. We
	 * resolve this by attempting to extract a combinator, then
	 * recovering when we detect that we've reached the end of the
	 * selector.
	 */

	error = parseSimpleSelector(c, vector, ctx, &selector);
	if (error != CSS_OK)
		return error;
	*result = selector;

	while ((token = parserutils_vector_peek(vector, *ctx)) != NULL &&
			tokenIsChar(token, ',') == false &&
			!(c->sel_fn_depth > 0 && tokenIsChar(token, ')'))) {
		css_combinator comb = CSS_COMBINATOR_NONE;
		css_selector *other = NULL;

		/* `::part()` binds tighter than any combinator -- it sits
		 * flush against the compound it applies to -- so it is taken
		 * before one is looked for. */
		if (isPart(c, vector, *ctx)) {
			error = parsePart(c, vector, ctx, &other);
			if (error != CSS_OK)
				return error;

			*result = other;

			error = css__stylesheet_selector_combine(c->sheet,
					CSS_COMBINATOR_PART, selector, other);
			if (error != CSS_OK) {
				css__stylesheet_selector_destroy(c->sheet,
						selector);
				return error;
			}

			selector = other;
			continue;
		}

		error = parseCombinator(c, vector, ctx, &comb);
		if (error != CSS_OK)
			return error;

		/* In the case of "html , body { ... }", the whitespace after
		 * "html" and "body" will be considered an ancestor combinator.
		 * This clearly is not the case, however. Therefore, as a
		 * special case, if we've got an ancestor combinator and there
		 * are no further tokens, or if the next token is a comma,
		 * we ignore the supposed combinator and continue. */
		if (comb == CSS_COMBINATOR_ANCESTOR &&
				((token = parserutils_vector_peek(vector,
					*ctx)) == NULL ||
				tokenIsChar(token, ',') ||
				(c->sel_fn_depth > 0 &&
					tokenIsChar(token, ')'))))
			continue;

		error = parseSimpleSelector(c, vector, ctx, &other);
		if (error != CSS_OK)
			return error;

		*result = other;

		error = css__stylesheet_selector_combine(c->sheet,
				comb, selector, other);
		if (error != CSS_OK) {
			css__stylesheet_selector_destroy(c->sheet, selector);
			return error;
		}

		selector = other;
	}

	return CSS_OK;
}

css_error parseSelectorList(css_language *c, const parserutils_vector *vector,
		css_rule *rule)
{
	css_error error;
	const css_token *token = NULL;
	css_selector *selector = NULL;
	int32_t ctx = 0;

	/* Strip any leading whitespace (can happen if in nested block) */
	consumeWhitespace(vector, &ctx);

	/* selector_list   -> selector [ ',' ws selector ]* */

	error = parseSelector(c, vector, &ctx, &selector);
	if (error != CSS_OK) {
		if (selector != NULL)
			css__stylesheet_selector_destroy(c->sheet, selector);
		return error;
	}

	assert(selector != NULL);

	error = css__stylesheet_rule_add_selector(c->sheet, rule, selector);
	if (error != CSS_OK) {
		css__stylesheet_selector_destroy(c->sheet, selector);
		return error;
	}

	while (parserutils_vector_peek(vector, ctx) != NULL) {
		token = parserutils_vector_iterate(vector, &ctx);
		if (tokenIsChar(token, ',') == false)
			return CSS_INVALID;

		consumeWhitespace(vector, &ctx);

		selector = NULL;

		error = parseSelector(c, vector, &ctx, &selector);
		if (error != CSS_OK) {
			if (selector != NULL) {
				css__stylesheet_selector_destroy(c->sheet,
						selector);
			}
			return error;
		}

		assert(selector != NULL);

		error = css__stylesheet_rule_add_selector(c->sheet, rule,
				selector);
		if (error != CSS_OK) {
			css__stylesheet_selector_destroy(c->sheet, selector);
			return error;
		}
	}

	return CSS_OK;
}

/**
 * Skip the rest of one alternative inside a selector function.
 *
 * Stops on the comma that starts the next alternative, or on the parenthesis
 * that closes the function; neither is consumed.
 */
static void skipSelectorAlternative(const parserutils_vector *vector,
		int32_t *ctx)
{
	const css_token *token;
	int depth = 0;

	while ((token = parserutils_vector_peek(vector, *ctx)) != NULL) {
		if (depth == 0 && (tokenIsChar(token, ',') ||
				tokenIsChar(token, ')')))
			return;

		if (token->type == CSS_TOKEN_FUNCTION || tokenIsChar(token, '('))
			depth++;
		else if (tokenIsChar(token, ')'))
			depth--;

		parserutils_vector_iterate(vector, ctx);
	}
}

/**
 * Parse the argument of `:is()` / `:where()`: a forgiving selector list.
 *
 * "Forgiving" is what makes these usable at all on real sites: a list is not
 * thrown away because one alternative uses something the engine does not
 * implement, so `:is(:has(a), .b)` still styles `.b`. The closing parenthesis
 * is left for the caller to consume.
 *
 * With \a relative set the list is a <relative-selector-list> -- the argument
 * of `:has()` -- so each alternative may open with a combinator saying how it
 * relates to the element under test. That combinator is recorded on the
 * chain's LEFTMOST selector, whose `comb` is otherwise unused (it has no
 * `combinator` link to describe): match_has() reads it back from there, and
 * every chain walker stops at a NULL `combinator` rather than at
 * CSS_COMBINATOR_NONE so that the extra value is harmless.
 *
 * \param c         Parsing context
 * \param vector    Token vector
 * \param ctx       Index of the first argument token, updated on exit
 * \param forgiving Drop an unparseable alternative rather than failing
 * \param relative  Accept a leading combinator on each alternative
 * \param result    Pointer to location to receive the list, owned by the sheet
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error parseSelectorFnArg(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, bool forgiving, bool relative,
		css_selector_list **result)
{
	css_selector_list *list = NULL;
	const css_token *token;
	css_error error;

	error = css__stylesheet_selector_list_create(c->sheet, &list);
	if (error != CSS_OK)
		return error;

	c->sel_fn_depth++;

	for (;;) {
		css_combinator rel = CSS_COMBINATOR_NONE;
		css_selector *selector = NULL;
		int32_t start = *ctx;

		consumeWhitespace(vector, ctx);

		if (relative) {
			token = parserutils_vector_peek(vector, *ctx);
			if (token != NULL) {
				if (tokenIsChar(token, '>'))
					rel = CSS_COMBINATOR_PARENT;
				else if (tokenIsChar(token, '+'))
					rel = CSS_COMBINATOR_SIBLING;
				else if (tokenIsChar(token, '~'))
					rel = CSS_COMBINATOR_GENERIC_SIBLING;

				if (rel != CSS_COMBINATOR_NONE) {
					parserutils_vector_iterate(vector, ctx);
					consumeWhitespace(vector, ctx);
				}
			}
		}

		error = parseSelector(c, vector, ctx, &selector);
		if (error != CSS_OK) {
			if (selector != NULL) {
				css__stylesheet_selector_destroy(c->sheet,
						selector);
			}

			if (error != CSS_INVALID || forgiving == false) {
				c->sel_fn_depth--;
				return error;
			}

			/* Drop just this alternative */
			*ctx = start;
			skipSelectorAlternative(vector, ctx);
		} else {
			if (rel != CSS_COMBINATOR_NONE) {
				css_selector *first = selector;

				while (first->combinator != NULL)
					first = first->combinator;

				first->data.comb = rel;
			}

			error = css__stylesheet_selector_list_append(c->sheet,
					list, selector);
			if (error != CSS_OK) {
				css__stylesheet_selector_destroy(c->sheet,
						selector);
				c->sel_fn_depth--;
				return error;
			}

			if (selector->specificity > list->specificity)
				list->specificity = selector->specificity;
		}

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, ',') == false)
			break;

		parserutils_vector_iterate(vector, ctx);
	}

	c->sel_fn_depth--;

	*result = list;

	return CSS_OK;
}

/******************************************************************************
 * Property parsing functions						      *
 ******************************************************************************/

/**
 * Measure the value of a declaration we are not going to parse.
 *
 * \param vector     Token vector
 * \param ctx        Index of the first value token
 * \param count      Updated to the number of value tokens, `!important`
 *                   and any trailing whitespace excluded
 * \param important  Updated to whether the declaration is important
 */
static void css__measure_raw_value(const parserutils_vector *vector,
		int32_t ctx, uint32_t *count, bool *important)
{
	int32_t end = ctx, last;

	while (parserutils_vector_peek(vector, end) != NULL)
		end++;

	*important = false;

	/* Trailing whitespace */
	while (end > ctx && ((const css_token *) parserutils_vector_peek(
			vector, end - 1))->type == CSS_TOKEN_S)
		end--;

	/* `! ws important` */
	last = end - 1;
	if (last > ctx) {
		const css_token *t = parserutils_vector_peek(vector, last);

		if (t != NULL && t->type == CSS_TOKEN_IDENT && t->idata != NULL &&
				lwc_string_length(t->idata) == 9 &&
				strncasecmp(lwc_string_data(t->idata),
					"important", 9) == 0) {
			int32_t bang = last - 1;

			while (bang > ctx &&
					((const css_token *) parserutils_vector_peek(
						vector, bang))->type ==
							CSS_TOKEN_S)
				bang--;

			if (bang >= ctx && tokenIsChar(parserutils_vector_peek(
					vector, bang), '!')) {
				*important = true;
				end = bang;

				while (end > ctx &&
						((const css_token *)
						parserutils_vector_peek(vector,
							end - 1))->type ==
								CSS_TOKEN_S)
					end--;
			}
		}
	}

	*count = (uint32_t) (end - ctx);
}

/**
 * Parse a custom property declaration (`--name: <tokens>`).
 *
 * The value is retained verbatim: it means nothing until var() substitutes
 * it somewhere.
 */
static css_error css__parse_custom_property(css_language *c,
		const css_token *property, const parserutils_vector *vector,
		int32_t *ctx, css_rule *rule)
{
	css_style *style = NULL;
	uint32_t count, index;
	bool important;
	css_error error;

	css__measure_raw_value(vector, *ctx, &count, &important);

	error = css__custom_blob_add(c->sheet, property->idata, 0, vector,
			*ctx, count, &index);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_create(c->sheet, &style);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_appendOPV(style, CSS_PROP_CUSTOM_DEF,
			important ? FLAG_IMPORTANT : 0, 0);
	if (error == CSS_OK)
		error = css__stylesheet_style_append(style, index);

	if (error != CSS_OK) {
		css__stylesheet_style_destroy(style);
		return error;
	}

	error = css__stylesheet_rule_append_style(c->sheet, rule, style);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(style);
		return error;
	}

	return CSS_OK;
}

/**
 * Parse a declaration whose value references var().
 *
 * \param prop  Property index (FIRST_PROP..LAST_PROP) being declared
 */
static css_error css__parse_pending_property(css_language *c, uint16_t prop,
		const parserutils_vector *vector, int32_t *ctx, css_rule *rule)
{
	css_style *style = NULL;
	uint32_t count, index;
	bool important;
	css_error error;

	css__measure_raw_value(vector, *ctx, &count, &important);

	error = css__custom_blob_add(c->sheet, NULL, prop, vector, *ctx,
			count, &index);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_create(c->sheet, &style);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_appendOPV(style, CSS_PROP_PENDING,
			important ? FLAG_IMPORTANT : 0, prop);
	if (error == CSS_OK)
		error = css__stylesheet_style_append(style, index);

	if (error != CSS_OK) {
		css__stylesheet_style_destroy(style);
		return error;
	}

	error = css__stylesheet_rule_append_style(c->sheet, rule, style);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(style);
		return error;
	}

	return CSS_OK;
}

css_error parseProperty(css_language *c, const css_token *property,
		const parserutils_vector *vector, int32_t *ctx, css_rule *rule)
{
	css_error error;
	css_prop_handler handler = NULL;
	int i = 0;
	uint8_t flags = 0;
	css_style *style = NULL;
	const css_token *token;

	/* A custom property (`--name`) has no grammar: keep its value as
	 * tokens for whatever var() eventually substitutes it into. */
	if (property->idata != NULL &&
			lwc_string_length(property->idata) > 2 &&
			strncmp(lwc_string_data(property->idata), "--", 2) == 0)
		return css__parse_custom_property(c, property, vector, ctx,
				rule);

	/* Find property index */
	/** \todo improve on this linear search */
	for (i = FIRST_PROP; i <= LAST_PROP; i++) {
		bool match = false;

		if (lwc_string_caseless_isequal(property->idata, c->strings[i],
				&match) == lwc_error_ok && match)
			break;
	}
	if (i == LAST_PROP + 1)
		return CSS_INVALID;

	/* CSS Animations 1, §3: a keyframe block ignores the animation
	 * longhands (an animation cannot redefine itself as it runs), and the
	 * `animation` shorthand with them. animation-timing-function is the
	 * one exception the spec makes, and it is not a property here. */
	if (rule != NULL && rule->type == CSS_RULE_KEYFRAME &&
			i >= ANIMATION && i <= ANIMATION_PLAY_STATE)
		return CSS_INVALID;

	/* A value that references var() cannot be parsed here: what it means
	 * depends on the element the declaration lands on. Keep the tokens
	 * and let the cascade substitute and parse them per element. */
	if (css__custom_value_has_var(vector, *ctx))
		return css__parse_pending_property(c, (uint16_t) i, vector,
				ctx, rule);

	/* Get handler */
	handler = property_handlers[i - FIRST_PROP];
	assert(handler != NULL);

	/* allocate style */
	error = css__stylesheet_style_create(c->sheet, &style);
	if (error != CSS_OK)
		return error;

	assert (style != NULL);

	/* Call the handler */
	error = handler(c, vector, ctx, style);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(style);
		return error;
	}

	/* Determine if this declaration is important or not */
	error = css__parse_important(c, vector, ctx, &flags);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(style);
		return error;
	}

	/* Ensure that we've exhausted all the input */
	consumeWhitespace(vector, ctx);
	token = parserutils_vector_iterate(vector, ctx);
	if (token != NULL) {
		/* Trailing junk, so discard declaration */
                css__stylesheet_style_destroy(style);
		return CSS_INVALID;
	}

	/* If it's important, then mark the style appropriately.
	 *
	 * Not inside a keyframe block: CSS Animations 1, §3 says `!important`
	 * there is ignored, and letting it through would put the declaration
	 * above the important author rules the animation is meant to lose to. */
	if (flags != 0 && (rule == NULL || rule->type != CSS_RULE_KEYFRAME))
		css__make_style_important(style);

	/* Append style to rule */
	error = css__stylesheet_rule_append_style(c->sheet, rule, style);
	if (error != CSS_OK) {
                css__stylesheet_style_destroy(style);
		return error;
	}

	/* Style owned or destroyed by stylesheet, so forget about it */

	return CSS_OK;
}

