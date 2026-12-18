/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2008 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include <assert.h>
#include <string.h>
#include <stdarg.h>

#include "stylesheet.h"
#include "customprop.h"
#include "bytecode/bytecode.h"
#include "parse/language.h"
#include "parse/mq.h"
#include "utils/parserutilserror.h"
#include "utils/utils.h"
#include "select/dispatch.h"
#include "select/font_face.h"

static css_error _add_selectors(css_stylesheet *sheet, css_rule *rule);
static css_error _remove_selectors(css_stylesheet *sheet, css_rule *rule);
static size_t _rule_size(const css_rule *rule);

/**
 * First child of a conditional group rule (@media, @supports)
 *
 * \param rule  Rule to inspect
 * \return First contained rule, or NULL if there are none or the rule is
 *         not a conditional group rule
 */
static inline css_rule *_rule_first_child(const css_rule *rule)
{
	if (rule->type == CSS_RULE_MEDIA)
		return ((const css_rule_media *) rule)->first_child;

	if (rule->type == CSS_RULE_SUPPORTS)
		return ((const css_rule_supports *) rule)->first_child;

	/* @keyframes is not a conditional group rule -- its children are
	 * keyframe blocks, not rulesets -- but it holds them in the same
	 * shape, and the walkers that only want to reach every rule may as
	 * well descend into it. */
	if (rule->type == CSS_RULE_KEYFRAMES)
		return ((const css_rule_keyframes *) rule)->first_child;

	return NULL;
}

/**
 * Add a string to a stylesheet's string vector.
 *
 * \param sheet The stylesheet to add string to.
 * \param string The string to add.
 * \param string_number Pointer to location to receive string number.
 * \return CSS_OK on success,
 *	   CSS_BADPARM on bad parameters,
 *	   CSS_NOMEM on memory exhaustion
 *
 * \post Ownership of \a string reference is passed to the stylesheet (even on failure)
 * \note The returned string number is guaranteed to be non-zero
 */
css_error css__stylesheet_string_add(css_stylesheet *sheet, lwc_string *string, uint32_t *string_number)
{
	uint32_t new_string_number; /* The string number count */

	/* search for the string in the existing vector */
	for (new_string_number = 0;
	     new_string_number < sheet->string_vector_c;
	     new_string_number++) {
		lwc_error res;
		bool isequal;
		res = lwc_string_isequal(string,
					 sheet->string_vector[new_string_number],
					 &isequal);

		if (res != lwc_error_ok) {
			lwc_string_unref(string);
			return css_error_from_lwc_error(res);
		}

		if (isequal) {
			lwc_string_unref(string);
			*string_number = (new_string_number + 1);
			return CSS_OK;
		}

	}

	/* string does not exist in current vector, add a new one */

	if (sheet->string_vector_c >= sheet->string_vector_l) {
		/* additional storage must be allocated to deal with
		 * this request.
		 */
		lwc_string **new_vector;
		uint32_t new_vector_len;

		new_vector_len = sheet->string_vector_l + 256;
		new_vector = realloc(sheet->string_vector,
				new_vector_len * sizeof(lwc_string *));

		if (new_vector == NULL) {
			lwc_string_unref(string);
			return CSS_NOMEM;
		}
		sheet->string_vector = new_vector;
		sheet->string_vector_l = new_vector_len;
	}

	sheet->string_vector_c++;
	sheet->string_vector[new_string_number] = string;
	*string_number = (new_string_number + 1);

	return CSS_OK;
}

/**
 * Get a string from a stylesheet's string vector.
 *
 * \param sheet The stylesheet to retrive string from.
 * \param string_number The string number to retrive.
 * \param string Pointer to location to receive string.
 * \return CSS_OK on success,
 *	   CSS_BADPARM on bad parameters,
 */
css_error css__stylesheet_string_get(css_stylesheet *sheet,
		uint32_t string_number, lwc_string **string)
{
	/* External string numbers = index into vector + 1 */
	string_number--;

	if (string_number > sheet->string_vector_c) {
		return CSS_BADPARM;
	}

	*string = sheet->string_vector[string_number];
	return CSS_OK;
}

/**
 * Create a stylesheet
 *
 * \param params      Stylesheet parameters
 * \param stylesheet  Pointer to location to receive stylesheet
 * \return CSS_OK on success,
 *	   CSS_BADPARM on bad parameters,
 *	   CSS_NOMEM on memory exhaustion
 */
css_error css_stylesheet_create(const css_stylesheet_params *params,
		css_stylesheet **stylesheet)
{
	css_parser_optparams optparams;
	css_error error;
	css_stylesheet *sheet;

	if (params == NULL || params->params_version !=
				CSS_STYLESHEET_PARAMS_VERSION_1 ||
			params->url == NULL || params->resolve == NULL ||
			stylesheet == NULL)
		return CSS_BADPARM;

	sheet = calloc(1, sizeof(css_stylesheet));
	if (sheet == NULL)
		return CSS_NOMEM;

	error = css__propstrings_get(&sheet->propstrings);
	if (error != CSS_OK) {
		free(sheet);
		return error;
	}

	sheet->inline_style = params->inline_style;

	{
		/* A charset that is only the referring document's encoding
		 * must lose to the sheet's own BOM/@charset; REFERRED does
		 * exactly that in css__charset_extract(). */
		css_charset_source cs_source = CSS_CHARSET_DEFAULT;
		if (params->charset != NULL)
			cs_source = params->charset_is_fallback ?
				CSS_CHARSET_REFERRED : CSS_CHARSET_DICTATED;

		if (params->inline_style) {
			error = css__parser_create_for_inline_style(
					params->charset, cs_source,
					&sheet->parser);
		} else {
			error = css__parser_create(params->charset, cs_source,
					&sheet->parser);
		}
	}

	if (error != CSS_OK) {
		css__propstrings_unref();
		free(sheet);
		return error;
	}

	sheet->quirks_allowed = params->allow_quirks;

	if (params->allow_quirks) {
		optparams.quirks = true;

		error = css__parser_setopt(sheet->parser, CSS_PARSER_QUIRKS,
				&optparams);
		if (error != CSS_OK) {
			css__parser_destroy(sheet->parser);
			css__propstrings_unref();
			free(sheet);
			return error;
		}
	}

	sheet->level = params->level;
	error = css__language_create(sheet, sheet->parser,
			&sheet->parser_frontend);
	if (error != CSS_OK) {
		css__parser_destroy(sheet->parser);
		css__propstrings_unref();
		free(sheet);
		return error;
	}

	error = css__selector_hash_create(&sheet->selectors);
	if (error != CSS_OK) {
		css__language_destroy(sheet->parser_frontend);
		css__parser_destroy(sheet->parser);
		css__propstrings_unref();
		free(sheet);
		return error;
	}

	sheet->url = strdup(params->url);
	if (sheet->url == NULL) {
		css__selector_hash_destroy(sheet->selectors);
		css__language_destroy(sheet->parser_frontend);
		css__parser_destroy(sheet->parser);
		css__propstrings_unref();
		free(sheet);
		return CSS_NOMEM;
	}

	if (params->title != NULL) {
		sheet->title = strdup(params->title);
		if (sheet->title == NULL) {
			free(sheet->url);
			css__selector_hash_destroy(sheet->selectors);
			css__language_destroy(sheet->parser_frontend);
			css__parser_destroy(sheet->parser);
			css__propstrings_unref();
			free(sheet);
			return CSS_NOMEM;
		}
	}

	sheet->resolve = params->resolve;
	sheet->resolve_pw = params->resolve_pw;

	sheet->import = params->import;
	sheet->import_pw = params->import_pw;

	sheet->color = params->color;
	sheet->color_pw = params->color_pw;

	sheet->font = params->font;
	sheet->font_pw = params->font_pw;

	sheet->size = sizeof(css_stylesheet) + strlen(sheet->url);
	if (sheet->title != NULL)
		sheet->size += strlen(sheet->title);

	*stylesheet = sheet;

	return CSS_OK;
}

/**
 * Destroy a stylesheet
 *
 * \param sheet	 The stylesheet to destroy
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_stylesheet_destroy(css_stylesheet *sheet)
{
	uint32_t index;
	css_rule *r, *s;

	if (sheet == NULL)
		return CSS_BADPARM;

	if (sheet->title != NULL)
		free(sheet->title);

	free(sheet->url);

	for (r = sheet->rule_list; r != NULL; r = s) {
		s = r->next;

		/* Detach from list */
		r->parent = NULL;
		r->prev = NULL;
		r->next = NULL;

		css__stylesheet_rule_destroy(sheet, r);
	}

	css__selector_hash_destroy(sheet->selectors);

	/* `:is()` / `:where()` arguments. They outlive the rules that
	 * referenced them because a detail is copied by value whenever its
	 * selector grows, so no single detail can own one. */
	while (sheet->selector_lists != NULL) {
		css_selector_list *list = sheet->selector_lists;
		uint32_t i;

		sheet->selector_lists = list->next;

		for (i = 0; i < list->n_selectors; i++)
			css__stylesheet_selector_destroy(sheet,
					list->selectors[i]);

		free(list->selectors);
		free(list);
	}

	/* These three may have been destroyed when parsing completed */
	if (sheet->parser_frontend != NULL)
		css__language_destroy(sheet->parser_frontend);

	if (sheet->parser != NULL)
		css__parser_destroy(sheet->parser);

	if (sheet->cached_style != NULL)
		css__stylesheet_style_destroy(sheet->cached_style);

	/* destroy retained custom property values */
	css__custom_blobs_destroy(sheet);

	/* destroy string vector */
	for (index = 0; index < sheet->string_vector_c; index++) {
		lwc_string_unref(sheet->string_vector[index]);
	}

	if (sheet->string_vector != NULL)
		free(sheet->string_vector);

	css__propstrings_unref();

	free(sheet);

	return CSS_OK;
}

/**
 * Append source data to a stylesheet
 *
 * \param sheet	 The stylesheet to append data to
 * \param data	 Pointer to data to append
 * \param len	 Length, in bytes, of data to append
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_stylesheet_append_data(css_stylesheet *sheet,
		const uint8_t *data, size_t len)
{
	if (sheet == NULL || data == NULL)
		return CSS_BADPARM;

	if (sheet->parser == NULL)
		return CSS_INVALID;

	return css__parser_parse_chunk(sheet->parser, data, len);
}

/**
 * Flag that the last of a stylesheet's data has been seen
 *
 * \param sheet	 The stylesheet in question
 * \return CSS_OK on success,
 *	   CSS_IMPORTS_PENDING if there are imports pending,
 *	   appropriate error otherwise
 */
