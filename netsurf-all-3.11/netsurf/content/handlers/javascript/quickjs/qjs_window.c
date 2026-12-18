/*
 * Copyright 2026 ColibriOS contributors
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 */

/**
 * \file
 * Other browsing contexts: WindowProxy stand-ins, postMessage, MessagePort
 * links and Worker threads.
 *
 * A same-origin frame shares this runtime, so its REAL global can be handed
 * over (nsq_thread_global()). Any other frame lives in another runtime and a
 * value cannot cross, so a script gets a stand-in that does what scripts do
 * with such a window -- postMessage to it, compare it, read its location --
 * routed through the browser_window tree. A stand-in holds the window's id,
 * never a pointer: it outlives the window whenever a frame navigates or goes.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include "utils/log.h"
#include "utils/corestrings.h"
#include "utils/nsurl.h"
#include "netsurf/browser_window.h"
#include "netsurf/content.h"
#include "content/hlcache.h"
#include "desktop/post_message.h"
#include "html/html.h"
#include "html/private.h"

#include "javascript/js.h"
#include "javascript/quickjs/qjs.h"
#include "javascript/quickjs/qjs_internal.h"
#include "javascript/quickjs/nsk_worker.h"

void nsk_log(const char *);

/** Most transfer lists hold one port; nobody sane ships more than a few. */
#define NSQ_MAX_TRANSFER_PORTS 8

static struct content *nsq_owner_content(JSContext *ctx)
{
	struct html_content *htmlc = nsq_owner_doc(ctx);

	return htmlc != NULL ? (struct content *)htmlc : NULL;
}

/* The origin scripts in this realm speak under: the DOCUMENT's, not the
 * window's -- while a page loads the window still shows the previous one,
 * and redhat.com's oidc handshake posted under that page's name. */
static void nsq_script_origin(JSContext *ctx, char *buf, size_t buflen)
{
	browser_window_script_origin(nsq_owner_bw(ctx), nsq_owner_content(ctx),
				     buf, buflen);
}

/* Only a pair of known, different origins is cross-origin: about:blank,
 * file: and a frame without its document yet read as same-origin, or
 * local fixtures would lose their own frames. */
static bool nsq_cross_origin(JSContext *ctx, struct browser_window *bw)
{
	char theirs[256], mine[256];

	theirs[0] = mine[0] = '\0';
	browser_window_origin(bw, theirs, sizeof(theirs));
	nsq_script_origin(ctx, mine, sizeof(mine));
	if (theirs[0] == '\0' || mine[0] == '\0' ||
	    strcmp(theirs, "null") == 0 || strcmp(mine, "null") == 0) {
		return false;
	}
	return strcmp(theirs, mine) != 0;
}

/* ---- serialisation for the trip to another runtime ----
 *
 * JSON, wrapped as {"v": message}: `undefined` survives as an absent
 * member and a top-level primitive needs no special case. Functions,
 * symbols and nodes drop out, Dates arrive as strings, a cycle throws --
 * everything pages actually post across frames goes through intact. */

static char *nsq_message_encode(JSContext *ctx, JSValueConst msg)
{
	JSValue wrap, json;
	const char *s;
	char *out = NULL;

	wrap = JS_NewObject(ctx);
	if (JS_IsException(wrap)) {
		return NULL;
	}
	JS_SetPropertyStr(ctx, wrap, "v", JS_DupValue(ctx, msg));
	json = JS_JSONStringify(ctx, wrap, JS_UNDEFINED, JS_UNDEFINED);
	JS_FreeValue(ctx, wrap);
	if (!JS_IsString(json)) {
		JS_FreeValue(ctx, json);
		return NULL;
	}
	s = JS_ToCString(ctx, json);
	if (s != NULL) {
		out = strdup(s);
		JS_FreeCString(ctx, s);
	}
	JS_FreeValue(ctx, json);
	return out;
}

/* The payload of another runtime's message; undefined if it does not
 * parse, which would be our bug, not the page's. */
