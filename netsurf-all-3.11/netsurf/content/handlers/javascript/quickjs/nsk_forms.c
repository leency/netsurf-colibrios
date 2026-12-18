/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 */

/**
 * \file
 * Constraint validation, shared by every form-control binding.
 *
 * See nsk_forms.h for why this exists.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>

#include <dom/html/html_input_element.h>
#include <dom/html/html_select_element.h>
#include <dom/html/html_option_element.h>
#include <dom/html/html_text_area_element.h>

#include "utils/corestrings.h"
#include "html/private.h"

#include "javascript/quickjs/nsk_forms.h"

/* ---- small helpers ------------------------------------------------------ */

/* Attribute names as dom_strings.
 *
 * Most of these are not in corestrings, and on this port every malloc costs a
 * 4 KiB page, so they are made once and kept rather than built per lookup. */
static dom_string *nsk_attr_string(const char *name)
{
	static struct {
		const char *name;
		dom_string *str;
	} cache[16];
	static unsigned int used = 0;
	unsigned int i;
	dom_string *str = NULL;

	for (i = 0; i < used; i++) {
		if (strcmp(cache[i].name, name) == 0) {
			return cache[i].str;
		}
	}

	if (dom_string_create((const uint8_t *)name, strlen(name),
			      &str) != DOM_NO_ERR) {
		return NULL;
	}

	if (used < (sizeof(cache) / sizeof(cache[0]))) {
		cache[used].name = name;
		cache[used].str = str;
		used++;
	}

	return str;
}

/* An attribute's value as a NUL-terminated copy in `buf`, or NULL when the
 * attribute is absent. Callers only ever want short values (a type, a number,
 * a pattern), and a truncated pattern is safer than a heap allocation here. */
static const char *nsk_attr(dom_node *node, const char *name,
			    char *buf, size_t buflen)
{
	dom_string *key = nsk_attr_string(name);
	dom_string *val = NULL;
	size_t n;

	buf[0] = '\0';

	if (key == NULL || node == NULL) {
		return NULL;
	}

	if (dom_element_get_attribute((dom_element *)node, key,
				      &val) != DOM_NO_ERR || val == NULL) {
		return NULL;
	}

	n = dom_string_byte_length(val);
	if (n >= buflen) {
		n = buflen - 1;
	}
	memcpy(buf, dom_string_data(val), n);
	buf[n] = '\0';
	dom_string_unref(val);

	return buf;
}

static bool nsk_has_attr(dom_node *node, const char *name)
{
	dom_string *key = nsk_attr_string(name);
	bool has = false;

	if (key == NULL || node == NULL) {
		return false;
	}

	dom_element_has_attribute((dom_element *)node, key, &has);

	return has;
}

/** the element's tag name, uppercased by libdom for HTML */
static bool nsk_is_tag(dom_node *node, const char *upper)
{
	dom_string *name = NULL;
	bool match;

	if (node == NULL ||
	    dom_node_get_node_name(node, &name) != DOM_NO_ERR ||
	    name == NULL) {
		return false;
	}

	match = (strlen(upper) == dom_string_byte_length(name)) &&
		(strncasecmp(dom_string_data(name), upper,
			     strlen(upper)) == 0);
	dom_string_unref(name);

	return match;
}

/** an <input>'s type, lowercased, defaulting to "text" */
static void nsk_input_type(dom_node *node, char *buf, size_t buflen)
{
	char raw[32];
	size_t i;

	if (nsk_attr(node, "type", raw, sizeof(raw)) == NULL ||
	    raw[0] == '\0') {
		strncpy(buf, "text", buflen - 1);
		buf[buflen - 1] = '\0';
		return;
	}

	for (i = 0; raw[i] != '\0' && i < buflen - 1; i++) {
		buf[i] = (raw[i] >= 'A' && raw[i] <= 'Z') ? raw[i] + 32 : raw[i];
	}
	buf[i] = '\0';
}

/** the control's current value; the returned dom_string is owned by the
 * caller, or NULL when the control has no value concept */
