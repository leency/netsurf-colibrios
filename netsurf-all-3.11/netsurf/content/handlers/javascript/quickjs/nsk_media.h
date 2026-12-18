/*
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 *
 * Copyright 2026 KolibriOS NetSurf port
 */

/**
 * \file
 * Content-attribute reflection shared by the media element bindings.
 *
 * nsgenbind emits one translation unit per interface, so a helper written in
 * HTMLMediaElement's prologue is invisible to HTMLVideoElement's. These live
 * in a header instead, and are what the reflected IDL attributes of
 * HTMLMediaElement, HTMLVideoElement and HTMLAudioElement are built from.
 */

#ifndef NETSURF_JAVASCRIPT_QUICKJS_NSK_MEDIA_H
#define NETSURF_JAVASCRIPT_QUICKJS_NSK_MEDIA_H

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <dom/dom.h>

#include "utils/corestrings.h"
#include "utils/nsurl.h"
#include "content/hlcache.h"
#include "html/private.h"
#include "javascript/quickjs/qjs.h"
#include "javascript/quickjs/qjs_dom.h"
#include "javascript/quickjs/nsk_boxmetrics.h"
#include "html/box.h"
#include "html/box_construct.h"
#include "html/box_special.h"
#include "html/object.h"
#include "image/video.h"

/**
 * Reflect a URL-valued content attribute, resolved against the document base.
 *
 * `src` and `poster` are both defined to reflect "as a URL", which means the
 * getter hands back an absolute URL however the attribute was written. A
 * relative `src` read back raw is the classic way a page's own comparison
 * (`if (v.src !== wanted)`) never settles.
 */
static inline JSValue nsk_media_url_attr(JSContext *ctx, dom_node *node,
					 dom_string *attr)
{
	dom_string *value = NULL;
	html_content *htmlc;
	nsurl *abs = NULL;
	JSValue ret;

	if (dom_element_get_attribute((dom_element *)node, attr, &value) !=
			DOM_NO_ERR || value == NULL) {
		return JS_NewStringLen(ctx, "", 0);
	}
	htmlc = nsk_node_content(node);
	if (htmlc != NULL && htmlc->base_url != NULL &&
	    nsurl_join(htmlc->base_url, dom_string_data(value), &abs) ==
			NSERROR_OK) {
		ret = JS_NewString(ctx, nsurl_access(abs));
		nsurl_unref(abs);
	} else {
		ret = nsq_dom_string(ctx, value);
	}
	dom_string_unref(value);
	return ret;
}

/** Reflect a string content attribute verbatim; absent reads as "". */
static inline JSValue nsk_media_str_attr(JSContext *ctx, dom_node *node,
					 dom_string *attr)
{
	dom_string *value = NULL;

	if (dom_element_get_attribute((dom_element *)node, attr, &value) !=
			DOM_NO_ERR) {
		value = NULL;
	}
	return nsq_dom_string_take(ctx, value, false);
}

/** Write a string content attribute from \a v. */
static inline JSValue nsk_media_set_str_attr(JSContext *ctx, dom_node *node,
					     dom_string *attr, JSValueConst v)
{
	dom_string *value = NULL;

	if (nsq_to_dom_string(ctx, v, &value) < 0) {
		return JS_EXCEPTION;
	}
	dom_element_set_attribute((dom_element *)node, attr, value);
	dom_string_unref(value);
	return JS_UNDEFINED;
}

/** A boolean content attribute reflects its mere presence. */
static inline JSValue nsk_media_bool_attr(JSContext *ctx, dom_node *node,
					  dom_string *attr)
{
	bool present = false;

	dom_element_has_attribute((dom_element *)node, attr, &present);
	return JS_NewBool(ctx, present);
}

/** Set or remove a boolean content attribute. */
static inline JSValue nsk_media_set_bool_attr(JSContext *ctx, dom_node *node,
					      dom_string *attr, JSValueConst v)
{
	nsk_set_bool_attr(node, attr, JS_ToBool(ctx, v) == 1);
	return JS_UNDEFINED;
}

/** Reflect an unsigned long content attribute; absent or junk reads as 0. */
static inline JSValue nsk_media_ulong_attr(JSContext *ctx, dom_node *node,
					   dom_string *attr)
{
	dom_string *value = NULL;
	unsigned long v = 0;

	if (dom_element_get_attribute((dom_element *)node, attr, &value) ==
			DOM_NO_ERR && value != NULL) {
		v = strtoul(dom_string_data(value), NULL, 10);
		dom_string_unref(value);
	}
	return JS_NewUint32(ctx, (uint32_t)v);
}