css_error css_stylesheet_data_done(css_stylesheet *sheet)
{
	const css_rule *r;
	css_error error;

	if (sheet == NULL)
		return CSS_BADPARM;

	if (sheet->parser == NULL)
		return CSS_INVALID;

	error = css__parser_completed(sheet->parser);
	if (error != CSS_OK)
		return error;

	/* Destroy the parser, as it's no longer needed */
	css__language_destroy(sheet->parser_frontend);
	css__parser_destroy(sheet->parser);

	sheet->parser_frontend = NULL;
	sheet->parser = NULL;

	/* If we have a cached style, drop it as we're done parsing. */
	if (sheet->cached_style != NULL) {
		css__stylesheet_style_destroy(sheet->cached_style);
		sheet->cached_style = NULL;
	}

	/* Determine if there are any pending imports */
	for (r = sheet->rule_list; r != NULL; r = r->next) {
		const css_rule_import *i = (const css_rule_import *) r;

		if (r->type != CSS_RULE_UNKNOWN &&
				r->type != CSS_RULE_CHARSET &&
				r->type != CSS_RULE_IMPORT)
			break;

		if (r->type == CSS_RULE_IMPORT && i->sheet == NULL)
			return CSS_IMPORTS_PENDING;
	}

	return CSS_OK;
}

/**
 * Retrieve the next pending import for the parent stylesheet
 *
 * \param parent  Parent stylesheet
 * \param url	  Pointer to object to be populated with details of URL of
 *		  imported stylesheet (potentially relative)
 * \return CSS_OK on success,
 *	   CSS_INVALID if there are no pending imports remaining
 *
 * The client must resolve the absolute URL of the imported stylesheet,
 * using the parent's URL as the base. It must then fetch the imported
 * stylesheet, and parse it to completion, including fetching any stylesheets
 * it may import. The resultant sheet must then be registered with the
 * parent using css_stylesheet_register_import().
 *
 * The client must then call this function again, to determine if there
 * are any further imports for the parent stylesheet, and, if so,
 * process them as described above.
 *
 * If the client is unable to fetch an imported stylesheet, it must
 * register an empty stylesheet with the parent in its place.
 */
css_error css_stylesheet_next_pending_import(css_stylesheet *parent,
		lwc_string **url)
{
	const css_rule *r;

	if (parent == NULL || url == NULL)
		return CSS_BADPARM;

	for (r = parent->rule_list; r != NULL; r = r->next) {
		const css_rule_import *i = (const css_rule_import *) r;

		if (r->type != CSS_RULE_UNKNOWN &&
				r->type != CSS_RULE_CHARSET &&
				r->type != CSS_RULE_IMPORT)
			break;

		if (r->type == CSS_RULE_IMPORT && i->sheet == NULL) {
			*url = lwc_string_ref(i->url);

			return CSS_OK;
		}
	}

	return CSS_INVALID;
}

/**
 * Register an imported stylesheet with its parent
 *
 * \param parent  Parent stylesheet
 * \param import  Imported sheet
 * \return CSS_OK on success,
 *	   CSS_INVALID if there are no outstanding imports,
 *	   appropriate error otherwise.
 *
 * Ownership of the imported stylesheet is retained by the client.
 */
css_error css_stylesheet_register_import(css_stylesheet *parent,
		css_stylesheet *import)
{
	css_rule *r;

	if (parent == NULL || import == NULL)
		return CSS_BADPARM;

	for (r = parent->rule_list; r != NULL; r = r->next) {
		css_rule_import *i = (css_rule_import *) r;

		if (r->type != CSS_RULE_UNKNOWN &&
				r->type != CSS_RULE_CHARSET &&
				r->type != CSS_RULE_IMPORT)
			break;

		if (r->type == CSS_RULE_IMPORT && i->sheet == NULL) {
			i->sheet = import;

			return CSS_OK;
		}
	}

	return CSS_INVALID;
}

/**
 * Replace the sheet registered against a numbered @import rule
 *
 * \param parent  Parent stylesheet
 * \param index   Index of the import rule, counting import rules from 0 in
 *                the order the client was told about them
 * \param import  Imported sheet
 * \return CSS_OK on success,
 *	   CSS_INVALID if \a parent has no import rule at \a index,
 *	   appropriate error otherwise.
 *
 * css_stylesheet_register_import() fills the first import rule that has no
 * sheet yet, which is all a client needs while it registers its imports in
 * order. A client that stands a placeholder in for an import whose fetch has
 * not finished has no such rule left to fill: it must be able to name the
 * rule it wants to correct. Replacing the sheet leaves the rule where it is,
 * so the imported rules keep their place in the cascade.
 *
 * Ownership of the imported stylesheet is retained by the client.
 */
css_error css_stylesheet_replace_import(css_stylesheet *parent,
		uint32_t index, css_stylesheet *import)
{
	css_rule *r;
	uint32_t n = 0;

	if (parent == NULL || import == NULL)
		return CSS_BADPARM;

	for (r = parent->rule_list; r != NULL; r = r->next) {
		css_rule_import *i = (css_rule_import *) r;

		if (r->type != CSS_RULE_UNKNOWN &&
				r->type != CSS_RULE_CHARSET &&
				r->type != CSS_RULE_IMPORT)
			break;

		if (r->type != CSS_RULE_IMPORT)
			continue;

		if (n++ == index) {
			i->sheet = import;

			return CSS_OK;
		}
	}

	return CSS_INVALID;
}

/**
 * Retrieve the language level of a stylesheet
 *
 * \param sheet	 The stylesheet to retrieve the language level of
 * \param level	 Pointer to location to receive language level
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_stylesheet_get_language_level(css_stylesheet *sheet,
		css_language_level *level)
{
	if (sheet == NULL || level == NULL)
		return CSS_BADPARM;

	*level = sheet->level;

	return CSS_OK;
}

/**
 * Retrieve the URL associated with a stylesheet
 *
 * \param sheet	 The stylesheet to retrieve the URL from
 * \param url	 Pointer to location to receive pointer to URL
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_stylesheet_get_url(css_stylesheet *sheet, const char **url)
{
	if (sheet == NULL || url == NULL)
		return CSS_BADPARM;

	*url = sheet->url;

	return CSS_OK;
}

/**
 * Retrieve the title associated with a stylesheet
 *
 * \param sheet	 The stylesheet to retrieve the title from
 * \param title	 Pointer to location to receive pointer to title
 * \return CSS_Ok on success, appropriate error otherwise
 */
css_error css_stylesheet_get_title(css_stylesheet *sheet, const char **title)
{
	if (sheet == NULL || title == NULL)
		return CSS_BADPARM;

	*title = sheet->title;

	return CSS_OK;
}

/**
 * Determine whether quirky parsing was permitted on a stylesheet
 *
 * \param sheet	  The stylesheet to consider
 * \param quirks  Pointer to location to receive quirkyness
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_stylesheet_quirks_allowed(css_stylesheet *sheet, bool *allowed)
{
	if (sheet == NULL || allowed == NULL)
		return CSS_BADPARM;

	*allowed = sheet->quirks_allowed;

	return CSS_OK;
}


/**
 * Determine whether quirky parsing was used on a stylesheet
 *
 * \param sheet	  The stylesheet to consider
 * \param quirks  Pointer to location to receive quirkyness
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_stylesheet_used_quirks(css_stylesheet *sheet, bool *quirks)
{
	if (sheet == NULL || quirks == NULL)
		return CSS_BADPARM;

	*quirks = sheet->quirks_used;

	return CSS_OK;
}

/**
 * Get disabled status of a stylesheet
 *
 * \param sheet	    The stylesheet to consider
 * \param disabled  Pointer to location to receive disabled state
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_stylesheet_get_disabled(css_stylesheet *sheet, bool *disabled)
{
	if (sheet == NULL || disabled == NULL)
		return CSS_BADPARM;

	*disabled = sheet->disabled;

	return CSS_OK;
}

/**
 * Set a stylesheet's disabled state
 *
 * \param sheet	    The stylesheet to modify
 * \param disabled  The new disabled state
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_stylesheet_set_disabled(css_stylesheet *sheet, bool disabled)
{
	if (sheet == NULL)
		return CSS_BADPARM;

	sheet->disabled = disabled;

	/** \todo needs to trigger some event announcing styles have changed */

	return CSS_OK;
}

/**
 * Determine the memory-resident size of a stylesheet
 *
 * \param sheet	 Sheet to consider
 * \param size	 Pointer to location to receive byte count
 * \return CSS_OK on success.
 *
 * \note The returned size will not include the size of interned strings
 *	 or imported stylesheets.
 */
css_error css_stylesheet_size(css_stylesheet *sheet, size_t *size)
{
	size_t bytes = 0;
	css_error error;

	if (sheet == NULL || size == NULL)
		return CSS_BADPARM;

	bytes = sheet->size;

	/* Selector hash */
	if (sheet->selectors != NULL) {
		size_t hash_size;

		error = css__selector_hash_size(sheet->selectors, &hash_size);
		if (error != CSS_OK)
			return error;

		bytes += hash_size;
	}

	*size = bytes;

	return CSS_OK;
}

/* Defined below, next to the main feature walk that shares it. */
static css_error scan_class_attr_pattern(const css_selector_detail *detail,
		css_selector_feature feature, css_selector_feature_fn cb, void *pw);

/**
 * Report the names qualifying one compound as reaching a later sibling.
 *
 * Called for the LEFT operand of a + or ~, so that a client can tell a class
 * that repositions its siblings' matches (`.open + .panel`) from one that
 * cannot. Only the immediate compound is walked: a name further left is an
 * ANCESTOR of the left operand, and everything a sibling combinator can
 * reach from there already sits inside that ancestor's own subtree, which
 * the client invalidates anyway.
 *
 * Functional-pseudo arguments are taken whole rather than picking out each
 * argument's own subject -- `:is(.a .b) + .c` then names .a too. That is
 * conservative in the safe direction and keeps this off the hot path.
 */
static css_error scan_sibling_lhs_features(const css_selector *s,
		css_selector_feature_fn cb, void *pw)
{
	const css_selector_detail *detail;
	css_error error;

	if (s == NULL)
		return CSS_OK;

	for (detail = &s->data; detail != NULL;
			detail = detail->next ? detail + 1 : NULL) {
		css_selector_feature feature;
		int32_t nth_a = 0, nth_b = 0;

		if (detail->value_type == CSS_SELECTOR_DETAIL_VALUE_NTH) {
			nth_a = detail->value.nth.a;
			nth_b = detail->value.nth.b;
		}

		if (detail->value_type == CSS_SELECTOR_DETAIL_VALUE_SELECTORS &&
		    detail->value.selectors != NULL) {
			const css_selector_list *list = detail->value.selectors;
			uint32_t i;

			for (i = 0; i < list->n_selectors; i++) {
				const css_selector *a;

				for (a = list->selectors[i]; a != NULL;
						a = a->combinator) {
					error = scan_sibling_lhs_features(a,
							cb, pw);
					if (error != CSS_OK)
						return error;
				}
			}
		}

		switch ((css_selector_type) detail->type) {
		case CSS_SELECTOR_CLASS:
			feature = CSS_SELECTOR_FEATURE_CLASS_SIBLING;
			break;
		case CSS_SELECTOR_ID:
			feature = CSS_SELECTOR_FEATURE_ID_SIBLING;
			break;
		case CSS_SELECTOR_ATTRIBUTE:
		case CSS_SELECTOR_ATTRIBUTE_EQUAL:
		case CSS_SELECTOR_ATTRIBUTE_DASHMATCH:
		case CSS_SELECTOR_ATTRIBUTE_INCLUDES:
		case CSS_SELECTOR_ATTRIBUTE_PREFIX:
		case CSS_SELECTOR_ATTRIBUTE_SUFFIX:
		case CSS_SELECTOR_ATTRIBUTE_SUBSTRING:
			feature = CSS_SELECTOR_FEATURE_ATTRIBUTE_SIBLING;
			break;
		default:
			continue;
		}

		error = cb(pw, feature, detail->qname.name, nth_a, nth_b);
		if (error != CSS_OK)
			return error;

		/* A `[class...]` here is the selector that made every class
		 * change in a document sibling-reaching; report its pattern
		 * so the client can ask whether THIS one moved. */
		if (feature == CSS_SELECTOR_FEATURE_ATTRIBUTE_SIBLING) {
			error = scan_class_attr_pattern(detail,
				CSS_SELECTOR_FEATURE_CLASS_ATTR_PATTERN_SIBLING,
				cb, pw);
			if (error != CSS_OK)
				return error;
		}
	}

	return CSS_OK;
}

