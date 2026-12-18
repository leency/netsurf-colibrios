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
 * Custom elements: the C side of the registry in generics.js.
 *
 * The registry itself (definitions, upgrades, callbacks, ElementInternals)
 * is script. What lives here is everything that decides whether a DOM
 * mutation is worth crossing into script for -- which on the pages that use
 * custom elements is nearly every mutation, and on the pages that do not is
 * none of them -- and the calls into the registry's hooks.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dom/dom.h>

#include "utils/log.h"
#include "utils/corestrings.h"
#include "netsurf/content.h"
#include "html/html.h"
#include "javascript/js.h"
#include "javascript/quickjs/qjs.h"
#include "javascript/quickjs/qjs_internal.h"

void nsq_ce_install(jsthread *thread);

/* ---- process-wide fast-path hints ----------------------------------------
 *
 * Reporting DOM mutations to the registry means building a wrapper for
 * every element that is inserted, removed or has an attribute changed,
 * which is a real cost on pages that never define a custom element -- the
 * vast majority. Only once customElements.define() has succeeded somewhere
 * are reactions reported, and then only for the elements and attribute
 * names some definition claims.
 *
 * The tables are process-wide and only grow: they are hints, and the worst
 * a stale entry does is let a reaction through for the registry to drop.
 */

/** Some page has defined a custom element. */
static bool ce_active = false;

/** Set once a customized built-in (`{extends: ...}`) is defined: only then
 * does an ordinary <button> need its `is` attribute looked at. */
static bool ce_has_is_defs = false;

/**
 * The attribute names some definition observes.
 *
 * attributeChangedCallback only fires for the names in observedAttributes,
 * and a Polymer page changes class/style/aria-* on nearly every frame: on
 * youtube's home page 64% of the profile was the hook returning at once.
 */
static char **ce_observed;
static size_t ce_observed_count;

/**
 * The element names some definition can upgrade.
 *
 * Every element entering the document used to cross into the registry; on
 * youtube's home page that was 29 s of a 76 s load and found nothing for most
 * of the 7893 elements. Compared case-insensitively: a custom element name
 * is lowercase by definition, but libdom answers with the uppercase nodeName
 * for anything in the HTML namespace.
 */
struct ce_name {
	char *name;
	size_t len;
};
static struct ce_name *ce_names;
static size_t ce_name_count;

static bool ce_observes(const char *name, size_t len)
{
	size_t i;

	for (i = 0; i < ce_observed_count; i++) {
		if (strlen(ce_observed[i]) == len &&
		    memcmp(ce_observed[i], name, len) == 0) {
			return true;
		}
	}
	return false;
}

static void ce_observe(const char *name, size_t len)
{
	char **grown;
	char *copy;

	if (len == 0 || ce_observes(name, len)) {
		return;
	}
	copy = malloc(len + 1);
	if (copy == NULL) {
		return;
	}
	grown = realloc(ce_observed, (ce_observed_count + 1) * sizeof(*grown));
	if (grown == NULL) {
		free(copy);
		return;
	}
	memcpy(copy, name, len);
	copy[len] = '\0';
	ce_observed = grown;
	ce_observed[ce_observed_count++] = copy;
}

static bool ce_name_eq(const char *a, const char *b, size_t len)
{
	size_t i;

	for (i = 0; i < len; i++) {
		char ca = a[i], cb = b[i];

		if (ca >= 'A' && ca <= 'Z') {
			ca = (char)(ca - 'A' + 'a');
		}
		if (cb >= 'A' && cb <= 'Z') {
			cb = (char)(cb - 'A' + 'a');
		}
		if (ca != cb) {
			return false;
		}
	}
	return true;
}

static bool ce_is_defined_name(const char *name, size_t len)
{
	size_t i;

	for (i = 0; i < ce_name_count; i++) {
		if (ce_names[i].len == len &&
		    ce_name_eq(ce_names[i].name, name, len)) {
			return true;
		}
	}
	return false;
}

/* exported interface documented in js.h */
bool js_custom_element_defined(const char *name, size_t len)
{
	return ce_is_defined_name(name, len);
}