static dom_string *nsk_control_value(dom_node *node)
{
	dom_string *val = NULL;

	if (nsk_is_tag(node, "INPUT")) {
		dom_html_input_element_get_value(
			(dom_html_input_element *)node, &val);
	} else if (nsk_is_tag(node, "TEXTAREA")) {
		dom_html_text_area_element_get_value(
			(dom_html_text_area_element *)node, &val);
	} else if (nsk_is_tag(node, "SELECT")) {
		dom_html_select_element_get_value(
			(dom_html_select_element *)node, &val);
	}

	return val;
}

/* ---- content attribute reflection --------------------------------------- */

JSValue nsk_reflect_str_get(JSContext *ctx, dom_node *node, const char *attr)
{
	dom_string *key = nsk_attr_string(attr);
	dom_string *val = NULL;

	if (key == NULL ||
	    dom_element_get_attribute((dom_element *)node, key,
				      &val) != DOM_NO_ERR) {
		val = NULL;
	}
	return nsq_dom_string_take(ctx, val, false);
}

JSValue nsk_reflect_str_set(JSContext *ctx, dom_node *node, const char *attr,
			    JSValueConst v)
{
	dom_string *key = nsk_attr_string(attr);
	dom_string *val = NULL;

	if (key == NULL) {
		return JS_UNDEFINED;
	}
	if (nsq_to_dom_string_nullable(ctx, v, &val) != 0) {
		return JS_EXCEPTION;
	}
	if (val == NULL &&
	    dom_string_create((const uint8_t *)"", 0, &val) != DOM_NO_ERR) {
		return JS_UNDEFINED;
	}
	dom_element_set_attribute((dom_element *)node, key, val);
	dom_string_unref(val);
	return JS_UNDEFINED;
}

JSValue nsk_reflect_bool_get(JSContext *ctx, dom_node *node, const char *attr)
{
	return JS_NewBool(ctx, nsk_has_attr(node, attr));
}

JSValue nsk_reflect_bool_set(JSContext *ctx, dom_node *node, const char *attr,
			     JSValueConst v)
{
	dom_string *key = nsk_attr_string(attr);

	if (key == NULL) {
		return JS_UNDEFINED;
	}

	if (JS_ToBool(ctx, v) > 0) {
		dom_string *val = NULL;

		if (dom_string_create((const uint8_t *)"", 0,
				      &val) == DOM_NO_ERR) {
			dom_element_set_attribute((dom_element *)node, key,
						  val);
			dom_string_unref(val);
		}
	} else {
		dom_element_remove_attribute((dom_element *)node, key);
	}
	return JS_UNDEFINED;
}

JSValue nsk_reflect_long_get(JSContext *ctx, dom_node *node, const char *attr,
			     long dflt)
{
	char buf[32];
	char *end = NULL;
	long v;

	if (nsk_attr(node, attr, buf, sizeof(buf)) == NULL || buf[0] == '\0') {
		return JS_NewInt32(ctx, (int32_t)dflt);
	}

	v = strtol(buf, &end, 10);
	if (end == buf) {
		v = dflt;
	}
	return JS_NewInt32(ctx, (int32_t)v);
}

JSValue nsk_reflect_long_set(JSContext *ctx, dom_node *node, const char *attr,
			     JSValueConst v)
{
	dom_string *key = nsk_attr_string(attr);
	dom_string *val = NULL;
	char buf[32];
	int32_t i;
	int n;

	if (key == NULL) {
		return JS_UNDEFINED;
	}
	if (JS_ToInt32(ctx, &i, v) != 0) {
		return JS_EXCEPTION;
	}

	n = snprintf(buf, sizeof(buf), "%ld", (long)i);
	if (n < 0 ||
	    dom_string_create((const uint8_t *)buf, (size_t)n,
			      &val) != DOM_NO_ERR) {
		return JS_UNDEFINED;
	}

	dom_element_set_attribute((dom_element *)node, key, val);
	dom_string_unref(val);
	return JS_UNDEFINED;
}

/* ---- custom validity ---------------------------------------------------- */

/* setCustomValidity()'s message is script state with no home in the DOM: it is
 * not an attribute (it must not serialise, and must not be visible to CSS or
 * to getAttribute), so it hangs off the node as user data. */