static JSValue nsq_message_decode(JSContext *ctx, const char *json)
{
	JSValue w = JS_ParseJSON(ctx, json, strlen(json), "message");
	JSValue v;

	if (JS_IsException(w)) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		NSLOG(netsurf, WARNING, "postMessage payload did not parse");
		return JS_UNDEFINED;
	}
	v = JS_GetPropertyStr(ctx, w, "v");
	JS_FreeValue(ctx, w);
	return v;
}

/* Ship the MessagePorts in a transfer list and collect their link ids.
 *
 * Each port the polyfill recognises (__nsPortShip(port, id) answers true)
 * is registered with the router and neutered here: the transferred half
 * belongs to the receiver from this moment. Other transferables cannot
 * cross a runtime -- the message is JSON -- and are ignored. */
static size_t nsq_ship_ports(JSContext *ctx, JSValueConst list,
			     struct browser_window *home, uint32_t *ports)
{
	JSValue global, ship;
	int64_t len = 0, i;
	size_t n = 0;

	if (!JS_IsArray(list)) {
		return 0;
	}
	global = JS_GetGlobalObject(ctx);
	ship = JS_GetPropertyStr(ctx, global, "__nsPortShip");
	JS_FreeValue(ctx, global);
	if (!JS_IsFunction(ctx, ship) ||
	    JS_GetLength(ctx, list, &len) < 0) {
		JS_FreeValue(ctx, ship);
		return 0;
	}
	for (i = 0; i < len && n < NSQ_MAX_TRANSFER_PORTS; i++) {
		JSValue port = JS_GetPropertyInt64(ctx, list, i);
		JSValue args[2], r;
		uint32_t link;

		if (!JS_IsObject(port)) {
			JS_FreeValue(ctx, port);
			continue;
		}
		link = browser_window_port_ship(home);
		if (link == 0) {
			JS_FreeValue(ctx, port);
			continue;
		}
		args[0] = port;
		args[1] = JS_NewUint32(ctx, link);
		r = nsq_call(ctx, ship, JS_UNDEFINED, 2, args);
		JS_FreeValue(ctx, port);
		/* not ours, or shipped already: the link is reaped with
		 * its window */
		if (JS_ToBool(ctx, r) == 1) {
			ports[n++] = link;
		}
		JS_FreeValue(ctx, r);
	}
	JS_FreeValue(ctx, ship);
	return n;
}

/* exported interface documented in qjs.h */
JSValue nsq_post_message(JSContext *ctx, struct browser_window *target,
			 int argc, JSValueConst *argv)
{
	/* sent BY the caller: `frame.contentWindow.postMessage()` runs in
	 * the frame's realm, but the source window, its origin and the
	 * ports in the transfer list are the caller's */
	struct browser_window *source =
		nsq_owner_bw(ctx = JS_NSK_IncumbentRealm(ctx));
	char source_origin[256];
	char *target_origin = NULL;
	uint32_t ports[NSQ_MAX_TRANSFER_PORTS];
	size_t n_ports = 0;
	JSValueConst opt = argc > 1 ? argv[1] : JS_UNDEFINED;
	char *json;

	nsq_script_origin(ctx, source_origin, sizeof(source_origin));

	/* The transfer list: the third argument, or the options bag's
	 * `transfer`. Shipped before the message is serialised, so a page
	 * that reads its own port back out of the message sees it neutered. */
	if (JS_IsObject(opt) && !JS_IsArray(opt)) {
		JSValue tr = JS_GetPropertyStr(ctx, opt, "transfer");
		n_ports = nsq_ship_ports(ctx, tr, source, ports);
		JS_FreeValue(ctx, tr);
	} else if (argc > 2) {
		n_ports = nsq_ship_ports(ctx, argv[2], source, ports);
	}

	if (JS_IsObject(opt) && !JS_IsArray(opt)) {
		/* postMessage(msg, {targetOrigin: ...}) */
		JSValue to = JS_GetPropertyStr(ctx, opt, "targetOrigin");
		if (JS_IsString(to)) {
			const char *s = JS_ToCString(ctx, to);
			if (s != NULL) {
				target_origin = strdup(s);
				JS_FreeCString(ctx, s);
			}
		}
		JS_FreeValue(ctx, to);
	} else if (!JS_IsUndefined(opt) && !JS_IsNull(opt)) {
		const char *s = JS_ToCString(ctx, opt);
		if (s == NULL) {
			return JS_EXCEPTION;
		}
		target_origin = strdup(s);
		JS_FreeCString(ctx, s);
	}

	json = nsq_message_encode(ctx, argc > 0 ? argv[0] : JS_UNDEFINED);
	if (json == NULL) {
		free(target_origin);
		if (JS_HasException(ctx)) {
			JS_FreeValue(ctx, JS_GetException(ctx));
		}
		return nsq_throw_dom_named(ctx, "DataCloneError",
				"postMessage: message could not be cloned");
	}

	if (target != NULL) {
		const char *to = target_origin != NULL ? target_origin : "*";

		/* "/" is "only the sender's own origin" */
		if (strcmp(to, "/") == 0) {
			to = source_origin;
		}
		browser_window_post_message(target, source, source_origin, to,
					    json, ports, n_ports);
	} else {
		/* a frame with no browsing context yet: the post goes
		 * nowhere, and the caller cannot tell */
		static int budget = 40;
		char b[300];

		if (budget > 0) {
			budget--;
			snprintf(b, sizeof(b), "PMSG void to=%.40s %.180s\n",
				 target_origin != NULL ? target_origin : "*",
				 json);
			nsk_log(b);
		}
	}
	free(json);
	free(target_origin);
	return JS_UNDEFINED;
}