/** Add a defined name; true when it was new. */
static bool ce_add_name(const char *name, size_t len)
{
	struct ce_name *grown;
	char *copy;

	if (len == 0 || ce_is_defined_name(name, len)) {
		return false;
	}
	copy = malloc(len + 1);
	if (copy == NULL) {
		return false;
	}
	grown = realloc(ce_names, (ce_name_count + 1) * sizeof(*grown));
	if (grown == NULL) {
		free(copy);
		return false;
	}
	memcpy(copy, name, len);
	copy[len] = '\0';
	ce_names = grown;
	ce_names[ce_name_count].name = copy;
	ce_names[ce_name_count].len = len;
	ce_name_count++;
	return true;
}

/**
 * Could a definition be interested in this element?
 *
 * The name test alone answers for an autonomous custom element. A customized
 * built-in is any element carrying an `is` attribute, so that is only asked
 * once one has been defined -- otherwise every <div> would pay for it.
 */
static bool ce_element_matters(struct dom_node *node)
{
	dom_string *name = NULL;
	const char *s;
	size_t len, i;
	bool ret = false;

	if (ce_name_count == 0 && !ce_has_is_defs) {
		return false;
	}

	if (!ce_has_is_defs) {
		dom_html_element_type tag;

		/* A custom element name contains a dash, so it is never a
		 * tag libdom knows: <ytd-app> parses as _UNKNOWN. One field
		 * read rejects every <div>, <span> and <a> without touching
		 * a string. */
		if (dom_html_element_get_tag_type(node, &tag) == DOM_NO_ERR &&
		    tag != DOM_HTML_ELEMENT_TYPE__UNKNOWN) {
			return false;
		}
	}

	if (dom_node_get_node_name(node, &name) != DOM_NO_ERR ||
	    name == NULL) {
		return false;
	}
	s = dom_string_data(name);
	len = dom_string_byte_length(name);

	/* SVG and MathML elements are _UNKNOWN too: no dash, no autonomous
	 * custom element. */
	for (i = 0; i < len; i++) {
		if (s[i] == '-') {
			ret = ce_is_defined_name(s, len);
			break;
		}
	}
	dom_string_unref(name);

	if (!ret && ce_has_is_defs) {
		bool has = false;

		if (dom_element_has_attribute((dom_element *)node,
					      corestring_dom_is,
					      &has) == DOM_NO_ERR) {
			ret = has;
		}
	}
	return ret;
}

/* ---- install ------------------------------------------------------------ */

/**
 * notify(observedAttributes, localName, isName): called by generics.js from
 * every successful customElements.define(). isName is a string only for a
 * customized built-in.
 */
static JSValue ce_notify(JSContext *ctx, JSValueConst this_val, int argc,
			 JSValueConst *argv)
{
	(void) this_val;

	ce_active = true;

	if (argc > 1 && JS_IsString(argv[1])) {
		size_t len = 0;
		const char *s = JS_ToCStringLen(ctx, &len, argv[1]);

		/* A name not seen defined before: `:defined` may now match
		 * differently in this document with nothing in the DOM
		 * saying so. The document restyles just that name's
		 * elements, if its sheets care at all. */
		if (s != NULL) {
			if (ce_add_name(s, len)) {
				html_note_custom_element_defined(
					(struct content *)nsq_owner_doc(ctx),
					s, len);
			}
			JS_FreeCString(ctx, s);
		}
	}
	if (argc > 2 && JS_IsString(argv[2])) {
		ce_has_is_defs = true;
	}

	if (argc > 0 && JS_IsArray(argv[0])) {
		JSValue lv = JS_GetPropertyStr(ctx, argv[0], "length");
		uint32_t n = 0, i;

		JS_ToUint32(ctx, &n, lv);
		JS_FreeValue(ctx, lv);
		for (i = 0; i < n; i++) {
			JSValue v = JS_GetPropertyUint32(ctx, argv[0], i);

			if (JS_IsString(v)) {
				size_t len = 0;
				const char *s = JS_ToCStringLen(ctx, &len, v);

				if (s != NULL) {
					ce_observe(s, len);
					JS_FreeCString(ctx, s);
				}
			}
			JS_FreeValue(ctx, v);
		}
	}
	return JS_UNDEFINED;
}