/**
 * Report the names a `:has()` argument mentions, as
 * CSS_SELECTOR_FEATURE_HAS_ATOM: element types, classes, ids and attribute
 * names, from every compound in the argument's combinator chains, recursing
 * through `:is()`/`:where()`. A compound that a name test cannot cover -- a
 * bare universal, `:not()`, any other pseudo -- reports a NULL name instead:
 * the client must then treat every subtree as potentially matching.
 *
 * What this buys: `:has()` looks DOWN, so a subtree edit can change an
 * ANCESTOR's match -- but only when the subtree could intersect the
 * argument. A removed subtree containing none of the reported names cannot
 * have participated in any `:has()` match, and the client may keep every
 * cached selection outside it.
 */
static bool scan_has_pseudo_is_state(lwc_string *name)
{
	static const char *state[] = {
		"hover", "active", "focus", "focus-within", "focus-visible",
		/* Positional pseudos qualifying an argument compound
		 * (`.deleted:last-child`): the compound's OTHER atoms
		 * already name what can intersect the subtree, and pure
		 * repositioning among elements outside it is the sibling
		 * invalidation's business. Treating them as unbounded shut
		 * the whole gate on every design-system sheet. */
		"first-child", "last-child", "only-child",
		"first-of-type", "last-of-type", "only-of-type",
		"nth-child", "nth-last-child",
		"nth-of-type", "nth-last-of-type",
		/* :empty flips only on the edited node's DIRECT parent,
		 * which the client's own :empty handling already covers
		 * (NetSurf's removal path refuses the fast answer whenever
		 * the parent could become empty). Gm3's text fields carry
		 * `:has(.helper-line:empty)` off-subject, and this one name
		 * was what kept the whole sheet unbounded. */
		"empty",
	};
	size_t i, len = lwc_string_length(name);
	const char *s = lwc_string_data(name);

	for (i = 0; i < sizeof(state) / sizeof(state[0]); i++) {
		if (strlen(state[i]) == len &&
		    memcmp(s, state[i], len) == 0)
			return true;
	}
	return false;
}

/**
 * Does this compound carry `:hover` or `:active`?
 *
 * Only the compound's OWN details are read: the state has to sit on the
 * element the atoms will name, not somewhere else in the chain.
 *
 * NOT the focus family, although the client's focus walk asks the same
 * question. Folding :focus / :focus-within / :focus-visible into this report
 * was tried (2026-09-11) and made things worse: the carrier sets are one
 * union with one "unbounded" bit, so a single focus rule whose carrier
 * compound names no class, id or type flips it -- and then EVERY element
 * answers STRONG for the hover walk too. On r/KolibriOS the hover walk's
 * `gated=` fell from 2..10 to 0 on every pass and the whole-document drops
 * it had stopped came back. Focus carriers need a set of their own.
 */
static bool scan_compound_has_hover(const css_selector *s)
{
	const css_selector_detail *detail;

	for (detail = &s->data; detail != NULL;
			detail = detail->next ? detail + 1 : NULL) {
		lwc_string *name = detail->qname.name;
		size_t len;

		/* `:not(:hover)` is a hover mention, not a hover carrier: the
		 * compound matches when the state is ABSENT. */
		if (detail->negate)
			continue;
		if (detail->type != CSS_SELECTOR_PSEUDO_CLASS || name == NULL)
			continue;

		len = lwc_string_length(name);
		if ((len == 5 &&
		     memcmp(lwc_string_data(name), "hover", 5) == 0) ||
		    (len == 6 &&
		     memcmp(lwc_string_data(name), "active", 6) == 0))
			return true;
	}

	return false;
}

/**
 * Report the names a `:hover` carrier compound requires of its element.
 *
 * Classes and ids are the report (CSS_SELECTOR_FEATURE_HOVER_ATOM): those
 * name the element a rule actually means. A compound qualified by nothing
 * but an element type reports that type instead, as the separate and much
 * weaker CSS_SELECTOR_FEATURE_HOVER_ATOM_TAG -- one `div:hover a` in a
 * sheet must not make every `<div>` on the page a carrier.
 *
 * A compound with neither (`*:hover .x`, a bare `:hover .x`, or one
 * qualified only by an attribute -- which names an ATTRIBUTE, not a value,
 * and would narrow nothing) is the NULL "unbounded" report.
 */
static css_error scan_hover_carrier_atoms(const css_selector *s,
		css_selector_feature_fn cb, void *pw)
{
	const css_selector_detail *detail;
	lwc_string *tag = NULL;
	css_error error;
	bool named = false;

	for (detail = &s->data; detail != NULL;
			detail = detail->next ? detail + 1 : NULL) {
		lwc_string *name = detail->qname.name;

		/* A simple `:not()` argument is stored as an ordinary detail of
		 * the compound with `negate` set, so without this the class in
		 * `div:not(.line):hover` would be reported as a name the carrier
		 * REQUIRES -- the exact opposite -- and would hide the `div`
		 * that the compound does require. */
		if (detail->negate)
			continue;

		switch ((css_selector_type) detail->type) {
		case CSS_SELECTOR_ELEMENT:
			if (name != NULL &&
			    !(lwc_string_length(name) == 1 &&
			      lwc_string_data(name)[0] == '*'))
				tag = name;
			break;
		case CSS_SELECTOR_CLASS:
		case CSS_SELECTOR_ID:
			if (name == NULL)
				break;
			error = cb(pw, CSS_SELECTOR_FEATURE_HOVER_ATOM,
				   name, 0, 0);
			if (error != CSS_OK)
				return error;
			named = true;
			break;
		default:
			break;
		}
	}

	if (named)
		return CSS_OK;

	return cb(pw, tag != NULL ?
			CSS_SELECTOR_FEATURE_HOVER_ATOM_TAG :
			CSS_SELECTOR_FEATURE_HOVER_ATOM,
		  tag, 0, 0);
}

/**
 * Is this pseudo-class one whose truth can change with no DOM mutation
 * behind it -- the pointer moving, the focus moving, a control being
 * checked, disabled or edited?
 *
 * Reported as CSS_SELECTOR_FEATURE_HAS_STATE when it appears inside a
 * `:has()` argument. Deliberately NOT the same list as
 * scan_has_pseudo_is_state(): that one also covers the positional family
 * and `:empty`, which are structural -- an element's state changing cannot
 * flip either, so naming them here would only cost the client conservatism
 * on the question it is actually asking.
 *
 * `:not(:checked)` arrives here as an ordinary detail of the compound with
 * `negate` set, and is a checkedness mention exactly as the plain form is:
 * the caller reports by name and does not consult negate.
 */
static bool scan_has_pseudo_is_dynamic_state(lwc_string *name)
{
	static const char *state[] = {
		"hover", "active",
		"focus", "focus-within", "focus-visible",
		"checked", "indeterminate", "default",
		"disabled", "enabled",
		"valid", "invalid", "required", "optional",
		"in-range", "out-of-range",
		"user-valid", "user-invalid",
		"read-only", "read-write", "placeholder-shown", "autofill",
		"target", "target-within",
		"link", "visited", "any-link", "local-link",
		"defined",
		"open", "modal", "popover-open", "fullscreen",
		"playing", "paused", "muted", "seeking", "buffering",
		"stalled", "current", "past", "future",
	};
	size_t i, len = lwc_string_length(name);
	const char *s = lwc_string_data(name);

	for (i = 0; i < sizeof(state) / sizeof(state[0]); i++) {
		if (strlen(state[i]) == len &&
		    memcmp(s, state[i], len) == 0)
			return true;
	}
	return false;
}

static css_error scan_has_argument_atoms(const css_selector *selector,
		css_selector_feature feature,
		css_selector_feature_fn cb, void *pw)
{
	const css_selector *s;
	const css_selector_detail *detail;
	css_error error;

	for (s = selector; s != NULL; s = s->combinator) {
		bool named = false, unbounded = false;

		for (detail = &s->data; detail != NULL;
				detail = detail->next ? detail + 1 : NULL) {
			lwc_string *name = detail->qname.name;

			switch ((css_selector_type) detail->type) {
			case CSS_SELECTOR_ELEMENT:
				/* The universal element ("*") qualifies every
				 * compound; alone it says nothing a name can
				 * test, and the !named fallback below covers
				 * that. */
				if (name != NULL &&
				    !(lwc_string_length(name) == 1 &&
				      lwc_string_data(name)[0] == '*')) {
					error = cb(pw, feature, name, 0, 0);
					if (error != CSS_OK)
						return error;
					named = true;
				}
				break;
			case CSS_SELECTOR_CLASS:
			case CSS_SELECTOR_ID:
			case CSS_SELECTOR_ATTRIBUTE:
			case CSS_SELECTOR_ATTRIBUTE_EQUAL:
			case CSS_SELECTOR_ATTRIBUTE_DASHMATCH:
			case CSS_SELECTOR_ATTRIBUTE_INCLUDES:
			case CSS_SELECTOR_ATTRIBUTE_PREFIX:
			case CSS_SELECTOR_ATTRIBUTE_SUFFIX:
			case CSS_SELECTOR_ATTRIBUTE_SUBSTRING:
				error = cb(pw, feature, name, 0, 0);
				if (error != CSS_OK)
					return error;
				named = true;
				break;
			case CSS_SELECTOR_PSEUDO_CLASS:
				/* Which STATE this argument can see, before
				 * the atom question below decides whether it
				 * bounds a subtree. The two are independent:
				 * `button:disabled` is bounded by `button`
				 * for a mutation and sees `disabled` for a
				 * state change. */
				if (name != NULL &&
				    scan_has_pseudo_is_dynamic_state(name)) {
					error = cb(pw,
						CSS_SELECTOR_FEATURE_HAS_STATE,
						name, 0, 0);
					if (error != CSS_OK)
						return error;
				}
				/* `:is()`/`:where()` forward to their own
				 * arguments; a dynamic-state or positional
				 * pseudo neither names nor unbounds (see
				 * scan_has_pseudo_is_state); anything else
				 * -- `:not()`, whose negation breaks the
				 * containment argument -- is beyond a
				 * name. */
				if (detail->value_type ==
					CSS_SELECTOR_DETAIL_VALUE_SELECTORS &&
				    detail->value.selectors != NULL &&
				    name != NULL &&
				    ((lwc_string_length(name) == 2 &&
				      memcmp(lwc_string_data(name),
					     "is", 2) == 0) ||
				     (lwc_string_length(name) == 5 &&
				      memcmp(lwc_string_data(name),
					     "where", 5) == 0))) {
					const css_selector_list *list =
						detail->value.selectors;
					uint32_t i;

					for (i = 0; i < list->n_selectors;
							i++) {
						error = scan_has_argument_atoms(
							list->selectors[i],
							feature, cb, pw);
						if (error != CSS_OK)
							return error;
					}
					named = true;
				} else if (name != NULL &&
					   scan_has_pseudo_is_state(name)) {
					/* Neither atom nor unbounded: the
					 * state machinery owns these
					 * transitions. Counts as "handled"
					 * so a state-only compound
					 * (`:has(:focus-visible)`) does not
					 * fall into the !named report. */
					named = true;
				} else {
					/* An unclassified pseudo-class: a
					 * complex `:not(...)`, or something
					 * this walk has never heard of. A
					 * state test can be hiding inside
					 * either, so the state report goes
					 * unbounded too -- unlike the
					 * `default:` case below, which is a
					 * detail kind (a pseudo-element)
					 * that cannot carry one. */
					if (name == NULL ||
					    !scan_has_pseudo_is_dynamic_state(
							name)) {
						error = cb(pw,
						  CSS_SELECTOR_FEATURE_HAS_STATE,
						  NULL, 0, 0);
						if (error != CSS_OK)
							return error;
					}
					unbounded = true;
				}
				break;
			default:
				unbounded = true;
				break;
			}
		}

		if (named == false || unbounded) {
			error = cb(pw, feature, NULL, 0, 0);
			if (error != CSS_OK)
				return error;
		}
	}

	return CSS_OK;
}

