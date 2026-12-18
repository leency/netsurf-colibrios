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
 * HTML's named properties: `<div id=out>` makes a bare `out` name that
 * element (the window's), and `<form name=viewform>` makes
 * `document.viewform` that form (the document's).
 *
 * Each is an object spliced into a prototype chain, as the spec puts it:
 * WindowProperties between Window.prototype and its parent, the document's
 * between Document.prototype and Node.prototype. Everything the window or
 * document really has is found before the chain reaches them, so a lookup
 * costs nothing until a name was about to fail anyway. Their one exotic hook
 * is get_own_property -- not a Proxy, whose get trap would answer an
 * unresolvable variable before the engine could throw ReferenceError.
 *
 * One object per realm (a realm is a document), answering from that realm's
 * document. A miss by NAME (a tree walk) is remembered until the DOM next
 * changes: Apollo's cache writer reads `globalThis.__DEV__` once per field,
 * and each read walked the whole document -- 28572 walks, 79 s, on
 * nytimes.com (2026-09-07). The id half is libdom's id map and stays live.
 */

#include <stdlib.h>
#include <string.h>
#include <dom/dom.h>

#include "utils/log.h"
#include "utils/corestrings.h"
#include "html/private.h"

#include "javascript/quickjs/qjs.h"
#include "javascript/quickjs/qjs_internal.h"

extern unsigned int nsk_dom_mut_seq;	/* html/dom_event.c */

#define NSQ_NAMED_MISS_MAX 4096

/** Names that resolved to nothing, valid for one mutation sequence. */
struct nsq_named {
	unsigned int gen;
	JSAtom *miss;		/* open addressing; 0 is empty */
	size_t cap, n;
};

static struct nsq_named *nsq_named_of(JSValueConst obj, int klass)
{
	return JS_GetOpaque(obj, nsq_any_class_id(klass));
}

static void nsq_named_clear(JSRuntime *rt, struct nsq_named *nm)
{
	size_t i;

	for (i = 0; i < nm->cap; i++) {
		if (nm->miss[i] != 0) {
			JS_FreeAtomRT(rt, nm->miss[i]);
			nm->miss[i] = 0;
		}
	}
	nm->n = 0;
}

/* exported interface documented in qjs_internal.h */
void nsq_named_finalizer(JSRuntime *rt, JSValueConst val)
{
	struct nsq_named *nm = JS_GetOpaque(val, JS_GetClassID(val));

	if (nm == NULL) {
		return;
	}
	nsq_named_clear(rt, nm);
	free(nm->miss);
	free(nm);
}

/* Forget everything when the document has moved on. */
static void nsq_named_sync(JSContext *ctx, struct nsq_named *nm)
{
	if (nm->gen != nsk_dom_mut_seq) {
		nsq_named_clear(JS_GetRuntime(ctx), nm);
		nm->gen = nsk_dom_mut_seq;
	}
}

static bool nsq_named_missed(struct nsq_named *nm, JSAtom a)
{
	size_t i;

	if (nm->cap == 0) {
		return false;
	}
	for (i = (size_t)a & (nm->cap - 1); nm->miss[i] != 0;
	     i = (i + 1) & (nm->cap - 1)) {
		if (nm->miss[i] == a) {
			return true;
		}
	}
	return false;
}

static void nsq_named_note_miss(JSContext *ctx, struct nsq_named *nm,
				JSAtom a)
{
	size_t i;

	if (nm->n >= NSQ_NAMED_MISS_MAX) {
		return;
	}
	if ((nm->n + 1) * 2 > nm->cap) {
		size_t cap = nm->cap != 0 ? nm->cap * 2 : 64, j;
		JSAtom *t = calloc(cap, sizeof(*t));

		if (t == NULL) {
			return;
		}
		for (j = 0; j < nm->cap; j++) {
			if (nm->miss[j] != 0) {
				for (i = (size_t)nm->miss[j] & (cap - 1);
				     t[i] != 0; i = (i + 1) & (cap - 1)) {
				}
				t[i] = nm->miss[j];
			}
		}
		free(nm->miss);
		nm->miss = t;
		nm->cap = cap;
	}
	for (i = (size_t)a & (nm->cap - 1); nm->miss[i] != 0;
	     i = (i + 1) & (nm->cap - 1)) {
	}
	nm->miss[i] = JS_DupAtom(ctx, a);
	nm->n++;
}

/* The asking realm's document, or NULL. */
static struct dom_document *nsq_named_document(JSContext *ctx)
{
	struct html_content *htmlc = nsq_owner_doc(ctx);

	return htmlc != NULL ? htmlc->document : NULL;
}

/* The property name as a dom_string, or NULL when it cannot be a name: a
 * symbol, "", or an internal key (a control-character prefix). */
static dom_string *nsq_named_key(JSContext *ctx, JSAtom prop)
{
	const char *s;
	size_t len;
	dom_string *ds = NULL;

	if (!JS_NSK_AtomIsString(ctx, prop)) {
		return NULL;
	}
	s = JS_AtomToCStringLen(ctx, &len, prop);
	if (s == NULL) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		return NULL;
	}
	if (len > 0 && (unsigned char)s[0] >= 0x20 &&
	    (unsigned char)s[0] != 0xff) {
		dom_string_create((const uint8_t *)s, len, &ds);
	}
	JS_FreeCString(ctx, s);
	return ds;
}

static bool nsq_named_tag_in(struct dom_node *n, const dom_html_element_type *tags)
{
	dom_html_element_type t;

	if (dom_html_element_get_tag_type(n, &t) != DOM_NO_ERR) {
		return false;
	}
	for (; *tags != DOM_HTML_ELEMENT_TYPE__COUNT; tags++) {
		if (*tags == t) {
			return true;
		}
	}
	return false;
}

/* The elements carrying name=key whose tag is in tags, appended to arr (an
 * array) from index *n; or, with arr undefined, just the first (a new
 * reference in *first). */
static void nsq_named_by_name(JSContext *ctx, struct dom_document *doc,
			      dom_string *key,
			      const dom_html_element_type *tags,
			      struct dom_node **first, JSValue arr,
			      uint32_t *n)
{
	dom_html_collection *col = NULL;
	uint32_t len = 0, i;

	if (dom_html_collection_create_by_attribute((struct dom_node *)doc,
			corestring_dom_name, key, &col) != DOM_NO_ERR ||
	    col == NULL) {
		return;
	}
	dom_html_collection_get_length(col, &len);
	for (i = 0; i < len; i++) {
		struct dom_node *el = NULL;

		if (dom_html_collection_item(col, i, &el) != DOM_NO_ERR ||
		    el == NULL) {
			continue;
		}
		if (nsq_named_tag_in(el, tags)) {
			if (first != NULL) {
				*first = el;
				break;
			}
			JS_SetPropertyUint32(ctx, arr, (*n)++,
					     nsq_node(ctx, el));
		}
		dom_node_unref(el);
	}
	dom_html_collection_unref(col);
}

/* ---- the window's ---- */

static const dom_html_element_type nsq_window_named_tags[] = {
	DOM_HTML_ELEMENT_TYPE_A, DOM_HTML_ELEMENT_TYPE_APPLET,
	DOM_HTML_ELEMENT_TYPE_AREA, DOM_HTML_ELEMENT_TYPE_EMBED,
	DOM_HTML_ELEMENT_TYPE_FORM, DOM_HTML_ELEMENT_TYPE_FRAME,
	DOM_HTML_ELEMENT_TYPE_FRAMESET, DOM_HTML_ELEMENT_TYPE_IMG,
	DOM_HTML_ELEMENT_TYPE_OBJECT, DOM_HTML_ELEMENT_TYPE__COUNT
};

static int nsq_window_named_get_own(JSContext *ctx,
				    JSPropertyDescriptor *desc,
				    JSValueConst obj, JSAtom prop)
{
	struct nsq_named *nm = nsq_named_of(obj,
			NSQ_XCLASS_WINDOW_PROPERTIES);
	struct dom_document *doc = nsq_named_document(ctx);
	struct dom_node *el = NULL;
	dom_string *key;

	if (nm == NULL || doc == NULL) {
		return 0;
	}
	key = nsq_named_key(ctx, prop);
	if (key == NULL) {
		return 0;
	}

	/* by id first: libdom answers that from its id map */
	if (dom_document_get_element_by_id(doc, key,
			(struct dom_element **)&el) != DOM_NO_ERR) {
		el = NULL;
	}
	nsq_named_sync(ctx, nm);
	if (el == NULL && !nsq_named_missed(nm, prop)) {
		nsq_named_by_name(ctx, doc, key, nsq_window_named_tags, &el,
				  JS_UNDEFINED, NULL);
		if (el == NULL) {
			nsq_named_note_miss(ctx, nm, prop);
		}
	}
	dom_string_unref(key);
	if (el == NULL) {
		return 0;
	}

	if (desc != NULL) {
		/* WRITABLE is not decoration: an assignment walks the chain
		 * for what would stop it, and a non-writable data property
		 * found here made `window.foo = 1` over an element with
		 * id="foo" a silent no-op. Writable, it creates the own
		 * property on the window that shadows this one. */
		desc->flags = JS_PROP_WRITABLE | JS_PROP_ENUMERABLE |
			      JS_PROP_CONFIGURABLE;
		desc->value = nsq_node_take(ctx, el);
		desc->getter = JS_UNDEFINED;
		desc->setter = JS_UNDEFINED;
	} else {
		dom_node_unref(el);
	}
	return 1;
}

/* ---- the document's ----
 *
 * Forms, images, embeds and objects by name; objects, and images that also
 * carry a name, by id. One match is the element, more are a list. Not
 * iframes: the spec's answer there is the frame's WindowProxy. Not
 * enumerable ([LegacyUnenumerableNamedProperties]). */

static const dom_html_element_type nsq_doc_named_tags[] = {
	DOM_HTML_ELEMENT_TYPE_FORM, DOM_HTML_ELEMENT_TYPE_IMG,
	DOM_HTML_ELEMENT_TYPE_EMBED, DOM_HTML_ELEMENT_TYPE_OBJECT,
	DOM_HTML_ELEMENT_TYPE__COUNT
};

static int nsq_doc_named_get_own(JSContext *ctx, JSPropertyDescriptor *desc,
				 JSValueConst obj, JSAtom prop)
{
	struct nsq_named *nm = nsq_named_of(obj, NSQ_XCLASS_DOCUMENT_NAMED);
	struct dom_document *doc = nsq_named_document(ctx);
	struct dom_node *el = NULL;
	dom_string *key;
	JSValue proto, arr, val;
	uint32_t n = 0;
	int inherited;

	if (nm == NULL || doc == NULL) {
		return 0;
	}

	/* What Node and EventTarget declare is found above us: answer
	 * "absent" from the chain without a lookup, so
	 * `document.addEventListener` costs one extra probe. */
	proto = JS_GetPrototype(ctx, obj);
	inherited = JS_IsObject(proto) ? JS_HasProperty(ctx, proto, prop) : 0;
	JS_FreeValue(ctx, proto);
	if (inherited != 0) {
		if (inherited < 0) {
			JS_FreeValue(ctx, JS_GetException(ctx));
		}
		return 0;
	}

	key = nsq_named_key(ctx, prop);
	if (key == NULL) {
		return 0;
	}
	nsq_named_sync(ctx, nm);
	arr = JS_NewArray(ctx);
	if (JS_IsException(arr)) {
		dom_string_unref(key);
		JS_FreeValue(ctx, JS_GetException(ctx));
		return 0;
	}
	if (!nsq_named_missed(nm, prop)) {
		nsq_named_by_name(ctx, doc, key, nsq_doc_named_tags, NULL,
				  arr, &n);
	}
	if (dom_document_get_element_by_id(doc, key,
			(struct dom_element **)&el) == DOM_NO_ERR &&
	    el != NULL) {
		dom_html_element_type t;
		bool has_name = false;
		bool counted = false;

		dom_html_element_get_tag_type(el, &t);
		dom_element_has_attribute(el, corestring_dom_name, &has_name);
		if (t == DOM_HTML_ELEMENT_TYPE_OBJECT ||
		    (t == DOM_HTML_ELEMENT_TYPE_IMG && has_name)) {
			/* already in by name? */
			uint32_t i;

			for (i = 0; i < n && !counted; i++) {
				JSValue v = JS_GetPropertyUint32(ctx, arr, i);

				counted = nsq_to_node(v) == el;
				JS_FreeValue(ctx, v);
			}
			if (!counted) {
				JS_SetPropertyUint32(ctx, arr, n++,
						     nsq_node(ctx, el));
			}
		}
		dom_node_unref(el);
	}
	if (n == 0) {
		nsq_named_note_miss(ctx, nm, prop);
	}
	dom_string_unref(key);

	if (n == 0) {
		JS_FreeValue(ctx, arr);
		return 0;
	}
	if (desc == NULL) {
		JS_FreeValue(ctx, arr);
		return 1;
	}
	if (n == 1) {
		val = JS_GetPropertyUint32(ctx, arr, 0);
		JS_FreeValue(ctx, arr);
	} else {
		val = arr;
	}
	desc->flags = JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE;
	desc->value = val;
	desc->getter = JS_UNDEFINED;
	desc->setter = JS_UNDEFINED;
	return 1;
}

static const JSClassExoticMethods nsq_window_named_exotic = {
	.get_own_property = nsq_window_named_get_own,
};

static const JSClassExoticMethods nsq_doc_named_exotic = {
	.get_own_property = nsq_doc_named_get_own,
};

/* exported interface documented in qjs_internal.h */
const JSClassExoticMethods *nsq_named_exotic(int klass)
{
	if (klass == NSQ_XCLASS_WINDOW_PROPERTIES) {
		return &nsq_window_named_exotic;
	}
	if (klass == NSQ_XCLASS_DOCUMENT_NAMED) {
		return &nsq_doc_named_exotic;
	}
	return NULL;
}

/* Put a named object of klass between the prototype of owner and that
 * prototype's parent. Nothing is changed if any step fails. */
static void nsq_named_splice(JSContext *ctx, int owner, int klass)
{
	JSValue proto, parent, obj;
	struct nsq_named *nm;

	/* Window.prototype is no class prototype: it is the global's own
	 * [[Prototype]] (nsq_realm_class) */
	if (owner == NSQ_CLASS_WINDOW) {
		JSValue global = JS_GetGlobalObject(ctx);

		proto = JS_GetPrototype(ctx, global);
		JS_FreeValue(ctx, global);
	} else {
		proto = nsq_proto(ctx, owner);
	}
	if (!JS_IsObject(proto)) {
		JS_FreeValue(ctx, proto);
		return;
	}
	parent = JS_GetPrototype(ctx, proto);
	nm = calloc(1, sizeof(*nm));
	obj = JS_NewObjectProtoClass(ctx, parent, nsq_any_class_id(klass));
	if (nm == NULL || JS_IsException(obj)) {
		free(nm);
		JS_FreeValue(ctx, obj);
		JS_FreeValue(ctx, parent);
		JS_FreeValue(ctx, proto);
		NSLOG(netsurf, WARNING, "no named properties object");
		return;
	}
	nm->gen = nsk_dom_mut_seq;
	JS_SetOpaque(obj, nm);
	if (JS_SetPrototype(ctx, proto, obj) < 0) {
		JS_FreeValue(ctx, JS_GetException(ctx));
	}
	JS_FreeValue(ctx, obj);
	JS_FreeValue(ctx, parent);
	JS_FreeValue(ctx, proto);
}

/* exported interface documented in qjs_internal.h */
void nsq_named_install(jsthread *thread)
{
	JSContext *ctx = thread->ctx;

	nsq_named_splice(ctx, NSQ_CLASS_WINDOW, NSQ_XCLASS_WINDOW_PROPERTIES);
	nsq_named_splice(ctx, NSQ_CLASS_DOCUMENT, NSQ_XCLASS_DOCUMENT_NAMED);
}