static void nsk_custom_validity_handler(dom_node_operation operation,
					dom_string *key,
					void *data,
					struct dom_node *src,
					struct dom_node *dst)
{
	char *msg = (char *)data;

	(void)src;

	if (data == NULL ||
	    dom_string_isequal(key,
			corestring_dom___ns_key_custom_validity) == false) {
		return;
	}

	switch (operation) {
	case DOM_NODE_CLONED:
	case DOM_NODE_IMPORTED:
	case DOM_NODE_ADOPTED:
		/* A clone starts with no custom error, which is what the spec
		 * says: the flag is not a content attribute. */
		(void)dst;
		break;

	case DOM_NODE_DELETED:
		free(msg);
		break;

	default:
		break;
	}
}

static const char *nsk_get_custom_validity(dom_node *node)
{
	char *msg = NULL;

	if (node == NULL ||
	    dom_node_get_user_data(node,
				   corestring_dom___ns_key_custom_validity,
				   &msg) != DOM_NO_ERR) {
		return NULL;
	}

	return (msg != NULL && msg[0] != '\0') ? msg : NULL;
}

JSValue nsk_set_custom_validity(JSContext *ctx, dom_node *node, JSValueConst v)
{
	const char *s = NULL;
	char *copy;
	char *old = NULL;

	if (!JS_IsNull(v) && !JS_IsUndefined(v)) {
		s = JS_ToCString(ctx, v);
		if (s == NULL) {
			return JS_EXCEPTION;
		}
	}
	copy = strdup(s != NULL ? s : "");
	JS_FreeCString(ctx, s);
	if (copy == NULL) {
		return JS_UNDEFINED;
	}

	if (dom_node_set_user_data(node,
				   corestring_dom___ns_key_custom_validity,
				   copy, nsk_custom_validity_handler,
				   &old) != DOM_NO_ERR) {
		free(copy);
		return JS_UNDEFINED;
	}

	free(old);
	return JS_UNDEFINED;
}

/* ---- the constraints ---------------------------------------------------- */

struct nsk_validity {
	bool value_missing;
	bool type_mismatch;
	bool pattern_mismatch;
	bool too_long;
	bool too_short;
	bool range_underflow;
	bool range_overflow;
	bool step_mismatch;
	bool bad_input;
	bool custom_error;
	bool valid;
};

/** a valid floating-point number per the HTML syntax, into *out */
static bool nsk_parse_number(const char *s, double *out)
{
	char *end = NULL;
	double v;

	if (s == NULL || s[0] == '\0') {
		return false;
	}

	v = strtod(s, &end);
	if (end == s || *end != '\0' || !isfinite(v)) {
		return false;
	}

	*out = v;
	return true;
}

/** the numeric types whose min/max/step are plain numbers */
static bool nsk_type_is_numeric(const char *type)
{
	return (strcmp(type, "number") == 0) || (strcmp(type, "range") == 0);
}

/* An e-mail address per HTML's deliberately loose definition: one @, a
 * non-empty local part with no spaces, and a domain of dot-separated labels of
 * letters, digits and hyphens. Not RFC 5322 -- the spec says so itself. */
static bool nsk_valid_email(const char *s)
{
	const char *at = strchr(s, '@');
	const char *p;
	size_t label = 0;

	if (at == NULL || at == s || at[1] == '\0' ||
	    strchr(at + 1, '@') != NULL) {
		return false;
	}

	for (p = s; p < at; p++) {
		if (*p <= ' ' || *p == '"' || *p == ',' || *p == '[' ||
		    *p == ']' || *p == '\\') {
			return false;
		}
	}

	for (p = at + 1; *p != '\0'; p++) {
		if (*p == '.') {
			if (label == 0) {
				return false;
			}
			label = 0;
			continue;
		}
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
		      (*p >= '0' && *p <= '9') || *p == '-')) {
			return false;
		}
		label++;
	}

	return label > 0;
}

/* An absolute URL: a scheme, then a colon, and something after it. That is
 * exactly what type=url requires -- "foo" fails, "http://foo.org" passes. */
