/*
 * Copyright 2026 NetSurf ColibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 */

/**
 * \file
 * Indexed and named properties of the list interfaces.
 *
 * WebIDL makes `list[i]` and `coll.name` properties of the platform object
 * itself. That is a class with exotic behaviour here: the engine asks these
 * hooks for a property the object does not own, and they answer from libdom.
 * Lists are iterable through Array.prototype.values, which reads length and
 * [i] like any array-like.
 */

#include <stdlib.h>
#include <string.h>

#include <dom/dom.h>

#include "utils/log.h"

#include "utils/corestrings.h"
#include "javascript/quickjs/qjs_internal.h"
#include "javascript/quickjs/qjs_dom.h"

/** How one interface answers [i] and, optionally, [name]. */
struct nsq_list_ops {
	int klass;
	/** element count; false on failure */
	bool (*length)(void *priv, uint32_t *len);
	/** the item at i (< length); JS_UNDEFINED for none */
	JSValue (*item)(JSContext *ctx, void *priv, uint32_t i);
	/** named lookup through the prototype's namedItem (or the getter
	 * given); NULL: no named properties */
	const char *named_method;
};

/* Interfaces whose indexed getter is their own item(): [i] goes through
 * their length and item() as script sees them. Rarer, so no C fast path. */
static const int nsq_generic_lists[] = {
	NSQ_CLASS_CSS_RULE_LIST, NSQ_CLASS_STYLE_SHEET_LIST,
	NSQ_CLASS_MEDIA_LIST, NSQ_CLASS_CSS_STYLE_DECLARATION,
	NSQ_CLASS_HTML_SELECT_ELEMENT, NSQ_CLASS_HTML_ALL_COLLECTION,
	NSQ_CLASS_PLUGIN_ARRAY, NSQ_CLASS_MIME_TYPE_ARRAY, NSQ_CLASS_PLUGIN,
};
#define NSQ_NGENERIC (sizeof(nsq_generic_lists) / sizeof(nsq_generic_lists[0]))

/* length as script reads it; -1 on an exception */
static int64_t nsq_generic_length(JSContext *ctx, JSValueConst obj)
{
	JSValue v = JS_GetPropertyStr(ctx, obj, "length");
	uint32_t len = 0;

	if (JS_IsException(v)) {
		return -1;
	}
	if (JS_ToUint32(ctx, &len, v) < 0) {
		JS_FreeValue(ctx, v);
		return -1;
	}
	JS_FreeValue(ctx, v);
	return len;
}

static int nsq_generic_get_own_property(JSContext *ctx,
					JSPropertyDescriptor *desc,
					JSValueConst obj, JSAtom prop)
{
	uint32_t idx;
	int64_t len;
	JSValue fn, key, v;

	if (!JS_NSK_AtomIsArrayIndex(ctx, &idx, prop)) {
		return 0;
	}
	len = nsq_generic_length(ctx, obj);
	if (len < 0) {
		return -1;
	}
	if (idx >= len) {
		return 0;
	}
	fn = JS_GetPropertyStr(ctx, obj, "item");
	if (!JS_IsFunction(ctx, fn)) {
		JS_FreeValue(ctx, fn);
		return JS_IsException(fn) ? -1 : 0;
	}
	key = JS_NewUint32(ctx, idx);
	v = JS_Call(ctx, fn, obj, 1, (JSValueConst *)&key);
	JS_FreeValue(ctx, fn);
	if (JS_IsException(v)) {
		return -1;
	}
	if (JS_IsNull(v) || JS_IsUndefined(v)) {
		JS_FreeValue(ctx, v);
		return 0;
	}
	if (desc != NULL) {
		desc->flags = JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE;
		desc->value = v;
		desc->getter = JS_UNDEFINED;
		desc->setter = JS_UNDEFINED;
	} else {
		JS_FreeValue(ctx, v);
	}
	return 1;
}