/**
 * Report one selector's features: every detail of every simple selector in
 * the combinator chain, plus the combinator kinds joining them.
 *
 * The argument of a functional pseudo-class -- `:is()`, `:where()`, `:not()`,
 * `:has()` -- is a selector list in its own right, and what it names matches
 * just as much as anything written at the top level. It is walked too, or a
 * document whose sheets only ever mention a class inside `:is()` would be
 * told that class is unreferenced and skip the invalidation it needs.
 */
/**
 * Report a `[class...]` selector's pattern and operator, for \a feature.
 *
 * Silent for anything but `class`, and for bare `[class]`, which has no
 * pattern and whose answer a value change cannot move. See
 * CSS_SELECTOR_FEATURE_CLASS_ATTR_PATTERN.
 */
static css_error scan_class_attr_pattern(const css_selector_detail *detail,
		css_selector_feature feature, css_selector_feature_fn cb, void *pw)
{
	css_selector_attr_match match;

	if (detail->qname.name == NULL ||
	    lwc_string_length(detail->qname.name) != 5 ||
	    memcmp(lwc_string_data(detail->qname.name), "class", 5) != 0)
		return CSS_OK;

	switch ((css_selector_type) detail->type) {
	case CSS_SELECTOR_ATTRIBUTE_EQUAL:
		match = CSS_SELECTOR_ATTR_MATCH_EXACT;
		break;
	case CSS_SELECTOR_ATTRIBUTE_DASHMATCH:
		match = CSS_SELECTOR_ATTR_MATCH_DASH;
		break;
	case CSS_SELECTOR_ATTRIBUTE_INCLUDES:
		match = CSS_SELECTOR_ATTR_MATCH_INCLUDES;
		break;
	case CSS_SELECTOR_ATTRIBUTE_PREFIX:
		match = CSS_SELECTOR_ATTR_MATCH_PREFIX;
		break;
	case CSS_SELECTOR_ATTRIBUTE_SUFFIX:
		match = CSS_SELECTOR_ATTR_MATCH_SUFFIX;
		break;
	case CSS_SELECTOR_ATTRIBUTE_SUBSTRING:
		match = CSS_SELECTOR_ATTR_MATCH_SUBSTRING;
		break;
	default:
		/* CSS_SELECTOR_ATTRIBUTE: bare presence, nothing to report. */
		return CSS_OK;
	}

	if (detail->value_type != CSS_SELECTOR_DETAIL_VALUE_STRING ||
	    detail->value.string == NULL)
		return CSS_OK;

	return cb(pw, feature, detail->value.string, (int32_t) match, 0);
}

static css_error scan_selector_features(const css_selector *selector,
		bool subject, css_selector_feature_fn cb, void *pw)
{
	const css_selector *s;
	const css_selector_detail *detail;
	css_error error;

	/* The subject compound's required name, by the same preference the
	 * selector hash buckets on: id, else a class, else a non-universal
	 * element name, else NULL ("no usable key"). One report per
	 * top-level selector; the recursive argument walks come through with
	 * subject == false and stay silent. */
	if (subject) {
		const css_selector_detail *d;
		lwc_string *key = NULL;

		for (d = &selector->data; d != NULL;
				d = d->next ? d + 1 : NULL) {
			if (d->type == CSS_SELECTOR_ID &&
					d->qname.name != NULL) {
				key = d->qname.name;
				break;
			}
			if (key == NULL && d->type == CSS_SELECTOR_CLASS &&
					d->qname.name != NULL)
				key = d->qname.name;
		}
		if (key == NULL && selector->data.qname.name != NULL &&
		    (lwc_string_length(selector->data.qname.name) != 1 ||
		     lwc_string_data(selector->data.qname.name)[0] != '*'))
			key = selector->data.qname.name;

		error = cb(pw, CSS_SELECTOR_FEATURE_SUBJECT_KEY, key, 0, 0);
		if (error != CSS_OK)
			return error;
	}

	/* The chain runs right to left, so the first entry is the subject. */
	for (s = selector; s != NULL; s = s->combinator, subject = false) {
		for (detail = &s->data; detail != NULL;
				detail = detail->next ? detail + 1 : NULL) {
			css_selector_feature feature;
			int32_t nth_a, nth_b;

			if (detail->value_type ==
					CSS_SELECTOR_DETAIL_VALUE_SELECTORS &&
			    detail->value.selectors != NULL) {
				const css_selector_list *list =
						detail->value.selectors;
				uint32_t i;

				/* An argument selector is never treated as
				 * subject: `:has()` genuinely names another
				 * element, and calling `:is()`'s argument
				 * non-subject only costs a client some
				 * conservatism. */
				for (i = 0; i < list->n_selectors; i++) {
					error = scan_selector_features(
						list->selectors[i], false,
						cb, pw);
					if (error != CSS_OK)
						return error;
				}

				/* ...and a `:has()` argument additionally
				 * reports its atoms; see
				 * scan_has_argument_atoms(). */
				if (detail->type == CSS_SELECTOR_PSEUDO_CLASS &&
				    detail->qname.name != NULL &&
				    lwc_string_length(detail->qname.name) == 3 &&
				    memcmp(lwc_string_data(detail->qname.name),
					   "has", 3) == 0) {
					css_selector_feature af = subject ?
						CSS_SELECTOR_FEATURE_HAS_ATOM :
						CSS_SELECTOR_FEATURE_HAS_ATOM_REACH;

					for (i = 0; i < list->n_selectors;
							i++) {
						error = scan_has_argument_atoms(
							list->selectors[i],
							af, cb, pw);
						if (error != CSS_OK)
							return error;
					}
				}
			}

			/* An+B, for the :nth-* family only. Everything else
			 * shares the union with a string or a selector list,
			 * so reading it would be nonsense. */
			nth_a = nth_b = 0;
			if (detail->value_type ==
					CSS_SELECTOR_DETAIL_VALUE_NTH) {
				nth_a = detail->value.nth.a;
				nth_b = detail->value.nth.b;
			}

			switch ((css_selector_type) detail->type) {
			case CSS_SELECTOR_CLASS:
				feature = CSS_SELECTOR_FEATURE_CLASS;
				break;
			case CSS_SELECTOR_ID:
				feature = CSS_SELECTOR_FEATURE_ID;
				break;
			case CSS_SELECTOR_ATTRIBUTE:
			case CSS_SELECTOR_ATTRIBUTE_EQUAL:
			case CSS_SELECTOR_ATTRIBUTE_DASHMATCH:
			case CSS_SELECTOR_ATTRIBUTE_INCLUDES:
			case CSS_SELECTOR_ATTRIBUTE_PREFIX:
			case CSS_SELECTOR_ATTRIBUTE_SUFFIX:
			case CSS_SELECTOR_ATTRIBUTE_SUBSTRING:
				feature = CSS_SELECTOR_FEATURE_ATTRIBUTE;
				break;
			case CSS_SELECTOR_PSEUDO_CLASS:
				feature = CSS_SELECTOR_FEATURE_PSEUDO_CLASS;
				break;
			default:
				continue;
			}

			error = cb(pw, feature, detail->qname.name,
					nth_a, nth_b);
			if (error != CSS_OK)
				return error;

			/* `class` additionally reports the selector's own
			 * pattern, subject and non-subject alike; see
			 * CSS_SELECTOR_FEATURE_CLASS_ATTR_PATTERN. */
			if (feature == CSS_SELECTOR_FEATURE_ATTRIBUTE) {
				error = scan_class_attr_pattern(detail,
					subject ?
					CSS_SELECTOR_FEATURE_CLASS_ATTR_PATTERN :
					CSS_SELECTOR_FEATURE_CLASS_ATTR_PATTERN_NON_SUBJECT,
					cb, pw);
				if (error != CSS_OK)
					return error;
			}

			/* The non-subject shadow report, one per feature
			 * kind. Anything qualifying a non-subject compound
			 * can reach OTHER elements' matches (descendants
			 * through descendant/child combinators, later
			 * siblings through + and ~), and the client's
			 * invalidation has to know that. */
			if (subject == false) {
				switch (feature) {
				case CSS_SELECTOR_FEATURE_CLASS:
					feature = CSS_SELECTOR_FEATURE_CLASS_NON_SUBJECT;
					break;
				case CSS_SELECTOR_FEATURE_ID:
					feature = CSS_SELECTOR_FEATURE_ID_NON_SUBJECT;
					break;
				case CSS_SELECTOR_FEATURE_ATTRIBUTE:
					feature = CSS_SELECTOR_FEATURE_ATTRIBUTE_NON_SUBJECT;
					break;
				case CSS_SELECTOR_FEATURE_PSEUDO_CLASS:
					feature = CSS_SELECTOR_FEATURE_PSEUDO_CLASS_NON_SUBJECT;
					break;
				default:
					feature = CSS_SELECTOR_FEATURE_SIBLING;
					break;
				}
				if (feature != CSS_SELECTOR_FEATURE_SIBLING) {
					error = cb(pw, feature,
							detail->qname.name,
							nth_a, nth_b);
					if (error != CSS_OK)
						return error;
				}
			}
		}

		/* The compound is done: if it carries `:hover` and is not
		 * the subject, name what it requires of its element. A
		 * client that knows those names can ask, per element,
		 * whether a hover transition on it can reach anything below
		 * -- instead of re-selecting the whole subtree because the
		 * page uses `X:hover Y` SOMEWHERE. */
		if (subject == false && scan_compound_has_hover(s)) {
			error = scan_hover_carrier_atoms(s, cb, pw);
			if (error != CSS_OK)
				return error;
		}

		if (s->data.comb == CSS_COMBINATOR_SIBLING ||
		    s->data.comb == CSS_COMBINATOR_GENERIC_SIBLING) {
			error = cb(pw, CSS_SELECTOR_FEATURE_SIBLING, NULL, 0, 0);
			if (error != CSS_OK)
				return error;

			/* ...and WHICH names on the left operand can move
			 * this compound's match. `s->combinator` is that
			 * operand: the chain runs right to left. */
			error = scan_sibling_lhs_features(s->combinator,
					cb, pw);
			if (error != CSS_OK)
				return error;

			/* The combinator hangs off its right-hand compound:
			 * for `.a + .b`, the SIBLING comb is on `.b`. So
			 * `subject` here says whether the element the
			 * combinator repositions is the subject itself. */
			if (subject == false) {
				error = cb(pw,
					CSS_SELECTOR_FEATURE_SIBLING_NON_SUBJECT,
					NULL, 0, 0);
				if (error != CSS_OK)
					return error;
			}
		}
	}

	return CSS_OK;
}