/* exported interface documented in qjs.h */
JSValue nsq_port_send(JSContext *ctx, int argc, JSValueConst *argv)
{
	uint32_t ports[NSQ_MAX_TRANSFER_PORTS];
	uint32_t link = 0;
	size_t n_ports;
	char *json;
	bool ok;

	if (argc < 3 || JS_ToUint32(ctx, &link, argv[0]) < 0 || link == 0) {
		return JS_FALSE;
	}
	/* a port sent down a port: reCAPTCHA opens a channel per request
	 * and hands the far end over the one it already has */
	n_ports = nsq_ship_ports(ctx, argc > 3 ? argv[3] : JS_UNDEFINED,
				 nsq_owner_bw(ctx), ports);
	json = nsq_message_encode(ctx, argv[2]);
	if (json == NULL) {
		if (JS_HasException(ctx)) {
			JS_FreeValue(ctx, JS_GetException(ctx));
		}
		return nsq_throw_dom_named(ctx, "DataCloneError",
				"postMessage: message could not be cloned");
	}
	ok = browser_window_port_send(link, JS_ToBool(ctx, argv[1]) == 1,
				      json, ports, n_ports) == NSERROR_OK;
	free(json);
	return JS_NewBool(ctx, ok);
}

/* The polyfill's MessagePort stand-ins for the link ids a message carried
 * (__nsPortMakeProxy); an empty array without ports or a polyfill. */
static JSValue nsq_message_ports(JSContext *ctx, const uint32_t *ports,
				 size_t n_ports)
{
	JSValue arr = JS_NewArray(ctx), global, make;
	uint32_t n = 0;
	size_t i;

	if (JS_IsException(arr) || ports == NULL || n_ports == 0) {
		return arr;
	}
	global = JS_GetGlobalObject(ctx);
	make = JS_GetPropertyStr(ctx, global, "__nsPortMakeProxy");
	JS_FreeValue(ctx, global);
	if (JS_IsFunction(ctx, make)) {
		for (i = 0; i < n_ports; i++) {
			JSValue id = JS_NewUint32(ctx, ports[i]);
			JSValue p = nsq_call(ctx, make, JS_UNDEFINED, 1, &id);

			if (JS_IsObject(p)) {
				JS_SetPropertyUint32(ctx, arr, n++, p);
			} else {
				JS_FreeValue(ctx, p);
			}
		}
	}
	JS_FreeValue(ctx, make);
	return arr;
}