static int nsq_generic_get_own_property_names(JSContext *ctx,
					      JSPropertyEnum **ptab,
					      uint32_t *plen, JSValueConst obj)
{
	JSPropertyEnum *tab;
	int64_t len = nsq_generic_length(ctx, obj);
	uint32_t i;

	*ptab = NULL;
	*plen = 0;
	if (len < 0) {
		return -1;
	}
	if (len == 0) {
		return 0;
	}
	tab = js_malloc(ctx, sizeof(*tab) * len);
	if (tab == NULL) {
		return -1;
	}
	for (i = 0; i < len; i++) {
		tab[i].is_enumerable = true;
		tab[i].atom = JS_NewAtomUInt32(ctx, i);
	}
	*ptab = tab;
	*plen = (uint32_t)len;
	return 0;
}

static const JSClassExoticMethods nsq_generic_list_exotic = {
	.get_own_property = nsq_generic_get_own_property,
	.get_own_property_names = nsq_generic_get_own_property_names,
};

/* ---- the interfaces ---- */

static bool coll_length(void *priv, uint32_t *len)
{
	html_collection_private_t *p = priv;
	return dom_html_collection_get_length(p->coll, len) == DOM_NO_ERR;
}

static JSValue coll_item(JSContext *ctx, void *priv, uint32_t i)
{
	html_collection_private_t *p = priv;
	struct dom_node *n = NULL;
	JSValue r;

	if (dom_html_collection_item(p->coll, i, &n) != DOM_NO_ERR ||
	    n == NULL) {
		return JS_UNDEFINED;
	}
	r = nsq_node(ctx, n);
	dom_node_unref(n);
	return r;
}

static bool nodes_length(void *priv, uint32_t *len)
{
	return nsq_nodelist_length(priv, len);
}

static JSValue nodes_item(JSContext *ctx, void *priv, uint32_t i)
{
	struct dom_node *n = nsq_nodelist_item(priv, i);

	if (n == NULL) {
		return JS_UNDEFINED;
	}
	return nsq_node_take(ctx, n);
}

static bool map_length(void *priv, uint32_t *len)
{
	named_node_map_private_t *p = priv;
	return dom_namednodemap_get_length(p->map, len) == DOM_NO_ERR;
}

static JSValue map_item(JSContext *ctx, void *priv, uint32_t i)
{
	named_node_map_private_t *p = priv;
	struct dom_node *n = NULL;
	JSValue r;

	if (dom_namednodemap_item(p->map, i, &n) != DOM_NO_ERR || n == NULL) {
		return JS_UNDEFINED;
	}
	r = nsq_node(ctx, n);
	dom_node_unref(n);
	return r;
}

static bool tokens_length(void *priv, uint32_t *len)
{
	dom_token_list_private_t *p = priv;
	return dom_tokenlist_get_length(p->tokens, len) == DOM_NO_ERR;
}

static JSValue tokens_item(JSContext *ctx, void *priv, uint32_t i)
{
	dom_token_list_private_t *p = priv;
	dom_string *s = NULL;

	if (dom_tokenlist_item(p->tokens, i, &s) != DOM_NO_ERR || s == NULL) {
		return JS_UNDEFINED;
	}
	return nsq_dom_string_take(ctx, s, false);
}

static const struct nsq_list_ops nsq_lists[] = {
	{ NSQ_CLASS_HTML_COLLECTION, coll_length, coll_item, "namedItem" },
	{ NSQ_CLASS_NODE_LIST, nodes_length, nodes_item, NULL },
	{ NSQ_CLASS_NAMED_NODE_MAP, map_length, map_item, "getNamedItem" },
	{ NSQ_CLASS_DOM_TOKEN_LIST, tokens_length, tokens_item, NULL },
};
#define NSQ_NLISTS (sizeof(nsq_lists) / sizeof(nsq_lists[0]))

/* ---- the hooks ---- */

/** the list ops and private data of obj (a list or a subclass) */
static const struct nsq_list_ops *nsq_list_of(JSValueConst obj, void **priv)
{
	size_t i;

	for (i = 0; i < NSQ_NLISTS; i++) {
		void *p = nsq_unwrap(obj, nsq_lists[i].klass);
		if (p != NULL) {
			*priv = p;
			return &nsq_lists[i];
		}
	}
	return NULL;
}

/** a named property is visible only when the prototype chain does not
 * have the name (WebIDL: no [LegacyOverrideBuiltIns]) */