static bool nsk_valid_url(const char *s)
{
	const char *p = s;

	if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z'))) {
		return false;
	}

	for (; *p != '\0' && *p != ':'; p++) {
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
		      (*p >= '0' && *p <= '9') || *p == '+' || *p == '-' ||
		      *p == '.')) {
			return false;
		}
	}

	return (*p == ':') && (p[1] != '\0') && (strchr(s, ' ') == NULL);
}

/* pattern="" is a regular expression, and the only regular expression engine
 * in this build is the script engine's own. Compiling through it costs a
 * couple of calls and gets the exact dialect a page's author tested against,
 * which no hand-rolled matcher would.
 *
 * The pattern is anchored and wrapped in a non-capturing group, per spec, so
 * that alternations bind the way authors expect. A pattern that does not
 * compile is ignored -- again per spec. */
static bool nsk_pattern_matches(JSContext *ctx, const char *pattern,
				const char *value)
{
	char anchored[512];

	if (snprintf(anchored, sizeof(anchored), "^(?:%s)$", pattern) < 0) {
		return true;
	}
	/* the realm's own RegExp, not one a page put on the global; a
	 * pattern that does not compile does not apply */
	return nsq_regexp_test(ctx, anchored, "v", value) != 0;
}

/* exported interface documented in nsk_forms.h */
bool nsk_pattern_mismatch(JSContext *ctx, dom_node *node)
{
	char pattern[512];
	char value[512];
	dom_string *val;
	size_t n;
	bool bad;

	if (ctx == NULL || node == NULL || !nsk_is_tag(node, "INPUT")) {
		return false;
	}

	if (nsk_attr(node, "pattern", pattern, sizeof(pattern)) == NULL ||
	    pattern[0] == '\0') {
		return false;
	}

	val = nsk_control_value(node);
	if (val == NULL) {
		return false;
	}

	n = dom_string_byte_length(val);
	if (n == 0) {
		/* An empty value is `required`'s business, not `pattern`'s. */
		dom_string_unref(val);
		return false;
	}
	if (n >= sizeof(value)) {
		n = sizeof(value) - 1;
	}
	memcpy(value, dom_string_data(val), n);
	value[n] = '\0';
	dom_string_unref(val);

	bad = !nsk_pattern_matches(ctx, pattern, value);

	return bad;
}

/* Is the control inside a disabled <fieldset>? A disabled fieldset disables
 * every descendant control except those in its first <legend>. */
static bool nsk_in_disabled_fieldset(dom_node *node)
{
	dom_node *n = dom_node_ref(node);

	while (true) {
		dom_node *parent = NULL;

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
			parent = NULL;
		}
		dom_node_unref(n);
		n = parent;

		if (n == NULL) {
			return false;
		}

		if (nsk_is_tag(n, "FIELDSET") && nsk_has_attr(n, "disabled")) {
			dom_node_unref(n);
			return true;
		}
	}
}

/* Is the control inside a <datalist>? Those are suggestions, not submitted
 * values, and are barred from validation. */
static bool nsk_in_datalist(dom_node *node)
{
	dom_node *n = dom_node_ref(node);

	while (true) {
		dom_node *parent = NULL;

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
			parent = NULL;
		}
		dom_node_unref(n);
		n = parent;

		if (n == NULL) {
			return false;
		}

		if (nsk_is_tag(n, "DATALIST")) {
			dom_node_unref(n);
			return true;
		}
	}
}

bool nsk_will_validate(dom_node *node)
{
	char type[32];

	if (node == NULL) {
		return false;
	}

	/* Never candidates: they submit nothing a constraint could describe. */
	if (nsk_is_tag(node, "OUTPUT") || nsk_is_tag(node, "FIELDSET") ||
	    nsk_is_tag(node, "OBJECT")) {
		return false;
	}

	if (!nsk_is_tag(node, "INPUT") && !nsk_is_tag(node, "SELECT") &&
	    !nsk_is_tag(node, "TEXTAREA") && !nsk_is_tag(node, "BUTTON")) {
		return false;
	}

	if (nsk_has_attr(node, "disabled") || nsk_in_disabled_fieldset(node) ||
	    nsk_in_datalist(node)) {
		return false;
	}

	if (nsk_is_tag(node, "INPUT")) {
		nsk_input_type(node, type, sizeof(type));
		if (strcmp(type, "hidden") == 0 || strcmp(type, "reset") == 0 ||
		    strcmp(type, "button") == 0) {
			return false;
		}
		/* readonly controls cannot be edited, so the user cannot fix
		 * them: the spec bars them too. */
		if (nsk_has_attr(node, "readonly")) {
			return false;
		}
	} else if (nsk_is_tag(node, "BUTTON")) {
		char btype[32];

		if (nsk_attr(node, "type", btype, sizeof(btype)) != NULL &&
		    (strcasecmp(btype, "reset") == 0 ||
		     strcasecmp(btype, "button") == 0)) {
			return false;
		}
	} else if (nsk_is_tag(node, "TEXTAREA")) {
		if (nsk_has_attr(node, "readonly")) {
			return false;
		}
	}

	return true;
}