/**
 * Walk a rule list, recursing into conditional group rules and imports.
 */
static css_error scan_rule_features(const css_rule *rule,
		css_selector_feature_fn cb, void *pw)
{
	css_error error;

	for (; rule != NULL; rule = rule->next) {
		switch ((css_rule_type) rule->type) {
		case CSS_RULE_SELECTOR:
		{
			const css_rule_selector *rs =
					(const css_rule_selector *) rule;
			uint32_t i;

			for (i = 0; i < rule->items; i++) {
				error = scan_selector_features(
						rs->selectors[i], true, cb, pw);
				if (error != CSS_OK)
					return error;
			}
			break;
		}
		case CSS_RULE_MEDIA:
			error = scan_rule_features(
				((const css_rule_media *) rule)->first_child,
				cb, pw);
			if (error != CSS_OK)
				return error;
			break;
		case CSS_RULE_SUPPORTS:
			error = scan_rule_features(
				((const css_rule_supports *) rule)->first_child,
				cb, pw);
			if (error != CSS_OK)
				return error;
			break;
		case CSS_RULE_IMPORT:
		{
			const css_rule_import *ri =
					(const css_rule_import *) rule;

			if (ri->sheet != NULL) {
				error = scan_rule_features(
						ri->sheet->rule_list, cb, pw);
				if (error != CSS_OK)
					return error;
			}
			break;
		}
		default:
			break;
		}
	}

	return CSS_OK;
}

/* Exported function documented in libcss/stylesheet.h */
css_error css_stylesheet_scan_features(css_stylesheet *sheet,
		css_selector_feature_fn cb, void *pw)
{
	if (sheet == NULL || cb == NULL)
		return CSS_BADPARM;

	return scan_rule_features(sheet->rule_list, cb, pw);
}

/******************************************************************************
 * Library-private API below here					      *
 ******************************************************************************/
/* Note, CSS_STYLE_DEFAULT_SIZE must be a power of 2 */
/* With a test set of NetSurf's homepage, BBC news, wikipedia, CNN, Ars, Google and El-Reg,
 * 16 seems to be a good medium between wastage and reallocs.
 */
#define CSS_STYLE_DEFAULT_SIZE 16

/**
 * Create a style
 *
 * \param sheet	 The stylesheet context
 * \param len	 The required length of the style
 * \param style	 Pointer to location to receive style
 * \return CSS_OK on success,
 *	   CSS_BADPARM on bad parameters,
 *	   CSS_NOMEM on memory exhaustion
 */
css_error css__stylesheet_style_create(css_stylesheet *sheet, css_style **style)
{
	css_style *s;

	if (sheet == NULL)
		return CSS_BADPARM;

	if (sheet->cached_style != NULL) {
		*style = sheet->cached_style;
		sheet->cached_style = NULL;
		return CSS_OK;
	}

	s = malloc(sizeof(css_style));
	if (s == NULL)
		return CSS_NOMEM;

	s->bytecode = malloc(sizeof(css_code_t) * CSS_STYLE_DEFAULT_SIZE);

	if (s->bytecode == NULL) {
		free(s); /* do not leak */

		return CSS_NOMEM;
	}
	s->allocated = CSS_STYLE_DEFAULT_SIZE;
	s->used = 0;
	s->sheet = sheet;

	*style = s;

	return CSS_OK;
}

css_error css__stylesheet_merge_style(css_style *target, css_style *style)
{
	css_code_t *newcode;
	uint32_t newcode_len;

	if (target == NULL || style == NULL)
		return CSS_BADPARM;

	newcode_len = target->used + style->used ;

	if (newcode_len > target->allocated) {
		newcode_len += CSS_STYLE_DEFAULT_SIZE - 1;
		newcode_len &= ~(CSS_STYLE_DEFAULT_SIZE - 1);
		newcode = realloc(target->bytecode,
				newcode_len * sizeof(css_code_t));

		if (newcode == NULL)
			return CSS_NOMEM;

		target->bytecode = newcode;
		target->allocated = newcode_len;
	}

	memcpy(target->bytecode + target->used, style->bytecode,
			style->used * sizeof(css_code_t));

	target->used += style->used;

	return CSS_OK;

}

/** append one or more css code entries to a style */
css_error css__stylesheet_style_vappend(css_style *style, uint32_t style_count, ...)
{
	va_list ap;
	css_error error = CSS_OK;
	css_code_t css_code;

	va_start(ap, style_count);
	while (style_count > 0) {
		css_code = va_arg(ap, css_code_t);
		error = css__stylesheet_style_append(style, css_code);
		if (error != CSS_OK)
			break;
		style_count--;
	}
	va_end(ap);
	return error;
}

/** append a css code entry to a style */
css_error css__stylesheet_style_append(css_style *style, css_code_t css_code)
{
	if (style == NULL)
		return CSS_BADPARM;

	if (style->allocated == style->used) {
		/* space not available to append, extend allocation */
		css_code_t *newcode;
		uint32_t newcode_len = style->allocated * 2;
		newcode = realloc(style->bytecode,
				sizeof(css_code_t) * newcode_len);
		if (newcode == NULL)
			return CSS_NOMEM;
		style->bytecode = newcode;
		style->allocated = newcode_len;
	}

	style->bytecode[style->used] = css_code;
	style->used++;

	return CSS_OK;
}

/**
 * Destroy a style
 *
 * \param sheet	 The stylesheet context
 * \param style	 The style to destroy
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__stylesheet_style_destroy(css_style *style)
{
	css_stylesheet *sheet;

	if (style == NULL)
		return CSS_BADPARM;

	sheet = style->sheet;

	if (sheet->cached_style == NULL) {
		sheet->cached_style = style;
		style->used = 0;
	} else if (sheet->cached_style->allocated < style->allocated) {
		free(sheet->cached_style->bytecode);
		free(sheet->cached_style);
		sheet->cached_style = style;
		style->used = 0;
	} else {
		free(style->bytecode);
		free(style);
	}

	return CSS_OK;
}

/**
 * Create an element selector
 *
 * \param sheet	    The stylesheet context
 * \param qname	    Qualified name of selector
 * \param selector  Pointer to location to receive selector object
 * \return CSS_OK on success,
 *	   CSS_BADPARM on bad parameters,
 *	   CSS_NOMEM on memory exhaustion
 */
css_error css__stylesheet_selector_create(css_stylesheet *sheet,
		css_qname *qname, css_selector **selector)
{
	css_selector *sel;

	if (sheet == NULL || qname == NULL || qname->name == NULL ||
			selector == NULL)
		return CSS_BADPARM;

	sel = malloc(sizeof(css_selector));
	if (sel == NULL)
		return CSS_NOMEM;

	memset(sel, 0, sizeof(css_selector));

	sel->data.type = CSS_SELECTOR_ELEMENT;
	if (qname->ns != NULL)
		sel->data.qname.ns = lwc_string_ref(qname->ns);
	else
		sel->data.qname.ns = NULL;
	sel->data.qname.name = lwc_string_ref(qname->name);
	sel->data.value.string = NULL;
	sel->data.value_type = CSS_SELECTOR_DETAIL_VALUE_STRING;

	if (sheet->inline_style) {
		sel->specificity = CSS_SPECIFICITY_A;
	} else {
		/* Initial specificity -- 1 for an element, 0 for universal */
		if (lwc_string_length(qname->name) != 1 ||
				lwc_string_data(qname->name)[0] != '*')
			sel->specificity = CSS_SPECIFICITY_D;
		else
			sel->specificity = 0;
	}

	sel->data.comb = CSS_COMBINATOR_NONE;

	*selector = sel;

	return CSS_OK;
}

/**
 * Destroy a selector object
 *
 * \param sheet	    The stylesheet context
 * \param selector  The selector to destroy
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__stylesheet_selector_destroy(css_stylesheet *sheet,
		css_selector *selector)
{
	css_selector *c, *d;
	css_selector_detail *detail;

	if (sheet == NULL || selector == NULL)
		return CSS_BADPARM;

	/* Must not be attached to a rule */
	assert(selector->rule == NULL);

	/* Destroy combinator chain */
	for (c = selector->combinator; c != NULL; c = d) {
		d = c->combinator;

		for (detail = &c->data; detail;) {
			if (detail->qname.ns != NULL)
				lwc_string_unref(detail->qname.ns);
			lwc_string_unref(detail->qname.name);

			if (detail->value_type ==
					CSS_SELECTOR_DETAIL_VALUE_STRING &&
					detail->value.string != NULL) {
				lwc_string_unref(detail->value.string);
			}

			if (detail->next)
				detail++;
			else
				detail = NULL;
		}

		free(c);
	}

	for (detail = &selector->data; detail;) {
		if (detail->qname.ns != NULL)
			lwc_string_unref(detail->qname.ns);
		lwc_string_unref(detail->qname.name);

		if (detail->value_type == CSS_SELECTOR_DETAIL_VALUE_STRING &&
				detail->value.string != NULL) {
			lwc_string_unref(detail->value.string);
		}

		if (detail->next)
			detail++;
		else
			detail = NULL;
	}


	/* Destroy this selector */
	free(selector);

	return CSS_OK;
}