static JSValue nsq_list_named(JSContext *ctx, JSValueConst obj,
			      const struct nsq_list_ops *ops, JSAtom prop)
{
	JSValue proto, fn, key, r;
	int shadowed;

	if (ops->named_method == NULL) {
		return JS_UNDEFINED;
	}
	proto = JS_GetPrototype(ctx, obj);
	if (!JS_IsObject(proto)) {
		JS_FreeValue(ctx, proto);
		return JS_UNDEFINED;
	}
	shadowed = JS_HasProperty(ctx, proto, prop);
	if (shadowed != 0) {
		JS_FreeValue(ctx, proto);
		return shadowed < 0 ? JS_EXCEPTION : JS_UNDEFINED;
	}
	fn = JS_GetPropertyStr(ctx, proto, ops->named_method);
	JS_FreeValue(ctx, proto);
	if (!JS_IsFunction(ctx, fn)) {
		JS_FreeValue(ctx, fn);
		return JS_UNDEFINED;
	}
	key = JS_AtomToString(ctx, prop);
	r = JS_Call(ctx, fn, obj, 1, (JSValueConst *)&key);
	JS_FreeValue(ctx, key);
	JS_FreeValue(ctx, fn);
	if (JS_IsNull(r)) {
		return JS_UNDEFINED;
	}
	return r;
}

static int nsq_list_get_own_property(JSContext *ctx, JSPropertyDescriptor *desc,
				     JSValueConst obj, JSAtom prop)
{
	const struct nsq_list_ops *ops;
	void *priv = NULL;
	JSValue v;
	uint32_t idx;

	ops = nsq_list_of(obj, &priv);
	if (ops == NULL) {
		return 0;
	}

	if (JS_NSK_AtomIsArrayIndex(ctx, &idx, prop)) {
		uint32_t len = 0;

		if (!ops->length(priv, &len) || idx >= len) {
			return 0;
		}
		v = ops->item(ctx, priv, idx);
	} else if (JS_NSK_AtomIsString(ctx, prop)) {
		v = nsq_list_named(ctx, obj, ops, prop);
	} else {
		return 0;
	}

	if (JS_IsException(v)) {
		return -1;
	}
	if (JS_IsUndefined(v)) {
		return 0;
	}
	if (desc != NULL) {
		desc->flags = JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE;
		desc->value = v;
		desc->getter = JS_UNDEFINED;
		desc->setter = JS_UNDEFINED;
	} else {
		JS_FreeValue(ctx, v);
	}
	return 1;
}

static int nsq_list_get_own_property_names(JSContext *ctx,
					   JSPropertyEnum **ptab,
					   uint32_t *plen, JSValueConst obj)
{
	const struct nsq_list_ops *ops;
	void *priv = NULL;
	JSPropertyEnum *tab;
	uint32_t len = 0, i;

	*ptab = NULL;
	*plen = 0;
	ops = nsq_list_of(obj, &priv);
	if (ops == NULL || !ops->length(priv, &len) || len == 0) {
		return 0;
	}
	tab = js_malloc(ctx, sizeof(*tab) * len);
	if (tab == NULL) {
		return -1;
	}
	for (i = 0; i < len; i++) {
		tab[i].is_enumerable = true;
		tab[i].atom = JS_NewAtomUInt32(ctx, i);
	}
	*ptab = tab;
	*plen = len;
	return 0;
}

static const JSClassExoticMethods nsq_list_exotic = {
	.get_own_property = nsq_list_get_own_property,
	.get_own_property_names = nsq_list_get_own_property_names,
};

/* ---- DOMStringMap: element.dataset ------------------------------------
 *
 * A property `fooBar` is the attribute `data-foo-bar` (HTML: an ASCII upper
 * case letter becomes `-` and its lower case). The map is
 * [LegacyOverrideBuiltIns], so its members shadow the prototype's.
 */

/** the data-* attribute for a property name; NULL when the name has none
 * (a `-` followed by a lower case letter cannot be encoded) */