/**
 * The interfaces whose interface objects the registry provides.
 *
 * `class Foo extends HTMLElement` has to construct through the registry: the
 * HTML element constructor's job is to hand back the element being created
 * or upgraded for new.target, which only the registry knows. So every element
 * interface goes to ceInstall(), along with the node interfaces they inherit
 * through, and the event interfaces it builds constructors for.
 *
 * Only an interface the binding cannot construct is handed over (see
 * ce_install_wants()): ceInstall() replaces the interface object of every
 * prototype it is given, and a native constructor -- `new Event()`,
 * `new Text()` -- is the better one. The rest keep theirs, and the registry
 * leaves a name it is not given alone. Symbol.toStringTag needs no help:
 * the realm stamps every prototype with it.
 */
static const char * const ce_interface_names[] = {
	"EventTarget", "Node", "Element", "CharacterData", "Text", "Comment",
	"Attr", "Document", "DocumentFragment", "Event", "CustomEvent",
	"UIEvent", "MouseEvent", "PointerEvent", "KeyboardEvent", "WheelEvent",
	"HTMLElement", "HTMLUnknownElement", "HTMLSlotElement",
	"HTMLHtmlElement",
	"HTMLHeadElement", "HTMLTitleElement", "HTMLBaseElement",
	"HTMLLinkElement", "HTMLMetaElement", "HTMLStyleElement",
	"HTMLBodyElement", "HTMLHeadingElement", "HTMLParagraphElement",
	"HTMLHRElement", "HTMLPreElement", "HTMLQuoteElement",
	"HTMLOListElement", "HTMLUListElement", "HTMLLIElement",
	"HTMLDListElement", "HTMLDivElement", "HTMLAnchorElement",
	"HTMLDataElement", "HTMLTimeElement", "HTMLSpanElement",
	"HTMLBRElement", "HTMLModElement", "HTMLPictureElement",
	"HTMLSourceElement", "HTMLImageElement", "HTMLIFrameElement",
	"HTMLEmbedElement", "HTMLObjectElement", "HTMLParamElement",
	"HTMLVideoElement", "HTMLAudioElement", "HTMLTrackElement",
	"HTMLMediaElement", "HTMLMapElement", "HTMLAreaElement",
	"HTMLTableElement", "HTMLTableCaptionElement", "HTMLTableColElement",
	"HTMLTableSectionElement", "HTMLTableRowElement",
	"HTMLTableCellElement", "HTMLFormElement", "HTMLLabelElement",
	"HTMLInputElement", "HTMLButtonElement", "HTMLSelectElement",
	"HTMLDataListElement", "HTMLOptGroupElement", "HTMLOptionElement",
	"HTMLTextAreaElement", "HTMLOutputElement", "HTMLProgressElement",
	"HTMLMeterElement", "HTMLFieldSetElement", "HTMLLegendElement",
	"HTMLDetailsElement", "HTMLDialogElement", "HTMLScriptElement",
	"HTMLTemplateElement", "HTMLCanvasElement", "HTMLMenuElement",
	"HTMLFontElement", "HTMLMarqueeElement", "HTMLFrameElement",
	"HTMLFrameSetElement",
};

/** The generated class of an interface name, or -1. */
static int ce_class_of(const char *name)
{
	int k;

	for (k = 0; k < NSQ_CLASS__COUNT; k++) {
		if (nsq_classes[k].name != NULL &&
		    strcmp(nsq_classes[k].name, name) == 0) {
			return k;
		}
	}
	return -1;
}

/** Whether the registry should provide name's interface object: bound,
 * published on the global, and not natively constructible. */
static bool ce_install_wants(int k)
{
	return k >= 0 && nsq_classes[k].ctor == NULL &&
	       !nsq_classes[k].global;
}