/**
 * Create an empty `:is()` / `:where()` argument list, owned by the sheet
 *
 * \param sheet  The stylesheet context
 * \param list   Pointer to location to receive the list
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__stylesheet_selector_list_create(css_stylesheet *sheet,
		css_selector_list **list)
{
	css_selector_list *l;

	if (sheet == NULL || list == NULL)
		return CSS_BADPARM;

	l = calloc(1, sizeof(css_selector_list));
	if (l == NULL)
		return CSS_NOMEM;

	l->next = sheet->selector_lists;
	sheet->selector_lists = l;

	sheet->size += sizeof(css_selector_list);

	*list = l;

	return CSS_OK;
}

/**
 * Append an alternative to a selector list
 *
 * The list takes ownership of \a selector.
 *
 * \param sheet     The stylesheet context
 * \param list      The list to append to
 * \param selector  The selector to append
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__stylesheet_selector_list_append(css_stylesheet *sheet,
		css_selector_list *list, css_selector *selector)
{
	css_selector **temp;

	if (sheet == NULL || list == NULL || selector == NULL)
		return CSS_BADPARM;

	temp = realloc(list->selectors,
			(list->n_selectors + 1) * sizeof(css_selector *));
	if (temp == NULL)
		return CSS_NOMEM;

	list->selectors = temp;
	list->selectors[list->n_selectors++] = selector;

	/* The sheet cache budgets by reported size, so this has to be counted
	 * even though it hangs off the sheet rather than off a rule. */
	sheet->size += sizeof(css_selector *) + sizeof(css_selector);

	return CSS_OK;
}

/**
 * Initialise a selector detail
 *
 * \param sheet	      The stylesheet context
 * \param type	      The type of selector to create
 * \param qname	      Qualified name of selector
 * \param value	      Value of selector
 * \param value_type  Type of \a value
 * \param negate      Whether the detail match should be negated
 * \param detail      Pointer to detail object to initialise
 * \return CSS_OK on success,
 *	   CSS_BADPARM on bad parameters
 *
 * \note No strings are referenced at this point: they will be
 *       referenced when appending the detail to a selector.
 */
css_error css__stylesheet_selector_detail_init(css_stylesheet *sheet,
		css_selector_type type, css_qname *qname,
		css_selector_detail_value value,
		css_selector_detail_value_type value_type,
		bool negate, css_selector_detail *detail)
{
	if (sheet == NULL || qname == NULL || qname->name == NULL ||
			detail == NULL)
		return CSS_BADPARM;

	memset(detail, 0, sizeof(css_selector_detail));

	detail->type = type;
	detail->qname = *qname;
	detail->value = value;
	detail->value_type = value_type;
	detail->negate = negate;

	return CSS_OK;
}

/**
 * Append a selector to the specifics chain of another selector
 *
 * \param sheet	    The stylesheet context
 * \param parent    Pointer to pointer to the parent selector (updated on exit)
 * \param specific  The selector to append (copied)
 * \return CSS_OK on success, appropriate error otherwise.
 */
css_error css__stylesheet_selector_append_specific(css_stylesheet *sheet,
		css_selector **parent, const css_selector_detail *detail)
{
	css_selector *temp;
	css_selector_detail *d;
	size_t num_details = 0;

	if (sheet == NULL || parent == NULL ||
			*parent == NULL || detail == NULL)
		return CSS_BADPARM;

	/** \todo this may want optimising -- counting blocks is O(n)
	 * In practice, however, n isn't likely to be large, so may be fine
	 */

	/* Count current number of detail blocks */
	for (d = &(*parent)->data; d->next != 0; d++)
		num_details++;

	/* Grow selector by one detail block */
	temp = realloc((*parent), sizeof(css_selector) +
			(num_details + 1) * sizeof(css_selector_detail));
	if (temp == NULL)
		return CSS_NOMEM;

	/* Copy detail into empty block */
	*(d = &(&temp->data)[num_details + 1]) = *detail;
	/* Flag that there's another block */
	(&temp->data)[num_details].next = 1;

	/* Ref the strings */
	if (detail->qname.ns != NULL)
		d->qname.ns = lwc_string_ref(detail->qname.ns);
	d->qname.name = lwc_string_ref(detail->qname.name);
	if (detail->value_type == CSS_SELECTOR_DETAIL_VALUE_STRING &&
			detail->value.string != NULL)
		d->value.string = lwc_string_ref(detail->value.string);

	(*parent) = temp;

	/* Update parent's specificity. `:is()` contributes the specificity of
	 * its most specific argument and `:where()` contributes nothing, so
	 * neither counts as an ordinary pseudo class. */
	if (detail->value_type == CSS_SELECTOR_DETAIL_VALUE_SELECTORS) {
		(*parent)->specificity += detail->value.selectors->specificity;
		return CSS_OK;
	}

	switch (detail->type) {
	case CSS_SELECTOR_CLASS:
	case CSS_SELECTOR_PSEUDO_CLASS:
	case CSS_SELECTOR_ATTRIBUTE:
	case CSS_SELECTOR_ATTRIBUTE_EQUAL:
	case CSS_SELECTOR_ATTRIBUTE_DASHMATCH:
	case CSS_SELECTOR_ATTRIBUTE_INCLUDES:
	case CSS_SELECTOR_ATTRIBUTE_PREFIX:
	case CSS_SELECTOR_ATTRIBUTE_SUFFIX:
	case CSS_SELECTOR_ATTRIBUTE_SUBSTRING:
		(*parent)->specificity += CSS_SPECIFICITY_C;
		break;
	case CSS_SELECTOR_ID:
		(*parent)->specificity += CSS_SPECIFICITY_B;
		break;
	case CSS_SELECTOR_PSEUDO_ELEMENT:
	case CSS_SELECTOR_PSEUDO_PART:
	case CSS_SELECTOR_ELEMENT:
		(*parent)->specificity += CSS_SPECIFICITY_D;
		break;
	}

	return CSS_OK;
}

/**
 * Combine a pair of selectors
 *
 * \param sheet	 The stylesheet context
 * \param type	 The combinator type
 * \param a	 The first operand
 * \param b	 The second operand
 * \return CSS_OK on success, appropriate error otherwise.
 *
 * For example, given A + B, the combinator field of B would point at A,
 * with a combinator type of CSS_COMBINATOR_SIBLING. Thus, given B, we can
 * find its combinator. It is not possible to find B given A.
 */
css_error css__stylesheet_selector_combine(css_stylesheet *sheet,
		css_combinator type, css_selector *a, css_selector *b)
{
	const css_selector_detail *det;

	if (sheet == NULL || a == NULL || b == NULL)
		return CSS_BADPARM;

	/* Ensure that there is no existing combinator on B */
	assert(b->combinator == NULL);

	/* A must not contain a pseudo element */
	for (det = &a->data; det != NULL; ) {
		if (det->type == CSS_SELECTOR_PSEUDO_ELEMENT)
			return CSS_INVALID;

		det = (det->next != 0) ? det + 1 : NULL;
	}

	b->combinator = a;
	b->data.comb = type;

	if (type == CSS_COMBINATOR_PART)
		sheet->uses_part = true;

	/* And propagate A's specificity to B */
	b->specificity += a->specificity;

	return CSS_OK;
}

/**
 * Create a CSS rule
 *
 * \param sheet	 The stylesheet context
 * \param type	 The rule type
 * \param rule	 Pointer to location to receive rule object
 * \return CSS_OK on success,
 *	   CSS_BADPARM on bad parameters,
 *	   CSS_NOMEM on memory exhaustion
 */
css_error css__stylesheet_rule_create(css_stylesheet *sheet, css_rule_type type,
		css_rule **rule)
{
	css_rule *r;
	size_t required = 0;

	if (sheet == NULL || rule == NULL)
		return CSS_BADPARM;

	switch (type) {
	case CSS_RULE_UNKNOWN:
		required = sizeof(css_rule);
		break;
	case CSS_RULE_SELECTOR:
		required = sizeof(css_rule_selector);
		break;
	case CSS_RULE_CHARSET:
		required = sizeof(css_rule_charset);
		break;
	case CSS_RULE_IMPORT:
		required = sizeof(css_rule_import);
		break;
	case CSS_RULE_MEDIA:
		required = sizeof(css_rule_media);
		break;
	case CSS_RULE_FONT_FACE:
		required = sizeof(css_rule_font_face);
		break;
	case CSS_RULE_PAGE:
		required = sizeof(css_rule_page);
		break;
	case CSS_RULE_SUPPORTS:
		required = sizeof(css_rule_supports);
		break;
	case CSS_RULE_KEYFRAMES:
		required = sizeof(css_rule_keyframes);
		break;
	case CSS_RULE_KEYFRAME:
		required = sizeof(css_rule_keyframe);
		break;
	}

	r = malloc(required);
	if (r == NULL)
		return CSS_NOMEM;

	memset(r, 0, required);

	r->type = type;

	*rule = r;

	return CSS_OK;
}

/**
 * Destroy a CSS rule
 *
 * \param sheet	 The stylesheet context
 * \param rule	 The rule to destroy
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__stylesheet_rule_destroy(css_stylesheet *sheet, css_rule *rule)
{
	if (sheet == NULL || rule == NULL)
		return CSS_BADPARM;

	/* Must be detached from parent/siblings */
	assert(rule->parent == NULL && rule->next == NULL &&
			rule->prev == NULL);

	/* Destroy type-specific contents */
	switch (rule->type) {
	case CSS_RULE_UNKNOWN:
		break;
	case CSS_RULE_SELECTOR:
	{
		css_rule_selector *s = (css_rule_selector *) rule;
		uint32_t i;

		for (i = 0; i < rule->items; i++) {
			css_selector *sel = s->selectors[i];

			/* Detach from rule */
			sel->rule = NULL;

			css__stylesheet_selector_destroy(sheet, sel);
		}

		if (s->selectors != NULL)
			free(s->selectors);

		if (s->style != NULL)
			css__stylesheet_style_destroy(s->style);
	}
		break;
	case CSS_RULE_CHARSET:
	{
		css_rule_charset *charset = (css_rule_charset *) rule;
		lwc_string_unref(charset->encoding);
	}
		break;
	case CSS_RULE_IMPORT:
	{
		css_rule_import *import = (css_rule_import *) rule;

		lwc_string_unref(import->url);
		if (import->media != NULL) {
			css__mq_query_destroy(import->media);
		}

		/* Do not destroy imported sheet: it is owned by the client */
	}
		break;
	case CSS_RULE_MEDIA:
	{
		css_rule_media *media = (css_rule_media *) rule;
		css_rule *c, *d;

		if (media->media != NULL) {
			css__mq_query_destroy(media->media);
		}

		for (c = media->first_child; c != NULL; c = d) {
			d = c->next;

			/* Detach from list */
			c->parent = NULL;
			c->prev = NULL;
			c->next = NULL;

			css__stylesheet_rule_destroy(sheet, c);
		}
	}
		break;
	case CSS_RULE_FONT_FACE:
	{
		css_rule_font_face *font_face_r = (css_rule_font_face *) rule;

		if (font_face_r->font_face != NULL)
			css__font_face_destroy(font_face_r->font_face);
	}
		break;
	case CSS_RULE_PAGE:
	{
		css_rule_page *page = (css_rule_page *) rule;

		if (page->selector != NULL) {
			page->selector->rule = NULL;
			css__stylesheet_selector_destroy(sheet, page->selector);
		}

		if (page->style != NULL)
			css__stylesheet_style_destroy(page->style);
	}
		break;
	case CSS_RULE_SUPPORTS:
	{
		css_rule_supports *supports = (css_rule_supports *) rule;
		css_rule *c, *d;

		for (c = supports->first_child; c != NULL; c = d) {
			d = c->next;

			/* Detach from list */
			c->parent = NULL;
			c->prev = NULL;
			c->next = NULL;

			css__stylesheet_rule_destroy(sheet, c);
		}
	}
		break;
	case CSS_RULE_KEYFRAMES:
	{
		css_rule_keyframes *kf = (css_rule_keyframes *) rule;
		css_rule *c, *d;

		if (kf->name != NULL)
			lwc_string_unref(kf->name);

		for (c = kf->first_child; c != NULL; c = d) {
			d = c->next;

			c->parent = NULL;
			c->prev = NULL;
			c->next = NULL;

			css__stylesheet_rule_destroy(sheet, c);
		}
	}
		break;
	case CSS_RULE_KEYFRAME:
	{
		css_rule_keyframe *k = (css_rule_keyframe *) rule;

		if (k->offsets != NULL)
			free(k->offsets);

		if (k->style != NULL)
			css__stylesheet_style_destroy(k->style);
	}
		break;
	}

	/* Destroy rule */
	free(rule);

	return CSS_OK;
}

