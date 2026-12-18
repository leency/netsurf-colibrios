/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

/* Answering "can you parse this?" from outside the parser.
 *
 * CSSOM asks the question constantly: `CSS.supports()` is an `@supports`
 * condition spelled for script, and a `style.foo = bar` assignment must leave
 * the declaration alone when `bar` does not parse. Both want the same answer
 * the `@supports` implementation already computes, so both are routed into it
 * rather than given a table of their own to fall out of date.
 *
 * The condition is evaluated by parsing a throwaway sheet holding nothing but
 * the `@supports` rule. That is not the cheapest route -- it builds a lexer
 * and a parser to read a dozen tokens -- but it is the only one that cannot
 * disagree with what a real sheet would do, which is the entire point. The
 * caller is expected to cache: see the memo in the CSSOM binding.
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <libcss/query.h>

#include "stylesheet.h"
#include "parse/propstrings.h"

uint32_t css_property_count(void)
{
	return LAST_PROP + 1 - FIRST_PROP;
}

css_error css_property_name(uint32_t idx, const char **name, size_t *len)
{
	if (name == NULL || len == NULL || idx >= css_property_count())
		return CSS_BADPARM;

	*name = stringmap[FIRST_PROP + idx].data;
	*len = stringmap[FIRST_PROP + idx].len;

	return CSS_OK;
}

/**
 * URL resolver for the throwaway sheet
 *
 * A condition can mention a url() -- `(background-image: url(x))` -- and the
 * parser resolves one as it goes. There is no document here to resolve
 * against, and the answer does not depend on the result, so the relative
 * reference is handed back unchanged.
 */
static css_error query_resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	UNUSED(pw);
	UNUSED(base);

	*abs = lwc_string_ref(rel);

	return CSS_OK;
}

css_error css_supports(const char *condition, size_t len,
		css_color_resolution_fn color, void *color_pw, bool *result)
{
	static const char prefix[] = "@supports ";
	static const char suffix[] = " {}";
	css_stylesheet_params params;
	css_stylesheet *sheet = NULL;
	css_rule *rule;
	css_error error;
	uint8_t *text;
	size_t textlen;
	bool matched = false;
	bool found = false;

	if (condition == NULL || result == NULL)
		return CSS_BADPARM;

	/* An empty condition is not a condition. Catching it here keeps the
	 * parser from seeing `@supports {}`, which is a different (and
	 * malformed) rule rather than a condition that is merely false. */
	if (len == 0)
		return CSS_INVALID;

	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.charset = "UTF-8";
	params.charset_is_fallback = false;
	params.url = "";
	params.title = NULL;
	params.allow_quirks = false;
	params.inline_style = false;
	params.resolve = query_resolve_url;
	params.resolve_pw = NULL;
	params.import = NULL;
	params.import_pw = NULL;
	/* Whether `(color: buttonface)` parses depends on the client: libcss
	 * has no system palette of its own. Probing without the resolver the
	 * client's sheets use would answer false for a declaration those
	 * sheets accept. */
	params.color = color;
	params.color_pw = color_pw;
	params.font = NULL;
	params.font_pw = NULL;

	error = css_stylesheet_create(&params, &sheet);
	if (error != CSS_OK)
		return error;

	textlen = (sizeof(prefix) - 1) + len + (sizeof(suffix) - 1);
	text = malloc(textlen);
	if (text == NULL) {
		css_stylesheet_destroy(sheet);
		return CSS_NOMEM;
	}

	memcpy(text, prefix, sizeof(prefix) - 1);
	memcpy(text + sizeof(prefix) - 1, condition, len);
	memcpy(text + sizeof(prefix) - 1 + len, suffix, sizeof(suffix) - 1);

	error = css_stylesheet_append_data(sheet, text, textlen);
	if (error == CSS_NEEDDATA)
		error = CSS_OK;
	if (error == CSS_OK)
		error = css_stylesheet_data_done(sheet);

	free(text);

	if (error != CSS_OK) {
		css_stylesheet_destroy(sheet);
		return error;
	}

	/* The parser evaluates the condition as it reads the prelude and
	 * stores the answer on the rule, whether or not it matched. No rule
	 * at all means the prelude was not a condition. */
	for (rule = sheet->rule_list; rule != NULL; rule = rule->next) {
		if (rule->type == CSS_RULE_SUPPORTS) {
			matched = ((css_rule_supports *) rule)->matched;
			found = true;
			break;
		}
	}

	css_stylesheet_destroy(sheet);

	if (!found)
		return CSS_INVALID;

	*result = matched;

	return CSS_OK;
}

#include "select/font_face.h"

/* Exported function, documented in include/libcss/query.h */
css_error css_font_face_descriptor_supported(const char *name, size_t namelen,
		const char *value, size_t valuelen, bool *result)
{
	static const char prefix[] = "@font-face{";
	static const char suffix[] = "}";
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_rule *rule;
	char *text;
	size_t textlen;
	css_error error;

	if (name == NULL || value == NULL || result == NULL)
		return CSS_BADPARM;

	*result = false;

	if (namelen == 0 || valuelen == 0)
		return CSS_OK;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.charset = "UTF-8";
	params.charset_is_fallback = false;
	params.url = "";
	params.resolve = query_resolve_url;

	error = css_stylesheet_create(&params, &sheet);
	if (error != CSS_OK)
		return error;

	textlen = (sizeof(prefix) - 1) + namelen + 1 + valuelen +
			(sizeof(suffix) - 1);
	text = malloc(textlen);
	if (text == NULL) {
		css_stylesheet_destroy(sheet);
		return CSS_NOMEM;
	}

	memcpy(text, prefix, sizeof(prefix) - 1);
	memcpy(text + sizeof(prefix) - 1, name, namelen);
	text[sizeof(prefix) - 1 + namelen] = ':';
	memcpy(text + sizeof(prefix) + namelen, value, valuelen);
	memcpy(text + sizeof(prefix) + namelen + valuelen, suffix,
			sizeof(suffix) - 1);

	error = css_stylesheet_append_data(sheet, (const uint8_t *) text,
			textlen);
	if (error == CSS_NEEDDATA)
		error = CSS_OK;
	if (error == CSS_OK)
		error = css_stylesheet_data_done(sheet);

	free(text);

	if (error != CSS_OK) {
		css_stylesheet_destroy(sheet);
		return error;
	}

	/* The block held one declaration: the descriptor took if the rule
	 * records any descriptor at all. */
	for (rule = sheet->rule_list; rule != NULL; rule = rule->next) {
		if (rule->type == CSS_RULE_FONT_FACE) {
			const css_font_face *ff =
					((css_rule_font_face *) rule)->font_face;

			*result = (ff != NULL && ff->set_mask != 0);
			break;
		}
	}

	css_stylesheet_destroy(sheet);

	return CSS_OK;
}