static dom_string *dsmap_attr_of(JSContext *ctx, JSAtom prop, bool *bad)
{
	const char *key;
	char *buf, *o;
	size_t len, i;
	dom_string *attr = NULL;

	*bad = false;
	if (!JS_NSK_AtomIsString(ctx, prop)) {
		return NULL;
	}
	key = JS_AtomToCStringLen(ctx, &len, prop);
	if (key == NULL) {
		return NULL;
	}
	buf = malloc(5 + len * 2 + 1);
	if (buf == NULL) {
		JS_FreeCString(ctx, key);
		return NULL;
	}
	memcpy(buf, "data-", 5);
	o = buf + 5;
	for (i = 0; i < len; i++) {
		char c = key[i];

		if (c == '-' && i + 1 < len &&
		    key[i + 1] >= 'a' && key[i + 1] <= 'z') {
			*bad = true;
			break;
		}
		if (c >= 'A' && c <= 'Z') {
			*o++ = '-';
			*o++ = (char)(c - 'A' + 'a');
		} else {
			*o++ = c;
		}
	}
	if (!*bad) {
		dom_string_create((const uint8_t *)buf, o - buf, &attr);
	}
	free(buf);
	JS_FreeCString(ctx, key);
	return attr;
}

/** the property name of an attribute, or NULL when it is not a data-* */
static char *dsmap_key_of(dom_string *name)
{
	const char *s = dom_string_data(name);
	size_t len = dom_string_byte_length(name), i;
	char *key, *o;

	if (len < 5 || memcmp(s, "data-", 5) != 0) {
		return NULL;
	}
	key = malloc(len - 5 + 1);
	if (key == NULL) {
		return NULL;
	}
	o = key;
	for (i = 5; i < len; i++) {
		if (s[i] == '-' && i + 1 < len &&
		    s[i + 1] >= 'a' && s[i + 1] <= 'z') {
			*o++ = (char)(s[i + 1] - 'a' + 'A');
			i++;
		} else {
			*o++ = s[i];
		}
	}
	*o = '\0';
	return key;
}

static struct dom_node *dsmap_node(JSValueConst obj)
{
	dom_string_map_private_t *p = nsq_unwrap(obj, NSQ_CLASS_DOM_STRING_MAP);

	return p != NULL ? p->node : NULL;
}

static int dsmap_get_own_property(JSContext *ctx, JSPropertyDescriptor *desc,
				  JSValueConst obj, JSAtom prop)
{
	struct dom_node *node = dsmap_node(obj);
	dom_string *attr, *val = NULL;
	bool bad;

	if (node == NULL) {
		return 0;
	}
	attr = dsmap_attr_of(ctx, prop, &bad);
	if (attr == NULL) {
		return 0;
	}
	if (dom_element_get_attribute(node, attr, &val) != DOM_NO_ERR) {
		val = NULL;
	}
	dom_string_unref(attr);
	if (val == NULL) {
		return 0;
	}
	if (desc != NULL) {
		desc->flags = JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE |
			      JS_PROP_WRITABLE;
		desc->value = nsq_dom_string_take(ctx, val, false);
		desc->getter = JS_UNDEFINED;
		desc->setter = JS_UNDEFINED;
	} else {
		dom_string_unref(val);
	}
	return 1;
}

static int dsmap_get_own_property_names(JSContext *ctx, JSPropertyEnum **ptab,
					uint32_t *plen, JSValueConst obj)
{
	struct dom_node *node = dsmap_node(obj);
	struct dom_namednodemap *attrs = NULL;
	JSPropertyEnum *tab;
	uint32_t len = 0, i, n = 0;

	*ptab = NULL;
	*plen = 0;
	if (node == NULL ||
	    dom_node_get_attributes(node, &attrs) != DOM_NO_ERR ||
	    attrs == NULL) {
		return 0;
	}
	if (dom_namednodemap_get_length(attrs, &len) != DOM_NO_ERR || len == 0) {
		dom_namednodemap_unref(attrs);
		return 0;
	}
	tab = js_malloc(ctx, sizeof(*tab) * len);
	if (tab == NULL) {
		dom_namednodemap_unref(attrs);
		return -1;
	}
	for (i = 0; i < len; i++) {
		struct dom_node *a = NULL;
		dom_string *name = NULL;
		char *key;

		if (dom_namednodemap_item(attrs, i, &a) != DOM_NO_ERR ||
		    a == NULL) {
			continue;
		}
		if (dom_attr_get_name((struct dom_attr *)a, &name) ==
				DOM_NO_ERR && name != NULL) {
			key = dsmap_key_of(name);
			if (key != NULL) {
				tab[n].is_enumerable = true;
				tab[n].atom = JS_NewAtom(ctx, key);
				n++;
				free(key);
			}
			dom_string_unref(name);
		}
		dom_node_unref(a);
	}
	dom_namednodemap_unref(attrs);
	*ptab = tab;
	*plen = n;
	return 0;
}