/** Write an unsigned long content attribute. */
static inline JSValue nsk_media_set_ulong_attr(JSContext *ctx, dom_node *node,
					       dom_string *attr, JSValueConst v)
{
	char buf[32];
	dom_string *value = NULL;
	uint32_t u;
	int len;

	if (JS_ToUint32(ctx, &u, v) < 0) {
		return JS_EXCEPTION;
	}
	len = snprintf(buf, sizeof(buf), "%u", (unsigned)u);
	if (dom_string_create((const uint8_t *)buf, len, &value) ==
			DOM_NO_ERR) {
		dom_element_set_attribute((dom_element *)node, attr, value);
		dom_string_unref(value);
	}
	return JS_UNDEFINED;
}

/**
 * The decoder behind a media element, if it has one.
 *
 * A <video> whose source could be decoded carries it as the object on its box
 * -- the same slot an <img> keeps its picture in (html/box_special.c) -- so
 * that is where every playback question is answered from. NULL means the
 * element has no playable resource: no src, an unsupported codec, a fetch
 * that failed, or simply a box that has not been built yet, and all four are
 * the same answer to the page.
 *
 * The box is found through the CURRENT generation only: a stale box from
 * before a re-box would answer with a decoder that nothing paints.
 */
static inline html_content *nsk_media_html_content(dom_node *node)
{
	return nsk_node_content(node);
}

/**
 * Note what a page asks a media element, with the answer.
 *
 * A player that never calls play() is waiting for something; the log has to
 * say what it keeps reading (soundcloud.com, 2026-09-11). Budgeted, since a
 * timeupdate handler reads currentTime forty times a second.
 */
static inline void nsk_media_trace(const char *what, dom_node *node,
		double v)
{
	/* Reads are polled (494 `ended` in one run) and would spend the
	 * whole budget before the first seek; they get their own. */
	static int budget = 600;
	static int read_budget = 80;
	int *bp = (what[0] == 'g' && what[1] == 'e' && what[2] == 't') ?
		  &read_budget : &budget;
	char b[120];
	int neg = v < 0.0;
	double a = neg ? -v : v;

	if (*bp <= 0) {
		return;
	}
	(*bp)--;
	if (a > 1e9 || a != a) {
		a = 0.0;
	}
	snprintf(b, sizeof b, "MEDIAJS %s node=%p v=%s%d.%02d\n", what,
		 (void *) node, neg ? "-" : "", (int) a,
		 (int) ((a - (int) a) * 100));
	nsk_log(b);
}

/**
 * Is this element outside the box tree?
 *
 * Detached (`new Audio()`, never inserted), or in the document but boxless:
 * an <audio> without `controls` is `display: none` (default.css), and box
 * construction leaves a BOX_NONE stub or nothing at all for those.
 */
static inline bool nsk_media_boxless(dom_node *node)
{
	struct box *box = box_for_node(node);

	return box == NULL || box->type == BOX_NONE;
}

static inline struct content *nsk_media_content(dom_node *node)
{
	struct box *box = box_for_node(node);
	struct content *c;

	if (box != NULL && box->object != NULL) {
		c = hlcache_handle_get_content(box->object);
		return nsvideo_is_video(c) ? c : NULL;
	}

	/* No box, or a box with nothing on it yet: the binding's own fetch
	 * for a box-less element (nsk_media_ensure_fetch) may have landed --
	 * or, for either kind, the fetch is still running but the sound in
	 * it is already open (image/video.c). The object list knows. */
	{
		html_content *htmlc = nsk_media_html_content(node);
		struct hlcache_handle *h;
		bool in_flight = false;

		if (htmlc == NULL) {
			return NULL;
		}
		h = html_object_media_for_node(htmlc, node, &in_flight);
		if (h != NULL) {
			c = hlcache_handle_get_content(h);
			return nsvideo_is_video(c) ? c : NULL;
		}
	}

	return NULL;
}