/* exported to qjs_exec.c */
void nsq_ce_install(jsthread *thread)
{
	JSContext *ctx = thread->ctx;
	JSValue protos, args[2], r;
	size_t i;

	if (!JS_IsObject(thread->generics)) {
		return;
	}
	protos = JS_NewObject(ctx);
	if (JS_IsException(protos)) {
		nsq_report_exception(ctx, "customElements install");
		return;
	}
	for (i = 0; i < sizeof(ce_interface_names) /
			sizeof(ce_interface_names[0]); i++) {
		int k = ce_class_of(ce_interface_names[i]);
		JSValue proto;

		if (!ce_install_wants(k)) {
			continue;
		}
		proto = nsq_proto(ctx, k);
		if (JS_IsObject(proto)) {
			JS_SetPropertyStr(ctx, protos, ce_interface_names[i],
					  proto);
		} else {
			JS_FreeValue(ctx, proto);
		}
	}

	args[0] = protos;
	args[1] = JS_NewCFunction(ctx, ce_notify, "notify", 3);
	nsq_enter_thread(thread);
	r = nsq_call_method(ctx, thread->generics, "ceInstall", 2,
			    (JSValueConst *)args);
	nsq_leave_thread(thread);
	if (JS_IsException(r)) {
		NSLOG(netsurf, WARNING, "Unable to install custom elements");
	}
	JS_FreeValue(ctx, r);
	JS_FreeValue(ctx, args[0]);
	JS_FreeValue(ctx, args[1]);
}

/* ---- upgrades from the binding ----------------------------------------- */

/** ceCreated(el, is) in ctx, which is already running script. A throw is
 * the registry's to report, not the caller's: an upgrade failure leaves the
 * element un-upgraded and the page running. */
static void ce_created_call(JSContext *ctx, JSValueConst generics,
			    JSValueConst fn, JSValueConst el, JSValueConst is)
{
	JSValue args[2], r;

	args[0] = (JSValue) el;
	args[1] = (JSValue) is;
	r = JS_Call(ctx, fn, generics, 2, (JSValueConst *)args);
	if (JS_IsException(r)) {
		nsq_report_exception(ctx, "custom element upgrade");
	}
	JS_FreeValue(ctx, r);
}

/* exported interface documented in qjs.h */
void nsq_ce_created(JSContext *ctx, JSValueConst el, JSValueConst opts)
{
	jsthread *t;
	JSValue fn, is = JS_UNDEFINED;

	if (!ce_active || !JS_IsObject(el)) {
		return;
	}
	t = nsq_thread(ctx);
	if (t == NULL || !JS_IsObject(t->generics)) {
		return;
	}
	fn = JS_GetPropertyStr(ctx, t->generics, "ceCreated");
	if (!JS_IsFunction(ctx, fn)) {
		JS_FreeValue(ctx, fn);
		return;
	}
	/* createElement()'s options carry `is` for a customized built-in:
	 * document.createElement("p", { is: "my-para" }) */
	if (JS_IsObject(opts)) {
		is = JS_GetPropertyStr(ctx, opts, "is");
		if (JS_IsException(is)) {
			nsq_report_exception(ctx, "createElement options");
			is = JS_UNDEFINED;
		} else if (!JS_IsString(is)) {
			JS_FreeValue(ctx, is);
			is = JS_UNDEFINED;
		}
	}
	ce_created_call(ctx, t->generics, fn, el, is);
	JS_FreeValue(ctx, is);
	JS_FreeValue(ctx, fn);
}

/**
 * Next node of a pre-order walk of root's subtree (root included), taking
 * over n's reference; NULL when the walk is done.
 */
static struct dom_node *ce_walk_next(struct dom_node *root,
				     struct dom_node *n)
{
	struct dom_node *next = NULL;

	if (dom_node_get_first_child(n, &next) == DOM_NO_ERR && next != NULL) {
		dom_node_unref(n);
		return next;
	}
	for (;;) {
		if (n == root) {
			dom_node_unref(n);
			return NULL;
		}
		next = NULL;
		if (dom_node_get_next_sibling(n, &next) == DOM_NO_ERR &&
		    next != NULL) {
			dom_node_unref(n);
			return next;
		}
		next = NULL;
		if (dom_node_get_parent_node(n, &next) != DOM_NO_ERR ||
		    next == NULL) {
			dom_node_unref(n);
			return NULL;
		}
		dom_node_unref(n);
		n = next;
	}
}