/* Has the user edited this control's value? The flag is set by
 * form_gadget_update_value(), which only the user-driven paths reach. */
static bool nsk_value_is_dirty(dom_node *node)
{
	void *edited = NULL;

	return dom_node_get_user_data(node,
				      corestring_dom___ns_key_user_edited,
				      &edited) == DOM_NO_ERR && edited != NULL;
}

static void nsk_compute_validity(JSContext *ctx, dom_node *node,
				 struct nsk_validity *v)
{
	dom_string *value = NULL;
	const char *val = "";
	size_t vlen = 0;
	char type[32] = "text";
	char buf[512];
	double num = 0.0, limit = 0.0;
	bool numeric = false, has_num = false;

	memset(v, 0, sizeof(*v));

	v->custom_error = (nsk_get_custom_validity(node) != NULL);

	if (!nsk_will_validate(node)) {
		/* A barred control's flags are all false and it is valid --
		 * including customError, which the spec keeps but which no
		 * longer makes the control invalid. */
		v->custom_error = false;
		v->valid = true;
		return;
	}

	value = nsk_control_value(node);
	if (value != NULL) {
		val = dom_string_data(value);
		vlen = dom_string_byte_length(value);
	}
	if (vlen >= sizeof(buf)) {
		vlen = sizeof(buf) - 1;
	}
	memcpy(buf, val, vlen);
	buf[vlen] = '\0';
	val = buf;

	if (nsk_is_tag(node, "INPUT")) {
		nsk_input_type(node, type, sizeof(type));
		numeric = nsk_type_is_numeric(type);
		has_num = nsk_parse_number(val, &num);
	}

	/* required */
	if (nsk_has_attr(node, "required")) {
		if (nsk_is_tag(node, "INPUT") &&
		    (strcmp(type, "checkbox") == 0 ||
		     strcmp(type, "radio") == 0)) {
			bool checked = false;

			dom_html_input_element_get_checked(
				(dom_html_input_element *)node, &checked);
			v->value_missing = !checked;
		} else {
			v->value_missing = (val[0] == '\0');
		}
	}

	/* typeMismatch: only the two types whose syntax the spec defines */
	if (val[0] != '\0' && nsk_is_tag(node, "INPUT")) {
		if (strcmp(type, "email") == 0) {
			v->type_mismatch = !nsk_valid_email(val);
		} else if (strcmp(type, "url") == 0) {
			v->type_mismatch = !nsk_valid_url(val);
		}
	}

	/* pattern */
	if (val[0] != '\0' && nsk_is_tag(node, "INPUT")) {
		char pattern[512];

		if (nsk_attr(node, "pattern", pattern,
			     sizeof(pattern)) != NULL && pattern[0] != '\0') {
			v->pattern_mismatch =
				!nsk_pattern_matches(ctx, pattern, val);
		}
	}

	/* length. The spec gates these on the value having been edited by the
	 * user, so a value that came from the markup or from a script is never
	 * too long or too short. form_gadget_update_value() marks the node when
	 * a real edit goes through it. */
	if (nsk_value_is_dirty(node) &&
	    (nsk_is_tag(node, "INPUT") || nsk_is_tag(node, "TEXTAREA"))) {
		char lim[32];
		char *end;
		long n;

		if (nsk_attr(node, "maxlength", lim, sizeof(lim)) != NULL) {
			n = strtol(lim, &end, 10);
			if (end != lim && n >= 0 && (long)strlen(val) > n) {
				v->too_long = true;
			}
		}
		if (nsk_attr(node, "minlength", lim, sizeof(lim)) != NULL) {
			n = strtol(lim, &end, 10);
			if (end != lim && n > 0 && val[0] != '\0' &&
			    (long)strlen(val) < n) {
				v->too_short = true;
			}
		}
	}