static int dsmap_define_own_property(JSContext *ctx, JSValueConst obj,
				     JSAtom prop, JSValueConst val,
				     JSValueConst getter, JSValueConst setter,
				     int flags)
{
	struct dom_node *node = dsmap_node(obj);
	dom_string *attr, *v = NULL;
	dom_exception exc;
	bool bad;

	(void) getter;
	(void) setter;
	if (node == NULL || (flags & (JS_PROP_HAS_GET | JS_PROP_HAS_SET))) {
		return false;
	}
	attr = dsmap_attr_of(ctx, prop, &bad);
	if (attr == NULL) {
		if (bad) {
			nsq_throw_dom_named(ctx, "SyntaxError",
				"'-' followed by a lower case letter cannot "
				"be in a dataset name");
			return -1;
		}
		return false;
	}
	if (nsq_to_dom_string(ctx, (flags & JS_PROP_HAS_VALUE) ? val :
			      JS_UNDEFINED, &v) < 0) {
		dom_string_unref(attr);
		return -1;
	}
	exc = dom_element_set_attribute(node, attr, v);
	dom_string_unref(v);
	dom_string_unref(attr);
	if (exc != DOM_NO_ERR) {
		nsq_throw_dom(ctx, exc, "dataset");
		return -1;
	}
	return true;
}

static int dsmap_delete_property(JSContext *ctx, JSValueConst obj, JSAtom prop)
{
	struct dom_node *node = dsmap_node(obj);
	dom_string *attr;
	bool bad;

	if (node == NULL) {
		return true;
	}
	attr = dsmap_attr_of(ctx, prop, &bad);
	if (attr != NULL) {
		dom_element_remove_attribute(node, attr);
		dom_string_unref(attr);
	}
	return true;
}

static const JSClassExoticMethods nsq_dsmap_exotic = {
	.get_own_property = dsmap_get_own_property,
	.get_own_property_names = dsmap_get_own_property_names,
	.delete_property = dsmap_delete_property,
	.define_own_property = dsmap_define_own_property,
};

/* ---- HTMLFormElement: form[i] and form.name ---------------------------
 *
 * A form's listed controls are its indexed properties, and their ids and
 * names its named ones. The interface is [LegacyOverrideBuiltIns], so a
 * control called "submit" does shadow form.submit -- which is what browsers
 * do and what scripts written against them expect. The name is matched in C
 * first: every member read on a form passes through here, and only a name a
 * control really carries is worth a JS object.
 */

static struct dom_html_collection *form_controls(JSValueConst obj)
{
	node_private_t *p = nsq_unwrap(obj, NSQ_CLASS_HTML_FORM_ELEMENT);
	struct dom_html_collection *coll = NULL;

	if (p == NULL || p->node == NULL ||
	    dom_html_form_element_get_elements(
			(dom_html_form_element *)p->node, &coll) !=
				DOM_NO_ERR) {
		return NULL;
	}
	return coll;
}

static bool form_control_is(struct dom_node *n, dom_string *key)
{
	dom_string *v = NULL;
	bool eq = false;

	if (dom_element_get_attribute(n, corestring_dom_id, &v) ==
			DOM_NO_ERR && v != NULL) {
		eq = dom_string_isequal(v, key);
		dom_string_unref(v);
		v = NULL;
	}
	if (!eq && dom_element_get_attribute(n, corestring_dom_name, &v) ==
			DOM_NO_ERR && v != NULL) {
		eq = dom_string_isequal(v, key);
		dom_string_unref(v);
	}
	return eq;
}