static bool ce_is_element(struct dom_node *n)
{
	dom_node_type type;

	return dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
	       type == DOM_ELEMENT_NODE;
}

/* exported interface documented in qjs.h */
void nsq_ce_created_tree(JSContext *ctx, struct dom_node *root)
{
	jsthread *t;
	JSValue fn;
	struct dom_node *n;

	if (!ce_active || root == NULL ||
	    (ce_name_count == 0 && !ce_has_is_defs)) {
		return;
	}
	t = nsq_thread(ctx);
	if (t == NULL || !JS_IsObject(t->generics)) {
		return;
	}
	fn = JS_GetPropertyStr(ctx, t->generics, "ceCreated");
	if (!JS_IsFunction(ctx, fn)) {
		JS_FreeValue(ctx, fn);
		return;
	}

	for (n = dom_node_ref(root); n != NULL; n = ce_walk_next(root, n)) {
		JSValue el;

		if (!ce_is_element(n) || !ce_element_matters(n)) {
			continue;
		}
		el = nsq_node(ctx, n);
		if (JS_IsException(el)) {
			nsq_report_exception(ctx, "custom element upgrade");
			continue;
		}
		ce_created_call(ctx, t->generics, fn, el, JS_UNDEFINED);
		JS_FreeValue(ctx, el);
	}
	JS_FreeValue(ctx, fn);
}

/* ---- reactions from libdom ---------------------------------------------- */

static bool ce_thread_usable(jsthread *thread)
{
	return thread != NULL && !thread->pending_destroy && !thread->closed &&
	       JS_IsObject(thread->generics);
}

/**
 * Call one of the registry's reaction hooks with an element and, for an
 * attribute change, the attribute's name and old and new values (null for
 * absent).
 */
static void ce_reaction(jsthread *thread, const char *fn,
			struct dom_node *node, dom_string *name,
			dom_string *old, dom_string *nval)
{
	JSContext *ctx;
	JSValue args[4], r;
	int argc = 1, i;

	if (!ce_active || node == NULL || !ce_thread_usable(thread)) {
		return;
	}
	ctx = thread->ctx;
	nsq_enter_thread(thread);

	args[0] = nsq_node(ctx, node);
	if (JS_IsException(args[0])) {
		nsq_report_exception(ctx, fn);
		goto out;
	}
	if (name != NULL) {
		args[1] = nsq_dom_string(ctx, name);
		args[2] = (old != NULL) ? nsq_dom_string(ctx, old) : JS_NULL;
		args[3] = (nval != NULL) ? nsq_dom_string(ctx, nval) : JS_NULL;
		argc = 4;
	}
	r = nsq_call_method(ctx, thread->generics, fn, argc,
			    (JSValueConst *)args);
	JS_FreeValue(ctx, r);
	for (i = 0; i < argc; i++) {
		JS_FreeValue(ctx, args[i]);
	}
out:
	nsq_leave_thread(thread);
}

/* exported interface documented in js.h */
bool js_element_may_react(jsthread *thread, struct dom_element *node)
{
	(void) thread;

	return ce_active && ce_element_matters((struct dom_node *)node);
}

/* exported interface documented in js.h */
void js_handle_element_connected(jsthread *thread, struct dom_element *node)
{
	/* One element, not a subtree: libdom dispatches
	 * DOMNodeInsertedIntoDocument at every descendant of an inserted
	 * node, so the caller reaches each of them in turn. */
	if (!ce_active || !ce_element_matters((struct dom_node *)node)) {
		return;
	}
	ce_reaction(thread, "ceConnected", (struct dom_node *)node,
		    NULL, NULL, NULL);
}