/**
 * Add a selector to a CSS rule
 *
 * \param sheet	    The stylesheet context
 * \param rule	    The rule to add to (must be of type CSS_RULE_SELECTOR)
 * \param selector  The selector to add
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__stylesheet_rule_add_selector(css_stylesheet *sheet,
		css_rule *rule, css_selector *selector)
{
	css_rule_selector *r = (css_rule_selector *) rule;
	css_selector **sels;

	if (sheet == NULL || rule == NULL || selector == NULL)
		return CSS_BADPARM;

	/* Ensure rule is a CSS_RULE_SELECTOR */
	assert(rule->type == CSS_RULE_SELECTOR);

	sels = realloc(r->selectors,
			(r->base.items + 1) * sizeof(css_selector *));
	if (sels == NULL)
		return CSS_NOMEM;

	/* Insert into rule's selector list */
	sels[r->base.items] = selector;
	r->base.items++;
	r->selectors = sels;

	/* Set selector's rule field */
	selector->rule = rule;

	return CSS_OK;
}


/**
 * Append a style to a CSS rule
 *
 * \param sheet	 The stylesheet context
 * \param rule	 The rule to add to (must be CSS_RULE_SELECTOR or CSS_RULE_PAGE)
 * \param style	 The style to add
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__stylesheet_rule_append_style(css_stylesheet *sheet,
		css_rule *rule, css_style *style)
{
	css_style *current_style;
	css_error error;

	if (sheet == NULL || rule == NULL || style == NULL)
		return CSS_BADPARM;

	assert(rule->type == CSS_RULE_SELECTOR || rule->type == CSS_RULE_PAGE ||
			rule->type == CSS_RULE_KEYFRAME);

	if (rule->type == CSS_RULE_SELECTOR)
		current_style = ((css_rule_selector *) rule)->style;
	else if (rule->type == CSS_RULE_KEYFRAME)
		current_style = ((css_rule_keyframe *) rule)->style;
	else
		current_style = ((css_rule_page *) rule)->style;

	if (current_style != NULL) {
		error = css__stylesheet_merge_style(current_style, style);

		if (error != CSS_OK)
			return error;

		/* Done with style */
		css__stylesheet_style_destroy(style);
	} else {
		/* No current style, so use this one */
		current_style = style;

		/* Add to the sheet's size */
		sheet->size += (style->used * sizeof(css_code_t));
	}

	if (rule->type == CSS_RULE_SELECTOR)
		((css_rule_selector *) rule)->style = current_style;
	else if (rule->type == CSS_RULE_KEYFRAME)
		((css_rule_keyframe *) rule)->style = current_style;
	else
		((css_rule_page *) rule)->style = current_style;

	return CSS_OK;
}

/**
 * Set the charset of a CSS rule
 *
 * \param sheet	   The stylesheet context
 * \param rule	   The rule to add to (must be of type CSS_RULE_CHARSET)
 * \param charset  The charset
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__stylesheet_rule_set_charset(css_stylesheet *sheet,
		css_rule *rule, lwc_string *charset)
{
	css_rule_charset *r = (css_rule_charset *) rule;

	if (sheet == NULL || rule == NULL || charset == NULL)
		return CSS_BADPARM;

	/* Ensure rule is a CSS_RULE_CHARSET */
	assert(rule->type == CSS_RULE_CHARSET);

	/* Set rule's encoding field */
	r->encoding = lwc_string_ref(charset);

	return CSS_OK;
}


/**
 * Set the necessary data to import a stylesheet associated with a rule
 *
 * \param sheet	  The stylesheet context
 * \param rule	  The rule to add to (must be of type CSS_RULE_IMPORT)
 * \param url	  The URL of the imported stylesheet
 * \param media	  The applicable media types for the imported stylesheet
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__stylesheet_rule_set_nascent_import(css_stylesheet *sheet,
		css_rule *rule, lwc_string *url,
		css_mq_query *media)
{
	css_rule_import *r = (css_rule_import *) rule;

	if (sheet == NULL || rule == NULL || url == NULL)
		return CSS_BADPARM;

	/* Ensure rule is a CSS_RULE_IMPORT */
	assert(rule->type == CSS_RULE_IMPORT);

	/* Set the rule's sheet field */
	r->url = lwc_string_ref(url);
	r->media = media;

	return CSS_OK;
}

/**
 * Set the media of an @media rule
 *
 * \param sheet	 The stylesheet context
 * \param rule	 The rule to add to (must be of type CSS_RULE_MEDIA)
 * \param media	 The applicable media types for the rule
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__stylesheet_rule_set_media(css_stylesheet *sheet,
		css_rule *rule, css_mq_query *media)
{
	css_rule_media *r = (css_rule_media *) rule;

	if (sheet == NULL || rule == NULL)
		return CSS_BADPARM;

	/* Ensure rule is a CSS_RULE_MEDIA */
	assert(rule->type == CSS_RULE_MEDIA);

	/* Set the rule's media */
	r->media = media;

	return CSS_OK;
}

/**
 * Set the outcome of an @supports rule's condition
 *
 * \param sheet	   The stylesheet context
 * \param rule	   The rule to set (must be of type CSS_RULE_SUPPORTS)
 * \param matched  Whether the condition evaluated to true
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__stylesheet_rule_set_supports(css_stylesheet *sheet,
		css_rule *rule, bool matched)
{
	css_rule_supports *r = (css_rule_supports *) rule;

	if (sheet == NULL || rule == NULL)
		return CSS_BADPARM;

	/* Ensure rule is a CSS_RULE_SUPPORTS */
	assert(rule->type == CSS_RULE_SUPPORTS);

	r->matched = matched;

	return CSS_OK;
}

/**
 * Set an @page rule selector
 *
 * \param sheet	    The stylesheet context
 * \param rule	    The rule to add to (must be of type CSS_RULE_PAGE)
 * \param selector  The page selector
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__stylesheet_rule_set_page_selector(css_stylesheet *sheet,
		css_rule *rule, css_selector *selector)
{
	css_rule_page *r = (css_rule_page *) rule;

	if (sheet == NULL || rule == NULL || selector == NULL)
		return CSS_BADPARM;

	/* Ensure rule is a CSS_RULE_PAGE */
	assert(rule->type == CSS_RULE_PAGE);

	/** \todo validate selector */

	/* Set the rule's selector */
	r->selector = selector;

	/* Set selector's rule field */
	selector->rule = rule;

	return CSS_OK;
}

/**
 * Add a rule to a stylesheet
 *
 * \param sheet	  The stylesheet to add to
 * \param rule	  The rule to add
 * \param parent  The parent rule, or NULL for a top-level rule
 * \return CSS_OK on success, appropriate error otherwise
 */
/**
 * Set the name of an @keyframes rule
 *
 * \param sheet  The stylesheet context
 * \param rule   The rule to set (must be of type CSS_RULE_KEYFRAMES)
 * \param name   The name; the rule takes the reference
 * 
eturn CSS_OK on success, appropriate error otherwise
 */
css_error css__stylesheet_rule_set_keyframes_name(css_stylesheet *sheet,
		css_rule *rule, lwc_string *name)
{
	css_rule_keyframes *kf = (css_rule_keyframes *) rule;

	UNUSED(sheet);

	if (rule == NULL || name == NULL)
		return CSS_BADPARM;

	assert(rule->type == CSS_RULE_KEYFRAMES);

	if (kf->name != NULL)
		lwc_string_unref(kf->name);

	kf->name = name;

	return CSS_OK;
}

/**
 * Set the offsets a keyframe block applies at
 *
 * \param sheet      The stylesheet context
 * \param rule       The rule to set (must be of type CSS_RULE_KEYFRAME)
 * \param offsets    Offsets as a fraction of the animation; the rule takes
 *                   ownership of the array
 * \param n_offsets  How many there are
 * 
eturn CSS_OK on success, appropriate error otherwise
 */
css_error css__stylesheet_rule_set_keyframe_offsets(css_stylesheet *sheet,
		css_rule *rule, css_fixed *offsets, uint32_t n_offsets)
{
	css_rule_keyframe *k = (css_rule_keyframe *) rule;

	UNUSED(sheet);

	if (rule == NULL || offsets == NULL || n_offsets == 0)
		return CSS_BADPARM;

	assert(rule->type == CSS_RULE_KEYFRAME);

	if (k->offsets != NULL)
		free(k->offsets);

	k->offsets = offsets;
	k->n_offsets = n_offsets;

	return CSS_OK;
}