/* ---- stand-ins ---- */

static struct browser_window *nsq_standin_bw(JSValueConst *data)
{
	uint32_t id = (uint32_t) JS_VALUE_GET_INT(data[0]);

	return browser_window_from_id(id);
}

static JSValue nsq_standin_post(JSContext *ctx, JSValueConst this_val,
				int argc, JSValueConst *argv, int magic,
				JSValueConst *data)
{
	(void) this_val;
	(void) magic;
	/* a window that went away swallows the message, as a closed one
	 * does in a browser */
	return nsq_post_message(ctx, nsq_standin_bw(data), argc, argv);
}

/* Navigating another browsing context through a stand-in is refused: an
 * ad frame navigating the tab is the failure mode of guessing. Listener
 * calls and focus()/blur() are accepted and do nothing -- dailymotion's
 * `contentWindow?.focus()` threw inside a React commit without them. */
static JSValue nsq_standin_noop(JSContext *ctx, JSValueConst this_val,
				int argc, JSValueConst *argv, int magic,
				JSValueConst *data)
{
	(void) ctx;
	(void) this_val;
	(void) argc;
	(void) argv;
	(void) data;
	if (magic == 1) {
		NSLOG(netsurf, INFO,
		      "blocked a cross-context navigation through location");
	}
	return JS_UNDEFINED;
}

/* href of a cross-origin Location: a SecurityError, which is what the
 * "can I see into this frame?" try/catch idiom is written against
 * (react-dom's getActiveElementDeep() stepped into a bbc.com player frame
 * on a plain string and threw inside its commit). */
static JSValue nsq_standin_href_denied(JSContext *ctx, JSValueConst this_val,
				       int argc, JSValueConst *argv)
{
	(void) this_val;
	(void) argc;
	(void) argv;
	return nsq_throw_dom_named(ctx, "SecurityError",
		"Blocked a frame with origin from accessing a cross-origin "
		"frame");
}

static void nsq_def_fn(JSContext *ctx, JSValueConst obj, const char *name,
		       JSCFunctionData *fn, int magic, JSValueConst id)
{
	JS_DefinePropertyValueStr(ctx, obj, name,
		JS_NewCFunctionData(ctx, fn, 0, magic, 1, &id),
		JS_PROP_C_W_E);
}

static JSValue nsq_standin_location(JSContext *ctx, struct browser_window *bw,
				    JSValueConst id)
{
	char origin[256];
	nsurl *url = browser_window_access_url(bw);
	JSValue loc = JS_NewObject(ctx);

	if (JS_IsException(loc)) {
		return loc;
	}
	browser_window_origin(bw, origin, sizeof(origin));
	if (nsq_cross_origin(ctx, bw)) {
		JSAtom href = JS_NewAtom(ctx, "href");
		JS_DefinePropertyGetSet(ctx, loc, href,
			JS_NewCFunction(ctx, nsq_standin_href_denied,
					"href", 0),
			JS_UNDEFINED, JS_PROP_CONFIGURABLE |
			JS_PROP_ENUMERABLE);
		JS_FreeAtom(ctx, href);
	} else {
		JS_DefinePropertyValueStr(ctx, loc, "href",
			JS_NewString(ctx, url != NULL ? nsurl_access(url) :
						       "about:blank"),
			JS_PROP_C_W_E);
	}
	JS_DefinePropertyValueStr(ctx, loc, "origin",
				  JS_NewString(ctx, origin), JS_PROP_C_W_E);
	nsq_def_fn(ctx, loc, "replace", nsq_standin_noop, 1, id);
	nsq_def_fn(ctx, loc, "assign", nsq_standin_noop, 1, id);
	nsq_def_fn(ctx, loc, "reload", nsq_standin_noop, 1, id);
	return loc;
}

/* exported interface documented in qjs.h
 *
 * Not bw's iframes array: while a page loads, that holds the frames of the
 * displayed document AND of the loading one (browser_window_sync_iframes),
 * so a frame of the new page reading parent.length counted the old page's
 * frames as well (tests/postmsg.html). */