/* exported interface documented in js.h */
void js_handle_element_disconnected(jsthread *thread, struct dom_element *node)
{
	struct dom_node *root = (struct dom_node *)node;
	struct dom_node *n;

	if (!ce_active || root == NULL) {
		return;
	}

	/* DOMNodeRemoved fires once, at the subtree's root, before the
	 * detach -- so the descendants are walked here, in C, and only the
	 * elements a definition claims cross into script. */
	for (n = dom_node_ref(root); n != NULL; n = ce_walk_next(root, n)) {
		if (ce_is_element(n) && ce_element_matters(n)) {
			ce_reaction(thread, "ceDisconnected", n,
				    NULL, NULL, NULL);
		}
	}
}

/* exported interface documented in js.h */
void js_handle_attribute_changed(jsthread *thread, struct dom_element *node,
				 dom_string *name, dom_string *old,
				 dom_string *nval)
{
	if (name == NULL || !ce_active) {
		return;
	}
	/* Nothing observes this name: the registry would drop the reaction,
	 * and the crossing costs more than the check. `disabled` reaches a
	 * form-associated element's formDisabledCallback, which is why a
	 * define() reports it with the observed names. */
	if (!ce_observes(dom_string_data(name),
			 dom_string_byte_length(name))) {
		return;
	}
	ce_reaction(thread, "ceAttributeChanged", (struct dom_node *)node,
		    name, old, nval);
}

/* ---- form-associated custom elements ------------------------------------ */

/** fn(form) in thread; the result (owned), or undefined. */
static JSValue ce_call_form(jsthread *thread, const char *fn,
			    struct dom_node *form)
{
	JSContext *ctx = thread->ctx;
	JSValue el, r;

	el = nsq_node(ctx, form);
	if (JS_IsException(el)) {
		nsq_report_exception(ctx, fn);
		return JS_UNDEFINED;
	}
	r = nsq_call_method(ctx, thread->generics, fn, 1,
			    (JSValueConst *)&el);
	JS_FreeValue(ctx, el);
	if (JS_IsException(r)) {
		return JS_UNDEFINED;
	}
	return r;
}

/* exported interface documented in js.h */
size_t js_form_custom_values(jsthread *thread, struct dom_node *form,
			     char ***values_out)
{
	JSContext *ctx;
	JSValue arr, lv;
	uint32_t len = 0, i;
	char **values = NULL;
	size_t pairs = 0;

	*values_out = NULL;

	/* No definition has ever been registered: nothing could have called
	 * setFormValue(), and an ordinary form submission must not pay for a
	 * call into script. */
	if (!ce_active || form == NULL || !ce_thread_usable(thread)) {
		return 0;
	}
	ctx = thread->ctx;
	nsq_enter_thread(thread);

	/* [name, value, name, value, ...] */
	arr = ce_call_form(thread, "ceFormValues", form);
	if (!JS_IsArray(arr)) {
		goto out;
	}
	lv = JS_GetPropertyStr(ctx, arr, "length");
	JS_ToUint32(ctx, &len, lv);
	JS_FreeValue(ctx, lv);
	len -= len & 1;		/* a half pair is not a pair */
	if (len == 0) {
		goto out;
	}

	values = calloc(len, sizeof(*values));
	if (values == NULL) {
		goto out;
	}
	for (i = 0; i < len; i++) {
		JSValue v = JS_GetPropertyUint32(ctx, arr, i);
		const char *s = JS_ToCString(ctx, v);

		JS_FreeValue(ctx, v);
		if (s == NULL) {
			JS_FreeValue(ctx, JS_GetException(ctx));
		}
		values[i] = strdup(s != NULL ? s : "");
		if (s != NULL) {
			JS_FreeCString(ctx, s);
		}
		if (values[i] == NULL) {
			while (i > 0) {
				free(values[--i]);
			}
			free(values);
			values = NULL;
			goto out;
		}
	}
	*values_out = values;
	pairs = len / 2;

out:
	JS_FreeValue(ctx, arr);
	nsq_leave_thread(thread);
	return pairs;
}

/* exported interface documented in js.h */
void js_form_custom_reset(jsthread *thread, struct dom_node *form)
{
	if (!ce_active || form == NULL || !ce_thread_usable(thread)) {
		return;
	}
	nsq_enter_thread(thread);
	JS_FreeValue(thread->ctx, ce_call_form(thread, "ceFormReset", form));
	nsq_leave_thread(thread);
}