/**
 * See that the element's resource is on its way, if it names one.
 *
 * A boxed element's fetch belongs to box construction (box_video()): the
 * answer is whether that fetch is still running. A box-less element --
 * `new Audio(url)`, or an <audio> with no `controls` -- is never reached by
 * box construction, so the fetch is started here, the way a detached
 * `new Image()` is fetched by the HTMLImageElement binding. Once it lands,
 * html/object.c hands the element to the decoder and any play() that was
 * called in the meantime is honoured (image/video.c).
 *
 * \return true if media is being fetched, or has been, for this element
 */
static inline bool nsk_media_ensure_fetch(dom_node *node)
{
	html_content *htmlc;
	nsurl *url;
	bool in_flight = false;
	bool ok;

	if (nsk_media_boxless(node) == false) {
		struct box *box = box_for_node(node);

		return box->object == NULL && (box->flags & VIDEO_HOLDER) != 0;
	}

	htmlc = nsk_media_html_content(node);
	if (htmlc == NULL) {
		return false;
	}

	url = box_media_source(node, htmlc);
	if (url == NULL) {
		return false;
	}

	/* A src that changed: the fetch for the old one is dropped. One
	 * that did not: the entry already there is the answer. */
	html_object_abandon_script_fetch(htmlc, node, url);
	if (html_object_media_for_node(htmlc, node, &in_flight) != NULL ||
			in_flight) {
		nsurl_unref(url);
		return true;
	}

	{
		char b[200];

		snprintf(b, sizeof b, "MEDIA box-less fetch node=%p %.120s\n",
			 (void *) node, nsurl_access(url));
		nsk_log(b);
	}

	ok = html_fetch_object_for_node(htmlc, url, node, CONTENT_IMAGE);
	nsurl_unref(url);

	return ok;
}

/** Mark the element: play as soon as its media lands. */
static inline void nsk_media_set_play_pending(dom_node *node)
{
	void *old = NULL;

	dom_node_set_user_data(node, corestring_dom___ns_key_media_play_pending,
			       (void *) 1, NULL, &old);
}

/** A promise already resolved with undefined, from the realm's own
 * Promise (whatever a page did to the global). */
static inline JSValue nsk_media_resolved(JSContext *ctx)
{
	JSValue funcs[2];
	JSValue p = JS_NewPromiseCapability(ctx, funcs);

	if (JS_IsException(p)) {
		return p;
	}
	JS_FreeValue(ctx, JS_Call(ctx, funcs[0], JS_UNDEFINED, 0, NULL));
	JS_FreeValue(ctx, funcs[0]);
	JS_FreeValue(ctx, funcs[1]);
	return p;
}

/**
 * Does this media element name a resource at all?
 *
 * `src` on the element, or a `<source>` child with one. This is the question
 * load() has to ask before it may report failure: the box's object slot
 * answers "is there a decoder YET", which during a fetch -- or before the box
 * exists -- is a no even when the resource is perfectly good.
 */
static inline bool nsk_media_has_source(dom_node *node)
{
	dom_string *value = NULL;
	dom_node *child = NULL;
	bool found = false;

	if (dom_element_get_attribute((dom_element *) node,
			corestring_dom_src, &value) == DOM_NO_ERR &&
			value != NULL) {
		found = dom_string_byte_length(value) > 0;
		dom_string_unref(value);
		if (found) {
			return true;
		}
	}

	if (dom_node_get_first_child(node, &child) != DOM_NO_ERR) {
		return false;
	}

	while (child != NULL) {
		dom_node *next = NULL;
		dom_html_element_type tag = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
		dom_node_type nt = DOM_NODE_TYPE_COUNT;

		if (dom_node_get_node_type(child, &nt) == DOM_NO_ERR &&
		    nt == DOM_ELEMENT_NODE &&
		    dom_html_element_get_tag_type(child, &tag) == DOM_NO_ERR &&
		    tag == DOM_HTML_ELEMENT_TYPE_SOURCE) {
			value = NULL;
			if (dom_element_get_attribute((dom_element *) child,
					corestring_dom_src, &value) ==
					DOM_NO_ERR && value != NULL) {
				found = dom_string_byte_length(value) > 0;
				dom_string_unref(value);
			}
		}

		if (found) {
			dom_node_unref(child);
			return true;
		}

		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(child);
		child = next;
	}

	return false;
}

/** Throw the DOMException the spec names for a bad index or range. */
static inline JSValue nsk_media_throw_index_size(JSContext *ctx,
						 const char *msg)
{
	return nsq_throw_dom_named(ctx, "IndexSizeError", msg);
}

#endif