struct browser_window *nsq_doc_frame(struct browser_window *bw,
				     struct html_content *doc, int index,
				     int *count)
{
	struct browser_window *hit = NULL;
	struct content_html_iframe *f;
	int n = 0;

	if (doc == NULL && bw != NULL) {
		struct hlcache_handle *h = browser_window_script_document(bw);

		if (h != NULL && content_get_type(h) == CONTENT_HTML) {
			doc = (struct html_content *)
				hlcache_handle_get_content(h);
		}
	}
	for (f = (doc != NULL) ? doc->iframe : NULL; f != NULL; f = f->next) {
		if (f->window == NULL) {
			continue;
		}
		if (n == index) {
			hit = f->window;
		}
		n++;
	}
	*count = n;
	return hit;
}

/* `frames` on a stand-in, indexed and named: reCAPTCHA's challenge frame
 * finds its sibling as window.parent.frames[name]. A getter, because the
 * frame set moves and building it eagerly would recurse through parent. */
static JSValue nsq_standin_frames(JSContext *ctx, JSValueConst this_val,
				  int argc, JSValueConst *argv, int magic,
				  JSValueConst *data)
{
	struct browser_window *bw = nsq_standin_bw(data);
	JSValue obj = JS_NewObject(ctx);
	int count, i;

	(void) this_val;
	(void) argc;
	(void) argv;
	(void) magic;
	if (JS_IsException(obj)) {
		return obj;
	}
	nsq_doc_frame(bw, NULL, -1, &count);
	for (i = 0; i < count; i++) {
		struct browser_window *child =
			nsq_doc_frame(bw, NULL, i, &count);
		const char *name = NULL;
		JSValue w;

		if (child == NULL) {
			continue;
		}
		w = nsq_window_proxy(ctx, child);
		if (browser_window_get_name(child, &name) == NSERROR_OK &&
		    name != NULL && *name != '\0') {
			JS_SetPropertyStr(ctx, obj, name, JS_DupValue(ctx, w));
		}
		JS_SetPropertyUint32(ctx, obj, (uint32_t)i, w);
	}
	JS_SetPropertyStr(ctx, obj, "length", JS_NewInt32(ctx, count));
	return obj;
}

/* The fields of a stand-in that move while its window lives. */
static void nsq_standin_refresh(JSContext *ctx, JSValueConst w,
				struct browser_window *bw, JSValueConst id)
{
	char origin[256];
	int frames;

	nsq_doc_frame(bw, NULL, -1, &frames);
	browser_window_origin(bw, origin, sizeof(origin));
	JS_SetPropertyStr(ctx, w, "length", JS_NewInt32(ctx, frames));
	JS_SetPropertyStr(ctx, w, "origin", JS_NewString(ctx, origin));
	JS_SetPropertyStr(ctx, w, "location",
			  nsq_standin_location(ctx, bw, id));
}

static JSValue nsq_window_proxy_ex(JSContext *ctx, struct browser_window *bw,
				   bool with_ancestors);

/* parent and top of a stand-in. Built without their own ancestors, or a
 * two-frame tree would recurse for ever; the memo entry goes in first,
 * so the recursion finds this object rather than building a second. */
static void nsq_standin_ancestors(JSContext *ctx, JSValueConst w,
				  struct browser_window *bw)
{
	struct browser_window *up = browser_window_get_parent(bw);
	struct browser_window *top = bw;

	while (browser_window_get_parent(top) != NULL) {
		top = browser_window_get_parent(top);
	}
	JS_SetPropertyStr(ctx, w, "parent",
			  nsq_window_proxy_ex(ctx, up != NULL ? up : bw, false));
	JS_SetPropertyStr(ctx, w, "top", nsq_window_proxy_ex(ctx, top, false));
}

/* The REAL Window of bw's script document, if it shares this runtime
 * (same-origin frames are settled onto one heap); else undefined. The
 * document RUNNING script, not the window's current content: a frame
 * still parsing has none yet, and reCAPTCHA's `e.source ===
 * f.contentWindow` guard compared two different stand-ins. */