css_error css__stylesheet_add_rule(css_stylesheet *sheet, css_rule *rule,
		css_rule *parent)
{
	css_error error;

	if (sheet == NULL || rule == NULL)
		return CSS_BADPARM;

	/* Need to fill in rule's index field before adding selectors
	 * because selector chains consider the rule index for sort order
	 */
	rule->index = sheet->rule_count;

	/* Mark the selectors as layered if any enclosing rule is an @layer
	 * block, before they are hashed: the hash chains are sorted on the
	 * cascade rank, which the flag is part of. The parent chain above
	 * `parent` is already linked (parents are added before their children);
	 * `parent` itself is only linked to `rule` further down. */
	if (rule->type == CSS_RULE_SELECTOR) {
		const css_rule *p;
		uint32_t layer = CSS_LAYER_UNLAYERED;

		/* The OUTERMOST enclosing layer, not the innermost: a nested
		 * `@layer a { @layer b { ... } }` is a sub-layer of `a` and
		 * sorts inside a's band, so a's ordinal is the one that keeps
		 * it ordered against the sheet's other top-level layers. */
		for (p = parent; p != NULL;
				p = (p->ptype == CSS_RULE_PARENT_RULE) ?
						p->parent : NULL) {
			if (p->type == CSS_RULE_MEDIA &&
					((const css_rule_media *) p)->is_layer) {
				layer = ((const css_rule_media *) p)->layer_ord;
			}
		}

		if (layer != CSS_LAYER_UNLAYERED) {
			css_rule_selector *rs = (css_rule_selector *) rule;
			uint32_t i;

			for (i = 0; i < rule->items; i++) {
				if (rs->selectors[i] != NULL)
					rs->selectors[i]->data.layer = layer;
			}
		}
	}

	/* Add any selectors to the hash */
	error = _add_selectors(sheet, rule);
	if (error != CSS_OK)
		return error;

	/* Add to the sheet's size */
	sheet->size += _rule_size(rule);

	if (parent != NULL) {
		css_rule **first_child, **last_child;

		/* Parent must be a conditional group rule, or NULL.  Both
		 * kinds keep their children in an identical pair of list
		 * pointers, so the insertion below is common to them. */
		if (parent->type == CSS_RULE_MEDIA) {
			css_rule_media *media = (css_rule_media *) parent;

			first_child = &media->first_child;
			last_child = &media->last_child;
		} else if (parent->type == CSS_RULE_KEYFRAMES) {
			css_rule_keyframes *kf = (css_rule_keyframes *) parent;

			first_child = &kf->first_child;
			last_child = &kf->last_child;
		} else {
			css_rule_supports *supports =
					(css_rule_supports *) parent;

			assert(parent->type == CSS_RULE_SUPPORTS);

			first_child = &supports->first_child;
			last_child = &supports->last_child;
		}

		/* Add rule to parent */
		rule->ptype = CSS_RULE_PARENT_RULE;
		rule->parent = parent;
		sheet->rule_count++;

		if (*last_child == NULL) {
			rule->prev = rule->next = NULL;
			*first_child = *last_child = rule;
		} else {
			(*last_child)->next = rule;
			rule->prev = *last_child;
			rule->next = NULL;
			*last_child = rule;
		}
	} else {
		/* Add rule to sheet */
		rule->ptype = CSS_RULE_PARENT_STYLESHEET;
		rule->parent = sheet;
		sheet->rule_count++;

		if (sheet->last_rule == NULL) {
			rule->prev = rule->next = NULL;
			sheet->rule_list = sheet->last_rule = rule;
		} else {
			sheet->last_rule->next = rule;
			rule->prev = sheet->last_rule;
			rule->next = NULL;
			sheet->last_rule = rule;
		}
	}

	/** \todo needs to trigger some event announcing styles have changed */

	return CSS_OK;
}

/**
 * Remove a rule from a stylesheet
 *
 * \param sheet	 The sheet to remove from
 * \param rule	 The rule to remove
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__stylesheet_remove_rule(css_stylesheet *sheet, css_rule *rule)
{
	css_error error;

	if (sheet == NULL || rule == NULL)
		return CSS_BADPARM;

	error = _remove_selectors(sheet, rule);
	if (error != CSS_OK)
		return error;

	/* Reduce sheet's size */
	sheet->size -= _rule_size(rule);

	if (rule->next == NULL)
		sheet->last_rule = rule->prev;
	else
		rule->next->prev = rule->prev;

	if (rule->prev == NULL)
		sheet->rule_list = rule->next;
	else
		rule->prev->next = rule->next;

	/* Invalidate linkage fields */
	rule->parent = NULL;
	rule->prev = NULL;
	rule->next = NULL;

	/**\ todo renumber subsequent rules? may not be necessary, as there's
	 * only an expectation that rules which occur later in the stylesheet
	 * have a higher index than those that appear earlier. There's no
	 * guarantee that the number space is continuous. */

	/** \todo needs to trigger some event announcing styles have changed */

	return CSS_OK;
}

/******************************************************************************
 * Private API below here						      *
 ******************************************************************************/

/**
 * Add selectors in a rule to the hash
 *
 * \param sheet	 Stylesheet containing hash
 * \param rule	 Rule to consider
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error _add_selectors(css_stylesheet *sheet, css_rule *rule)
{
	css_error error;

	if (sheet == NULL || rule == NULL)
		return CSS_BADPARM;

	/* Rule must not be in sheet */
	assert(rule->parent == NULL);

	switch (rule->type) {
	case CSS_RULE_SELECTOR:
	{
		css_rule_selector *s = (css_rule_selector *) rule;
		int32_t i;

		for (i = 0; i < rule->items; i++) {
			css_selector *sel = s->selectors[i];

			error = css__selector_hash_insert(
					sheet->selectors, sel);
			if (error != CSS_OK) {
				/* Failed, revert our changes */
				for (i--; i >= 0; i--) {
					sel = s->selectors[i];

					/* Ignore errors */
					css__selector_hash_remove(
							sheet->selectors, sel);
				}

				return error;
			}
		}
	}
		break;
	case CSS_RULE_MEDIA:
	case CSS_RULE_SUPPORTS:
	{
		css_rule *r;

		for (r = _rule_first_child(rule); r != NULL; r = r->next) {
			error = _add_selectors(sheet, r);
			if (error != CSS_OK) {
				/* Failed, revert our changes */
				for (r = r->prev; r != NULL; r = r->prev) {
					_remove_selectors(sheet, r);
				}

				return error;
			}
		}
	}
		break;
	}

	return CSS_OK;
}

/**
 * Remove selectors in a rule from the hash
 *
 * \param sheet	 Stylesheet containing hash
 * \param rule	 Rule to consider
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error _remove_selectors(css_stylesheet *sheet, css_rule *rule)
{
	css_error error;

	if (sheet == NULL || rule == NULL)
		return CSS_BADPARM;

	switch (rule->type) {
	case CSS_RULE_SELECTOR:
	{
		css_rule_selector *s = (css_rule_selector *) rule;
		int32_t i;

		for (i = 0; i < rule->items; i++) {
			css_selector *sel = s->selectors[i];

			error = css__selector_hash_remove(sheet->selectors, sel);
			if (error != CSS_OK)
				return error;
		}
	}
		break;
	case CSS_RULE_MEDIA:
	case CSS_RULE_SUPPORTS:
	{
		css_rule *r;

		for (r = _rule_first_child(rule); r != NULL; r = r->next) {
			error = _remove_selectors(sheet, r);
			if (error != CSS_OK)
				return error;
		}
	}
		break;
	}

	return CSS_OK;
}

/**
 * Calculate the size of a rule
 *
 * \param r  Rule to consider
 * \return Size in bytes
 *
 * \note The returned size does not include interned strings.
 */
size_t _rule_size(const css_rule *r)
{
	size_t bytes = 0;

	if (r->type == CSS_RULE_SELECTOR) {
		const css_rule_selector *rs = (const css_rule_selector *) r;
		uint32_t i;

		bytes += sizeof(css_rule_selector);

		/* Process selector chains */
		bytes += r->items * sizeof(css_selector *);
		for (i = 0; i < r->items; i++) {
			const css_selector *s = rs->selectors[i];

			do {
				const css_selector_detail *d = &s->data;

				bytes += sizeof(css_selector);

				while (d->next) {
					bytes += sizeof(css_selector_detail);
					d++;
				}

				s = s->combinator;
			} while (s != NULL);
		}

		if (rs->style != NULL)
			bytes += (rs->style->used * sizeof(css_code_t));
	} else if (r->type == CSS_RULE_CHARSET) {
		bytes += sizeof(css_rule_charset);
	} else if (r->type == CSS_RULE_IMPORT) {
		bytes += sizeof(css_rule_import);
	} else if (r->type == CSS_RULE_MEDIA || r->type == CSS_RULE_SUPPORTS) {
		const css_rule *c;

		bytes += (r->type == CSS_RULE_MEDIA) ?
				sizeof(css_rule_media) :
				sizeof(css_rule_supports);

		/* Process children */
		for (c = _rule_first_child(r); c != NULL; c = c->next)
			bytes += _rule_size(c);
	} else if (r->type == CSS_RULE_KEYFRAMES) {
		const css_rule *c;

		bytes += sizeof(css_rule_keyframes);

		for (c = _rule_first_child(r); c != NULL; c = c->next)
			bytes += _rule_size(c);
	} else if (r->type == CSS_RULE_KEYFRAME) {
		const css_rule_keyframe *k = (const css_rule_keyframe *) r;

		bytes += sizeof(css_rule_keyframe);
		bytes += k->n_offsets * sizeof(css_fixed);

		if (k->style != NULL)
			bytes += (k->style->used * sizeof(css_code_t));
	} else if (r->type == CSS_RULE_FONT_FACE) {
		const css_rule_font_face *rf = (const css_rule_font_face *) r;

		bytes += sizeof(css_rule_font_face);

		if (rf->font_face != NULL)
			bytes += sizeof(css_font_face);
	} else if (r->type == CSS_RULE_PAGE) {
		const css_rule_page *rp = (const css_rule_page *) r;
		const css_selector *s = rp->selector;

		/* Process selector chain */
		while (s != NULL) {
			const css_selector_detail *d = &s->data;

			bytes += sizeof(css_selector);

			while (d->next) {
				bytes += sizeof(css_selector_detail);
				d++;
			}

			s = s->combinator;
		}

		if (rp->style != NULL)
			bytes += (rp->style->used * sizeof(css_code_t));
	}

	return bytes;
}


/******************************************************************************
 * Cascade layer registry                                                     *
 ******************************************************************************/

/* One ordered list of layer names for the process. See css__layer_ordinal()
 * in stylesheet.h for why it is not per-stylesheet.
 *
 * Never reset: the compiled-sheet cache hands the same parsed sheet back to a
 * later page, ordinals and all, so a per-document reset would leave those
 * baked ordinals pointing into a table that had been renumbered underneath
 * them. Names are design-system-specific and the list is capped, so carrying
 * it for the life of the process costs a few hundred bytes. */
static lwc_string *layer_names[CSS_LAYER_MAX - CSS_LAYER_FIRST + 1];
static uint32_t layer_count;

/* exported interface documented in stylesheet.h */
uint32_t css__layer_ordinal(lwc_string *name)
{
	uint32_t i;

	/* An anonymous `@layer { ... }` is its own layer, unnameable and
	 * unmergeable, and it sorts where it appears. Give it the next
	 * ordinal without recording a name. */
	if (name == NULL) {
		if (layer_count < CSS_LAYER_MAX - CSS_LAYER_FIRST + 1) {
			layer_names[layer_count] = NULL;
			layer_count++;
		}
		return CSS_LAYER_FIRST + layer_count - 1;
	}

	for (i = 0; i < layer_count; i++) {
		bool match = false;

		if (layer_names[i] != NULL &&
				lwc_string_isequal(layer_names[i], name,
					&match) == lwc_error_ok && match)
			return CSS_LAYER_FIRST + i;
	}

	if (layer_count >= CSS_LAYER_MAX - CSS_LAYER_FIRST + 1) {
		/* Out of ordinals: everything further shares the top layer,
		 * which is no worse than the flat "layered" rank this
		 * replaced. */
		return CSS_LAYER_MAX;
	}

	layer_names[layer_count] = lwc_string_ref(name);
	layer_count++;

	return CSS_LAYER_FIRST + layer_count - 1;
}