/* The value of form.<key>: undefined for no control of that name. */
static JSValue form_named(JSContext *ctx, struct dom_html_collection *coll,
			  JSAtom prop)
{
	struct dom_node *first = NULL;
	dom_string *key = NULL;
	uint32_t len = 0, i, hits = 0;
	const char *s;
	size_t slen;
	JSValue r = JS_UNDEFINED;

	s = JS_AtomToCStringLen(ctx, &slen, prop);
	if (s == NULL) {
		return JS_EXCEPTION;
	}
	if (slen == 0 ||
	    dom_string_create((const uint8_t *)s, slen, &key) != DOM_NO_ERR) {
		JS_FreeCString(ctx, s);
		return JS_UNDEFINED;
	}
	dom_html_collection_get_length(coll, &len);
	for (i = 0; i < len && hits < 2; i++) {
		struct dom_node *n = NULL;

		if (dom_html_collection_item(coll, i, &n) != DOM_NO_ERR ||
		    n == NULL) {
			continue;
		}
		if (form_control_is(n, key)) {
			if (hits++ == 0) {
				first = n;
				continue;
			}
		}
		dom_node_unref(n);
	}
	dom_string_unref(key);

	if (hits == 1) {
		r = nsq_node_take(ctx, first);
	} else if (hits > 1) {
		/* a group: the collection's own namedItem() makes the
		 * RadioNodeList */
		JSValue c, fn, k;

		if (first != NULL) {
			dom_node_unref(first);
		}
		dom_html_collection_ref(coll);
		c = nsk_form_controls_collection(ctx, coll);
		if (JS_IsException(c)) {
			JS_FreeCString(ctx, s);
			return c;
		}
		fn = JS_GetPropertyStr(ctx, c, "namedItem");
		k = JS_NewStringLen(ctx, s, slen);
		r = JS_Call(ctx, fn, c, 1, (JSValueConst *)&k);
		JS_FreeValue(ctx, k);
		JS_FreeValue(ctx, fn);
		JS_FreeValue(ctx, c);
		if (JS_IsNull(r)) {
			r = JS_UNDEFINED;
		}
	}
	JS_FreeCString(ctx, s);
	return r;
}

static int form_get_own_property(JSContext *ctx, JSPropertyDescriptor *desc,
				 JSValueConst obj, JSAtom prop)
{
	struct dom_html_collection *coll;
	JSValue v = JS_UNDEFINED;
	uint32_t idx;
	int flags = JS_PROP_CONFIGURABLE;

	if (JS_NSK_AtomIsArrayIndex(ctx, &idx, prop)) {
		struct dom_node *n = NULL;

		coll = form_controls(obj);
		if (coll == NULL) {
			return 0;
		}
		if (dom_html_collection_item(coll, idx, &n) == DOM_NO_ERR &&
		    n != NULL) {
			v = nsq_node_take(ctx, n);
		}
		flags |= JS_PROP_ENUMERABLE;
	} else if (JS_NSK_AtomIsString(ctx, prop)) {
		JSValue proto = JS_GetPrototype(ctx, obj);
		int shadowed = JS_IsObject(proto) ?
			JS_HasProperty(ctx, proto, prop) : 0;

		JS_FreeValue(ctx, proto);
		/* no [LegacyOverrideBuiltIns]: a control named "action" leaves
		 * form.action the URL (tests/formaction.html) */
		if (shadowed != 0) {
			return shadowed < 0 ? -1 : 0;
		}
		coll = form_controls(obj);
		if (coll == NULL) {
			return 0;
		}
		/* named: [LegacyUnenumerableNamedProperties] */
		v = form_named(ctx, coll, prop);
	} else {
		return 0;
	}
	dom_html_collection_unref(coll);

	if (JS_IsException(v)) {
		return -1;
	}
	if (JS_IsUndefined(v)) {
		return 0;
	}
	if (desc != NULL) {
		desc->flags = flags;
		desc->value = v;
		desc->getter = JS_UNDEFINED;
		desc->setter = JS_UNDEFINED;
	} else {
		JS_FreeValue(ctx, v);
	}
	return 1;
}