	/* range and step, for the types whose value is a number */
	if (numeric && has_num) {
		char minbuf[32], maxbuf[32];

		if (nsk_attr(node, "min", minbuf, sizeof(minbuf)) != NULL &&
		    nsk_parse_number(minbuf, &limit)) {
			v->range_underflow = (num < limit);
		}
		if (nsk_attr(node, "max", maxbuf, sizeof(maxbuf)) != NULL &&
		    nsk_parse_number(maxbuf, &limit)) {
			v->range_overflow = (num > limit);
		}
	}
	if (numeric && has_num) {
		char stepbuf[32];
		double step = 1.0;
		double base = 0.0;
		double off, rounded;

		if (nsk_attr(node, "step", stepbuf, sizeof(stepbuf)) != NULL) {
			if (strcasecmp(stepbuf, "any") == 0) {
				step = 0.0;
			} else if (!nsk_parse_number(stepbuf, &step) ||
				   step <= 0.0) {
				step = 1.0;
			}
		}

		if (step > 0.0) {
			char basebuf[32];

			/* The step base is `min`, or failing that the `value`
			 * content attribute: `step=2 value=3` is on its own
			 * grid until the value moves off it. */
			if (nsk_attr(node, "min", basebuf,
				     sizeof(basebuf)) == NULL ||
			    !nsk_parse_number(basebuf, &base)) {
				if (nsk_attr(node, "value", basebuf,
					     sizeof(basebuf)) == NULL ||
				    !nsk_parse_number(basebuf, &base)) {
					base = 0.0;
				}
			}

			off = (num - base) / step;
			rounded = floor(off + 0.5);
			/* A relative epsilon: 0.1 steps cannot be represented
			 * exactly, and a strict test would call every one of
			 * them a mismatch. */
			if (fabs(off - rounded) >
			    1e-7 * (fabs(off) > 1.0 ? fabs(off) : 1.0)) {
				v->step_mismatch = true;
			}
		}
	}

	/* badInput would need the raw text of a widget whose value did not
	 * parse; this port sanitises on the way in, so there is never any. */

	if (value != NULL) {
		dom_string_unref(value);
	}

	v->valid = !(v->value_missing || v->type_mismatch ||
		     v->pattern_mismatch || v->too_long || v->too_short ||
		     v->range_underflow || v->range_overflow ||
		     v->step_mismatch || v->bad_input || v->custom_error);
}

JSValue nsk_push_validity(JSContext *ctx, dom_node *node)
{
	struct nsk_validity v;
	JSValue o;

	nsk_compute_validity(ctx, node, &v);

	o = JS_NewObject(ctx);
	if (JS_IsException(o)) {
		return o;
	}

#define NSK_FLAG(name, field) \
	JS_SetPropertyStr(ctx, o, name, JS_NewBool(ctx, v.field))

	NSK_FLAG("valueMissing", value_missing);
	NSK_FLAG("typeMismatch", type_mismatch);
	NSK_FLAG("patternMismatch", pattern_mismatch);
	NSK_FLAG("tooLong", too_long);
	NSK_FLAG("tooShort", too_short);
	NSK_FLAG("rangeUnderflow", range_underflow);
	NSK_FLAG("rangeOverflow", range_overflow);
	NSK_FLAG("stepMismatch", step_mismatch);
	NSK_FLAG("badInput", bad_input);
	NSK_FLAG("customError", custom_error);
	NSK_FLAG("valid", valid);

#undef NSK_FLAG

	return o;
}

bool nsk_control_is_valid(JSContext *ctx, dom_node *node)
{
	struct nsk_validity v;

	nsk_compute_validity(ctx, node, &v);

	return v.valid;
}