static JSValue nsq_real_window(JSContext *ctx, struct browser_window *bw)
{
	struct hlcache_handle *h = browser_window_script_document(bw);

	if (h == NULL || content_get_type(h) != CONTENT_HTML) {
		return JS_UNDEFINED;
	}
	return nsq_thread_global(ctx, html_get_jsthread(h));
}

/* ONE stand-in per browsing context per realm: a WindowProxy is compared
 * by identity (`e.source === frame.contentWindow`), and a fresh object per
 * read failed reCAPTCHA's handshake silently. */
static JSValue nsq_window_proxy_ex(JSContext *ctx, struct browser_window *bw,
				   bool with_ancestors)
{
	jsthread *t = nsq_thread(ctx);
	JSValue w, id;
	uint32_t wid;
	JSAtom key = JS_ATOM_NULL;

	if (bw == NULL) {
		return JS_NULL;
	}
	if (bw == nsq_owner_bw(ctx)) {
		return JS_GetGlobalObject(ctx);
	}
	w = nsq_real_window(ctx, bw);
	if (JS_IsObject(w)) {
		return w;
	}

	wid = browser_window_get_id(bw);
	id = JS_NewInt32(ctx, (int32_t) wid);
	if (t != NULL && wid != 0) {
		if (!JS_IsObject(t->proxies)) {
			t->proxies = JS_NewObjectProto(ctx, JS_NULL);
		}
		key = JS_NewAtomUInt32(ctx, wid);
		w = JS_GetProperty(ctx, t->proxies, key);
		if (JS_IsObject(w)) {
			JS_FreeAtom(ctx, key);
			nsq_standin_refresh(ctx, w, bw, id);
			/* only a caller wanting ancestors rewrites them: the
			 * no-ancestors call is building another stand-in's
			 * parent/top, and its placeholders would overwrite
			 * the real ones (frames[0].parent === frames[0]) */
			if (with_ancestors) {
				nsq_standin_ancestors(ctx, w, bw);
			}
			return w;
		}
		JS_FreeValue(ctx, w);
	}

	w = JS_NewObject(ctx);
	if (JS_IsException(w)) {
		JS_FreeAtom(ctx, key);
		return w;
	}
	if (key != JS_ATOM_NULL) {
		JS_SetProperty(ctx, t->proxies, key, JS_DupValue(ctx, w));
		JS_FreeAtom(ctx, key);
	}

	nsq_def_fn(ctx, w, "postMessage", nsq_standin_post, 0, id);
	/* nothing here can hear another document's window events:
	 * subscribing is accepted rather than a TypeError at the call */
	nsq_def_fn(ctx, w, "addEventListener", nsq_standin_noop, 0, id);
	nsq_def_fn(ctx, w, "removeEventListener", nsq_standin_noop, 0, id);
	nsq_def_fn(ctx, w, "focus", nsq_standin_noop, 0, id);
	nsq_def_fn(ctx, w, "blur", nsq_standin_noop, 0, id);
	JS_SetPropertyStr(ctx, w, "self", JS_DupValue(ctx, w));
	JS_SetPropertyStr(ctx, w, "window", JS_DupValue(ctx, w));
	{
		JSAtom frames = JS_NewAtom(ctx, "frames");
		JS_DefinePropertyGetSet(ctx, w, frames,
			JS_NewCFunctionData(ctx, nsq_standin_frames, 0, 0, 1,
					    &id),
			JS_UNDEFINED, JS_PROP_CONFIGURABLE |
			JS_PROP_ENUMERABLE);
		JS_FreeAtom(ctx, frames);
	}
	JS_SetPropertyStr(ctx, w, "closed", JS_FALSE);
	/* another origin's document is what a browser refuses to hand over,
	 * and null is what "can I reach my embedder?" checks expect */
	JS_SetPropertyStr(ctx, w, "document", JS_NULL);
	nsq_standin_refresh(ctx, w, bw, id);
	if (with_ancestors) {
		nsq_standin_ancestors(ctx, w, bw);
	} else {
		JS_SetPropertyStr(ctx, w, "parent", JS_DupValue(ctx, w));
		JS_SetPropertyStr(ctx, w, "top", JS_DupValue(ctx, w));
	}
	return w;
}