static int form_get_own_property_names(JSContext *ctx, JSPropertyEnum **ptab,
				       uint32_t *plen, JSValueConst obj)
{
	struct dom_html_collection *coll = form_controls(obj);
	JSPropertyEnum *tab;
	uint32_t len = 0, i;

	*ptab = NULL;
	*plen = 0;
	if (coll == NULL) {
		return 0;
	}
	dom_html_collection_get_length(coll, &len);
	dom_html_collection_unref(coll);
	if (len == 0) {
		return 0;
	}
	tab = js_malloc(ctx, sizeof(*tab) * len);
	if (tab == NULL) {
		return -1;
	}
	for (i = 0; i < len; i++) {
		tab[i].is_enumerable = true;
		tab[i].atom = JS_NewAtomUInt32(ctx, i);
	}
	*ptab = tab;
	*plen = len;
	return 0;
}

static const JSClassExoticMethods nsq_form_exotic = {
	.get_own_property = form_get_own_property,
	.get_own_property_names = form_get_own_property_names,
};

/** exotic methods for class k: lists and their subclasses, the dataset
 * map and the form */
const JSClassExoticMethods *nsq_class_exotic(int k)
{
	size_t i;
	int c;

	if (k == NSQ_CLASS_DOM_STRING_MAP) {
		return &nsq_dsmap_exotic;
	}
	if (k == NSQ_CLASS_HTML_FORM_ELEMENT) {
		return &nsq_form_exotic;
	}

	for (c = k; c != NSQ_CLASS_NONE; c = nsq_class_parent(c)) {
		for (i = 0; i < NSQ_NLISTS; i++) {
			if (nsq_lists[i].klass == c) {
				return &nsq_list_exotic;
			}
		}
		for (i = 0; i < NSQ_NGENERIC; i++) {
			if (nsq_generic_lists[i] == c) {
				return &nsq_generic_list_exotic;
			}
		}
	}
	return NULL;
}

/** make the list prototypes iterable (WebIDL value iterators) */
void nsq_lists_realm_setup(JSContext *ctx)
{
	JSValue global = JS_GetGlobalObject(ctx);
	JSValue arr = JS_GetPropertyStr(ctx, global, "Array");
	JSValue aproto = JS_GetPropertyStr(ctx, arr, "prototype");
	JSValue values = JS_GetPropertyStr(ctx, aproto, "values");
	JSValue sym = JS_GetPropertyStr(ctx, global, "Symbol");
	JSValue it = JS_GetPropertyStr(ctx, sym, "iterator");
	JSAtom it_atom = JS_ValueToAtom(ctx, it);
	size_t i;

	for (i = 0; i < NSQ_NLISTS; i++) {
		JSValue proto = nsq_proto(ctx, nsq_lists[i].klass);
		JS_DefinePropertyValue(ctx, proto, it_atom,
				       JS_DupValue(ctx, values),
				       JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
		/* forEach, keys, values, entries as an array has them */
		if (nsq_lists[i].klass != NSQ_CLASS_HTML_COLLECTION &&
		    nsq_lists[i].klass != NSQ_CLASS_NAMED_NODE_MAP) {
			static const char *const fns[] = {
				"forEach", "keys", "values", "entries"
			};
			size_t f;
			for (f = 0; f < 4; f++) {
				JS_DefinePropertyValueStr(ctx, proto, fns[f],
					JS_GetPropertyStr(ctx, aproto, fns[f]),
					JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE |
					JS_PROP_ENUMERABLE);
			}
		}
		JS_FreeValue(ctx, proto);
	}
	/* an indexed getter and a length make an interface iterable */
	for (i = 0; i < NSQ_NGENERIC; i++) {
		JSValue proto = nsq_proto(ctx, nsq_generic_lists[i]);
		JS_DefinePropertyValue(ctx, proto, it_atom,
				       JS_DupValue(ctx, values),
				       JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
		JS_FreeValue(ctx, proto);
	}

	JS_FreeAtom(ctx, it_atom);
	JS_FreeValue(ctx, it);
	JS_FreeValue(ctx, sym);
	JS_FreeValue(ctx, values);
	JS_FreeValue(ctx, aproto);
	JS_FreeValue(ctx, arr);
	JS_FreeValue(ctx, global);
}