/* Exported function, documented in nsk_forms.h */
bool nsk_has_range_limits(JSContext *ctx, dom_node *node, bool *outside)
{
	struct nsk_validity v;
	char buf[32];

	*outside = false;

	/* Both selectors are defined only for controls that HAVE a range
	 * limit, which is why this is not "is the value in range": an input
	 * with no min and no max matches neither :in-range nor
	 * :out-of-range, and reporting one of them would put a border on
	 * every text field a page styles that way. */
	if (!nsk_will_validate(node))
		return false;
	if (nsk_attr(node, "min", buf, sizeof(buf)) == NULL &&
	    nsk_attr(node, "max", buf, sizeof(buf)) == NULL)
		return false;

	nsk_input_type(node, buf, sizeof(buf));
	if (!nsk_type_is_numeric(buf))
		return false;

	nsk_compute_validity(ctx, node, &v);
	*outside = v.range_underflow || v.range_overflow;

	return true;
}

JSValue nsk_push_validation_message(JSContext *ctx, dom_node *node)
{
	struct nsk_validity v;
	const char *custom;
	const char *msg;

	if (!nsk_will_validate(node)) {
		return JS_NewString(ctx, "");
	}

	custom = nsk_get_custom_validity(node);
	if (custom != NULL) {
		return JS_NewString(ctx, custom);
	}

	nsk_compute_validity(ctx, node, &v);

	if (v.valid) {
		msg = "";
	} else if (v.value_missing) {
		msg = "Please fill out this field.";
	} else if (v.type_mismatch) {
		msg = "Please enter a value of the right type.";
	} else if (v.pattern_mismatch) {
		msg = "Please match the requested format.";
	} else if (v.too_long) {
		msg = "Please shorten this text.";
	} else if (v.too_short) {
		msg = "Please lengthen this text.";
	} else if (v.range_underflow) {
		msg = "Value must be greater than or equal to the minimum.";
	} else if (v.range_overflow) {
		msg = "Value must be less than or equal to the maximum.";
	} else if (v.step_mismatch) {
		msg = "Please enter a valid value.";
	} else {
		msg = "Please enter a valid value.";
	}

	return JS_NewString(ctx, msg);
}

JSValue nsk_check_validity(JSContext *ctx, dom_node *node)
{
	bool valid = nsk_control_is_valid(ctx, node);

	if (!valid) {
		/* The spec fires "invalid" at the control, cancelable so that
		 * a script can suppress the browser's own reporting. */
		fire_generic_dom_event(corestring_dom_invalid, node,
				       false, true);
	}

	return JS_NewBool(ctx, valid);
}

/* A form validates every control it owns, and fires "invalid" at each failing
 * one -- there is no short circuit, because a page that listens for the event
 * expects to hear about all of them. */
JSValue nsk_form_check_validity(JSContext *ctx, dom_node *form)
{
	dom_nodelist *list = NULL;
	uint32_t len = 0, i;
	bool valid = true;
	static const char *tags[] = { "input", "select", "textarea", "button" };
	unsigned int t;

	for (t = 0; t < (sizeof(tags) / sizeof(tags[0])); t++) {
		dom_string *name = nsk_attr_string(tags[t]);

		if (name == NULL ||
		    dom_element_get_elements_by_tag_name((dom_element *)form,
					name, &list) != DOM_NO_ERR ||
		    list == NULL) {
			continue;
		}

		dom_nodelist_get_length(list, &len);

		for (i = 0; i < len; i++) {
			dom_node *n = NULL;

			if (dom_nodelist_item(list, i, &n) != DOM_NO_ERR ||
			    n == NULL) {
				continue;
			}

			if (nsk_will_validate(n) &&
			    !nsk_control_is_valid(ctx, n)) {
				valid = false;
				fire_generic_dom_event(corestring_dom_invalid,
						       n, false, true);
			}

			dom_node_unref(n);
		}

		dom_nodelist_unref(list);
		list = NULL;
	}

	return JS_NewBool(ctx, valid);
}

/* ---- value sanitisation ------------------------------------------------- */