/* exported interface documented in qjs.h */
JSValue nsq_window_proxy(JSContext *ctx, struct browser_window *bw)
{
	return nsq_window_proxy_ex(ctx, bw, true);
}

/* ---- delivery ---- */

/* exported interface documented in js.h */
bool js_fire_message_event(jsthread *thread, const char *data_json,
			   const char *origin, uint32_t source_id,
			   const uint32_t *ports, size_t n_ports)
{
	JSContext *ctx;
	dom_event *evt;
	JSValue ev, g;

	if (thread == NULL || thread->closed || data_json == NULL) {
		return false;
	}
	/* a dom_event backs it so Event's accessors work; MessageEvent's
	 * own members are plain properties */
	if (dom_event_create(&evt) != DOM_NO_ERR) {
		return false;
	}
	if (dom_event_init(evt, corestring_dom_message, false, false) !=
			DOM_NO_ERR) {
		dom_event_unref(evt);
		return false;
	}

	ctx = thread->ctx;
	nsq_enter_thread(thread);
	ev = nsq_event(ctx, evt);
	if (JS_IsException(ev)) {
		nsq_report_exception(ctx, "message event");
	} else {
		JS_DefinePropertyValueStr(ctx, ev, "data",
			nsq_message_decode(ctx, data_json), JS_PROP_C_W_E);
		JS_DefinePropertyValueStr(ctx, ev, "origin",
			JS_NewString(ctx, origin != NULL ? origin : ""),
			JS_PROP_C_W_E);
		JS_DefinePropertyValueStr(ctx, ev, "lastEventId",
			JS_NewString(ctx, ""), JS_PROP_C_W_E);
		JS_DefinePropertyValueStr(ctx, ev, "source",
			nsq_window_proxy(ctx, browser_window_from_id(source_id)),
			JS_PROP_C_W_E);
		JS_DefinePropertyValueStr(ctx, ev, "ports",
			nsq_message_ports(ctx, ports, n_ports),
			JS_PROP_C_W_E);
		g = JS_GetGlobalObject(ctx);
		nsq_fire_listeners(ctx, g, ev, NSQ_PASS_ALL);
		JS_FreeValue(ctx, g);
	}
	JS_FreeValue(ctx, ev);
	nsq_ptrmap_del(ctx, &thread->events, evt);
	nsq_leave_thread(thread);
	dom_event_unref(evt);
	return true;
}

/* exported interface documented in js.h */
bool js_fire_port_message(jsthread *thread, uint32_t link, bool to_home,
			  const char *data_json,
			  const uint32_t *ports, size_t n_ports)
{
	JSContext *ctx;
	JSValue global, fn, args[4], r;
	bool ok = false;

	if (thread == NULL || thread->closed || data_json == NULL) {
		return false;
	}
	ctx = thread->ctx;
	nsq_enter_thread(thread);
	/* __nsPortDeliver(link, toHome, data, ports) fires it at this
	 * document's end of the link: a port message never runs the
	 * window's listeners */
	global = JS_GetGlobalObject(ctx);
	fn = JS_GetPropertyStr(ctx, global, "__nsPortDeliver");
	JS_FreeValue(ctx, global);
	if (JS_IsFunction(ctx, fn)) {
		args[0] = JS_NewUint32(ctx, link);
		args[1] = JS_NewBool(ctx, to_home);
		args[2] = nsq_message_decode(ctx, data_json);
		args[3] = nsq_message_ports(ctx, ports, n_ports);
		r = nsq_call(ctx, fn, JS_UNDEFINED, 4, args);
		ok = !JS_IsException(r);
		JS_FreeValue(ctx, r);
		JS_FreeValue(ctx, args[2]);
		JS_FreeValue(ctx, args[3]);
	}
	JS_FreeValue(ctx, fn);
	nsq_leave_thread(thread);
	return ok;
}