const char *nsk_input_sanitise(dom_node *node, const char *in, size_t inlen,
			       size_t *outlen)
{
	char type[32];
	char buf[64];
	double v;

	*outlen = inlen;

	if (!nsk_is_tag(node, "INPUT")) {
		return in;
	}

	nsk_input_type(node, type, sizeof(type));

	if (!nsk_type_is_numeric(type)) {
		return in;
	}

	if (inlen >= sizeof(buf)) {
		*outlen = 0;
		return "";
	}

	memcpy(buf, in, inlen);
	buf[inlen] = '\0';

	if (buf[0] == '\0') {
		return in;
	}

	/* "the value sanitization algorithm is as follows: if the value of the
	 * element is not a valid floating-point number, set it to the empty
	 * string instead". This is what makes `input.value = "foobar"` read
	 * back as "" on a number field. */
	if (!nsk_parse_number(buf, &v)) {
		*outlen = 0;
		return "";
	}

	return in;
}


JSValue nsk_form_owner(JSContext *ctx, dom_node *node)
{
	dom_node *n;
	dom_string *id = NULL;

	if (node == NULL) {
		return JS_NULL;
	}

	/* form="" names a form by id, from anywhere in the document. */
	if (dom_element_get_attribute((dom_element *)node,
				      corestring_dom_form, &id) == DOM_NO_ERR &&
	    id != NULL) {
		dom_document *doc = NULL;
		dom_element *target = NULL;

		if (dom_node_get_owner_document(node, &doc) == DOM_NO_ERR &&
		    doc != NULL) {
			if (dom_document_get_element_by_id(doc, id,
					&target) != DOM_NO_ERR) {
				target = NULL;
			}
			dom_node_unref((dom_node *)doc);
		}
		dom_string_unref(id);

		if (target != NULL) {
			if (nsk_is_tag((dom_node *)target, "FORM")) {
				JSValue r = nsq_node(ctx, (dom_node *)target);
				dom_node_unref((dom_node *)target);
				return r;
			}
			dom_node_unref((dom_node *)target);
		}

		/* An attribute naming something that is not a form means the
		 * element is in NO form, not that the ancestor walk applies:
		 * the attribute is the association, right or wrong. */
		return JS_NULL;
	}

	n = dom_node_ref(node);
	while (true) {
		dom_node *parent = NULL;

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
			parent = NULL;
		}
		dom_node_unref(n);
		n = parent;

		if (n == NULL) {
			break;
		}

		if (nsk_is_tag(n, "FORM")) {
			JSValue r = nsq_node(ctx, n);
			dom_node_unref(n);
			return r;
		}
	}

	return JS_NULL;
}


JSValue nsk_listed_elements(JSContext *ctx, dom_node *node)
{
	static const char *const listed[] = {
		"BUTTON", "FIELDSET", "INPUT", "OBJECT", "OUTPUT",
		"SELECT", "TEXTAREA"
	};
	JSValue arr = JS_NewArray(ctx);
	uint32_t out = 0;
	dom_node *n;

	if (node == NULL || JS_IsException(arr)) {
		return arr;
	}

	/* Depth first, which is tree order. */
	if (dom_node_get_first_child(node, &n) != DOM_NO_ERR) {
		n = NULL;
	}

	while (n != NULL) {
		dom_node *next = NULL;
		size_t i;

		for (i = 0; i < sizeof(listed) / sizeof(listed[0]); i++) {
			if (nsk_is_tag(n, listed[i])) {
				JS_SetPropertyUint32(ctx, arr, out++,
						     nsq_node(ctx, n));
				break;
			}
		}

		if (dom_node_get_first_child(n, &next) != DOM_NO_ERR) {
			next = NULL;
		}

		while (next == NULL && n != NULL) {
			dom_node *up = NULL;

			if (dom_node_get_next_sibling(n, &next) != DOM_NO_ERR) {
				next = NULL;
			}
			if (next != NULL) {
				break;
			}
			if (dom_node_get_parent_node(n, &up) != DOM_NO_ERR) {
				up = NULL;
			}
			dom_node_unref(n);
			n = up;

			/* Do not walk out past the element we started at. */
			if (n == node) {
				dom_node_unref(n);
				n = NULL;
			}
		}

		if (n != NULL) {
			dom_node_unref(n);
		}
		n = next;
	}

	return arr;
}