/* ---- workers ---- */

/* exported interface documented in qjs.h */
JSValue nsq_worker_spawn(JSContext *ctx, int argc, JSValueConst *argv)
{
	jsthread *thread = nsq_thread(ctx);
	const char *src;
	size_t src_len = 0, init_len = 0;
	uint8_t *init;
	char url[160];
	JSValue u;
	int id;

	if (thread == NULL || argc < 2 || !JS_IsObject(argv[0])) {
		return JS_NewInt32(ctx, 0);
	}
	src = JS_ToCStringLen(ctx, &src_len, argv[1]);
	if (src == NULL) {
		return JS_EXCEPTION;
	}
	u = JS_GetPropertyStr(ctx, argv[0], "url");
	url[0] = '\0';
	if (JS_IsString(u)) {
		const char *s = JS_ToCString(ctx, u);
		if (s != NULL) {
			snprintf(url, sizeof(url), "%s", s);
			JS_FreeCString(ctx, s);
		}
	}
	JS_FreeValue(ctx, u);

	init = JS_WriteObject(ctx, &init_len, argv[0],
			      JS_WRITE_OBJ_REFERENCE);
	if (init == NULL) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		JS_FreeCString(ctx, src);
		return JS_NewInt32(ctx, 0);
	}
	id = nsk_worker_spawn(thread, init, init_len, src, src_len, url);
	js_free(ctx, init);
	JS_FreeCString(ctx, src);
	return JS_NewInt32(ctx, id);
}

/* exported interface documented in qjs.h */
JSValue nsq_worker_post(JSContext *ctx, int argc, JSValueConst *argv)
{
	int32_t id = 0;
	uint32_t tag = 0;
	uint8_t *buf;
	size_t len = 0;
	bool ok;

	if (argc < 3 || JS_ToInt32(ctx, &id, argv[0]) < 0 ||
	    JS_ToUint32(ctx, &tag, argv[2]) < 0) {
		return JS_EXCEPTION;
	}
	buf = JS_WriteObject(ctx, &len, argv[1], JS_WRITE_OBJ_REFERENCE);
	if (buf == NULL) {
		/* the polyfill tries the JSON shape next, then throws
		 * DataCloneError: the pending exception names the value */
		return JS_EXCEPTION;
	}
	ok = nsk_worker_post(id, buf, len, tag);
	js_free(ctx, buf);
	return JS_NewBool(ctx, ok);
}

/* exported interface documented in nsk_worker.h */
void js_worker_deliver(void *owner, int id, const uint8_t *buf, size_t len,
		       uint32_t tag)
{
	jsthread *thread = owner;
	JSContext *ctx;
	JSValue global, fn, args[3], r;

	if (thread == NULL || thread->pending_destroy || thread->closed) {
		return;
	}
	ctx = thread->ctx;
	nsq_enter_thread(thread);
	/* __nsWorkerRecv(id, envelope, tag) in the polyfill does the rest */
	global = JS_GetGlobalObject(ctx);
	fn = JS_GetPropertyStr(ctx, global, "__nsWorkerRecv");
	JS_FreeValue(ctx, global);
	if (JS_IsFunction(ctx, fn)) {
		args[0] = JS_NewInt32(ctx, id);
		args[1] = JS_ReadObject(ctx, buf, len, JS_READ_OBJ_REFERENCE);
		if (JS_IsException(args[1])) {
			JS_FreeValue(ctx, JS_GetException(ctx));
			args[1] = JS_UNDEFINED;
		}
		args[2] = JS_NewUint32(ctx, tag);
		r = nsq_call(ctx, fn, JS_UNDEFINED, 3, args);
		JS_FreeValue(ctx, r);
		JS_FreeValue(ctx, args[1]);
	}
	JS_FreeValue(ctx, fn);
	nsq_leave_thread(thread);
}
