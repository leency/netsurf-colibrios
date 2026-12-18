/*
 * Copyright 2007 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2010 Michael Drake <tlsa@netsurf-browser.org>
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

/**
 * \file
 * Implementation of HTML content handling.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <math.h>
#include <nsutils/time.h>

#include "utils/utils.h"
#include "utils/config.h"
#include "utils/corestrings.h"
#include "utils/http.h"
#include "utils/libdom.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "utils/talloc.h"
#include "utils/utf8.h"
#include "utils/nsoption.h"
#include "utils/string.h"
#include "utils/ascii.h"
#include "netsurf/content.h"
#include "netsurf/browser_window.h"
#include "netsurf/utf8.h"
#include "netsurf/keypress.h"
#include "netsurf/layout.h"
#include "netsurf/misc.h"
#include "content/hlcache.h"
#include "content/llcache.h"
#include "content/content_factory.h"
#include "content/textsearch.h"
#include "content/fetchers/about/srcdoc.h"
#include "desktop/selection.h"
#include "desktop/scrollbar.h"
#include "desktop/textarea.h"
#include "netsurf/bitmap.h"
#include "javascript/js.h"
#include "desktop/gui_internal.h"

#include "kolibrios/kolibri_prof.h"
#include "kolibrios/kolibri_status.h"

#include "html/html.h"
#include "html/private.h"
#include "html/dom_event.h"
#include "html/css.h"
#include "css/select.h"
#include "css/utils.h"
#include "css/hints.h"
#include "css/customprops.h"
#include "css/fxprops.h"
#include "html/object.h"
#include "html/html_save.h"
#include "html/interaction.h"
#include "html/box.h"
#include "html/box_construct.h"
#include "html/box_inspect.h"
#include "html/box_manipulate.h"
#include "html/font.h"
#include "html/form_internal.h"
#include "html/popover.h"
#include "html/hover.h"
#include "html/imagemap.h"
#include "html/style_features.h"
#include "html/svg_inline.h"
#include "html/webfont.h"
#include "html/layout.h"
#include "html/textselection.h"
#include "html/shadow.h"
#ifdef WITH_VIDEO
#include "image/video_mse.h"
#endif

#define CHUNK 4096

/* Change these to 1 to cause a dump to stderr of the frameset or box
 * when the trees have been built.
 */
#define ALWAYS_DUMP_FRAMESET 0
#define ALWAYS_DUMP_BOX 0

static const char *html_types[] = {
	"application/xhtml+xml",
	"text/html"
};

/**
 * Fire an event at the DOM
 *
 * Helper that swallows DOM errors.
 *
 * \param[in] event   the event to fire at the DOM
 * \param[in] target  the event target
 * \return true on success
 */
static bool fire_dom_event(dom_event *event, dom_node *target)
{
	dom_exception exc;
	bool result;

	exc = dom_event_target_dispatch_event(target, event, &result);
	if (exc != DOM_NO_ERR) {
		return false;
	}

	return result;
}

/* Exported interface, see html_internal.h */
bool fire_generic_dom_event(dom_string *type, dom_node *target,
		bool bubbles, bool cancelable)
{
	dom_exception exc;
	dom_event *evt;
	bool result;

	exc = dom_event_create(&evt);
	if (exc != DOM_NO_ERR) return false;
	exc = dom_event_init(evt, type, bubbles, cancelable);
	if (exc != DOM_NO_ERR) {
		dom_event_unref(evt);
		return false;
	}
	NSLOG(netsurf, INFO, "Dispatching '%.*s' against %p",
	      (int)dom_string_byte_length(type), dom_string_data(type), target);
	result = fire_dom_event(evt, target);
	dom_event_unref(evt);
	return result;
}

/* Exported interface documented in html/html.h */
void html_box_fire_load_event(struct box *box)
{
	if (box == NULL || box->node == NULL) {
		return;
	}

	fire_generic_dom_event(corestring_dom_load, box->node, false, false);
}

/* Exported interface documented in html/html.h */
void html_iframe_fire_load_event(hlcache_handle *parent,
				 struct browser_window *child)
{
	html_content *c;
	struct content_html_iframe *cur;

	if (parent == NULL || child == NULL ||
	    content_get_type(parent) != CONTENT_HTML) {
		return;
	}

	c = (html_content *) hlcache_handle_get_content(parent);
	if (c == NULL) {
		return;
	}

	for (cur = c->iframe; cur != NULL; cur = cur->next) {
		if (cur->window == child) {
			/* A page that downloads a generated file drives a
			 * hidden iframe and waits on exactly this event
			 * before it submits anything into it, so when such a
			 * flow stalls the first question is whether the event
			 * went out at all and against which frame. */
			{ extern void nsk_log(const char *); char b[300];
			  snprintf(b, sizeof(b),
			    "IFRAMELOAD fire name=[%.40s] url=%.180s\n",
			    cur->name != NULL ? cur->name : "-",
			    cur->url != NULL ? nsurl_access(cur->url) : "-");
			  nsk_log(b); }

			fire_generic_dom_event(corestring_dom_load, cur->node,
					       false, false);
			return;
		}
	}

	{ extern void nsk_log(const char *);
	  nsk_log("IFRAMELOAD miss (no descriptor for this window)\n"); }
}

/**
 * Is \a c an HTML content?
 *
 * NOT content_get_type(): that one takes an hlcache_handle and dereferences
 * it (handle->entry->content) before reading the handler. Handed a
 * struct content * -- which is what the front end has, and what these two
 * entry points are declared to take -- it reads the content's own first word
 * as a cache entry and ends up calling through whatever that lands on. It
 * cost several page faults at a constant EIP of 0x65697622, the ASCII of a
 * page string, before the "corrupt heap" reading of that was abandoned.
 */
static bool html_content_is_html(struct content *c)
{
	return c != NULL && c->handler != NULL && c->handler->type != NULL &&
			c->handler->type() == CONTENT_HTML;
}

/* Deliver the `scroll` event queued by html_fire_scroll_event(). */
static void html_fire_scroll_cb(void *pw)
{
	html_content *htmlc = pw;
	dom_event *evt = NULL;

	htmlc->kos_scroll_event_pending = false;

	if (htmlc->document == NULL) {
		return;
	}

	if (dom_event_create(&evt) != DOM_NO_ERR) {
		return;
	}
	if (dom_event_init(evt, corestring_dom_scroll, true, false) !=
			DOM_NO_ERR) {
		dom_event_unref(evt);
		return;
	}

	{ extern void nsk_log(const char *); static int budget = 40;
	  if (budget > 0) { int sx = 0, sy = 0; char b[64];
		budget--;
		if (htmlc->bw != NULL)
			browser_window_get_scroll(htmlc->bw, &sx, &sy);
		snprintf(b, sizeof(b), "SCROLLEV y=%d\n", sy);
		nsk_log(b); } }

	/* Bubbles to window.addEventListener('scroll') listeners through
	 * the default-action hook (dom_event.c), like every node event. */
	(void) fire_dom_event(evt, (dom_node *) htmlc->document);

	dom_event_unref(evt);
}

/* Exported interface documented in html/html.h */
bool html_has_fixed_boxes(struct content *c)
{
	html_content *htmlc = (html_content *) c;

	return html_content_is_html(c) && htmlc->has_fixed_boxes;
}

/* Exported interface documented in html/html.h */
void html_fire_scroll_event(struct content *c)
{
	html_content *htmlc = (html_content *) c;

	if (html_content_is_html(c) == false ||
	    htmlc->document == NULL || htmlc->jsthread == NULL) {
		return;
	}

	/* Asynchronous, and at most one in flight.
	 *
	 * Asynchronous because the caller may itself be script:
	 * window.scrollTo() reaches the front end through
	 * browser_window_set_scroll_offset(), and running a listener from
	 * inside that call would re-enter the engine underneath the frame
	 * that asked for the scroll. Browsers do not do it there either --
	 * the event belongs to the next rendering opportunity.
	 *
	 * Coalesced because a single wheel notch is several pan steps, and a
	 * lazy loader only needs to hear that the viewport moved. */
	if (htmlc->kos_scroll_event_pending) {
		return;
	}
	htmlc->kos_scroll_event_pending = true;
	guit->misc->schedule(0, html_fire_scroll_cb, htmlc);
}

/* Deliver the per-element `scroll` events queued by
 * html_fire_element_scroll_event(). */
static void html_fire_elem_scroll_cb(void *pw)
{
	html_content *htmlc = pw;
	unsigned int n = htmlc->kos_scroll_target_count;
	unsigned int i;

	/* Cleared up front: a listener may scroll the same box again, and
	 * that scroll gets its own event rather than being swallowed. */
	htmlc->kos_scroll_target_count = 0;

	for (i = 0; i < n; i++) {
		dom_node *node = htmlc->kos_scroll_targets[i];
		dom_event *evt = NULL;

		htmlc->kos_scroll_targets[i] = NULL;

		/* HUNTING (skins.webamp.org: the museum grid stops growing).
		 * Say that the container heard about the scroll and where it
		 * now sits, so "the event never fired" and "the listener ran
		 * and asked for nothing" are distinguishable in the log. */
		{
			extern void nsk_log(const char *);
			extern int nsk_scroll_offset(struct dom_node *, bool);
			static int budget = 80;
			dom_string *name = NULL;
			char b[120];

			if (budget <= 0) {
				goto dispatch;
			}
			budget--;
			(void) dom_node_get_node_name(node, &name);
			snprintf(b, sizeof(b), "SCROLLEV <%s> top=%d\n",
				 name != NULL ? dom_string_data(name) : "?",
				 nsk_scroll_offset(node, true));
			nsk_log(b);
			if (name != NULL) {
				dom_string_unref(name);
			}
		}
	dispatch:

		if (htmlc->document != NULL &&
		    dom_event_create(&evt) == DOM_NO_ERR) {
			/* Not bubbling: CSSOM-view says a scroll event at an
			 * element stays there; only the document's reaches
			 * the window. */
			if (dom_event_init(evt, corestring_dom_scroll,
					   false, false) == DOM_NO_ERR) {
				(void) fire_dom_event(evt, node);
			}
			dom_event_unref(evt);
		}

		dom_node_unref(node);
	}
}

/* Exported interface documented in html/html.h */
void html_fire_element_scroll_event(struct content *c, struct dom_node *node)
{
	html_content *htmlc = (html_content *) c;
	unsigned int i;

	if (html_content_is_html(c) == false || node == NULL ||
	    htmlc->document == NULL || htmlc->jsthread == NULL) {
		return;
	}

	/* Already queued for this element: a wheel notch is several pan
	 * steps and a windowed list only needs the resting offset. */
	for (i = 0; i < htmlc->kos_scroll_target_count; i++) {
		if (htmlc->kos_scroll_targets[i] == node) {
			return;
		}
	}

	/* Full is not an error: more than eight boxes scrolling before the
	 * timer runs means the ones already queued describe the gesture. */
	if (htmlc->kos_scroll_target_count >= HTML_SCROLL_TARGETS_MAX) {
		return;
	}

	if (htmlc->kos_scroll_target_count == 0) {
		guit->misc->schedule(0, html_fire_elem_scroll_cb, htmlc);
	}

	htmlc->kos_scroll_targets[htmlc->kos_scroll_target_count++] =
			dom_node_ref(node);
}

/**
 * Deliver the layout notification a script asked for.
 *
 * `__nsreflow` is this port's own event, not a web one: ResizeObserver has
 * no other way to learn that a box changed size, and paint timing no other
 * way to learn that anything was laid out at all. It is dispatched at the
 * Window only -- nothing in the document should see a non-standard type --
 * and only when script has switched it on.
 */
static void html_fire_layout_cb(void *pw)
{
	html_content *htmlc = pw;

	htmlc->kos_layout_event_pending = false;

	if (htmlc->jsthread == NULL || !htmlc->kos_layout_notify) {
		return;
	}

	js_fire_window_event(htmlc->jsthread, "__nsreflow", NULL);
}

/* Exported interface documented in html/html.h */
void html_fire_layout_event(struct content *c)
{
	html_content *htmlc = (html_content *) c;

	if (html_content_is_html(c) == false ||
	    htmlc->jsthread == NULL ||
	    !htmlc->kos_layout_notify ||
	    htmlc->kos_layout_event_pending) {
		return;
	}

	/* Scheduled, not fired here: the caller is the tail of a reflow, and
	 * an observer callback that writes style would re-enter layout from
	 * inside it. The delay also coalesces the several reflows a single
	 * window resize produces into one notification. */
	htmlc->kos_layout_event_pending = true;
	guit->misc->schedule(0, html_fire_layout_cb, htmlc);
}

/* Exported interface documented in html/html.h */
void html_fire_resize_event(struct content *c)
{
	html_content *htmlc = (html_content *) c;

	if (html_content_is_html(c) == false || htmlc->jsthread == NULL) {
		return;
	}

	/* `resize` targets the Window and does not bubble, so unlike scroll
	 * there is nothing to dispatch through the document. */
	js_fire_window_event(htmlc->jsthread, "resize", NULL);
}

/* Exported interface documented in html/html.h */
/** Most elements of one newly-defined name that get the scoped treatment
 * below; past that the document-wide rebuild is the cheaper answer. */
#define HTML_CE_SCOPED_MAX 64

void html_note_custom_element_defined(struct content *c,
				      const char *name, size_t name_len)
{
	html_content *htmlc = (html_content *) c;
	dom_string *tag = NULL;
	dom_nodelist *els = NULL;
	uint32_t n = 0, i;
	dom_node *pair[2] = { NULL, NULL };
	int np = 0;

	if (c == NULL || html_content_is_html(c) == false) {
		return;
	}
	if (html_style_features_defined(htmlc) == false) {
		return;
	}

	/* Only the elements of THIS name can have changed what they match.
	 *
	 * `:defined` is a subject-side test, so a definition arriving late
	 * restyles the elements it upgrades and whatever selectors reach
	 * through them -- their own subtrees. Everything else in the document
	 * matches exactly as it did a moment ago.
	 *
	 * Retiring the whole style cache and rebuilding the whole box tree
	 * was the safe answer, and it cost apple.com a 3.8 s re-box over 1557
	 * elements per customElements.define() -- a page that defines a dozen
	 * <amp-*> components pays it a dozen times. Naming the subtrees keeps
	 * the pending re-box on the incremental path instead.
	 *
	 * The document-wide fallback stays for what this cannot scope: a
	 * customized built-in (`is=`, no tag name of its own) and a name with
	 * more instances than the walk is worth. */
	if (name == NULL || name_len == 0 || htmlc->document == NULL ||
	    dom_string_create((const uint8_t *) name, name_len, &tag) !=
			DOM_NO_ERR) {
		html_style_cache_flush(htmlc);
		html_kos_schedule_style_reconvert(htmlc);
		return;
	}

	if (dom_document_get_elements_by_tag_name(htmlc->document, tag,
			&els) != DOM_NO_ERR || els == NULL) {
		dom_string_unref(tag);
		html_style_cache_flush(htmlc);
		html_kos_schedule_style_reconvert(htmlc);
		return;
	}
	dom_string_unref(tag);

	if (dom_nodelist_get_length(els, &n) != DOM_NO_ERR) {
		n = HTML_CE_SCOPED_MAX + 1;
	}

	{ extern void nsk_log(const char *); static int budget = 20;
	  if (budget > 0) { char b[120]; budget--;
		snprintf(b, sizeof(b), "CEDEFINED <%.40s> n=%u scoped=%d\n",
			 name, (unsigned) n, n <= HTML_CE_SCOPED_MAX);
		nsk_log(b); } }

	if (n > HTML_CE_SCOPED_MAX) {
		dom_nodelist_unref(els);
		html_style_cache_flush(htmlc);
		html_kos_schedule_style_reconvert(htmlc);
		return;
	}

	for (i = 0; i < n; i++) {
		dom_node *el = NULL;

		if (dom_nodelist_item(els, i, &el) != DOM_NO_ERR || el == NULL) {
			continue;
		}

		html_style_cache_drop_tree(el);

		/* The noted scheduler takes two nodes at a time and
		 * accumulates; an empty pair would veto the incremental
		 * path, so only full or half-full pairs are handed over. */
		pair[np++] = el;
		if (np == 2) {
			html_kos_schedule_style_reconvert_noted(htmlc,
					pair[0], pair[1]);
			dom_node_unref(pair[0]);
			dom_node_unref(pair[1]);
			np = 0;
		}
	}
	if (np == 1) {
		html_kos_schedule_style_reconvert_noted(htmlc, pair[0], NULL);
		dom_node_unref(pair[0]);
	}

	dom_nodelist_unref(els);
}

/* Exported interface documented in html/html.h */
void html_set_page_visibility(struct content *c, bool hidden)
{
	html_content *htmlc = (html_content *) c;

	if (html_content_is_html(c) == false || htmlc->jsthread == NULL) {
		return;
	}

	/* Delivered as a private window event rather than as a
	 * `visibilitychange` dispatched here.
	 *
	 * visibilitychange targets the DOCUMENT and bubbles, and its state is
	 * read back off document.visibilityState -- which is a polyfill
	 * property, not something libdom owns. Firing the real event from C
	 * would mean the listener could observe a stale state. So C states the
	 * transition, polyfill.js updates its own view of it and dispatches
	 * the spec-shaped event at the document. The steady-state answer
	 * (document.hidden with no transition, e.g. in a tab that was created
	 * in the background) comes from __nsPageHidden() instead, so the two
	 * paths cannot disagree. */
	js_fire_window_event(htmlc->jsthread,
			     hidden ? "__nshidden" : "__nsvisible", NULL);
}

/**
 * How far a `position: fixed` box is painted from where layout left it.
 *
 * Layout has no scroll position to work with and leaves every fixed box at
 * the document origin plus its insets; paint puts it back on the viewport
 * (html_redraw_stacked_ent()). Every walk that reasons in document
 * coordinates -- box_at_point() and the arithmetic around it -- has to know
 * the same number, in document px rather than the target px paint works in.
 */
void html_fixed_offset(const html_content *html, int *ox, int *oy)
{
	float k = (html->fixed_scale > 0.0f) ? html->fixed_scale : 1.0f;

	*ox = (int) (html->fixed_ox / k);
	*oy = (int) (html->fixed_oy / k);
}

/* How far to move the point before asking BOX about it. */
static inline int html_fixed_shift(const struct box *box, int off)
{
	return ((box->flags & FIXED_HIT) != 0) ? off : 0;
}

/**
 * Dispatch a `wheel` event at the element under the pointer.
 *
 * WheelEvent derives from MouseEvent and libdom's own wheel class models the
 * withdrawn DOM 3 event, so the deltas ride on the mouse event; the binding picks
 * the WheelEvent prototype off the type string, the same way it does for
 * pointer events.
 *
 * \param html   the content the wheel is over
 * \param x      document x-coordinate of the pointer
 * \param y      document y-coordinate of the pointer
 * \param scrx   px of intended horizontal scroll
 * \param scry   px of intended vertical scroll
 * \return false iff a handler called preventDefault()
 */
static bool html_wheel_event_at_point(html_content *html, int x, int y,
		int scrx, int scry)
{
	struct box *box = html->layout;
	struct box *next;
	struct box *deepest = NULL;
	int box_x = 0, box_y = 0;
	int fox, foy;
	dom_mouse_event *evt;
	dom_node *target = NULL;
	bool result;

	if (html->jsthread == NULL || box == NULL) {
		return true;
	}

	html_fixed_offset(html, &fox, &foy);

	/* The target is the deepest element under the pointer, which is not
	 * the same as the deepest *scrollable* one the caller goes on to
	 * find: a listener on an inner div must see the event even though
	 * the scroll belongs to an ancestor. */
	while ((next = box_at_point(&html->unit_len_ctx, box, x, y,
			fox, foy, &box_x, &box_y)) != NULL) {
		box = next;
		if (box->node != NULL) {
			deepest = box;
		}
	}
	target = (deepest != NULL) ? deepest->node : NULL;
	if (target == NULL) {
		return true;
	}

	if (dom_mouse_event_create(&evt) != DOM_NO_ERR) {
		return true;
	}

	if (dom_mouse_event_init(evt, corestring_dom_wheel, true, true, NULL,
			0, x, y, x, y, false, false, false, false, 0,
			NULL) != DOM_NO_ERR) {
		dom_event_unref(evt);
		return true;
	}

	/* deltaMode stays DOM_DELTA_PIXEL: the front end has already turned
	 * the notch into a pixel count, so reporting lines would have every
	 * caller multiply by a line height that was applied twice. */
	dom_mouse_event_set_deltas(evt, (double)scrx, (double)scry, 0.0, 0);

	/* A wheel notch is user activity exactly like a mouse move, but it
	 * never went through mouse_dispatch_dom_events, so it left no
	 * pointer stamp -- and every re-box a scroll handler asks for
	 * (airbnb collapses its header from one) then paid the cost-scaled
	 * storm delay: with a 14 s lazy-mount re-box just finished, the
	 * header sat broken for another 14 s of debounce. Stamp it, so the
	 * follow-up goes at the interactive floor like any other gesture. */
	nsu_getmonotonic_ms(&html_kos_last_pointer_ms);

	/* Dispatched here rather than through fire_dom_event(), which answers
	 * `false` both for "a listener called preventDefault()" and for "the
	 * dispatch itself failed".  The caller reads that as "the page handled
	 * the scroll" and drops the gesture, so a DOM-level failure -- a target
	 * that is not an event target, an event already in flight -- would
	 * silently make the wheel dead over that element.  Only a real
	 * cancellation may stop a scroll. */
	{
		dom_exception exc;

		exc = dom_event_target_dispatch_event(target, (dom_event *)evt,
				&result);
		if (exc != DOM_NO_ERR) {
			{ extern void nsk_log(const char *);
			  static int budget = 10;
			  if (budget > 0) { budget--; char b[80];
				snprintf(b, sizeof(b),
					 "WHEEL dispatch failed exc=%d\n",
					 (int) exc);
				nsk_log(b); } }
			result = true;
		}
	}

	dom_event_unref(evt);

	/* Firefox follows an uncancelled vertical `wheel` with the legacy
	 * DOMMouseScroll, detail = lines (3 per notch, positive down), and
	 * cancelling that one cancels the scroll too. websdr.org zooms its
	 * waterfall on it and on nothing newer. */
	if (result && scry != 0) {
		static dom_string *dms = NULL;

		if (dms == NULL && dom_string_create(
				(const uint8_t *)"DOMMouseScroll", 14,
				&dms) != DOM_NO_ERR) {
			dms = NULL;
		}
		if (dms != NULL && dom_mouse_event_create(&evt) == DOM_NO_ERR) {
			if (dom_mouse_event_init(evt, dms, true, true, NULL,
					scry > 0 ? 3 : -3, x, y, x, y,
					false, false, false, false, 0,
					NULL) == DOM_NO_ERR &&
			    dom_event_target_dispatch_event(target,
					(dom_event *)evt, &result) !=
					DOM_NO_ERR) {
				result = true;
			}
			dom_event_unref(evt);
		}
	}

	return result;
}


/* Exported interface, see html_internal.h */
bool fire_dom_mouse_event(dom_string *type, dom_node *target,
		bool bubbles, bool cancelable,
		int page_x, int page_y, int client_x, int client_y,
		int detail, unsigned short button, unsigned short buttons,
		bool ctrl, bool shift, bool alt,
		dom_node *related_target, struct jsthread *jsthread)
{
	dom_mouse_event *evt;
	dom_exception exc;
	bool result;

	exc = dom_mouse_event_create(&evt);
	if (exc != DOM_NO_ERR) {
		return false;
	}

	/* The screen coordinates carry the page coordinates: the core knows
	 * where the pointer is in the document, and nothing here knows where
	 * the window sits on the screen. MouseEvent.pageX/pageY read them
	 * back out, which is the pair scripts actually position things by. */
	exc = dom_mouse_event_init(evt, type, bubbles, cancelable, NULL,
			detail, page_x, page_y, client_x, client_y,
			ctrl, alt, shift, false, button,
			(dom_event_target *) related_target);
	if (exc != DOM_NO_ERR) {
		dom_event_unref(evt);
		return false;
	}
	dom_mouse_event_set_buttons(evt, buttons);

	NSLOG(netsurf, DEEPDEBUG, "Dispatching '%.*s' against %p at %d,%d",
	      (int)dom_string_byte_length(type), dom_string_data(type),
	      target, page_x, page_y);

	/* Menus that close on an outside click listen on window; the
	 * default-action hook (dom_event.c) carries a bubbling event there
	 * after the document, mouseenter/mouseleave excepted, as the DOM
	 * path has it. */
	result = fire_dom_event((dom_event *) evt, target);

	dom_event_unref(evt);
	return result;
}

/* Exported interface, see html_internal.h
 *
 * The HTML standard's click(): "fire a synthetic pointer event named click",
 * with the not-trusted flag set and nothing about a real pointer in it.
 * This used to be fire_generic_dom_event(): a plain Event, and TRUSTED, as
 * everything libdom creates starts out -- so a script's own a.click() read
 * back isTrusted true, which no browser can produce and which is exactly
 * what google.com/search's BotGuard tests (it clicks an anchor and reads
 * the flag). Activation behaviour does not depend on the flag: links still
 * follow and checkboxes still toggle, as they do in Firefox. */
/* The click fire_dom_synthetic_click() is dispatching; the binding gives it the
 * PointerEvent prototype, as Firefox does for el.click(). */
dom_event *nsk_pointer_click_evt;

bool fire_dom_synthetic_click(dom_node *target)
{
	dom_event *prev_click;
	dom_mouse_event *evt;
	bool result;

	if (dom_mouse_event_create(&evt) != DOM_NO_ERR) {
		return false;
	}
	if (dom_mouse_event_init(evt, corestring_dom_click, true, true, NULL,
			0, 0, 0, 0, 0, false, false, false, false, 0,
			NULL) != DOM_NO_ERR) {
		dom_event_unref(evt);
		return false;
	}
	dom_event_set_is_trusted((dom_event *) evt, false);
	prev_click = nsk_pointer_click_evt;
	nsk_pointer_click_evt = (dom_event *) evt;
	result = fire_dom_event((dom_event *) evt, target);
	nsk_pointer_click_evt = prev_click;
	dom_event_unref(evt);
	return result;
}

/**
 * Is a script allowed to read the system clipboard at this instant?
 *
 * Only while a Ctrl+V keydown is being dispatched -- the user gesture that
 * asks for a paste, and the only moment window.__nsClipboardText() answers
 * with anything. The polyfill's `paste` ClipboardEvent is built inside that
 * dispatch; a script reaching for the clipboard at any other time gets an
 * empty string rather than whatever the user last copied elsewhere.
 */
static bool html_clipboard_read_gesture;

bool nsk_clipboard_read_allowed(void)
{
	return html_clipboard_read_gesture;
}

/* Exported interface, see html_internal.h */
bool fire_dom_keyboard_event(dom_string *type, dom_node *target,
		bool bubbles, bool cancelable, uint32_t key,
		struct jsthread *jsthread)
{
	bool is_special = key <= 0x001F || (0x007F <= key && key <= 0x009F);
	dom_string *dom_key = NULL;
	dom_string *dom_code = NULL;
	dom_keyboard_event *evt;
	dom_exception exc;
	bool ctrl = false;
	bool shift = false;
	bool alt = false;
	bool result;
	/* The letter a Ctrl shortcut was folded out of, if any: see the
	 * NS_KEY_COPY_SELECTION group below. Zero for everything else. */
	char folded_letter = '\0';

	/* The front end delivers one UCS4 value per keystroke and nothing else,
	 * so both halves of a KeyboardEvent have to be rebuilt here: the `key`
	 * name from the code, and the modifier flags from the state the front
	 * end is holding. Enter is the one that matters most -- the control
	 * codes below had no case at all, so `key` stayed the empty string the
	 * event is initialised with (and `keyCode`, derived from it, stayed 0).
	 * A composer that submits on `e.key === "Enter"` -- chatgpt.com's among
	 * them -- therefore never submitted, and the unhandled Return fell
	 * through to the textarea's default action and opened a second line. */
	{
		extern void nsk_key_modifier_state(bool *ctrl, bool *shift);

		nsk_key_modifier_state(&ctrl, &shift);
	}

	if (is_special) {
		switch (key) {
		case NS_KEY_ESCAPE:
			dom_key = dom_string_ref(corestring_dom_Escape);
			break;
		case NS_KEY_NL:
		case NS_KEY_CR:
			dom_key = dom_string_ref(corestring_dom_Enter);
			break;
		case NS_KEY_TAB:
			dom_key = dom_string_ref(corestring_dom_Tab);
			break;
		case NS_KEY_SHIFT_TAB:
			/* The front end folds the modifier into the code; the
			 * event has to carry it as a flag again. */
			dom_key = dom_string_ref(corestring_dom_Tab);
			shift = true;
			break;
		case NS_KEY_DELETE_LEFT:
			dom_key = dom_string_ref(corestring_dom_Backspace);
			break;
		case NS_KEY_DELETE_RIGHT:
			dom_key = dom_string_ref(corestring_dom_Delete);
			break;
		case NS_KEY_LINE_START:
			dom_key = dom_string_ref(corestring_dom_Home);
			break;
		case NS_KEY_LINE_END:
			dom_key = dom_string_ref(corestring_dom_End);
			break;
		case NS_KEY_SHIFT_LINE_START:
			dom_key = dom_string_ref(corestring_dom_Home);
			shift = true;
			break;
		case NS_KEY_SHIFT_LINE_END:
			dom_key = dom_string_ref(corestring_dom_End);
			shift = true;
			break;
		case NS_KEY_SHIFT_LEFT:
			dom_key = dom_string_ref(corestring_dom_ArrowLeft);
			shift = true;
			break;
		case NS_KEY_SHIFT_RIGHT:
			dom_key = dom_string_ref(corestring_dom_ArrowRight);
			shift = true;
			break;
		case NS_KEY_WORD_LEFT:
		case NS_KEY_SHIFT_WORD_LEFT:
			dom_key = dom_string_ref(corestring_dom_ArrowLeft);
			ctrl = true;
			shift = (key == NS_KEY_SHIFT_WORD_LEFT);
			break;
		case NS_KEY_WORD_RIGHT:
		case NS_KEY_SHIFT_WORD_RIGHT:
			dom_key = dom_string_ref(corestring_dom_ArrowRight);
			ctrl = true;
			shift = (key == NS_KEY_SHIFT_WORD_RIGHT);
			break;
		case NS_KEY_LEFT:
			dom_key = dom_string_ref(corestring_dom_ArrowLeft);
			break;
		case NS_KEY_RIGHT:
			dom_key = dom_string_ref(corestring_dom_ArrowRight);
			break;
		case NS_KEY_UP:
			dom_key = dom_string_ref(corestring_dom_ArrowUp);
			break;
		case NS_KEY_DOWN:
			dom_key = dom_string_ref(corestring_dom_ArrowDown);
			break;
		case NS_KEY_PAGE_UP:
			dom_key = dom_string_ref(corestring_dom_PageUp);
			break;
		case NS_KEY_PAGE_DOWN:
			dom_key = dom_string_ref(corestring_dom_PageDown);
			break;
		case NS_KEY_TEXT_START:
			/* Ctrl+Home, as distinct from the plain Home above. */
			dom_key = dom_string_ref(corestring_dom_Home);
			ctrl = true;
			break;
		case NS_KEY_TEXT_END:
			dom_key = dom_string_ref(corestring_dom_End);
			ctrl = true;
			break;

		/* The Ctrl shortcuts the front end folds into one code each.
		 * They arrived with no case at all, so every one of them
		 * dispatched `key=""` `code=""` -- a page whose editor binds
		 * Mod-c/Mod-v/Mod-x/Mod-a/Mod-z (CodeMirror's keymap is
		 * exactly that) could not recognise a single one of them.
		 * Unfold the letter again; `ctrl` is already true from the
		 * modifier state, but say so explicitly because the key can
		 * outlive the physical Ctrl by a frame. */
		case NS_KEY_SELECT_ALL:
			folded_letter = 'a';
			break;
		case NS_KEY_COPY_SELECTION:
			folded_letter = 'c';
			break;
		case NS_KEY_DELETE_LINE:
			folded_letter = 'u';
			break;
		case NS_KEY_PASTE:
			folded_letter = 'v';
			break;
		case NS_KEY_CUT_SELECTION:
			folded_letter = 'x';
			break;
		case NS_KEY_CLEAR_SELECTION:
			folded_letter = 'z';
			break;

		default:
			dom_key = NULL;
			break;
		}

		if (folded_letter != '\0') {
			char one[2];

			one[0] = folded_letter;
			one[1] = '\0';
			ctrl = true;
			exc = dom_string_create((const uint8_t *)one, 1,
					&dom_key);
			if (exc != DOM_NO_ERR) {
				dom_key = NULL;
				folded_letter = '\0';
			}
		}
	} else {
		char utf8[6];
		size_t length = utf8_from_ucs4(key, utf8);
		utf8[length] = '\0';

		exc = dom_string_create((const uint8_t *)utf8, strlen(utf8),
				&dom_key);
		if (exc != DOM_NO_ERR) {
			return exc;
		}
	}

	exc = dom_keyboard_event_create(&evt);
	if (exc != DOM_NO_ERR) {
		dom_string_unref(dom_key);
		return false;
	}

	/* KeyboardEvent.code: pages tracking held keys index by e.code
	 * ("ArrowLeft", "KeyA", "Space"), so an event with only .key set
	 * is invisible to them. Derive it from what we have. */
	if (folded_letter != '\0') {
		char codebuf[8];

		snprintf(codebuf, sizeof(codebuf), "Key%c",
			 (char)(folded_letter - 'a' + 'A'));
		exc = dom_string_create((const uint8_t *)codebuf,
				strlen(codebuf), &dom_code);
		if (exc != DOM_NO_ERR)
			dom_code = NULL;
	} else if (is_special) {
		if (dom_key != NULL)
			dom_code = dom_string_ref(dom_key);
	} else {
		char codebuf[8];
		const char *code = NULL;
		if ((key >= 'a' && key <= 'z') || (key >= 'A' && key <= 'Z')) {
			snprintf(codebuf, sizeof(codebuf), "Key%c",
				 (char)(key >= 'a' ? key - 'a' + 'A' : key));
			code = codebuf;
		} else if (key >= '0' && key <= '9') {
			snprintf(codebuf, sizeof(codebuf), "Digit%c",
				 (char)key);
			code = codebuf;
		} else if (key == ' ') {
			code = "Space";
		}
		if (code != NULL) {
			exc = dom_string_create((const uint8_t *)code,
					strlen(code), &dom_code);
			if (exc != DOM_NO_ERR)
				dom_code = NULL;
		}
	}

	exc = dom_keyboard_event_init(evt, type, bubbles, cancelable, NULL,
			dom_key, dom_code, DOM_KEY_LOCATION_STANDARD, ctrl,
			shift, alt, false, false, false);
	dom_string_unref(dom_key);
	if (dom_code != NULL)
		dom_string_unref(dom_code);
	if (exc != DOM_NO_ERR) {
		dom_event_unref(evt);
		return false;
	}

	NSLOG(netsurf, INFO, "Dispatching '%.*s' against %p",
			(int)dom_string_byte_length(type), dom_string_data(type), target);

	/* TEMPORARY key trace, the other half of NSKEY core in html_keypress():
	 * that line prints the raw code, this one what the DOM event actually
	 * carries.  `key=[]` means the code fell through the switch above and
	 * nothing testing e.key can ever match. */
	{
		extern void nsk_log(const char *);
		dom_string *k = NULL;
		dom_string *c = NULL;
		char b[192];

		/* Read back off the event: the two locals were unref'd the
		 * moment it took its own references. */
		dom_keyboard_event_get_key(evt, &k);
		dom_keyboard_event_get_code(evt, &c);

		snprintf(b, sizeof(b),
			 "NSKEYEV %.*s key=[%.*s] code=[%.*s] "
			 "ctrl=%d shift=%d\n",
			 (int)dom_string_byte_length(type),
			 dom_string_data(type),
			 (k != NULL) ? (int)dom_string_byte_length(k) : 0,
			 (k != NULL) ? dom_string_data(k) : "",
			 (c != NULL) ? (int)dom_string_byte_length(c) : 0,
			 (c != NULL) ? dom_string_data(c) : "",
			 ctrl ? 1 : 0, shift ? 1 : 0);
		nsk_log(b);

		if (k != NULL) {
			dom_string_unref(k);
		}
		if (c != NULL) {
			dom_string_unref(c);
		}
	}

	{
		bool was_gesture = html_clipboard_read_gesture;

		if (key == NS_KEY_PASTE) {
			html_clipboard_read_gesture = true;
		}

		/* Games indexing keys[e.code] listen on window: the same
		 * event object gets there through the default-action hook
		 * (dom_event.c) once the tree is done with it. */
		result = fire_dom_event((dom_event *) evt, target);

		html_clipboard_read_gesture = was_gesture;
	}

	dom_event_unref(evt);
	return result;
}

/**
 * Whether any iframe of this content is still loading.
 *
 * The load event must not fire before the children have loaded (HTML "delay
 * the load event"): iframe.contentDocument is reached through box ->
 * browser_window -> content, so a load handler that runs first sees undefined
 * and concludes the iframe is unreachable rather than merely late.
 */
static bool html_iframes_loading(html_content *htmlc)
{
	struct content_html_iframe *cur;

	for (cur = htmlc->iframe; cur != NULL; cur = cur->next) {
		struct hlcache_handle *h;

		if (cur->url == NULL) {
			/* Nothing to wait for: a frame with no src (or one
			 * pointed at its own document) has a browsing context
			 * but never fetches anything. */
			continue;
		}

		if (cur->window == NULL) {
			/* The window is made by the next
			 * browser_window_sync_iframes(); the fetch has not
			 * even been started. */
			return true;
		}

		h = browser_window_get_content(cur->window);
		if (h == NULL) {
			return true;
		}

		switch (content_get_status(h)) {
		case CONTENT_STATUS_DONE:
		case CONTENT_STATUS_ERROR:
			break;
		default:
			return true;
		}
	}

	return false;
}

/**
 * Fire the deferred window "load" event.
 *
 * Scheduled rather than called inline: the content is locked while it
 * reformats, and a load handler is free to mutate the DOM (which schedules a
 * re-box) or navigate. Running from the scheduler keeps that out of the middle
 * of a layout.
 */
/* llcache's disc writeout waits while a document is loading (llcache.c,
 * llcache_persist_hold()): held from creation until the load event has
 * fired, or the document is stopped or destroyed before that. That is the
 * same moment the page reads "Done", and the same anchor the bytecode
 * cache flush uses -- no timer, no magic number. */
static void html_persist_hold(html_content *html)
{
	extern void llcache_persist_hold(int delta);

	if (!html->nsk_persist_hold) {
		html->nsk_persist_hold = true;
		llcache_persist_hold(1);
	}
}

static void html_persist_release(html_content *html)
{
	extern void llcache_persist_hold(int delta);

	if (html->nsk_persist_hold) {
		html->nsk_persist_hold = false;
		llcache_persist_hold(-1);
	}
}

static void html_fire_load_cb(void *p)
{
	html_content *htmlc = p;

	if (htmlc->jsload_fired) {
		return;
	}

	if (htmlc->aborted ||
	    content__get_status(&htmlc->base) == CONTENT_STATUS_ERROR) {
		return;
	}

	/* Wait for the iframes, but not indefinitely: a child that never
	 * completes (or a frontend with no iframe support) must not cost the
	 * page its load event. 40 x 50ms = 2s. */
	if (htmlc->jsload_iframe_waits < 40 && html_iframes_loading(htmlc)) {
		htmlc->jsload_iframe_waits++;
		guit->misc->schedule(50, html_fire_load_cb, htmlc);
		return;
	}

	/* Wait for the content's own fetches too. The window load event is
	 * defined to fire once every pending subresource -- scripts, images,
	 * stylesheets, dynamically inserted ones included -- has finished,
	 * and pages arm real work from it. Armed at first layout, load used
	 * to beat any script that arrived later: bing.com registers the
	 * window-load listener that pulls in its whole AutoSuggest module
	 * from a bundle deep in a cascade of injected scripts, so the event
	 * had already passed by the time the listener existed. No listener,
	 * no module -- no search suggestions, no Enter-to-submit, and the
	 * search box's self-re-clicking wrapper (which a loaded AutoSuggest
	 * stops with stopPropagation) span unopposed at 100% CPU.
	 *
	 * Quiet must hold for three consecutive ticks: base.active drops to
	 * zero between a script finishing and its evaluation inserting the
	 * next fetch of the cascade. The cap (300 x 50ms = 15s) keeps a hung
	 * fetch from suppressing the event altogether; the iframe wait above
	 * has its own, shorter bound. */
	if (htmlc->jsload_res_waits < 300) {
		if (htmlc->base.active > 0) {
			htmlc->jsload_quiet_ticks = 0;
			htmlc->jsload_res_waits++;
			guit->misc->schedule(50, html_fire_load_cb, htmlc);
			return;
		}
		if (htmlc->jsload_quiet_ticks < 2) {
			htmlc->jsload_quiet_ticks++;
			htmlc->jsload_res_waits++;
			guit->misc->schedule(50, html_fire_load_cb, htmlc);
			return;
		}
	}

	htmlc->jsload_fired = true;
	html_persist_release(htmlc);

	/* Diagnosing load-order races (bing above) needs this visible: the
	 * window-side dispatch never crosses libdom, so nothing else in the
	 * log says when -- or whether -- the page got its load event. */
	{ extern void nsk_log(const char *); char b[80];
	  snprintf(b, sizeof(b), "WINLOAD fired waits=%u active=%d\n",
		   htmlc->jsload_res_waits, (int) htmlc->base.active);
	  nsk_log(b); }

	if (htmlc->jsthread != NULL) {
		js_fire_event(htmlc->jsthread, "load", htmlc->document, NULL);

		/* And again at the Window.  Window is not a dom node, so the
		 * dispatch above reaches document-level listeners and nothing
		 * else -- while `load` is overwhelmingly listened for as
		 * window.addEventListener("load", ...) or window.onload,
		 * neither of which libdom can see.  Without this the page's
		 * usual "wait until everything is ready" hook never runs.
		 *
		 * The two do not double-deliver: js_fire_event() handles only
		 * the `<body onload>` case, and bows out when there is a
		 * window.onload for the dispatch below to call. It used to call
		 * that handler itself as well, which ran every window.onload
		 * twice. */
		js_fire_window_event(htmlc->jsthread, "load", NULL);
	}

	/* The page is as loaded as it gets: flush any compiled-bytecode
	 * cache entries the load queued. The write happens on a worker
	 * thread, so this costs the event loop nothing either way; the
	 * point of anchoring it here is that it does not start EARLIER,
	 * competing with the load's own fetches and layout. */
	{
		extern void nsq_jsbc_flush(void);

		nsq_jsbc_flush();
	}
}

/**
 * Arm the deferred window "load" event.
 *
 * The event used to be fired from html_finish_conversion(), i.e. before the
 * DOM was converted to a box tree and long before anything was laid out, so
 * every geometry API a load handler touched returned zero. It is now armed
 * once the first layout has happened (html_reformat), with a fallback arm when
 * box conversion completes, for the contents nobody ever lays out (no window
 * attached) -- those must still get their load event, just without geometry.
 *
 * Re-arming is harmless: scheduling replaces the pending callback, and the
 * jsload_fired flag keeps the event to a single delivery.
 */
static void html_arm_load_event(html_content *htmlc)
{
	if (htmlc->jsload_fired || htmlc->jsthread == NULL || htmlc->aborted) {
		return;
	}

	guit->misc->schedule(0, html_fire_load_cb, htmlc);
}

/* exported interface documented in html/private.h */
void html_kos_document_written(dom_node *doc)
{
	html_content *c = NULL;

	if (doc == NULL) {
		return;
	}
	if (dom_node_get_user_data(doc,
			corestring_dom___ns_key_html_content_data,
			&c) != DOM_NO_ERR || c == NULL) {
		return;
	}
	if (c->jsthread == NULL || c->aborted) {
		return;
	}

	/* The document just became a different document: whatever load it
	 * had belonged to the markup that open() threw away. Re-arm from
	 * scratch, including the waits -- html_fire_load_cb counts them per
	 * document and a frame that has already spent them would fire at
	 * once, ahead of the subresources this markup asks for. */
	c->jsload_fired = false;
	c->jsload_iframe_waits = 0;
	c->jsload_res_waits = 0;
	c->jsload_quiet_ticks = 0;

	{ extern void nsk_log(const char *); static int budget = 20; char b[80];
	  if (budget > 0) { budget--;
		snprintf(b, sizeof(b), "DOCWRITTEN arm load c=%p active=%d\n",
			 (void *) c, (int) c->base.active);
		nsk_log(b); } }

	html_arm_load_event(c);
}

/**
 * Land the objects that are already in the cache before the first layout.
 *
 * A cache HIT is not delivered synchronously. llcache_object_retrieve_from_cache()
 * finds the object, hands it back, and emits nothing -- the events that turn it
 * into a content ride the user queue, which waits for the scheduler (see the
 * comment at "The client needs to catch up with the object's state" in
 * llcache.c). Box conversion therefore ends with every <img> requested and none
 * of them answered, content_set_ready() lays the page out and paints it without
 * a single picture, and the images arrive a tick later -- through the reflow
 * limiter in html_object_reflow_soon(), so on a heavy page the second, pictured
 * frame is hundreds of ms behind the first, and everything moves when it lands.
 * That is the "F5 draws the page bare, then draws it again with the images"
 * everyone sees, and it happens with a 100% warm cache.
 *
 * One synchronous pass here fixes it: an already-cached object goes
 * HAD_HEADERS -> hlcache hit -> LOADING/READY/DONE inside the call, and
 * html_object_callback() attaches it to its box. The content is still LOADING
 * at this point, which is exactly what makes it safe -- that callback's reflow
 * paths are all gated on status, so nothing re-enters layout from under us; the
 * box simply owns its object by the time the first layout runs.
 *
 * It never blocks: catch-up only delivers state the cache already has, so an
 * object still on the wire is untouched and takes the normal scheduled route.
 * Passes repeat only while they are landing objects (a miss in the high-level
 * cache needs a second pass to get from "content created" to DONE), and are
 * capped both in number and by a wall-clock budget, so a page whose images all
 * have to be decoded from source cannot hold the first paint hostage.
 */
#define HTML_SETTLE_CACHED_MAX_PASSES 4
#define HTML_SETTLE_CACHED_BUDGET_MS  100

static void html_settle_cached_objects(html_content *c)
{
	uint64_t ms_start, ms_now;
	int pass;
	int active_before = c->base.active;

	if (c->aborted || c->base.active == 0) {
		return;
	}

	nsu_getmonotonic_ms(&ms_start);

	for (pass = 0; pass < HTML_SETTLE_CACHED_MAX_PASSES; pass++) {
		int active_pre = c->base.active;

		llcache_sync_catch_up();

		if (c->aborted || c->base.active == 0 ||
		    c->base.active == active_pre) {
			/* Nothing left, or nothing landed: the rest is genuinely
			 * still fetching. */
			pass++;
			break;
		}

		nsu_getmonotonic_ms(&ms_now);
		if (ms_now - ms_start >= HTML_SETTLE_CACHED_BUDGET_MS) {
			pass++;
			break;
		}
	}

	nsu_getmonotonic_ms(&ms_now);
	{ extern void nsk_log(const char *); char b[140];
	  snprintf(b, sizeof(b),
	    "OBJSETTLE passes=%d active %d->%d in %ums\n",
	    pass, active_before, c->base.active,
	    (unsigned) (ms_now - ms_start)); nsk_log(b); }
}


/**
 * Perform post-box-creation conversion of a document
 *
 * \param c        HTML content to complete conversion of
 * \param success  Whether box tree construction was successful
 */
static void html_box_convert_done(html_content *c, bool success)
{
	nserror err;
	dom_exception exc; /* returned by libdom functions */
	dom_node *html;

	NSLOG(netsurf, INFO, "DOM to box conversion complete (content %p)", c);

	c->box_conversion_context = NULL;

	/* This content may already be dead.
	 *
	 * A conversion that fails takes the branch below: it broadcasts
	 * NSERROR_BOX_CONVERT and calls content_set_error(), which marks the
	 * content ERROR and -- crucially -- UNLOCKS it, an errored content
	 * being about to be destroyed. If a SECOND conversion of the same
	 * content then completes, this function walks on as if nothing had
	 * happened and calls content_set_ready(), whose first act is to assert
	 * the content is locked. pcworld.com and khanacademy.org took the
	 * browser down that way on 2026-09-04; the trace says it plainly --
	 * `REBOXREQ status=3` (ERROR) with `inconv=1` for hundreds of lines,
	 * then the assert the moment the walk finished.
	 *
	 * The pair of conversions that produced it is fixed in
	 * html_kos_provisional_layout(), but the invariant is worth holding
	 * here regardless: there is nothing to complete on a content nobody
	 * will display, and the READY this would announce resurrects a failed
	 * load. The aborted case below is the same situation arrived at
	 * deliberately and is handled the same way. */
	if (content__get_status(&c->base) != CONTENT_STATUS_LOADING ||
	    content__is_locked(&c->base) == false) {
		{ extern void nsk_log(const char *); char b[96];
		  snprintf(b, sizeof(b),
			   "BOXCONV done-on-dead c=%p status=%d locked=%d "
			   "success=%d\n",
			   (void *) c,
			   (int) content__get_status(&c->base),
			   (int) content__is_locked(&c->base),
			   (int) success);
		  nsk_log(b); }

		/* Only an errored content is going away; anything else here
		 * would be a double completion over a page that is on screen,
		 * and dropping its objects would blank it. */
		if (content__get_status(&c->base) == CONTENT_STATUS_ERROR) {
			html_object_free_objects(c);
		}
		return;
	}

	/* Clean up and report error if unsuccessful or aborted */
	if ((success == false) || (c->aborted)) {
		html_object_free_objects(c);

		if (success == false) {
			content_broadcast_error(&c->base, NSERROR_BOX_CONVERT, NULL);
		} else {
			content_broadcast_error(&c->base, NSERROR_STOPPED, NULL);
		}

		content_set_error(&c->base);
		return;
	}


#if ALWAYS_DUMP_BOX
	box_dump(&c->unit_len_ctx, stderr, c->layout->children, 0, true);
#endif
#if ALWAYS_DUMP_FRAMESET
	if (c->frameset)
		html_dump_frameset(c->frameset, 0);
#endif

	exc = dom_document_get_document_element(c->document, (void *) &html);
	if ((exc != DOM_NO_ERR) || (html == NULL)) {
		/** @todo should this call html_object_free_objects(c);
		 * like the other error paths
		 */
		NSLOG(netsurf, INFO, "error retrieving html element from dom");
		content_broadcast_error(&c->base, NSERROR_DOM, NULL);
		content_set_error(&c->base);
		return;
	}

	/* extract image maps - can't do this sensibly in dom_to_box */
	err = imagemap_extract(c);
	if (err != NSERROR_OK) {
		NSLOG(netsurf, INFO, "imagemap extraction failed");
		html_object_free_objects(c);
		content_broadcast_error(&c->base, err, NULL);
		content_set_error(&c->base);
		dom_node_unref(html);
		return;
	}
	/*imagemap_dump(c);*/

	/* Destroy the parser binding */
	dom_hubbub_parser_destroy(c->parser);
	c->parser = NULL;

	/* Every object the page wants has now been requested. Answer the ones
	 * the cache can answer before the first layout, so the first frame is
	 * already the pictured one. */
	html_settle_cached_objects(c);

	/* content_set_ready() is what drives the first reformat: the browser
	 * window lays the box tree out synchronously while handling
	 * CONTENT_MSG_READY, so html_reformat() has normally already armed the
	 * load event by the time this returns. The arm below is the fallback
	 * for contents that are never laid out at all. */
	content_set_ready(&c->base);

	html_proceed_to_done(c);

	html_arm_load_event(c);

	dom_node_unref(html);
}

/* Documented in html_internal.h */
nserror
html_proceed_to_done(html_content *html)
{
	switch (content__get_status(&html->base)) {
	case CONTENT_STATUS_READY:
		if (html->base.active == 0) {
			/* Last call for the sprite icons.
			 *
			 * An `<svg><use href="#id">` whose symbol was not in
			 * the document yet serialises to an EMPTY svg and
			 * parks itself on kos_svg_use[]; the only thing that
			 * ever woke those was a later insertion carrying a
			 * <symbol>. When the sprite came in ahead of the
			 * icons, or through a path that insertion test did
			 * not recognise, no such insertion ever followed and
			 * the icons stayed blank for the life of the page --
			 * samsung.com parked 24 and was woken once, ebay 17
			 * twice, alibaba 16 once. Everything the document is
			 * ever going to hold is here now, so sweep the list
			 * unconditionally, once. Icons that still cannot
			 * resolve re-park and simply stay unresolved; there
			 * is no second DONE to loop on. */
			nsk_svg_use_symbols_arrived(html, NULL);
			content_set_done(&html->base);
			return NSERROR_OK;
		}
		break;
	case CONTENT_STATUS_DONE:
		/* fallthrough */
	case CONTENT_STATUS_LOADING:
		return NSERROR_OK;
	default:
		NSLOG(netsurf, ERROR, "Content status unexpectedly not LOADING/READY/DONE");
		break;
	}
	return NSERROR_UNKNOWN;
}


/* exported function documented in html/html_internal.h */
bool html_get_dimensions(html_content *htmlc)
{
	css_fixed device_dpi = nscss_screen_dpi;
	unsigned f_size;
	unsigned f_min;
	unsigned w;
	unsigned h;
	bool changed;
	union content_msg_data msg_data = {
		.getdims = {
			.viewport_width = &w,
			.viewport_height = &h,
		},
	};

	/* Deterministic fallback: if no window is attached yet the broadcast
	 * writes nothing and w/h would be stack garbage, randomly matching
	 * desktop media queries (e.g. BBC's min-width:1280 layout in a 997px
	 * window). The sentinel is negative, NOT zero: a zero-sized iframe
	 * (`iframe { width: 0; height: 0 }`, as Acid3 sizes its helpers) is a
	 * real answer, and promoting it to 800x600 made every min-width media
	 * query inside such frames match. */
	w = -1;
	h = -1;

	content_broadcast(&htmlc->base, CONTENT_MSG_GETDIMS, &msg_data);

	if (w < 0 || h < 0) {
		/* No responder: assume a modest viewport instead of garbage. */
		w = 800;
		h = 600;
	}

	w = css_unit_device2css_px(INTTOFIX(w), device_dpi);
	h = css_unit_device2css_px(INTTOFIX(h), device_dpi);

	changed = (htmlc->media.width != w || htmlc->media.height != h);

	if (changed) {
		/* A resize re-evaluates every media query, so the cached
		 * selection results no longer describe this viewport. */
		html_style_cache_flush(htmlc);
	}

	htmlc->media.width  = w;
	htmlc->media.height = h;
	htmlc->unit_len_ctx.viewport_width  = w;
	htmlc->unit_len_ctx.viewport_height = h;
	htmlc->unit_len_ctx.device_dpi = device_dpi;

	/** \todo Change nsoption font sizes to px. */
	f_size = FDIV(FMUL(F_96, FDIV(INTTOFIX(nsoption_int(font_size)), F_10)), F_72);
	f_min  = FDIV(FMUL(F_96, FDIV(INTTOFIX(nsoption_int(font_min_size)), F_10)), F_72);

	htmlc->unit_len_ctx.font_size_default = f_size;
	htmlc->unit_len_ctx.font_size_minimum = f_min;

	/* The default font size deliberately does NOT reach the @media
	 * evaluators. A rem in a media query is 16px on both sides of the
	 * fence -- css_unit_len2px_mq() in libcss and CP_MQ_FONT_PX in the
	 * nscss pre-processor -- because that is the initial size every
	 * responsive stylesheet is authored against. Feeding the port's 11pt
	 * default in made `64rem` worth 938px, so every site's desktop
	 * breakpoint fired ~9% early; what the two must never do is disagree
	 * with EACH OTHER, or the pruner deletes blocks libcss wanted
	 * (bbc.com/sport's promo cards lost their `order: 2` that way, and the
	 * "Football" strip printed above the photo). */

	/* Let libcss ask the font layer for `ch` instead of guessing 0.4em.
	 * The member is declared const in the public struct, so it can only be
	 * written through a cast -- the context itself is ordinary heap
	 * memory, so this is well defined. */
	htmlc->unit_len_ctx.pw = &htmlc->unit_len_ctx;
	*(css_unit_len_measure *) (void *) &htmlc->unit_len_ctx.measure =
			font_measure_css_unit;

	return changed;
}

/* exported function documented in html/html_internal.h */
/**
 * Does this document have enough of a body to be worth laying out early?
 *
 * The parser fills <head> long before anything visible exists, and laying out
 * a document whose body is still empty buys nothing and costs a conversion.
 * One element child of <body> is the whole test -- by the time a script is
 * measuring, the subtree it is measuring is in there.
 */
static bool html_kos_body_has_content(html_content *c)
{
	dom_html_element *body = NULL;
	dom_node *child = NULL;
	bool found = false;

	if (dom_html_document_get_body((dom_html_document *) c->document,
				       &body) != DOM_NO_ERR || body == NULL) {
		return false;
	}

	if (dom_node_get_first_child((dom_node *) body, &child) == DOM_NO_ERR) {
		while (child != NULL) {
			dom_node_type type;
			dom_node *next = NULL;

			if (dom_node_get_node_type(child, &type) == DOM_NO_ERR &&
			    type == DOM_ELEMENT_NODE) {
				found = true;
				dom_node_unref(child);
				break;
			}
			if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
				next = NULL;
			}
			dom_node_unref(child);
			child = next;
		}
	}

	dom_node_unref((dom_node *) body);

	return found;
}

/* exported interface documented in html/private.h */
bool html_kos_provisional_layout(html_content *c)
{
	dom_node *root = NULL;
	css_select_ctx *ctx = NULL;
	uint64_t t0 = 0, t1 = 0;

	/* Every bail below is a page that keeps reading zeros, so say which
	 * one it was -- once per reason per content, since the caller is on
	 * the path of thousands of reads. */
#define PROV_BAIL(why) do {						\
		extern void nsk_log(const char *);			\
		static int budget = 12;					\
		if (budget > 0) { budget--; nsk_log("PROVSKIP " why "\n"); } \
		return false;						\
	} while (0)

	if (c == NULL || c->kos_ever_had_layout || c->kos_provisional_tried) {
		return false;
	}
	if (nsoption_bool(provisional_layout) == false) {
		PROV_BAIL("option-off");
	}
	if (c->aborted || c->document == NULL) {
		PROV_BAIL("no-document");
	}
	/* html_content::bw is deliberately NOT the test: it is set by
	 * html_open(), which the browser window calls once the content is
	 * READY -- i.e. never during a parse. What a layout actually needs is
	 * a viewport, and CONTENT_MSG_GETDIMS is answered from the moment the
	 * window holds the handle (it is what makes parse-time @media queries
	 * work at all). */
	{
		unsigned w = (unsigned) -1, h = (unsigned) -1;
		union content_msg_data dims = {
			.getdims = { .viewport_width = &w,
				     .viewport_height = &h }
		};

		content_broadcast(&c->base, CONTENT_MSG_GETDIMS, &dims);

		if ((int) w <= 0 || (int) h <= 0) {
			PROV_BAIL("no-viewport");
		}

		/* html_kos_reconvert_done() lays out against these, and
		 * nothing has set them yet: the browser window fills them in
		 * from its own reformat, which has not happened. */
		if (c->base.available_width <= 0) {
			c->base.available_width = (int) w;
			c->base.available_height = (int) h;
		}
	}

	/* Not from under the tokeniser. An inline <script> runs with hubbub
	 * on the stack and the document spliced open at the script element;
	 * converting THAT is asking for a box tree of a half-written page,
	 * and box conversion starts object fetches, which can re-enter the
	 * parser through llcache catch-up. The same rule script.c applies to
	 * running top-level scripts. */
	if (c->parse_in_progress) {
		PROV_BAIL("tokeniser-on-stack");
	}
	if (c->reflowing || c->box_conversion_context != NULL ||
	    c->select_ctx != NULL) {
		PROV_BAIL("busy");
	}

	/* Without the UA sheet there is no cascade worth laying out; and an
	 * empty body is not worth a conversion. */
	if (c->stylesheets == NULL ||
	    c->stylesheets[STYLESHEET_BASE].sheet == NULL) {
		PROV_BAIL("no-ua-sheet");
	}
	if (html_kos_body_has_content(c) == false) {
		PROV_BAIL("empty-body");
	}
#undef PROV_BAIL

	if (dom_document_get_document_element(c->document,
					      (void *) &root) != DOM_NO_ERR ||
	    root == NULL) {
		/* No root: nothing will ever make this work, so stop asking. */
		c->kos_provisional_tried = true;
		return false;
	}
	dom_node_unref(root);

	c->kos_provisional_tried = true;

	/* A local <style> travels through the fetch machinery, and this
	 * layout is asked for from inside a script that has kept the main
	 * loop from polling it. cnn.com's 1.8 MB inline sheet was still in
	 * flight here, so the provisional pass styled 3289 elements without
	 * the page's own CSS, answered offsetTop from that, and the first
	 * class flip that needed a rule from the sheet (CSSSYNC) then paid
	 * for a second full restyle -- 4.4 s of re-box for the same nodes.
	 * The spin below is the one CSSSYNC does: it makes those fetches
	 * complete now, so the sheet set the page is laid out with is the
	 * one it declares. */
	html_css_flush_pending_styles(c);

	/* ...and that spin is RE-ENTRANT, which is the whole trap here.
	 *
	 * It pumps the fetchers and the low-level cache synchronously, so the
	 * document's last outstanding stylesheet can complete inside it -- and
	 * a stylesheet completing is exactly what opens the conversion gate:
	 * css.c calls html_begin_conversion(), which calls
	 * html_finish_conversion(), which builds the document's real selection
	 * context and starts the real, incremental dom_to_box(). By the time
	 * this returns, the page can already be converting.
	 *
	 * Everything below then ran on a document that was no longer waiting
	 * for it: it overwrote c->select_ctx with a context of its own (the
	 * conversion's leaked), found no layout afterwards, destroyed that
	 * context and left NULL behind. The conversion's very first step --
	 * still sitting in the scheduler -- then selected the <html> element
	 * against no context at all, html_box_get_style() answered NULL, and
	 * box_construct_element() failed the WHOLE document with
	 * NSERROR_BOX_CONVERT. pcworld.com and khanacademy.org rendered
	 * "Error occurred fetching page / BoxConvert" on every load because of
	 * it, and then took the browser down when the second conversion
	 * completed into content_set_ready() (see html_box_convert_done()).
	 *
	 * So re-test what the guard above tested. There is nothing provisional
	 * left to do for a document the real conversion already owns.
	 * kos_provisional_tried stays set: it has been tried, and this
	 * document is past needing it. */
	if (c->reflowing || c->box_conversion_context != NULL ||
	    c->select_ctx != NULL || c->aborted) {
		{ extern void nsk_log(const char *); static int budget = 12;
		  if (budget > 0) { budget--;
			nsk_log("PROVSKIP busy-after-flush\n"); } }
		return false;
	}

	/* The viewport has to be known before the context is built: @media
	 * conditions are evaluated during the build. */
	html_get_dimensions(c);

	if (html_css_new_selection_context(c, &ctx) != NSERROR_OK ||
	    ctx == NULL) {
		return false;
	}

	/* The build is re-entrant for the same reason -- it compiles sheets
	 * and scans for web fonts, both of which reach the fetchers -- so the
	 * same race is live across it. khanacademy.org lost the document
	 * exactly here rather than at the flush. Installing this context now
	 * would drop the conversion's on the floor. */
	if (c->reflowing || c->box_conversion_context != NULL ||
	    c->select_ctx != NULL || c->aborted) {
		{ extern void nsk_log(const char *); static int budget = 12;
		  if (budget > 0) { budget--;
			nsk_log("PROVSKIP busy-after-build\n"); } }
		css_select_ctx_destroy(ctx);
		return false;
	}

	c->select_ctx = ctx;
	c->kos_provisional_layout = true;
	c->kos_prov_sheet_gen = c->kos_sheet_generation;

	/* Everything selected against the probe context was selected against
	 * fewer sheets than this one has. */
	if (c->kos_probe_select_ctx != NULL) {
		css_select_ctx_destroy(c->kos_probe_select_ctx);
		c->kos_probe_select_ctx = NULL;
	}
	html_style_cache_flush(c);

	nsu_getmonotonic_ms(&t0);
	html_kos_reconvert_now(c);
	nsu_getmonotonic_ms(&t1);

	{
		extern void nsk_log(const char *);
		char b[160];
		const char *u = nsurl_access(llcache_handle_get_url(
					c->base.llcache));

		snprintf(b, sizeof(b),
			 "PROVLAYOUT %ums laid=%d boxes=%p %.90s\n",
			 (unsigned) (t1 - t0), (int) c->kos_ever_had_layout,
			 (void *) c->layout, u != NULL ? u : "?");
		nsk_log(b);
	}

	/* The reformat is what sets kos_ever_had_layout; if the window never
	 * ran one, the document is no better off than before and the flag
	 * would only mislead the re-box gates. */
	if (c->kos_ever_had_layout == false) {
		c->kos_provisional_layout = false;

		/* Only the context this call installed, and only while
		 * nothing is reading it: html_kos_reconvert_now() above is
		 * re-entrant too, and a real conversion that started under it
		 * owns c->select_ctx and is selecting against it. Destroying
		 * that is the bug described at the flush above. */
		if (c->select_ctx == ctx &&
		    c->box_conversion_context == NULL) {
			css_select_ctx_destroy(c->select_ctx);
			c->select_ctx = NULL;
		}
		return false;
	}

	return true;
}

/* exported interface documented in html/html.h */
bool html_kos_has_layout(struct hlcache_handle *h)
{
	html_content *c;

	if (h == NULL || content_get_type(h) != CONTENT_HTML) {
		return false;
	}
	c = (html_content *) hlcache_handle_get_content(h);
	/* Not while the incremental dom_to_box() is part way down the
	 * tree: that walk yields to the scheduler, and a paint from there
	 * would draw a half-built tree. */
	return c != NULL && c->kos_ever_had_layout && c->layout != NULL &&
	       c->box_conversion_context == NULL && !c->reflowing;
}

/* exported interface documented in html/html.h */
bool html_kos_still_working(struct hlcache_handle *h,
			    unsigned int *active, bool *rebox)
{
	html_content *c;

	if (active != NULL) {
		*active = 0;
	}
	if (rebox != NULL) {
		*rebox = false;
	}

	if (h == NULL || content_get_type(h) != CONTENT_HTML) {
		return false;
	}
	c = (html_content *) hlcache_handle_get_content(h);
	if (c == NULL) {
		return false;
	}

	if (active != NULL) {
		*active = c->base.active;
	}
	if (rebox != NULL) {
		*rebox = c->kos_reconvert_pending ||
			 c->box_conversion_context != NULL;
	}

	/* Work that will still change what is on screen: a sub-resource in
	 * flight, a re-box already queued, or one part way down the tree. */
	return c->base.active != 0 || c->kos_reconvert_pending ||
	       c->box_conversion_context != NULL;
}

/* exported interface documented in html/html.h */
void html_kos_note_owner_window(struct content *c, struct browser_window *bw)
{
	html_content *html = (html_content *) c;

	if (html == NULL || bw == NULL) {
		return;
	}
	/* A handle, not the pointer: see html_content::kos_owner_bw_id. */
	html->kos_owner_bw_id = browser_window_get_id(bw);
}


/* exported interface documented in html/html.h */
struct browser_window *html_kos_owner_window(struct html_content *c)
{
	if (c == NULL) {
		return NULL;
	}
	if (c->bw != NULL) {
		return c->bw;
	}
	/* NULL for a window that has since been destroyed, which is the whole
	 * point of holding a handle here. */
	return browser_window_from_id(c->kos_owner_bw_id);
}


/* exported interface documented in html/html.h */
bool html_kos_ensure_layout(struct hlcache_handle *h)
{
	html_content *c;

	if (h == NULL || content_get_type(h) != CONTENT_HTML) {
		return false;
	}
	c = (html_content *) hlcache_handle_get_content(h);
	if (c == NULL) {
		return false;
	}
	if (c->kos_ever_had_layout && c->layout != NULL) {
		return true;
	}
	if (html_kos_finish_conversion_now(c)) {
		return c->kos_ever_had_layout && c->layout != NULL;
	}
	return html_kos_provisional_layout(c);
}

/**
 * Run the rest of a stalled first conversion, here and now.
 *
 * The provisional layout above refuses outright when a conversion owns the
 * document (`PROVSKIP busy`), and it is right to: a half-built box tree is
 * not a page. But the case that matters is not "a conversion is running", it
 * is "a conversion is STOPPED". The incremental dom_to_box() walk yields to
 * the scheduler between steps, and a script that never returns to the event
 * loop never lets the scheduler run -- so the walk stops where it is, for as
 * long as the script lasts.
 *
 * coursera.org and booking.com are both that shape: their own React bundle
 * hydrates for 33-45 s in one uninterrupted run, `box_conversion_context`
 * stays non-NULL the whole time, every long-run tick logs `PROVSKIP busy` /
 * `laid=0`, and the 60 s capture photographs a white page -- of a document
 * whose box tree was half built and merely parked.
 *
 * The tick is already an interruption of that script (it lays out and paints
 * from there), so it can just as well take the walk's next step back off the
 * scheduler and finish it, which is exactly what finish_dom_to_box() does for
 * a re-box in dom_event.c. What follows -- content_set_ready(), the first
 * reformat -- is the same work the scheduler would have done, and the `load`
 * event is ARMED rather than fired (html_arm_load_event), so no page script
 * re-enters from under the one that is running.
 *
 * Returns true when the conversion was taken over here (successfully or
 * not), so the caller knows not to try the provisional path as well.
 */
bool html_kos_finish_conversion_now(html_content *c)
{
#define FIN_BAIL(why) do {						\
		extern void nsk_log(const char *);			\
		static int budget = 12;					\
		if (budget > 0) { budget--; nsk_log("FINCONV skip " why "\n"); } \
		return false;						\
	} while (0)

	if (c == NULL || c->box_conversion_context == NULL) {
		return false;
	}
	/* Not from under the tokeniser, and not from inside a walk that is
	 * already unwinding: both would re-enter the same context. */
	if (c->parse_in_progress || c->kos_finishing_conversion) {
		FIN_BAIL("busy");
	}
	if (c->reflowing || c->aborted) {
		FIN_BAIL("reflow");
	}
	/* A re-box has a layout already (the first branch of the caller
	 * returned), so a context here with kos_in_reconvert set means the
	 * page lost its tree some other way. Leave that to the re-box logic
	 * in dom_event.c, which knows how to bound it. */
	if (c->kos_in_reconvert) {
		FIN_BAIL("rebox");
	}
	/* html_box_convert_done() refuses anything that is not a live,
	 * locked, LOADING content -- it would take the "done-on-dead" exit
	 * and leave us with no tree and no conversion either. */
	if (content__get_status(&c->base) != CONTENT_STATUS_LOADING ||
	    content__is_locked(&c->base) == false) {
		FIN_BAIL("not-loading");
	}
#undef FIN_BAIL

	{
		extern void nsk_log(const char *);
		uint64_t t0 = 0, t1 = 0;
		char b[112];

		nsu_getmonotonic_ms(&t0);
		c->kos_finishing_conversion = true;
		/* Same meaning as the re-box's use of it: the tree is being
		 * built from under a script, so nothing on this path may
		 * repaint on its own -- the tick paints once, afterwards. */
		c->kos_sync_reconvert = true;
		finish_dom_to_box(c->box_conversion_context);
		c->kos_sync_reconvert = false;
		c->kos_finishing_conversion = false;
		nsu_getmonotonic_ms(&t1);

		snprintf(b, sizeof(b),
			 "FINCONV done %ums laid=%d status=%d\n",
			 (unsigned) (t1 - t0),
			 (int) (c->kos_ever_had_layout && c->layout != NULL),
			 (int) content__get_status(&c->base));
		nsk_log(b);
	}

	return true;
}

void html_finish_conversion(html_content *htmlc)
{
	union content_msg_data msg_data;
	dom_exception exc; /* returned by libdom functions */
	dom_node *html;
	nserror error;

	/* Bail out if we've been aborted */
	if (htmlc->aborted) {
		content_broadcast_error(&htmlc->base, NSERROR_STOPPED, NULL);
		content_set_error(&htmlc->base);
		return;
	}

	/* If we already have a selection context, then we have already
	 * "finished" conversion.  We can get here twice if e.g. some JS
	 * adds a new stylesheet, and the stylesheet gets added after
	 * the HTML content is initially finished.
	 *
	 * If we didn't do this, the HTML content would try to rebuild the
	 * box tree for the html content when this new stylesheet is ready.
	 * NetSurf has no concept of dynamically changing documents, so this
	 * would break badly.
	 */
	if (htmlc->select_ctx != NULL) {
		if (htmlc->kos_provisional_layout == false) {
			NSLOG(netsurf, INFO,
				"Ignoring style change: NS layout is static.");
			/* The sheet that brought us here may have been the
			 * document's LAST outstanding fetch. Objects and
			 * scripts each finish the content themselves when they
			 * refund the final charge, but a stylesheet's callback
			 * only ever reaches this point -- and until now this
			 * point did nothing. A page whose script appends a
			 * <style> after load, and whose images all landed
			 * before it, therefore sat in READY with active=0 for
			 * good: no DONE, no "Done 8.0s", and the status bar on
			 * "Connecting..." for the life of the page. DPG Media's
			 * privacy gate in front of willy.radio (2026-09-11) was
			 * that shape: four late svelte <style>s, the last of
			 * them the final refund. Same rule as the object and
			 * script paths: READY with nothing owed is DONE. */
			html_proceed_to_done(htmlc);
			return;
		}

		/* The provisional tree IS the document's tree when nothing
		 * that shaped it has moved: it was built against the sheets
		 * the page declares (html_kos_provisional_layout pulls the
		 * pending ones in first), every mutation since went through
		 * the re-box machinery, and a sheet that arrived late has
		 * already rebuilt the context and restamped the generation
		 * (html_css_late_sheet_cb). Rebuilding it here selected every
		 * element's style a third time and re-made every box --
		 * 14 s of cnn.com's load, for a tree identical to the one
		 * being thrown away. So finish on it: apply any re-box still
		 * pending, then run the completion the fresh conversion would
		 * have run. */
		if (htmlc->layout != NULL && htmlc->kos_ever_had_layout &&
		    htmlc->box_conversion_context == NULL &&
		    htmlc->kos_late_sheet_pending == false &&
		    htmlc->kos_prov_sheet_gen == htmlc->kos_sheet_generation &&
		    htmlc->kos_probe_select_ctx == NULL) {
			if (htmlc->kos_reconvert_pending)
				html_kos_reconvert_now(htmlc);
			if (htmlc->box_conversion_context == NULL &&
			    htmlc->layout != NULL) {
				{ extern void nsk_log(const char *); char b[96];
				  snprintf(b, sizeof(b),
					   "CONVADOPT gen=%u boxes=%p\n",
					   htmlc->kos_sheet_generation,
					   (void *) htmlc->layout);
				  nsk_log(b); }
				htmlc->kos_provisional_layout = false;
				html_get_dimensions(htmlc);
				html_box_convert_done(htmlc, true);
				return;
			}
		}
		{ extern void nsk_log(const char *); char b[128];
		  snprintf(b, sizeof(b),
			   "CONVREDO layout=%d ever=%d inconv=%d late=%d "
			   "gen=%u/%u probe=%d\n",
			   (int) (htmlc->layout != NULL),
			   (int) htmlc->kos_ever_had_layout,
			   (int) (htmlc->box_conversion_context != NULL),
			   (int) htmlc->kos_late_sheet_pending,
			   htmlc->kos_prov_sheet_gen,
			   htmlc->kos_sheet_generation,
			   (int) (htmlc->kos_probe_select_ctx != NULL));
		  nsk_log(b); }

		/* Ours: built early so a script measuring during the parse
		 * got numbers rather than zeros (html_kos_provisional_layout).
		 * The real conversion owns the document from here, and more
		 * sheets have almost certainly arrived since -- drop it and
		 * let the build below make the real one. The box tree it
		 * produced is superseded by the dom_to_box() at the end of
		 * this function, exactly as a re-box supersedes one. */
		css_select_ctx_destroy(htmlc->select_ctx);
		htmlc->select_ctx = NULL;
		htmlc->kos_provisional_layout = false;
		html_style_cache_flush(htmlc);

		/* The iframe descriptors outlive the tree -- they belong to
		 * the <iframe> elements -- but the boxes they name are about
		 * to be freed with the generation the conversion below
		 * supersedes. box_iframe() refills each descriptor as the
		 * walk reaches it, EXCEPT for a hidden one (it returns before
		 * the assignment) and for an element script removed in the
		 * meantime, and browser_window_sync_iframes() then reads
		 * geometry out of freed memory. The full re-box has always
		 * cleared them here; this path is the same rebuild. */
		html_iframes_unlink_boxes(htmlc);
	}

	/* Viewport dimensions must be known BEFORE the selection context is
	 * built: the custom-property collector evaluates @media(min-width:...)
	 * conditions against media.width when picking definitions (BBC's
	 * header menu is revealed by a wide-viewport --var override). */
	html_get_dimensions(htmlc);

	/* create new css selection context */
	error = html_css_new_selection_context(htmlc, &htmlc->select_ctx);
	if (error != NSERROR_OK) {
		content_broadcast_error(&htmlc->base, error, NULL);
		content_set_error(&htmlc->base);
		return;
	}

	/* A provisional context built for a computed-style read during
	 * parsing has been superseded; drop it here rather than waiting for
	 * the next unboxed query, and retire everything selected against it.
	 * See html_probe_select_ctx(). */
	if (htmlc->kos_probe_select_ctx != NULL) {
		css_select_ctx_destroy(htmlc->kos_probe_select_ctx);
		htmlc->kos_probe_select_ctx = NULL;
		html_style_cache_flush(htmlc);
	}


	/* The "load" event (fired at the Document's Window object, with its
	 * target set to the Document object) used to be dispatched here.
	 * Nothing is laid out yet at this point -- the box tree does not even
	 * exist -- so every load handler asking for geometry got zeroes.
	 * It is now armed from html_reformat() once the first layout is in;
	 * see html_arm_load_event(). */

	/* convert dom tree to box tree */
	NSLOG(netsurf, INFO, "DOM to box (%p)", htmlc);
	content_set_status(&htmlc->base, messages_get("Processing"));
	msg_data.explicit_status_text = NULL;
	content_broadcast(&htmlc->base, CONTENT_MSG_STATUS, &msg_data);

	exc = dom_document_get_document_element(htmlc->document, (void *) &html);
	if ((exc != DOM_NO_ERR) || (html == NULL)) {
		NSLOG(netsurf, INFO, "error retrieving html element from dom");
		content_broadcast_error(&htmlc->base, NSERROR_DOM, NULL);
		content_set_error(&htmlc->base);
		return;
	}

	html_get_dimensions(htmlc);

	/* Incrementally, unless a script is measuring this document.
	 *
	 * dom_to_box() yields to the scheduler every ten elements, so page JS
	 * runs while the walker is part way down the tree -- and for as long
	 * as that lasts, `box_conversion_context != NULL` makes every re-box
	 * path refuse, by necessity: two conversions must not write one
	 * content. A script that inserts something and measures it in that
	 * window therefore gets no box and no way to make one, i.e. a zero.
	 *
	 * That is the airbnb price dialog, and it is a RACE -- it reproduced
	 * on Leency's machine and not on mine, because there the modal
	 * mounted 1500 log lines inside this walk and here it mounted before
	 * it started. The window is only open when a script is running
	 * against a document that already has a layout, which is exactly what
	 * kos_provisional_layout says. Close it: convert in one go, so no
	 * script ever sees a half-built tree.
	 *
	 * Everything else keeps the incremental walk. This costs the event
	 * loop one uninterrupted conversion (1.2 s on airbnb) at a point in
	 * the load where nothing is interactive yet.
	 *
	 * The test is kos_ever_had_layout, NOT kos_provisional_layout: the
	 * top of this function has already recognised the provisional
	 * context, thrown it away and cleared that flag, so reading it here
	 * is always false and the branch never ran. "This document already
	 * has a layout" is the honest form of the same question anyway --
	 * without a provisional layout the first one comes after this
	 * conversion, so the flag is false and nothing changes. */
	/* A re-box can be in flight here: the provisional layout makes the
	 * document re-boxable during the parse, and an async one started
	 * that way (bbc.com: `REBOX start sync=0 status=0`) yields to the
	 * scheduler every ten elements, so the parser finishing is just
	 * another thing that runs between two of its steps. The conversion
	 * below used to overwrite the pointer in silence, and when its own
	 * completion cleared it the re-box walker was left running with no
	 * owner -- see the orphan guard in convert_xml_to_box_inner() for
	 * what that did to the page. This conversion is the one that has to
	 * happen (READY, the load event, the parser's teardown all hang off
	 * it), so the re-box yields: the pointer stops naming it and the
	 * walker retires at its next step. Not cancelled here, because the
	 * parser can finish from under one of that walker's own object
	 * fetches, i.e. with the walker on the stack. */
	if (htmlc->box_conversion_context != NULL) {
		extern bool nsk_rebox_full_active;

		{ extern void nsk_log(const char *); char b[80];
		  snprintf(b, sizeof(b), "CONVORPHAN rebox ctx=%p inrebox=%d\n",
			   htmlc->box_conversion_context,
			   (int) htmlc->kos_in_reconvert);
		  nsk_log(b); }
		htmlc->box_conversion_context = NULL;
		htmlc->kos_in_reconvert = false;
		htmlc->kos_sync_reconvert = false;
		nsk_rebox_full_active = false;
		/* The orphaned walk had reclaimed pooled objects into the
		 * boxes of the generation it was building, and that
		 * generation is the prev_bctx the conversion below frees
		 * when it completes. Its sever pass walks only the live
		 * layout, which those boxes were never under, so every
		 * such object would keep naming freed memory. Park them
		 * all now, exactly as a re-box does before its own walk;
		 * the conversion below reclaims them by URL. */
		html_kos_park_objects_for_rebuild(htmlc);
	}

		if (htmlc->kos_ever_had_layout) {
		uint64_t t0 = 0, t1 = 0;

		nsu_getmonotonic_ms(&t0);
		error = dom_to_box_sync(html, htmlc, html_box_convert_done,
					&htmlc->box_conversion_context);
		nsu_getmonotonic_ms(&t1);

		{ extern void nsk_log(const char *); char b[64];
		  snprintf(b, sizeof(b), "CONVSYNC %ums\n",
			   (unsigned) (t1 - t0));
		  nsk_log(b); }
	} else {
		error = dom_to_box(html, htmlc, html_box_convert_done,
				   &htmlc->box_conversion_context);
	}
	if (error != NSERROR_OK) {
		NSLOG(netsurf, INFO, "box conversion failed");
		dom_node_unref(html);
		html_object_free_objects(htmlc);
		content_broadcast_error(&htmlc->base, error, NULL);
		content_set_error(&htmlc->base);
		return;
	}

	dom_node_unref(html);
}


static void
html_document_user_data_handler(dom_node_operation operation,
				dom_string *key, void *data,
				struct dom_node *src,
				struct dom_node *dst)
{
	if (dom_string_isequal(corestring_dom___ns_key_html_content_data,
			       key) == false || data == NULL) {
		return;
	}

	switch (operation) {
	case DOM_NODE_CLONED:
		NSLOG(netsurf, INFO, "Cloned");
		break;
	case DOM_NODE_RENAMED:
		NSLOG(netsurf, INFO, "Renamed");
		break;
	case DOM_NODE_IMPORTED:
		NSLOG(netsurf, INFO, "imported");
		break;
	case DOM_NODE_ADOPTED:
		NSLOG(netsurf, INFO, "Adopted");
		break;
	case DOM_NODE_DELETED:
		/* This is the only path I expect */
		break;
	default:
		NSLOG(netsurf, INFO, "User data operation not handled.");
		assert(0);
	}
}


static nserror
html_create_html_data(html_content *c, const http_parameter *params)
{
	lwc_string *charset;
	nserror nerror;
	dom_hubbub_parser_params parse_params;
	dom_hubbub_error error;
	dom_exception err;
	void *old_node_data;
	const char *prefer_color_mode = (nsoption_bool(prefer_dark_mode)) ?
			"dark" : "light";

	c->parser = NULL;
	c->parse_completed = false;
	c->conversion_begun = false;
	c->document = NULL;
	c->quirks = DOM_DOCUMENT_QUIRKS_MODE_NONE;
	c->encoding = NULL;
	c->base_url = nsurl_ref(content_get_url(&c->base));
	c->base_target = NULL;
	c->aborted = false;
	c->refresh = false;
	c->reflowing = false;
	c->title = NULL;
	c->bctx = NULL;
	c->bctx_root = NULL;
	c->layout = NULL;
	c->background_colour = NS_TRANSPARENT;
	c->stylesheet_count = 0;
	c->script_stylesheet_count = 0;
	c->stylesheets = NULL;
	c->retired_sheet_count = 0;
	c->retired_sheets = NULL;
	c->retired_handle_count = 0;
	c->retired_handles = NULL;
	c->select_ctx = NULL;
	c->media.type = CSS_MEDIA_SCREEN;
	c->universal = NULL;
	c->num_objects = 0;
	c->object_list = NULL;
	c->forms = NULL;
	c->imagemaps = NULL;
	c->bw = NULL;
	c->frameset = NULL;
	c->iframe = NULL;
	c->page = NULL;
	c->font_func = guit->layout;
	c->drag_type = HTML_DRAG_NONE;
	c->drag_owner.no_owner = true;
	c->selection_type = HTML_SELECTION_NONE;
	c->selection_owner.none = true;
	c->focus_type = HTML_FOCUS_SELF;
	c->focus_owner.self = true;
	c->focus_node = NULL;
	c->scripts_count = 0;
	c->scripts = NULL;
	c->jsthread = NULL;

	c->enable_scripting = nsoption_bool(enable_js);
	/* Our own about: pages carry no script, yet with scripting on the
	 * first inserted element builds the whole JS realm (protorestore,
	 * polyfill, generics, prescript): 1.44 s of about:welcome's 1.3 s
	 * "Done" in the log, on a page of plain links (2026-09-27).
	 * about:blank and about:srcdoc stay scripted: the parent's scripts
	 * write into them. */
	{
		const char *u = nsurl_access(c->base_url);

		if (strncmp(u, "about:", 6) == 0 &&
		    strncmp(u + 6, "blank", 5) != 0 &&
		    strncmp(u + 6, "srcdoc", 6) != 0)
			c->enable_scripting = false;
	}
	c->base.active = 1; /* The html content itself is active */

	if (lwc_intern_string("*", SLEN("*"), &c->universal) != lwc_error_ok) {
		return NSERROR_NOMEM;
	}

	if (lwc_intern_string(prefer_color_mode, strlen(prefer_color_mode),
			&c->media.prefers_color_scheme) != lwc_error_ok) {
		lwc_string_unref(c->universal);
		c->universal = NULL;
		return NSERROR_NOMEM;
	}

	c->sel = selection_create((struct content *)c);

	nerror = http_parameter_list_find_item(params, corestring_lwc_charset, &charset);
	if (nerror == NSERROR_OK) {
		c->encoding = strdup(lwc_string_data(charset));

		lwc_string_unref(charset);

		if (c->encoding == NULL) {
			lwc_string_unref(c->universal);
			c->universal = NULL;
			lwc_string_unref(c->media.prefers_color_scheme);
			c->media.prefers_color_scheme = NULL;
			return NSERROR_NOMEM;

		}
		c->encoding_source = DOM_HUBBUB_ENCODING_SOURCE_HEADER;
	}

	/* Create the parser binding */
	parse_params.enc = c->encoding;
	parse_params.fix_enc = true;
	parse_params.enable_script = c->enable_scripting;
	parse_params.msg = NULL;
	parse_params.script = html_process_script;
	parse_params.ctx = c;
	parse_params.daf = html_dom_event_fetcher;

	error = dom_hubbub_parser_create(&parse_params,
					 &c->parser,
					 &c->document);
	if ((error != DOM_HUBBUB_OK) && (c->encoding != NULL)) {
		/* Ok, we don't support the declared encoding. Bailing out
		 * isn't exactly user-friendly, so fall back to autodetect */
		free(c->encoding);
		c->encoding = NULL;

		parse_params.enc = c->encoding;

		error = dom_hubbub_parser_create(&parse_params,
						 &c->parser,
						 &c->document);
	}
	if (error != DOM_HUBBUB_OK) {
		nsurl_unref(c->base_url);
		c->base_url = NULL;

		lwc_string_unref(c->universal);
		c->universal = NULL;
		lwc_string_unref(c->media.prefers_color_scheme);
		c->media.prefers_color_scheme = NULL;

		return libdom_hubbub_error_to_nserror(error);
	}

	err = dom_node_set_user_data(c->document,
				     corestring_dom___ns_key_html_content_data,
				     c, html_document_user_data_handler,
				     (void *) &old_node_data);
	if (err != DOM_NO_ERR) {
		dom_hubbub_parser_destroy(c->parser);
		c->parser = NULL;
		nsurl_unref(c->base_url);
		c->base_url = NULL;

		lwc_string_unref(c->universal);
		c->universal = NULL;
		lwc_string_unref(c->media.prefers_color_scheme);
		c->media.prefers_color_scheme = NULL;

		NSLOG(netsurf, INFO, "Unable to set user data.");
		return NSERROR_DOM;
	}

	assert(old_node_data == NULL);

	/* Tell libdom what this document's address is.
	 *
	 * Nothing ever did, so doc->uri kept the literal "about:blank" libdom
	 * initialises it to (libdom/src/core/document.c:128) -- on every page.
	 * That string IS document.baseURI, and it is also the base every
	 * JS-side URL decomposition resolves against: nsk_attr_url() in
	 * netsurf.bnd joins the href attribute onto dom_node_get_base(), which
	 * is this. So `a.href` came back as "about:/ua/notebooks/" and
	 * `a.hostname` as "" for every link on every page -- while layout and
	 * navigation were unaffected, because those resolve C-side against
	 * html_content::base_url and never ask libdom.
	 *
	 * base_url is the post-redirect content URL here. NetSurf 3.11 does
	 * not implement <base href> at all (no reference to the element
	 * anywhere in the html handler), so there is nothing later to keep
	 * this in step with. */
	{
		dom_string *uri = NULL;
		const char *addr = nsurl_access(c->base_url);

		if (addr != NULL &&
		    dom_string_create((const uint8_t *)addr, strlen(addr),
				      &uri) == DOM_NO_ERR) {
			dom_document_set_uri(c->document, uri);
			dom_string_unref(uri);
		}
	}

	return NSERROR_OK;

}

/**
 * Create a CONTENT_HTML.
 *
 * The content_html_data structure is initialized and the HTML parser is
 * created.
 */

/* Live html_content instances. The compiled-stylesheet cache reached 51MB
 * against a 10MB budget on ibm.com with exactly ONE unref across five
 * navigations: nothing can be evicted while a document still holds a
 * reference, so either documents outlive their navigation or something
 * else keeps them alive. This says which, before anything is guessed at. */
static unsigned nsk_html_live;
static unsigned nsk_html_made;

static void nsk_html_census(const char *what, void *p, const char *url)
{
	extern void nsk_log(const char *);
	char b[200];

	sprintf(b, "DOCLIFE %-7s ptr=%p live=%u made=%u %.90s\n", what, p,
		nsk_html_live, nsk_html_made, url != NULL ? url : "?");
	nsk_log(b);
}

static nserror
html_create(const content_handler *handler,
	    lwc_string *imime_type,
	    const http_parameter *params,
	    llcache_handle *llcache,
	    const char *fallback_charset,
	    bool quirks,
	    struct content **c)
{
	html_content *html;
	nserror error;

	html = calloc(1, sizeof(html_content));
	if (html == NULL)
		return NSERROR_NOMEM;

	error = content__init(&html->base, handler, imime_type, params,
			llcache, fallback_charset, quirks);
	if (error != NSERROR_OK) {
		free(html);
		return error;
	}

	error = html_create_html_data(html, params);
	if (error != NSERROR_OK) {
		content_broadcast_error(&html->base, error, NULL);
		free(html);
		return error;
	}
	html_persist_hold(html);

	nsk_html_live++;
	nsk_html_made++;
	nsk_html_census("create", html, nsurl_access(
		llcache_handle_get_url(llcache)));

	error = html_css_new_stylesheets(html);
	if (error != NSERROR_OK) {
		content_broadcast_error(&html->base, error, NULL);
		free(html);
		return error;
	}

	/* Start each document with an empty CSS custom-property palette so a
	 * previous page's (or another site's) theme colours don't leak in. */
	nscss_customprops_reset();
	nscss_atprop_reset();

	/* Disarm the click-armed DOM mutation trace (see nsk_dom_trace_node()
	 * in dom_event.c). Its budget exists to capture what a click does to
	 * the document it was clicked in -- but a click on a LINK arms it and
	 * then the navigation it starts burns the whole budget on the new
	 * page's own parse: board.kolibrios.org emitted 3014 `NSDBG submod=`
	 * lines, one flushed FAT16 write each, and cost 1.15s of a 4.9s load.
	 * Every measurement taken by clicking a link was inflated by it. A new
	 * document is a new subject, so it starts untraced; mutations within a
	 * page still log, which is what the trace was for. */
	{
		extern int nsk_dom_trace;

		nsk_dom_trace = 0;
	}

	*c = (struct content *) html;

	return NSERROR_OK;
}



static nserror
html_process_encoding_change(struct content *c,
			     const char *data,
			     unsigned int size)
{
	html_content *html = (html_content *) c;
	dom_hubbub_parser_params parse_params;
	dom_hubbub_error error;
	const char *encoding;
	const uint8_t *source_data;
	size_t source_size;
	dom_exception err;
	void *old_node_data;

	/* Retrieve new encoding */
	encoding = dom_hubbub_parser_get_encoding(html->parser,
						  &html->encoding_source);
	if (encoding == NULL) {
		return NSERROR_NOMEM;
	}

	if (html->encoding != NULL) {
		free(html->encoding);
		html->encoding = NULL;
	}

	html->encoding = strdup(encoding);
	if (html->encoding == NULL) {
		return NSERROR_NOMEM;
	}

	/* Destroy binding */
	dom_hubbub_parser_destroy(html->parser);
	html->parser = NULL;

	if (html->document != NULL) {
		dom_node_unref(html->document);
	}

	parse_params.enc = html->encoding;
	parse_params.fix_enc = true;
	parse_params.enable_script = html->enable_scripting;
	parse_params.msg = NULL;
	parse_params.script = html_process_script;
	parse_params.ctx = html;
	parse_params.daf = html_dom_event_fetcher;

	/* Create new binding, using the new encoding */
	error = dom_hubbub_parser_create(&parse_params,
					 &html->parser,
					 &html->document);
	if (error != DOM_HUBBUB_OK) {
		/* Ok, we don't support the declared encoding. Bailing out
		 * isn't exactly user-friendly, so fall back to Windows-1252 */
		free(html->encoding);
		html->encoding = strdup("Windows-1252");
		if (html->encoding == NULL) {
			return NSERROR_NOMEM;
		}
		parse_params.enc = html->encoding;

		error = dom_hubbub_parser_create(&parse_params,
						 &html->parser,
						 &html->document);

		if (error != DOM_HUBBUB_OK) {
			return libdom_hubbub_error_to_nserror(error);
		}

	}

	/* The document is a NEW node: the old one was unref'd above and the
	 * second dom_hubbub_parser_create() made another. Everything that
	 * finds the html_content from a DOM node does it through this user
	 * data (nsk_node_content(), html_content_from_node(), the readyState
	 * getter), so leaving it unset makes the whole document anonymous:
	 * html_kos_flush_reconvert(NULL) is a no-op, which means every
	 * getBoundingClientRect() and offset* read on the page answers from
	 * the layout as it was BEFORE the script's own mutation, for ever.
	 *
	 * cnn.com is one such page -- it declares its charset far enough in
	 * to force this re-parse -- and its header-fit loop
	 * `for (; left > max;) { hideOneMore(); left = measure(); }` then
	 * cannot terminate, because `left` never changes. Two 120 s watchdog
	 * kills per load came from this one missing line. */
	err = dom_node_set_user_data(html->document,
				     corestring_dom___ns_key_html_content_data,
				     html, html_document_user_data_handler,
				     (void *) &old_node_data);
	if (err != DOM_NO_ERR) {
		return NSERROR_NOMEM;
	}

	source_data = content__get_source_data(c, &source_size);

	/* Reprocess all the data.  This is safe because
	 * the encoding is now specified at parser start which means
	 * it cannot be changed again.
	 */
	/* The whole document again, node by node: the same hold as the
	 * ordinary feed, or cnn.com (a charset re-parse) pays the observer
	 * callback per node on the second pass having just been spared it
	 * on the first. */
	js_parse_hold(1);
	error = dom_hubbub_parser_parse_chunk(html->parser,
					      source_data,
					      source_size);
	js_parse_hold(-1);
	js_drain_jobs(html->jsthread);

	return libdom_hubbub_error_to_nserror(error);
}


/**
 * Process data for CONTENT_HTML.
 */

static bool html_process_data_inner(struct content *c, const char *data,
		unsigned int size);

static bool
html_process_data(struct content *c, const char *data, unsigned int size)
{
	uint64_t t0 = nsk_prof_begin();
	int nsk_ph = nsk_load_enter(NSK_LOAD_HTML);
	bool r = html_process_data_inner(c, data, size);
	nsk_load_leave(nsk_ph);
	nsk_prof_end(NSK_PROF_PARSE, t0);
	nsk_activity("Parsing HTML");
	return r;
}

/**
 * Hold source bytes back until the outermost parse returns.
 */
static bool html_parse_defer(html_content *html, const char *data,
		unsigned int size)
{
	if (html->parse_deferred_len + size > html->parse_deferred_alloc) {
		size_t want = (html->parse_deferred_len + size) * 2;
		char *buf = realloc(html->parse_deferred, want);

		if (buf == NULL)
			return false;

		html->parse_deferred = buf;
		html->parse_deferred_alloc = want;
	}

	memcpy(html->parse_deferred + html->parse_deferred_len, data, size);
	html->parse_deferred_len += size;

	NSLOG(netsurf, INFO,
	      "Deferred %u bytes from a re-entrant parse (%p)", size, html);

	return true;
}

static bool html_process_data_inner(struct content *c, const char *data,
		unsigned int size)
{
	html_content *html = (html_content *) c;
	dom_hubbub_error dom_ret;
	nserror err = NSERROR_OK; /* assume its all going to be ok */

	/* Re-entrant feed: a synchronous script is running and the tokeniser
	 * is parked mid-<script>. Parsing now would splice the rest of the
	 * document into that script element's text -- the "ветка" game lost
	 * everything after its first inline script that way, and the text it
	 * did get was then compiled as JS ("unexpected token '<'"). Stash the
	 * bytes; the outer call drains them. */
	if (html->parse_in_progress) {
		return html_parse_defer(html, data, size);
	}

	
	html->parse_in_progress = true;
	js_parse_hold(1);

	dom_ret = dom_hubbub_parser_parse_chunk(html->parser,
					      (const uint8_t *) data,
					      size);

	/* Drain anything a nested script fed us while we were inside. A
	 * PAUSED return is routine (the tokeniser stopped on a script), and
	 * the held-back bytes must still go in, in order, before any later
	 * chunk from the fetcher. */
	while (html->parse_deferred_len > 0 &&
	       (dom_ret == DOM_HUBBUB_OK ||
		dom_ret == DOM_HUBBUB_HUBBUB_ERR_PAUSED)) {
		char *buf = html->parse_deferred;
		size_t len = html->parse_deferred_len;

		html->parse_deferred = NULL;
		html->parse_deferred_len = 0;
		html->parse_deferred_alloc = 0;

		dom_ret = dom_hubbub_parser_parse_chunk(html->parser,
						(const uint8_t *) buf, len);
		free(buf);
	}

	if (html->parse_deferred_len > 0) {
		/* The parse is failing; the held bytes have nowhere to go. */
		free(html->parse_deferred);
		html->parse_deferred = NULL;
		html->parse_deferred_len = 0;
		html->parse_deferred_alloc = 0;
	}

	html->parse_in_progress = false;
	/* The parser's own microtask checkpoint: see js_parse_hold(). Before
	 * the deferred completion below, so DOMContentLoaded's handlers see
	 * the observer records their page queued during the parse. */
	js_parse_hold(-1);
	js_drain_jobs(html->jsthread);

	/* A completion that arrived while we were inside the tokeniser. */
	if (html->parse_complete_deferred) {
		html->parse_complete_deferred = false;
		html_begin_conversion(html);
	}

	err = libdom_hubbub_error_to_nserror(dom_ret);

	/* deal with encoding change */
	if (err == NSERROR_ENCODING_CHANGE) {
		 err = html_process_encoding_change(c, data, size);
	}

	/* broadcast the error if necessary */
	if (err != NSERROR_OK) {
		content_broadcast_error(c, err, NULL);
		return false;
	}

	return true;
}


/**
 * Convert a CONTENT_HTML for display.
 *
 * The following steps are carried out in order:
 *
 *  - parsing to an XML tree is completed
 *  - stylesheets are fetched
 *  - the XML tree is converted to a box tree and object fetches are started
 *
 * On exit, the content status will be either CONTENT_STATUS_DONE if the
 * document is completely loaded or CONTENT_STATUS_READY if objects are still
 * being fetched.
 */

static bool html_convert(struct content *c)
{
	html_content *htmlc = (html_content *) c;
	dom_exception exc; /* returned by libdom functions */

	/* The quirk check and associated stylesheet fetch is "safe"
	 * once the root node has been inserted into the document
	 * which must have happened by this point in the parse.
	 *
	 * faliure to retrive the quirk mode or to start the
	 * stylesheet fetch is non fatal as this "only" affects the
	 * render and it would annoy the user to fail the entire
	 * render for want of a quirks stylesheet.
	 */
	exc = dom_document_get_quirks_mode(htmlc->document, &htmlc->quirks);
	if (exc == DOM_NO_ERR) {
		html_css_quirks_stylesheets(htmlc);
		NSLOG(netsurf, INFO, "quirks set to %d", htmlc->quirks);
	}

	htmlc->base.active--; /* the html fetch is no longer active */
	NSLOG(netsurf, INFO, "%d fetches active (%p)", htmlc->base.active, c);

	/* The parse cannot be completed here because it may be paused
	 * untill all the resources being fetched have completed.
	 */

	/* if there are no active fetches in progress no scripts are
	 * being fetched or they completed already.
	 */
	if (html_can_begin_conversion(htmlc)) {
		return html_begin_conversion(htmlc);
	}
	return true;
}

/* Name everything base.active is still owed by.
 *
 * base.active is a bare counter, so "2 fetches outstanding" does not say
 * which two. This walks the lists that feed it -- stylesheets, scripts,
 * modules, objects -- and names them. Shared by the two places that need to
 * ask: CONVWAIT (before the first conversion) and THROBDEBT (after it, from
 * the throbber tick).
 */
static void html__debt_line(html_content *htmlc, const char *tag)
{
	extern void nsk_log(const char *);
	struct content_html_object *o;
	char b[460];
	size_t n;
	unsigned int i, nmod = 0, nsheet = 0, nscript = 0, nobj = 0;

	/* Sheets still fetching, and sheets a script has left marked
	 * modified -- the second is the one that stalls indefinitely, because
	 * the flag is cleared by a scheduled callback that a long-running
	 * script never lets run. */
	for (i = 0; i != htmlc->stylesheet_count; i++) {
		struct html_stylesheet *sh = &htmlc->stylesheets[i];

		if (sh->modified) {
			nmod++;
		}
		if (sh->sheet != NULL &&
		    content_get_status(sh->sheet) != CONTENT_STATUS_DONE) {
			nsheet++;
		}
	}
	for (i = 0; i != htmlc->scripts_count; i++) {
		struct html_script *sc = &htmlc->scripts[i];

		if (sc->type != HTML_SCRIPT_INLINE &&
		    sc->data.handle != NULL &&
		    content_get_status(sc->data.handle) !=
				CONTENT_STATUS_DONE) {
			nscript++;
		}
	}
	/* Only the objects that hold a charge can hold the tally up; an
	 * unboxed (script-owned) image never took one. */
	for (o = htmlc->object_list; o != NULL; o = o->next) {
		if (o->active_counted) {
			nobj++;
		}
	}

	n = snprintf(b, sizeof(b),
		     "%s active=%d status=%d parsed=%d inparse=%d "
		     "sheets=%u(fetching=%u modified=%u) scripts=%u"
		     "(fetching=%u) mods_pending=%u objects=%u(charged=%u)",
		     tag, htmlc->base.active, (int) htmlc->base.status,
		     (int) htmlc->parse_completed,
		     (int) htmlc->parse_in_progress,
		     htmlc->stylesheet_count, nsheet, nmod,
		     htmlc->scripts_count, nscript, htmlc->modules_pending,
		     htmlc->num_objects, nobj);

	/* Name the culprits: a count alone does not say which slot, and the
	 * slot number is what the CSSDONE/RESSHEET lines are keyed on. */
	for (i = 0; i != htmlc->stylesheet_count && n < sizeof(b) - 24; i++) {
		struct html_stylesheet *sh = &htmlc->stylesheets[i];
		const char *why = NULL;

		if (sh->modified) {
			why = "mod";
		} else if (sh->sheet != NULL &&
			   content_get_status(sh->sheet) !=
					CONTENT_STATUS_DONE) {
			why = "fetch";
		}
		if (why != NULL) {
			n += snprintf(b + n, sizeof(b) - n, " css%u:%s",
				      i, why);
		}
	}
	for (i = 0; i != htmlc->scripts_count && n < sizeof(b) - 24; i++) {
		struct html_script *sc = &htmlc->scripts[i];

		if (sc->type != HTML_SCRIPT_INLINE &&
		    sc->data.handle != NULL &&
		    content_get_status(sc->data.handle) !=
				CONTENT_STATUS_DONE) {
			n += snprintf(b + n, sizeof(b) - n, " js%u:t%d", i,
				      (int) sc->type);
		}
	}
	for (o = htmlc->object_list; o != NULL && n < sizeof(b) - 44; o = o->next) {
		if (o->active_counted) {
			n += snprintf(b + n, sizeof(b) - n, " obj:%.36s",
				      o->url != NULL ?
					nsurl_access(o->url) : "?");
		}
	}
	if (n < sizeof(b) - 2) {
		b[n] = '\n';
		b[n + 1] = '\0';
	} else {
		b[sizeof(b) - 2] = '\n';
		b[sizeof(b) - 1] = '\0';
	}
	nsk_log(b);
}

/* CONVWAIT: why the first conversion has not started.
 *
 * A document that never converts has no box tree, so nothing is laid out and
 * nothing is painted -- the window stays white for as long as the page lives.
 * 23 of the 152 sites in the 2026-09-04 sweep ended that way, soundcloud.com
 * among them, and the only trace was an absence: no REFORMAT line anywhere in
 * the log.
 *
 * Throttled to one line per 500 ms and 30 lines a document: this is on the
 * path of every stylesheet and script completion.
 */
static void nsk_convwait(html_content *htmlc)
{
	static uint64_t last;
	static unsigned budget = 30;
	uint64_t now = 0;

	if (budget == 0) {
		return;
	}
	(void) nsu_getmonotonic_ms(&now);
	if (last != 0 && now - last < 500) {
		return;
	}
	last = now;
	budget--;

	html__debt_line(htmlc, "CONVWAIT");
}

/* Exported interface documented in html/html.h */
void html_log_debt(struct content *c)
{
	if (!html_content_is_html(c)) {
		return;
	}

	html__debt_line((html_content *) c, "THROBDEBT");
}

/* Exported interface documented in html_internal.h */
bool html_can_begin_conversion(html_content *htmlc)
{
	unsigned int i;

	/* Cannot begin conversion if we're still fetching stuff */
	if (htmlc->base.active != 0) {
		nsk_convwait(htmlc);
		return false;
	}

	for (i = 0; i != htmlc->stylesheet_count; i++) {
		/* Cannot begin conversion if the stylesheets are modified */
		if (htmlc->stylesheets[i].modified) {
			nsk_convwait(htmlc);
			return false;
		}
	}

	/* All is good, begin */
	return true;
}

static bool html_begin_conversion_inner(html_content *htmlc);

bool
html_begin_conversion(html_content *htmlc)
{
	/* _once: a paused parse makes this re-enter itself (completed ->
	 * sync script -> called again from the script's callback). */
	uint64_t t0 = nsk_prof_begin_once(NSK_PROF_BEGIN_CONV);
	bool r = html_begin_conversion_inner(htmlc);

	nsk_prof_end_once(NSK_PROF_BEGIN_CONV, t0);
	return r;
}

static bool
html_begin_conversion_inner(html_content *htmlc)
{
	dom_node *html;
	nserror ns_error;
	struct form *f;
	dom_exception exc; /* returned by libdom functions */
	dom_string *node_name = NULL;
	dom_hubbub_error error;

	/* The act of completing the parse can result in additional data
	 * being flushed through the parser. This may result in new style or
	 * script nodes, upon which the conversion depends. Thus, once we
	 * have completed the parse, we must check again to see if we can
	 * begin the conversion. If we can't, we must stop and wait for the
	 * new styles/scripts to be processed. Once they have been processed,
	 * we will be called again to begin the conversion for real. Thus,
	 * we must also ensure that we don't attempt to complete the parse
	 * multiple times, so store a flag to indicate that parsing is
	 * complete to avoid repeating the completion pointlessly.
	 */
	if (htmlc->parse_completed == false) {
		uint64_t nsk_t0;

		/* Same re-entrancy trap as html_process_data_inner: this is
		 * reachable from inside a synchronous script (a stylesheet
		 * completing under fetch_sync_poll calls back here), and
		 * completing the parse from underneath the tokeniser would
		 * splice the document tail into the running <script>. Note it
		 * and let the outer parse retry once it unwinds. */
		
		if (htmlc->parse_in_progress) {
			NSLOG(netsurf, WARNING,
			      "Deferring parse completion, re-entrant (%p)",
			      htmlc);
			htmlc->parse_complete_deferred = true;
			return true;
		}

		NSLOG(netsurf, INFO, "Completing parse (%p)", htmlc);
		/* complete parsing -- this flushes whatever HTML the
		 * tokeniser held back behind the last <script>, which for a
		 * script at the top of <body> is most of the document. */
		nsk_t0 = nsk_prof_begin_once(NSK_PROF_PARSE_FINISH);
		htmlc->parse_in_progress = true;
		js_parse_hold(1);
		error = dom_hubbub_parser_completed(htmlc->parser);
		js_parse_hold(-1);
		htmlc->parse_in_progress = false;
		js_drain_jobs(htmlc->jsthread);
		nsk_prof_end_once(NSK_PROF_PARSE_FINISH, nsk_t0);
		if (htmlc->parse_deferred != NULL) {
			/* Nothing can consume these: the tokeniser is shut.
			 * The fetch is complete by the time we get here, so
			 * this only ever holds a re-entrant scrap. */
			NSLOG(netsurf, INFO,
			      "Dropping %u deferred bytes at parse "
			      "completion (%p)",
			      (unsigned) htmlc->parse_deferred_len, htmlc);
			free(htmlc->parse_deferred);
			htmlc->parse_deferred = NULL;
			htmlc->parse_deferred_len = 0;
			htmlc->parse_deferred_alloc = 0;
		}
		if (error == DOM_HUBBUB_HUBBUB_ERR_PAUSED) {
			/* The act of completing the parse failed because we've
			 * encountered a sync script which needs to run.
			 *
			 * base.active is NOT a usable test for "somebody will
			 * come back to us": convert_script_sync_cb decrements
			 * it BEFORE it executes the script, so while a sync
			 * script runs the count can already be 0. If that
			 * script's own execution completes a stylesheet fetch
			 * (llcache catches up re-entrantly inside JSEXEC), the
			 * CSS callback calls us here with the parser still
			 * paused and active == 0 -- git.kolibrios.org does
			 * exactly this via assets/js/iife.*.js. Falling through
			 * to the failure branch below then broadcast an ERROR
			 * carrying NSERROR_OK (PAUSED maps to OK in
			 * libdom_hubbub_error_to_nserror), and
			 * browser_window__handle_error asserts on it -- the
			 * browser died on a page that had nothing wrong with
			 * it. Whoever unpauses the parser (script.c) calls
			 * html_can_begin_conversion()/html_begin_conversion()
			 * afterwards, so returning true here cannot stall. */
			NSLOG(netsurf, INFO, "Completing parse brought synchronous JS to light, cannot complete yet");
			return true;
		}
		if (error != DOM_HUBBUB_OK) {
			nserror parse_err = libdom_hubbub_error_to_nserror(error);

			NSLOG(netsurf, INFO, "Parsing failed");

			/* Never broadcast a "failure" of NSERROR_OK: the
			 * receiver asserts on it. Any hubbub status that maps
			 * to OK means nothing actually went wrong. */
			if (parse_err == NSERROR_OK) {
				return true;
			}

			content_broadcast_error(&htmlc->base, parse_err, NULL);

			return false;
		}
		htmlc->parse_completed = true;
	}

	if (html_can_begin_conversion(htmlc) == false) {
		NSLOG(netsurf, INFO, "Can't begin conversion (%p)", htmlc);
		/* We can't proceed (see commentary above) */
		return true;
	}

	/* Give up processing if we've been aborted */
	if (htmlc->aborted) {
		NSLOG(netsurf, INFO, "Conversion aborted (%p) (active: %u)",
		      htmlc, htmlc->base.active);
		content_set_error(&htmlc->base);
		content_broadcast_error(&htmlc->base, NSERROR_STOPPED, NULL);
		return false;
	}

	/* Conversion begins proper at this point */
	htmlc->conversion_begun = true;

	/* complete script execution, including deferred scripts */
	html_script_exec(htmlc, true);

	/* Fire a simple event that bubbles named DOMContentLoaded at the
	 * Document.
	 *
	 * Order matters and is why this sits here rather than anywhere
	 * later: deferred scripts have just run, so a script that registers
	 * a DOMContentLoaded listener (the overwhelmingly common way page
	 * code waits for the DOM) is already listening.  Fire it before the
	 * deferred scripts and every such listener is silently dropped.
	 */
	if (htmlc->document != NULL && htmlc->jsdcl_fired == false) {
		dom_event *evt = NULL;

		htmlc->jsdcl_fired = true;

		/* What document.readyState answers from inside the listeners:
		 * the getter reads the html_content off the document's user
		 * data, so log the fields it keys on and whether the lookup
		 * lands back here. A listener that saw "loading" during this
		 * very event re-armed itself on find-searcher.com. */
		{
			extern void nsk_log(const char *);
			html_content *ud = NULL;
			char b[160];

			if (dom_node_get_user_data(htmlc->document,
					corestring_dom___ns_key_html_content_data,
					&ud) != DOM_NO_ERR)
				ud = NULL;
			snprintf(b, sizeof(b),
				 "DCL fire status=%d parsed=%d ud=%s\n",
				 (int)htmlc->base.status,
				 htmlc->parse_completed ? 1 : 0,
				 ud == htmlc ? "self" : ud == NULL ? "NULL" : "other");
			nsk_log(b);
		}

		/* Not fire_generic_dom_event(): Window is not a dom node, so
		 * libdom propagation stops at the document and a listener
		 * added with window.addEventListener("DOMContentLoaded", ...)
		 * -- which the spec DOES deliver to, the event bubbling from
		 * the document to the window -- never runs. The mouse and
		 * keyboard paths already forward to the window for the same
		 * reason; this one did not.
		 *
		 * seznam.cz's boot is exactly that listener: client-init.js
		 * registers it on window, and only from inside it does it call
		 * HP.main() to hydrate. Nothing ran, no error was raised, and
		 * everything downstream stalled behind it -- the search tabs
		 * had no handlers, the page never called login.cfg(), so
		 * login.js never synced and cwl.js timed out waiting for it.
		 */
		if (dom_event_create(&evt) == DOM_NO_ERR) {
			if (dom_event_init(evt,
					corestring_dom_domcontentloaded,
					true, false) == DOM_NO_ERR) {
				/* ...and on to the window listeners, by way
				 * of the default-action hook (dom_event.c). */
				fire_dom_event(evt,
					(dom_node *)htmlc->document);
			}
			dom_event_unref(evt);
		}
	}

	/* get encoding */
	if (htmlc->encoding == NULL) {
		const char *encoding;

		encoding = dom_hubbub_parser_get_encoding(htmlc->parser,
					&htmlc->encoding_source);
		if (encoding == NULL) {
			content_broadcast_error(&htmlc->base,
						NSERROR_NOMEM,
						NULL);
			return false;
		}

		htmlc->encoding = strdup(encoding);
		if (htmlc->encoding == NULL) {
			content_broadcast_error(&htmlc->base,
						NSERROR_NOMEM,
						NULL);
			return false;
		}
	}

	/* locate root element and ensure it is html */
	exc = dom_document_get_document_element(htmlc->document, (void *) &html);
	if ((exc != DOM_NO_ERR) || (html == NULL)) {
		NSLOG(netsurf, INFO, "error retrieving html element from dom");
		content_broadcast_error(&htmlc->base, NSERROR_DOM, NULL);
		return false;
	}

	exc = dom_node_get_node_name(html, &node_name);
	if ((exc != DOM_NO_ERR) ||
	    (node_name == NULL) ||
	    (!dom_string_caseless_lwc_isequal(node_name,
			corestring_lwc_html))) {
		NSLOG(netsurf, INFO, "root element not html");
		content_broadcast_error(&htmlc->base, NSERROR_DOM, NULL);
		dom_node_unref(html);
		return false;
	}
	dom_string_unref(node_name);

	/* Retrieve forms from parser */
	htmlc->forms = html_forms_get_forms(htmlc->encoding,
			(dom_html_document *) htmlc->document);
	for (f = htmlc->forms; f != NULL; f = f->prev) {
		nsurl *action;

		/* Make all actions absolute */
		if (f->action == NULL || f->action[0] == '\0') {
			/* HTML5 4.10.22.3 step 9 */
			nsurl *doc_addr = content_get_url(&htmlc->base);
			ns_error = nsurl_join(htmlc->base_url,
					      nsurl_access(doc_addr),
					      &action);
		} else {
			ns_error = nsurl_join(htmlc->base_url,
					      f->action,
					      &action);
		}

		if (ns_error != NSERROR_OK) {
			content_broadcast_error(&htmlc->base, ns_error, NULL);

			dom_node_unref(html);
			return false;
		}

		free(f->action);
		f->action = strdup(nsurl_access(action));
		nsurl_unref(action);
		if (f->action == NULL) {
			content_broadcast_error(&htmlc->base,
						NSERROR_NOMEM,
						NULL);

			dom_node_unref(html);
			return false;
		}

		/* Ensure each form has a document encoding */
		if (f->document_charset == NULL) {
			f->document_charset = strdup(htmlc->encoding);
			if (f->document_charset == NULL) {
				content_broadcast_error(&htmlc->base,
							NSERROR_NOMEM,
							NULL);
				dom_node_unref(html);
				return false;
			}
		}
	}

	dom_node_unref(html);

	if (htmlc->base.active == 0) {
		html_finish_conversion(htmlc);
	}

	return true;
}


/**
 * Stop loading a CONTENT_HTML.
 *
 * called when the content is aborted. This must clean up any state
 * created during the fetch.
 */

static void html_stop(struct content *c)
{
	html_content *htmlc = (html_content *) c;

	switch (c->status) {
	case CONTENT_STATUS_LOADING:
		/* Still loading; simply flag that we've been aborted
		 * html_convert/html_finish_conversion will do the rest */
		htmlc->aborted = true;
		if (htmlc->jsthread != NULL) {
			/* Close the JS thread to cancel out any callbacks */
			js_closethread(htmlc->jsthread);
		}
		break;

	case CONTENT_STATUS_READY:
		html_object_abort_objects(htmlc);

		/* If there are no further active fetches and we're still
		 * in the READY state, transition to the DONE state. */
		if (c->status == CONTENT_STATUS_READY && c->active == 0) {
			content_set_done(c);
		}
		html_persist_release(htmlc);

		break;

	case CONTENT_STATUS_DONE:
		/* Nothing to do */
		break;

	default:
		NSLOG(netsurf, INFO, "Unexpected status %d (%p)", c->status,
		      c);
		assert(0);
	}
}


/**
 * Reformat a CONTENT_HTML to a new width.
 */

/* Zone profiler (ColibriOS frontend); the wrapper keeps the measured body
 * untouched, whatever its return paths. */
static void html_reformat_inner(struct content *c, int width, int height);

/**
 * Re-run the page's own measurement after the first layout.
 *
 * `resize` is what code that depends on viewport-relative geometry already
 * listens to, and firing it is the smallest thing that makes such a page
 * recompute. Only pages that actually measured too early get it.
 */
static void html_kos_remeasure_cb(void *pw)
{
	html_content *htmlc = pw;

	{ extern void nsk_log(const char *);
	  nsk_log("PREMEASURE re-firing resize after first layout\n"); }

	html_fire_resize_event(&htmlc->base);
}

static void html_reformat(struct content *c, int width, int height)
{
	uint64_t t0 = nsk_prof_begin();
	int nsk_ph = nsk_load_enter(NSK_LOAD_LAYOUT);
	html_reformat_inner(c, width, height);
	nsk_load_leave(nsk_ph);
	nsk_prof_end(NSK_PROF_LAYOUT, t0);
	nsk_activity("Laying out page");

	/* The caret an editable region owns is hidden by the reformat message
	 * this call is about to raise; put it back once that has happened,
	 * at wherever its DOM position has just been laid out. */
	guit->misc->schedule(0, html_refresh_edit_caret, c);

	/* Focus fixup runs off a fresh layout, and scheduled rather than
	 * called: the blur it may fire runs JS, which cannot re-enter from
	 * a reformat's tail. Repeat schedules coalesce on (cb, ctx). */
	guit->misc->schedule(0, html_focus_fixup_cb, c);
}

/* Wall clock of the reformat in progress, for the REFORMAT done line:
 * a popover toggle forces one over an 11495px document. */
static uint64_t nsk_reformat_t0;

static void html_reformat_inner(struct content *c, int width, int height)
{
	nsu_getmonotonic_ms(&nsk_reformat_t0);
	html_content *htmlc = (html_content *) c;
	struct box *layout;
	uint64_t ms_before;
	uint64_t ms_after;
	uint64_t ms_interval;

	nsu_getmonotonic_ms(&ms_before);

	/* Re-measure the viewport. It used to be read once, at the end of
	 * conversion, which is right for the window -- a window resize goes
	 * through browser_window_reformat and the whole content is rebuilt --
	 * but wrong for an IFRAME: its size is decided by the parent's box
	 * tree, so a script that resizes the frame changes this content's
	 * viewport without anything here noticing. Every @media query and
	 * every vw/vh inside such a frame kept answering for the size the
	 * frame had when it first loaded (Acid3 test 46 sets the helper frame
	 * to 100x100 and asks it which media queries now match).
	 *
	 * A change also invalidates the selection results, which only a
	 * re-box can redo; html_get_dimensions() has already dropped the
	 * style cache, so the re-box picks the new answers up. Scheduled, not
	 * run here: a reformat must not rebuild the tree it is laying out. */
	if (html_get_dimensions(htmlc)) {
		html_kos_schedule_style_reconvert(htmlc);
	}

	htmlc->reflowing = true;

	/* DIAGNOSTIC (apple.com 2026-09-09): every layout of a document that
	 * has not reached DONE, with the dimensions it was given -- the
	 * provisional branch in html_kos_reconvert_done() hands over
	 * available_width/height, and a 0 there is a 0 for every vh unit
	 * and every fixed box on the page. */
	if (c->status != CONTENT_STATUS_DONE) {
		extern void nsk_log(const char *);
		static int budget = 200;

		if (budget > 0) {
			char b[128];

			budget--;
			snprintf(b, sizeof(b),
				 "REFORMAT w=%d h=%d status=%d avail=%dx%d "
				 "prov=%d\n",
				 width, height, (int) c->status,
				 c->available_width, c->available_height,
				 (int) htmlc->kos_provisional_layout);
			nsk_log(b);
		}
	}

	htmlc->unit_len_ctx.viewport_width = css_unit_device2css_px(
			INTTOFIX(width), htmlc->unit_len_ctx.device_dpi);
	htmlc->unit_len_ctx.viewport_height = css_unit_device2css_px(
			INTTOFIX(height), htmlc->unit_len_ctx.device_dpi);
	html_set_root_style(htmlc, htmlc->layout->style);

	layout_document(htmlc, width, height);
	layout = htmlc->layout;

	/* width and height are at least margin box of document */
	c->width = layout->x + layout->padding[LEFT] + layout->width +
		layout->padding[RIGHT] + layout->border[RIGHT].width +
		layout->margin[RIGHT];
	c->height = layout->y + layout->padding[TOP] + layout->height +
		layout->padding[BOTTOM] + layout->border[BOTTOM].width +
		layout->margin[BOTTOM];

	/* If boxes overflow the right or bottom edge, expand the document to
	 * contain them so they can be scrolled to -- UNLESS the page suppresses
	 * scrolling on that axis via overflow:hidden on the root (html) or body.
	 *
	 * box_used_overflow_x/y() force the root boxes to overflow:visible (the
	 * root's overflow normally becomes the viewport scrollbar), which means a
	 * `body { overflow-x: hidden }` -- the standard guard sites use against
	 * accidental horizontal scroll -- is ignored, and a single mis-laid
	 * nowrap/flex row (abcnews) inflates descendant_x1 to ~11678px, blowing
	 * the canvas up and scattering the visible page into a tiny corner. Per
	 * CSS the root element's overflow propagates to the viewport (and body's
	 * applies when html's is visible); honour it here so the extent stays
	 * clamped to the laid-out (viewport-fitted) size. */
	{
		struct box *body = (layout != NULL) ? layout->children : NULL;
		enum css_overflow_e ox = CSS_OVERFLOW_VISIBLE;
		enum css_overflow_e oy = CSS_OVERFLOW_VISIBLE;
		if (layout != NULL && layout->style != NULL) {
			ox = css_computed_overflow_x(layout->style);
			oy = css_computed_overflow_y(layout->style);
		}
		if (ox == CSS_OVERFLOW_VISIBLE && body != NULL && body->style != NULL)
			ox = css_computed_overflow_x(body->style);
		if (oy == CSS_OVERFLOW_VISIBLE && body != NULL && body->style != NULL)
			oy = css_computed_overflow_y(body->style);

		/* scroll_x1/y1, not descendant_x1/y1: position:fixed boxes are
		 * anchored to the viewport and make no scrollable overflow. */
		if (ox != CSS_OVERFLOW_HIDDEN && ox != CSS_OVERFLOW_CLIP) {
			if (c->width < layout->x + layout->scroll_x1)
				c->width = layout->x + layout->scroll_x1;
		}
		if (oy != CSS_OVERFLOW_HIDDEN && oy != CSS_OVERFLOW_CLIP) {
			if (c->height < layout->y + layout->scroll_y1)
				c->height = layout->y + layout->scroll_y1;
		}
	}

	selection_reinit(htmlc->sel);

	/* Diagnostic: when the laid-out content is much wider than the
	 * viewport, walk the box tree with ACCUMULATED coordinates and name the
	 * boxes that stick out far to the right -- wide boxes AND narrow boxes
	 * positioned at huge x (the earlier width-only walk missed those:
	 * abcnews' 11678px extent had no box wider than 1.5 viewports).
	 *
	 * A *small* overflow (a few px past the viewport, enough to raise the
	 * horizontal scrollbar) has a different signature -- one box sticking
	 * out by a pixel or two -- so below 2x use a plain "past the right
	 * edge" test instead of the far-right heuristics. */
	if (c->width > width && layout != NULL) {
		extern void nsk_log(const char *);
		const bool narrow = (c->width <= width * 2);
		struct {
			struct box *b;   /* next sibling to visit */
			int ox, oy;      /* accumulated parent offset */
		} stk[48];
		/* Per process, not per reflow: at 400 lines a reflow,
		 * samsung.com's 69 reflows wrote 27 602 WIDE lines -- 2.7 MB
		 * of a 3.4 MB log, each line a get_node_name() and a class
		 * read, synchronously into FAT16 mid-load (2026-09-06). The
		 * first few reflows say everything the tag can say. */
		int sp = 0;
		static int budget = 1200;
		stk[0].b = layout; stk[0].ox = 0; stk[0].oy = 0;
		sp = 1;
		while (sp > 0 && budget > 0) {
			struct box *b = stk[sp - 1].b;
			int ox = stk[sp - 1].ox, oy = stk[sp - 1].oy;
			if (b == NULL) { sp--; continue; }
			stk[sp - 1].b = b->next;
			{
				int ax = ox + b->x;
				/* For a small overflow the culprit's own
				 * content width often still fits (a 100%-wide
				 * box plus a 1px border): the extent comes
				 * from descendant_x1, which is the border-edge
				 * bbox relative to the box, and that is what
				 * c->width is built from. Test that, so the
				 * whole ancestor chain down to the offending
				 * box is named. */
				if (narrow ?
				    (ax + b->descendant_x1 >= c->width) :
				    (b->width > width * 3 / 2 ||
				     ax + b->width > width * 2 ||
				     ax > width * 2)) {
					char cls[40] = "";
					char tag[24] = "";
					char lb[200];
					if (b->node != NULL) {
						dom_string *v = NULL;
						if (dom_node_get_node_name(
							b->node, &v) ==
						    DOM_NO_ERR && v != NULL) {
							size_t n = dom_string_byte_length(v);
							if (n > sizeof(tag) - 1)
								n = sizeof(tag) - 1;
							memcpy(tag, dom_string_data(v), n);
							tag[n] = '\0';
							dom_string_unref(v);
							v = NULL;
						}
						if (dom_element_get_attribute(
							(struct dom_element *)b->node,
							corestring_dom_class,
							&v) == DOM_NO_ERR &&
						    v != NULL) {
							size_t n = dom_string_byte_length(v);
							if (n > sizeof(cls) - 1)
								n = sizeof(cls) - 1;
							memcpy(cls, dom_string_data(v), n);
							cls[n] = '\0';
							dom_string_unref(v);
						}
					}
					snprintf(lb, sizeof(lb),
						"WIDE t=%d <%s> ax=%d w=%d h=%d dx1=%d pr=%d br=%d mr=%d cls=%s\n",
						(int)b->type, tag, ax, b->width,
						b->height, b->descendant_x1,
						b->padding[RIGHT],
						b->border[RIGHT].width,
						b->margin[RIGHT], cls);
					nsk_log(lb);
					budget--;
				}
				if (b->children != NULL && sp < 48) {
					stk[sp].b = b->children;
					stk[sp].ox = ax;
					stk[sp].oy = oy + b->y;
					sp++;
				}
			}
		}
	}

	htmlc->reflowing = false;
	htmlc->had_initial_layout = true;

	/* TEMPORARY (parse-time cascade survey, 2026-08-26): one line per
	 * DOCUMENT (iframes included), at the moment the first layout closes
	 * the parse-time window. style/empty: computed-style reads made while
	 * parsing, and how many were answered from a cascade with no sheets in
	 * it at all. var/varempty: the same for custom-property reads, the
	 * design-system idiom. geo/synth: geometry reads with no box, and how
	 * many nsk_parse_time_style_rect() could still answer. */
	if (htmlc->kos_ever_had_layout == false) {
		extern void nsk_log(const char *);
		extern void nsk_survey_log(const char *);
		const char *u = nsurl_access(llcache_handle_get_url(
					htmlc->base.llcache));
		char b[260];

		snprintf(b, sizeof(b),
			 "PARSECSS style=%u empty=%u var=%u varempty=%u "
			 "geo=%u synth=%u sheets=%u %.120s\n",
			 htmlc->kos_pt_style_reads, htmlc->kos_pt_style_empty,
			 htmlc->kos_pt_var_reads, htmlc->kos_pt_var_empty,
			 htmlc->kos_pt_geo_reads, htmlc->kos_pt_geo_synth,
			 htmlc->kos_selctx_built, u != NULL ? u : "?");
		nsk_log(b);
		nsk_survey_log(b);
	}

	/* The FIRST layout has just built every box in the document, which
	 * satisfies every incremental re-box note taken up to this point --
	 * the same argument the full-rebuild path makes when it calls this
	 * ("Committed to the full rebuild: it satisfies every note").
	 *
	 * Nothing used to clear them, and the resolution refuses to run at
	 * all before this flag is set (`REBOXINC skip ... ever=0`), so a
	 * whole parse of notes just accumulated: one.com reached the first
	 * interaction with the list SATURATED, n=256 and forty
	 * `INCPAIR merged` behind it. One of them was `<html>` -- whose box
	 * is the root and has no parent to splice against -- so the first
	 * flush after load ran dry on it (`INCDRY HTML:noparent`), bailed,
	 * and rebuilt the entire document. That is what the reader paid for
	 * moving the mouse onto the header.
	 *
	 * Only on the false->true edge: a later reformat must not throw away
	 * notes taken since the last re-box. */
	if (htmlc->kos_ever_had_layout == false) {
		html_kos_inc_notes_clear(htmlc);
	}

	htmlc->kos_ever_had_layout = true;

	/* First layout done: this is what paint timing reports. */
	if (htmlc->kos_first_layout_ms == 0) {
		nsu_getmonotonic_ms(&htmlc->kos_first_layout_ms);
	}
	/* TEMPORARY (bbc stale screen): prove the reformat tail runs.
	 * `ms` because a popover toggle reformats the whole document and
	 * nothing said what that cost. */
	{ extern void nsk_log(const char *);
	  extern int nsk_log_hot_enabled;
	  static int budget = 10;
	  if (budget > 0 || nsk_log_hot_enabled) {
		char b[80];
		uint64_t t1 = 0;
		unsigned ms = 0;

		if (budget > 0)
			budget--;
		nsu_getmonotonic_ms(&t1);
		if (nsk_reformat_t0 != 0 && t1 > nsk_reformat_t0)
			ms = (unsigned) (t1 - nsk_reformat_t0);
		snprintf(b, sizeof(b), "REFORMAT done ms=%u status=%d\n",
			 ms, (int) content__get_status(c));
		nsk_log(b); } }

	/* Geometry is now real, so load handlers can be told about it. */
	html_arm_load_event(htmlc);

	/* ... and so can anything observing layout: ResizeObserver, and the
	 * paint entries on the performance timeline. */
	html_fire_layout_event(c);

	/* A script measured before any layout existed and got 0 (see
	 * kos_premature_measure). Tell it to measure again, once, now that
	 * there is something to measure. Scheduled rather than fired here:
	 * this is the tail of a reflow, and a listener that writes style
	 * would re-enter layout from inside it. */
	if (htmlc->kos_premature_measure) {
		htmlc->kos_premature_measure = false;
		guit->misc->schedule(0, html_kos_remeasure_cb, htmlc);
	}

	/* calculate next reflow time at three times what it took to reflow */
	nsu_getmonotonic_ms(&ms_after);

	ms_interval = (ms_after - ms_before) * 3;
	if (ms_interval < (nsoption_uint(min_reflow_period) * 10)) {
		ms_interval = nsoption_uint(min_reflow_period) * 10;
	}
	c->reformat_time = ms_after + ms_interval;
}


/**
 * Redraw a box.
 *
 * \param  h	content containing the box, of type CONTENT_HTML
 * \param  box  box to redraw
 */

/* The rectangle a repaint request for BOX must actually name.
 *
 * A box inside a scroller is only visible through that scroller's padding
 * box, and once it has been scrolled past an edge it is not visible at all.
 * The request has to say so, because the repaint it starts is NOT a walk down
 * from the root that would meet the scroller's own clip on the way: a box the
 * stacking passes lift -- an absolutely positioned pseudo element, say -- is
 * painted from its collector with whatever rectangle the request carried, so
 * an unclipped request paints it wherever it happens to fall.
 *
 * That is the css3test.com sidebar (2026-09-09), and tests/sbclip.html is the
 * reduction: scroll the list, and the score emoticon of every row that had
 * gone past the bottom edge went on being painted, in a column down the page
 * below the list. The trace showed each one plotted with `clip=` equal to its
 * own 14x16 box -- the request's rectangle, with nothing of the list in it.
 *
 * box_coords_safe() already subtracts the scroll offsets, so both rectangles
 * are in the same space and a plain intersection is the whole job.
 *
 * \return false when nothing of the box can be seen, so there is nothing to
 *         repaint at all.
 */
static bool html_box_repaint_rect(struct box *box, int *px, int *py,
		int *pw, int *ph)
{
	struct box *anc;
	int x, y, w, h;
	int esc;	/* 0 clipped as usual, 1 escaping as absolute, 2 fixed */

	if (box_coords_safe(box, &x, &y) == false)
		return false;
	/* A list scrolled inside a stuck sidebar asked for its repaint where
	 * the sidebar would sit unstuck, and its rows did not move on
	 * screen. */
	y += box_sticky_offset(box);

	w = box->padding[LEFT] + box->width + box->padding[RIGHT];
	h = box->padding[TOP] + box->height + box->padding[BOTTOM];

	/* An out-of-flow box escapes the static wrappers below its containing
	 * block: an absolute box every non-positioned ancestor, a fixed box
	 * everything up to a transformed one. Clipping it by those threw away
	 * the repaint of an absolute dropdown inside an overflow:hidden nav
	 * (w <= 0 below). The same rule as redraw.c html_oof_clip_step(),
	 * which paint follows; the escape restarts at each out-of-flow
	 * ancestor. */
	esc = 0;
	if (box->style != NULL) {
		if (css_computed_position(box->style) == CSS_POSITION_ABSOLUTE)
			esc = 1;
		else if (css_computed_position(box->style) ==
				CSS_POSITION_FIXED)
			esc = 2;
	}

	for (anc = box->parent; anc != NULL; anc = anc->parent) {
		int ax, ay, aw, ah, x1, y1;
		uint8_t pos;

		if (anc->style == NULL)
			continue;
		pos = css_computed_position(anc->style);
		if (esc == 1) {
			if (pos == CSS_POSITION_STATIC)
				continue;
			esc = 0;
		} else if (esc == 2) {
			if (box_transform_items(anc, anc->style, NULL) ==
					false)
				continue;
			esc = 0;
		}
		if (pos == CSS_POSITION_ABSOLUTE)
			esc = 1;
		else if (pos == CSS_POSITION_FIXED)
			esc = 2;

		if (box_used_overflow_x(anc) == CSS_OVERFLOW_VISIBLE &&
				box_used_overflow_y(anc) == CSS_OVERFLOW_VISIBLE)
			continue;
		if (box_coords_safe(anc, &ax, &ay) == false)
			continue;
		ay += box_sticky_offset(anc);

		aw = anc->padding[LEFT] + anc->width + anc->padding[RIGHT];
		ah = anc->padding[TOP] + anc->height + anc->padding[BOTTOM];

		x1 = (x + w < ax + aw) ? x + w : ax + aw;
		y1 = (y + h < ay + ah) ? y + h : ay + ah;
		if (x < ax)
			x = ax;
		if (y < ay)
			y = ay;
		w = x1 - x;
		h = y1 - y;
		if (w <= 0 || h <= 0)
			return false;
	}

	*px = x;
	*py = y;
	*pw = w;
	*ph = h;
	return true;
}


void html_redraw_a_box(hlcache_handle *h, struct box *box)
{
	int x, y, bw, bh;

	/* Reached from object completions and DOM mutation handlers, both of
	 * which can land between an incremental re-box and its reflow, where
	 * a rebuilt float has no container yet -- see box_inspect.h. Nothing
	 * to redraw at a position that does not exist; the reflow the re-box
	 * scheduled repaints this box properly. */
	if (html_box_repaint_rect(box, &x, &y, &bw, &bh) == false)
		return;

	content_request_redraw(h, x, y, bw, bh);
}


/**
 * Redraw a box.
 *
 * \param html  content containing the box, of type CONTENT_HTML
 * \param box  box to redraw.
 */

void html__redraw_a_box(struct html_content *html, struct box *box)
{
	int x, y, w, h;

	/* Same refusal as html_redraw_a_box() above, and the same clip to
	 * the scrollers the box sits inside. */
	if (html_box_repaint_rect(box, &x, &y, &w, &h) == false)
		return;

	content__request_redraw((struct content *)html, x, y, w, h);
}

/* exported interface documented in html/private.h */
void html_set_root_style(html_content *c, const css_computed_style *style)
{
	css_computed_style *old = (css_computed_style *)
			c->unit_len_ctx.root_style;

	if (old == style)
		return;

	/* Reference the new one FIRST: the two can be related through the
	 * arena, and releasing before referencing would let the last reference
	 * to a shared block go in between. */
	if (style != NULL)
		css_computed_style_ref((css_computed_style *) style);

	c->unit_len_ctx.root_style = style;

	if (old != NULL)
		css_computed_style_destroy(old);
}


static void html_destroy_frameset(struct content_html_frames *frameset)
{
	int i;

	if (frameset->name) {
		talloc_free(frameset->name);
		frameset->name = NULL;
	}
	if (frameset->url) {
		talloc_free(frameset->url);
		frameset->url = NULL;
	}
	if (frameset->children) {
		for (i = 0; i < (frameset->rows * frameset->cols); i++) {
			if (frameset->children[i].name) {
				talloc_free(frameset->children[i].name);
				frameset->children[i].name = NULL;
			}
			if (frameset->children[i].url) {
				nsurl_unref(frameset->children[i].url);
				frameset->children[i].url = NULL;
			}
			if (frameset->children[i].children)
				html_destroy_frameset(&frameset->children[i]);
		}
		talloc_free(frameset->children);
		frameset->children = NULL;
	}
}

/* ------------------------------------------------------------------ *
 * iframe descriptors
 *
 * One per <iframe> element in the document, made when the element is
 * inserted and destroyed when it leaves. See the note on struct
 * content_html_iframe for why this is keyed on the element rather than on the
 * box it generates.
 * ------------------------------------------------------------------ */

static void html_iframe_free_one(struct content_html_iframe *iframe)
{
	if (iframe->node != NULL) {
		dom_node_unref(iframe->node);
	}
	if (iframe->url != NULL) {
		nsurl_unref(iframe->url);
	}
	if (iframe->loaded_url != NULL) {
		nsurl_unref(iframe->loaded_url);
	}
	fetch_about_srcdoc_release(iframe->srcdoc_id);
	free(iframe->name);
	free(iframe);
}

static void html_destroy_iframe(struct content_html_iframe *iframe)
{
	struct content_html_iframe *next;

	next = iframe;
	while ((iframe = next) != NULL) {
		next = iframe->next;
		html_iframe_free_one(iframe);
	}
}

/* exported interface documented in html/private.h */
struct content_html_iframe *
html_iframe_for_node(html_content *htmlc, struct dom_node *node)
{
	struct content_html_iframe *cur;

	for (cur = htmlc->iframe; cur != NULL; cur = cur->next) {
		if (cur->node == node) {
			return cur;
		}
	}

	return NULL;
}

/**
 * (Re-)read the presentational attributes and src of an iframe element.
 *
 * Runs on every insertion event for the element, so an attribute written
 * before the element was appended is picked up as well as one written after.
 */
static void
html_iframe_read_attributes(html_content *content,
			    struct content_html_iframe *iframe)
{
	dom_node *n = iframe->node;
	dom_exception err;
	dom_string *s;
	nsurl *url = NULL;
	int i;

	err = dom_element_get_attribute(n, corestring_dom_src, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		if (box_extract_link(content, s, content->base_url,
				     &url) == false) {
			url = NULL;
		}
		dom_string_unref(s);
	}

	/* A frame whose src is the document's own URL is a recursion the
	 * fetch cache would happily service forever; the browsing context is
	 * still made, it just stays empty. */
	if (url != NULL &&
	    nsurl_compare(content->base_url, url, NSURL_COMPLETE)) {
		nsurl_unref(url);
		url = NULL;
	}

	/* srcdoc beats src: the attribute IS the document.
	 *
	 * There is no URL to fetch, so the body is parked in the about:
	 * fetcher and the frame is pointed at `about:srcdoc?<id>` -- a path
	 * of `srcdoc`, which browser_window__frame_same_origin() and
	 * html_kos_inherit_base_url() already read as "inherits the parent",
	 * so the document lands on the parent's origin, base URL and JS heap
	 * the way HTML says a srcdoc document does.
	 *
	 * A new id per distinct body, and the same id while the attribute is
	 * unchanged: the id is in the URL, so minting one on every re-read
	 * would renavigate the frame on every insertion event, and reusing
	 * one for new text would serve the old body back out of the cache.
	 *
	 * vuejs.org/examples is the whole @vue/repl preview pane: the compiled
	 * component is posted into a srcdoc sandbox, which without this sat at
	 * about:blank and rendered nothing at all. */
	err = dom_element_get_attribute(n, corestring_dom_srcdoc, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		const char *doc = (const char *) dom_string_data(s);
		size_t doclen = dom_string_byte_length(s);

		if (iframe->srcdoc_id == 0 ||
		    fetch_about_srcdoc_matches(iframe->srcdoc_id,
					       doc, doclen) == false) {
			uint32_t id = fetch_about_srcdoc_register(doc, doclen);

			if (id != 0) {
				fetch_about_srcdoc_release(iframe->srcdoc_id);
				iframe->srcdoc_id = id;
				{ extern void nsk_log(const char *);
				  char b[120];
				  snprintf(b, sizeof(b),
					   "SRCDOC park id=%u bytes=%u\n",
					   (unsigned int) id,
					   (unsigned int) doclen);
				  nsk_log(b); }
			}
		}
		dom_string_unref(s);
	} else if (iframe->srcdoc_id != 0) {
		fetch_about_srcdoc_release(iframe->srcdoc_id);
		iframe->srcdoc_id = 0;
	}

	if (iframe->srcdoc_id != 0) {
		char about[48];

		snprintf(about, sizeof(about), "about:srcdoc?%u",
			 (unsigned int) iframe->srcdoc_id);
		if (url != NULL) {
			nsurl_unref(url);
			url = NULL;
		}
		if (nsurl_create(about, &url) != NSERROR_OK) {
			url = NULL;
		}
	}

	/* A frame with no usable src is `about:blank`, not "no document".
	 *
	 * HTML gives every in-tree <iframe> a browsing context holding a real,
	 * same-origin, empty document from the moment it is inserted, and
	 * script leans on that hard: `f = document.createElement("iframe");
	 * body.appendChild(f); f.contentWindow.document.open()` is the
	 * standard way to get at a set of untouched globals. Leaving the
	 * descriptor with no URL meant the window loaded nothing, so
	 * contentDocument and contentWindow.document were both undefined --
	 * which is how html-load's anti-adblock loader concluded it was being
	 * interfered with ("cannot read property 'open' of undefined") and
	 * blanked notebookcheck.com. */
	if (url == NULL) {
		if (nsurl_create("about:blank", &url) != NSERROR_OK) {
			url = NULL;
		}
	}

	if (iframe->url != NULL) {
		nsurl_unref(iframe->url);
	}
	iframe->url = url;

	free(iframe->name);
	iframe->name = NULL;
	err = dom_element_get_attribute(n, corestring_dom_name, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		iframe->name = strdup(dom_string_data(s));
		dom_string_unref(s);
	}

	iframe->border = true;
	err = dom_element_get_attribute(n, corestring_dom_frameborder, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		i = atoi(dom_string_data(s));
		iframe->border = (i != 0);
		dom_string_unref(s);
	}

	err = dom_element_get_attribute(n, corestring_dom_bordercolor, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		css_color color;

		if (nscss_parse_colour(dom_string_data(s), &color)) {
			iframe->border_colour = nscss_color_to_ns(color);
		}
		dom_string_unref(s);
	}

	iframe->scrolling = BW_SCROLLING_AUTO;
	err = dom_element_get_attribute(n, corestring_dom_scrolling, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		if (dom_string_caseless_lwc_isequal(s, corestring_lwc_yes)) {
			iframe->scrolling = BW_SCROLLING_YES;
		} else if (dom_string_caseless_lwc_isequal(s,
				corestring_lwc_no)) {
			iframe->scrolling = BW_SCROLLING_NO;
		}
		dom_string_unref(s);
	}

	iframe->margin_width = 0;
	err = dom_element_get_attribute(n, corestring_dom_marginwidth, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		iframe->margin_width = atoi(dom_string_data(s));
		dom_string_unref(s);
	}

	iframe->margin_height = 0;
	err = dom_element_get_attribute(n, corestring_dom_marginheight, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		iframe->margin_height = atoi(dom_string_data(s));
		dom_string_unref(s);
	}
}

/* exported interface documented in html/private.h */
void html_iframe_element_inserted(html_content *content, struct dom_node *node)
{
	struct content_html_iframe *iframe, *tail;

	/* html_shadow_connected(), not dom_node_in_document(): a frame
	 * inside a shadow root hangs off a template's content fragment,
	 * whose parent chain never reaches the document, and the plain test
	 * said "not in the document" for every one of them. Cloudflare's
	 * Turnstile puts its whole widget in a closed shadow root, so its
	 * frame never got a window and the managed challenge could not
	 * complete (sourceforge.net). */
	if (node == NULL || html_shadow_connected(node) == false) {
		/* An element built but not yet appended has no browsing
		 * context; it gets one when it is put in the document. */
		return;
	}

	iframe = html_iframe_for_node(content, node);
	if (iframe != NULL) {
		/* Already known -- a move within the document, or a
		 * re-insertion. Re-read src in case it changed on the way. */
		html_iframe_read_attributes(content, iframe);
		return;
	}

	iframe = calloc(1, sizeof(*iframe));
	if (iframe == NULL) {
		return;
	}

	iframe->node = dom_node_ref(node);
	iframe->border = true;
	iframe->scrolling = BW_SCROLLING_AUTO;

	html_iframe_read_attributes(content, iframe);

	/* Appended, not prepended: the descriptor order is the order the
	 * browser window's iframes array is built in, and a page that walks
	 * window.frames expects document order. */
	if (content->iframe == NULL) {
		content->iframe = iframe;
	} else {
		for (tail = content->iframe; tail->next != NULL;
		     tail = tail->next) {
			/* find the end */
		}
		tail->next = iframe;
	}
}

/* exported interface documented in html/private.h */
void html_iframe_src_changed(html_content *content, struct dom_node *node)
{
	struct content_html_iframe *iframe;

	iframe = html_iframe_for_node(content, node);
	if (iframe == NULL) {
		/* src set before the element was appended: nothing to do,
		 * the insertion will read it. */
		return;
	}

	html_iframe_read_attributes(content, iframe);
}

/* exported interface documented in html/html.h */
void html_iframes_prune(hlcache_handle *h)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);
	struct content_html_iframe *cur, *prev = NULL;

	if (c == NULL) {
		return;
	}

	cur = c->iframe;
	while (cur != NULL) {
		struct content_html_iframe *next = cur->next;

		/* Same test as html_iframe_element_inserted(): a frame in a
		 * shadow tree is connected through its host. */
		if (html_shadow_connected(cur->node)) {
			prev = cur;
			cur = next;
			continue;
		}

		/* The window is owned by the parent browser_window's array;
		 * the sync that follows finds no descriptor pointing at it
		 * and tears it down. */
		if (prev == NULL) {
			c->iframe = next;
		} else {
			prev->next = next;
		}
		html_iframe_free_one(cur);
		cur = next;
	}
}

/* exported interface documented in html/private.h */
void html_iframes_unlink_boxes(html_content *content)
{
	struct content_html_iframe *cur;

	for (cur = content->iframe; cur != NULL; cur = cur->next) {
		cur->box = NULL;
	}
}


/* exported interface documented in html/private.h */
void html_iframe_unlink_box(html_content *content, struct box *box)
{
	struct content_html_iframe *cur;

	if (content == NULL || box == NULL) {
		return;
	}

	for (cur = content->iframe; cur != NULL; cur = cur->next) {
		if (cur->box == box) {
			cur->box = NULL;
		}
	}
}


static void html_free_layout(html_content *htmlc)
{
	if (htmlc->bctx_root != NULL) {
		/* freeing talloc context should let the entire box
		 * set be destroyed -- every generation is a child of the
		 * root, so one free takes them all.
		 */
		talloc_free(htmlc->bctx_root);
		htmlc->bctx_root = NULL;
		htmlc->bctx = NULL;
		htmlc->layout = NULL;
	}
}

/**
 * Destroy a CONTENT_HTML and free all resources it owns.
 */

static void html_destroy(struct content *c)
{
	html_content *html = (html_content *) c;
	struct form *f, *g;

	NSLOG(netsurf, INFO, "content %p", c);
	{
		extern void html_redraw_pins_reset(const html_content *html);
		html_redraw_pins_reset(html);
	}
	html_persist_release(html);

	if (nsk_html_live > 0)
		nsk_html_live--;
	nsk_html_census("destroy", html, nsurl_access(content_get_url(c)));

	/* ColibriOS: drop any pending post-mutation reconversion timer */
	html_kos_reconvert_cancel(html);

	/* drop the deferred "load" event if it never got to run */
	guit->misc->schedule(-1, html_fire_load_cb, html);

	/* ...and the pending focus fixup, which holds no references */
	guit->misc->schedule(-1, html_focus_fixup_cb, html);

	/* ...and the caret re-placement, likewise */
	guit->misc->schedule(-1, html_refresh_edit_caret, html);

	/* ...and the deferred "scroll" event */
	guit->misc->schedule(-1, html_fire_scroll_cb, html);

	/* ...and the post-layout `resize`: it fired into a freed content on
	 * bankofamerica.com (page fault in html_fire_resize_event) */
	guit->misc->schedule(-1, html_kos_remeasure_cb, html);

	/* ...and the per-element ones, whose targets we hold a ref on */
	guit->misc->schedule(-1, html_fire_elem_scroll_cb, html);
	while (html->kos_scroll_target_count > 0) {
		dom_node_unref(html->kos_scroll_targets
				[--html->kos_scroll_target_count]);
	}

	/* The nodes a forced re-box proved it cannot box are held by ref too */
	html_kos_nobox_forget_all(html);

	/* and any deferred transitionend dispatches */
	nsk_transition_abort(html);


	/* If we're still converting a layout, cancel it */
	if (html->box_conversion_context != NULL) {
		if (cancel_dom_to_box(html->box_conversion_context) != NSERROR_OK) {
			NSLOG(netsurf, CRITICAL, "WARNING, Unable to cancel conversion context, browser may crash");
		}
	}

	selection_destroy(html->sel);

	/* Release the element element.focus() last pointed at */
	if (html->script_focus != NULL) {
		dom_node_unref(html->script_focus);
		html->script_focus = NULL;
	}

	/* ...and the element the core's caret was anchored to */
	if (html->focus_node != NULL) {
		dom_node_unref(html->focus_node);
		html->focus_node = NULL;
	}

	/* ...and the text node a contenteditable caret holds (interaction.c
	 * html_caret_hold() takes a reference; nothing else drops it) */
	if (html->caret_node != NULL) {
		dom_node_unref(html->caret_node);
		html->caret_node = NULL;
	}

	/* ...and whatever was left showing in the top layer */
	html_popover_clear(html);

	/* Destroy forms */
	for (f = html->forms; f != NULL; f = g) {
		g = f->prev;

		form_free(f);
	}

	/* And the controls that were never in one. */
	while (html->formless_controls != NULL) {
		struct form_control *c = html->formless_controls;

		html->formless_controls = c->next;
		form_free_control(c);
	}

	imagemap_destroy(html);

	html_style_features_fini(html);

	html_css_sheet_delta_fini(html);

	html_webfont_fini(html);

	if (html->mouse_over_node != NULL) {
		dom_node_unref(html->mouse_over_node);
		html->mouse_over_node = NULL;
	}

	if (html->pointer_capture_node != NULL) {
		/* Silently: the document is going away, so there is nobody
		 * left to hear lostpointercapture. */
		dom_node_unref(html->pointer_capture_node);
		html->pointer_capture_node = NULL;
		html->pointer_capture_pending = false;
	}

	if (html->pressed_node != NULL) {
		dom_node_unref(html->pressed_node);
		html->pressed_node = NULL;
	}

	if (html->hovered_node != NULL) {
		dom_node_unref(html->hovered_node);
		html->hovered_node = NULL;
	}

	if (html->mousedown_node != NULL) {
		dom_node_unref(html->mousedown_node);
		html->mousedown_node = NULL;
	}

	html_hover_fini(html);

	if (c->refresh)
		nsurl_unref(c->refresh);

	if (html->base_url)
		nsurl_unref(html->base_url);

	/* At this point we can be moderately confident the JS is offline
	 * so we destroy the JS thread.
	 */
	if (html->jsthread != NULL) {
		js_destroythread(html->jsthread);
		html->jsthread = NULL;
	}

#ifdef WITH_VIDEO
	/* The page's MediaSources: nothing will feed them again. A store a
	 * <video> content is still playing lives until that content goes. */
	nsvideo_mse_release_owner(html);
#endif

	if (html->parser != NULL) {
		dom_hubbub_parser_destroy(html->parser);
		html->parser = NULL;
	}

	if (html->document != NULL) {
		/* Sever the document -> html_content mapping BEFORE letting go
		 * of the document.
		 *
		 * Our reference is not necessarily the last one: script in
		 * another heap holds nodes of this document (a parent page
		 * reading contentDocument does exactly that), and libdom keeps
		 * the document alive for them. Every "which content does this
		 * node belong to" lookup in the port goes through this user
		 * data -- nsk_iframe_owner(), nsk_node_content(),
		 * html_content_from_node(), the readyState getter, the box
		 * metrics -- and each of them would have gone on handing out
		 * the html_content that is being freed right here.
		 *
		 * Passing NULL removes the entry outright (libdom's
		 * _dom_node_set_user_data), so those lookups answer "no
		 * content", which they all already handle: it is the ordinary
		 * answer for a node that is not in a document. */
		void *old_data = NULL;

		(void) dom_node_set_user_data(html->document,
				corestring_dom___ns_key_html_content_data,
				NULL, NULL, &old_data);
		dom_node_unref(html->document);
		html->document = NULL;
	}

	if (html->title != NULL) {
		dom_node_unref(html->title);
		html->title = NULL;
	}

	/* Free encoding */
	if (html->encoding != NULL) {
		free(html->encoding);
		html->encoding = NULL;
	}

	/* Free any source held back from a re-entrant parse */
	if (html->parse_deferred != NULL) {
		free(html->parse_deferred);
		html->parse_deferred = NULL;
		html->parse_deferred_len = 0;
		html->parse_deferred_alloc = 0;
	}

	/* Free base target */
	if (html->base_target != NULL) {
		free(html->base_target);
		html->base_target = NULL;
	}

	/* Free frameset */
	if (html->frameset != NULL) {
		html_destroy_frameset(html->frameset);
		talloc_free(html->frameset);
		html->frameset = NULL;
	}

	/* Free iframes */
	if (html->iframe != NULL) {
		html_destroy_iframe(html->iframe);
		html->iframe = NULL;
	}

	/* Destroy selection context */
	if (html->select_ctx != NULL) {
		css_select_ctx_destroy(html->select_ctx);
		html->select_ctx = NULL;
	}

	html_clear_stale_styles(html);

	if (html->kos_probe_select_ctx != NULL) {
		css_select_ctx_destroy(html->kos_probe_select_ctx);
		html->kos_probe_select_ctx = NULL;
	}

	if (html->universal != NULL) {
		lwc_string_unref(html->universal);
		html->universal = NULL;
	}

	if (html->media.prefers_color_scheme != NULL) {
		lwc_string_unref(html->media.prefers_color_scheme);
		html->media.prefers_color_scheme = NULL;
	}

	/* Let go of the root style before the styles it lives among do. */
	html_set_root_style(html, NULL);

	/* Free stylesheets */
	html_css_free_stylesheets(html);

	/* Free scripts */
	html_script_free(html);

	/* Free the ES modules they imported */
	html_module_free(html);

	/* Free objects */
	html_object_free_objects(html);

	/* free layout */
	html_free_layout(html);
}


static nserror html_clone(const struct content *old, struct content **newc)
{
	/** \todo Clone HTML specifics */

	/* In the meantime, we should never be called, as HTML contents
	 * cannot be shared and we're not intending to fix printing's
	 * cloning of documents. */
	assert(0 && "html_clone should never be called");

	return true;
}


/**
 * Give an about:blank frame the base URL of the context that made it.
 *
 * Such a document has no base URL of its own -- HTML calls what it uses
 * instead the "fallback base URL", and it is the creator's. Without it a
 * script navigating its own srcless iframe,
 *
 *     f.contentWindow.location.replace('child.html')
 *
 * resolved `child.html` against `about:blank` and asked for
 * `about:child.html`, which came back as "Unknown page". The same held for
 * every relative URL a script wrote into such a frame -- a link, an image, a
 * stylesheet.
 *
 * Only about:blank and about:srcdoc inherit; every other about: page is the
 * browser's own and keeps its own base. This is the same test
 * browser_window__frame_same_origin() applies for the JS heap.
 */
static void
html_kos_inherit_base_url(html_content *html, struct browser_window *bw)
{
	struct browser_window *parent;
	lwc_string *path;
	nsurl *inherited;
	bool blank;

	if (bw == NULL || html->base_url == NULL) {
		return;
	}
	if (nsurl_has_component(html->base_url, NSURL_HOST)) {
		return;		/* a real origin, with a base of its own */
	}

	path = nsurl_get_component(html->base_url, NSURL_PATH);
	if (path == NULL) {
		return;
	}
	blank = strcmp(lwc_string_data(path), "blank") == 0 ||
		strcmp(lwc_string_data(path), "srcdoc") == 0;
	lwc_string_unref(path);
	if (blank == false) {
		return;
	}

	parent = browser_window_get_parent(bw);
	if (parent == NULL) {
		return;		/* a tab at about:blank has no creator here */
	}
	inherited = browser_window_access_document_url(parent);
	if (inherited == NULL) {
		return;
	}

	nsurl_unref(html->base_url);
	html->base_url = nsurl_ref(inherited);
}

/**
 * Handle a window containing a CONTENT_HTML being opened.
 */

static nserror
html_open(struct content *c,
	  struct browser_window *bw,
	  struct content *page,
	  struct object_params *params)
{
	html_content *html = (html_content *) c;

	html->bw = bw;
	html->page = (html_content *) page;

	html_kos_inherit_base_url(html, bw);

	html->drag_type = HTML_DRAG_NONE;
	html->drag_owner.no_owner = true;

	/* text selection */
	selection_init(html->sel);
	html->selection_type = HTML_SELECTION_NONE;
	html->selection_owner.none = true;

	html_object_open_objects(html, bw);

	return NSERROR_OK;
}


/**
 * Handle a window containing a CONTENT_HTML being closed.
 */

static nserror html_close(struct content *c)
{
	html_content *htmlc = (html_content *) c;
	nserror ret = NSERROR_OK;

	selection_clear(htmlc->sel, false);

	/* A closed document must stop polling for its load event: the
	 * callback re-arms itself every 50ms while iframes are pending, and
	 * it used to keep doing that after close -- walking iframe windows
	 * that the NEXT document's sync_iframes had already freed as
	 * unclaimed (notebookcheck's anti-adblock reload cycle died on
	 * content_get_status of such a window's content). Firing load for a
	 * document no longer on display is wrong anyway. */
	guit->misc->schedule(-1, html_fire_load_cb, htmlc);

	/* Sever the iframe descriptors' window back-pointers, exactly as
	 * browser_window_destroy_iframes() does: past this point the windows
	 * are bw->iframes' alone and the next sync_iframes destroys them as
	 * unclaimed -- a descriptor still holding one would dangle. The
	 * dangling set exists because a reformat of the outgoing document
	 * can resurrect its iframes (sync_iframes recreates windows for
	 * descriptors destroy_iframes has just severed) while the fetch of
	 * its replacement is in flight. loaded_url goes too, so a reopen
	 * from cache renavigates the recreated windows instead of thinking
	 * they are already there. */
	{
		struct content_html_iframe *cur;

		for (cur = htmlc->iframe; cur != NULL; cur = cur->next) {
			cur->window = NULL;
			if (cur->loaded_url != NULL) {
				nsurl_unref(cur->loaded_url);
				cur->loaded_url = NULL;
			}
		}
	}

	/* clear the html content reference to the browser window */
	htmlc->bw = NULL;
	htmlc->kos_owner_bw_id = 0;

	/* remove all object references from the html content */
	html_object_close_objects(htmlc);

	if (htmlc->jsthread != NULL) {
		/* Close, but do not destroy (yet) the JS thread */
		ret = js_closethread(htmlc->jsthread);
	}

	return ret;
}


/**
 * Return an HTML content's selection context
 */

static void html_clear_selection(struct content *c)
{
	html_content *html = (html_content *) c;

	switch (html->selection_type) {
	case HTML_SELECTION_NONE:
		/* Nothing to do */
		assert(html->selection_owner.none == true);
		break;
	case HTML_SELECTION_TEXTAREA:
		textarea_clear_selection(html->selection_owner.textarea->
				gadget->data.text.ta);
		break;
	case HTML_SELECTION_SELF:
		assert(html->selection_owner.none == false);
		selection_clear(html->sel, true);
		break;
	case HTML_SELECTION_CONTENT:
		content_clear_selection(html->selection_owner.content->object);
		break;
	default:
		break;
	}

	/* There is no selection now. */
	html->selection_type = HTML_SELECTION_NONE;
	html->selection_owner.none = true;
}


/**
 * Return an HTML content's selection context
 */

static char *html_get_selection(struct content *c)
{
	html_content *html = (html_content *) c;

	switch (html->selection_type) {
	case HTML_SELECTION_TEXTAREA:
		return textarea_get_selection(html->selection_owner.textarea->
				gadget->data.text.ta);
	case HTML_SELECTION_SELF:
		assert(html->selection_owner.none == false);
		return selection_get_copy(html->sel);
	case HTML_SELECTION_CONTENT:
		return content_get_selection(
				html->selection_owner.content->object);
	case HTML_SELECTION_NONE:
		/* Nothing to do */
		assert(html->selection_owner.none == true);
		break;
	default:
		break;
	}

	return NULL;
}


/**
 * Get access to any content, link URLs and objects (images) currently
 * at the given (x, y) coordinates.
 *
 * \param[in] c html content to look inside
 * \param[in] x x-coordinate of point of interest
 * \param[in] y y-coordinate of point of interest
 * \param[out] data Positional features struct to be updated with any
 *             relevent content, or set to NULL if none.
 * \return NSERROR_OK on success else appropriate error code.
 */
static nserror
html_get_contextual_content(struct content *c, int x, int y,
			    struct browser_window_features *data)
{
	html_content *html = (html_content *) c;

	struct box *box = html->layout;
	struct box *next;
	int box_x = 0, box_y = 0;
	int fox, foy;

	html_fixed_offset(html, &fox, &foy);

	while ((next = box_at_point(&html->unit_len_ctx, box, x, y,
			fox, foy, &box_x, &box_y)) != NULL) {
		int px, py;

		box = next;
		px = x - html_fixed_shift(box, fox);
		py = y - html_fixed_shift(box, foy);

		/* hidden boxes are ignored */
		if ((box->style != NULL) &&
		    css_computed_visibility(box->style) == CSS_VISIBILITY_HIDDEN) {
			continue;
		}

		if (box->iframe) {
			float scale = browser_window_get_scale(box->iframe);
			browser_window_get_features(box->iframe,
						    (px - box_x) * scale,
						    (py - box_y) * scale,
						    data);
		}

		if (box->object)
			content_get_contextual_content(box->object,
					px - box_x, py - box_y, data);

		if (box->object)
			data->object = box->object;

		if (box->href)
			data->link = box->href;

		if (box->usemap) {
			const char *target = NULL;
			nsurl *url = imagemap_get(html, box->usemap, box_x,
					box_y, px, py, &target);
			/* Box might have imagemap, but no actual link area
			 * at point */
			if (url != NULL)
				data->link = url;
		}
		if (box->gadget) {
			switch (box->gadget->type) {
			case GADGET_TEXTBOX:
			case GADGET_TEXTAREA:
			case GADGET_PASSWORD:
				data->form_features = CTX_FORM_TEXT;
				break;

			case GADGET_FILE:
				data->form_features = CTX_FORM_FILE;
				break;

			default:
				data->form_features = CTX_FORM_NONE;
				break;
			}
		}
	}
	return NSERROR_OK;
}



/* HUNTING (chatgpt.com: the answer will not scroll).
 *
 * The conversation is `.wm-app-threadViewport{height:100%; overflow-y:auto;
 * scrollbar-width:none}` -- 637px of viewport over 949px of thread, with no
 * bar to see because the site hides it. Three different failures look
 * identical from the page: the site cancelled the `wheel` event, the box
 * never got a scrollbar object to move, or its bar was already at the end.
 * Name the boxes a notch walks past and what each one did. */
static void nsk_wheel_note(struct box *box, int moved)
{
	extern void nsk_log(const char *);
	static int budget = 60;
	char tag[16] = "?";
	char cls[48] = "";
	char s[220];

	if (budget <= 0)
		return;
	budget--;

	if (box->node != NULL) {
		dom_string *v = NULL;

		if (dom_node_get_node_name(box->node, &v) == DOM_NO_ERR &&
				v != NULL) {
			snprintf(tag, sizeof(tag), "%.15s",
				 dom_string_data(v));
			dom_string_unref(v);
			v = NULL;
		}
		if (dom_element_get_attribute((dom_element *) box->node,
				corestring_dom_class, &v) == DOM_NO_ERR &&
				v != NULL) {
			snprintf(cls, sizeof(cls), "%.47s",
				 dom_string_data(v));
			dom_string_unref(v);
		}
	}

	snprintf(s, sizeof(s),
		 "WHEELBOX <%s> h=%d sy1=%d ovy=%d bar=%d moved=%d cls=%s\n",
		 tag, box->height, box->scroll_y1,
		 (int) box_used_overflow_y(box),
		 box->scroll_y != NULL ? 1 : 0, moved, cls);
	nsk_log(s);
}


/**
 * Scroll deepest thing within the content which can be scrolled at given point
 *
 * \param c	html content to look inside
 * \param x	x-coordinate of point of interest
 * \param y	y-coordinate of point of interest
 * \param scrx	number of px try to scroll something in x direction
 * \param scry	number of px try to scroll something in y direction
 * \return true iff scroll was consumed by something in the content
 */
static bool
html_scroll_at_point(struct content *c, int x, int y, int scrx, int scry)
{
	html_content *html = (html_content *) c;

	struct box *box = html->layout;
	struct box *next;
	int box_x = 0, box_y = 0;
	int fox, foy;
	bool handled_scroll = false;

	/* Fire `wheel` before anything moves.  Nothing used to fire it at
	 * all, so a page that scroll-jacks -- carousels, sticky headers,
	 * one-screen-per-gesture layouts -- saw no wheel input whatsoever and
	 * sat still while the document scrolled underneath it.  The event is
	 * cancelable and preventDefault() means "I handled the scroll", so a
	 * cancelled event consumes the gesture without scrolling. */
	{ extern void nsk_log(const char *); static int budget = 40;
	  if (budget > 0) { budget--; char b[80];
		snprintf(b, sizeof(b), "WHEEL dy=%d dx=%d at=%d,%d\n",
			 scry, scrx, x, y);
		nsk_log(b); } }

	if (html_wheel_event_at_point(html, x, y, scrx, scry) == false) {
		{ extern void nsk_log(const char *); static int budget = 20;
		  if (budget > 0) { budget--;
			nsk_log("WHEEL cancelled by the page\n"); } }
		return true;
	}

	html_fixed_offset(html, &fox, &foy);

	/* TODO: invert order; visit deepest box first */

	while ((next = box_at_point(&html->unit_len_ctx, box, x, y,
			fox, foy, &box_x, &box_y)) != NULL) {
		int px, py;

		box = next;
		px = x - html_fixed_shift(box, fox);
		py = y - html_fixed_shift(box, foy);

		if (box->style && css_computed_visibility(box->style) ==
				CSS_VISIBILITY_HIDDEN)
			continue;

		/* Pass into iframe */
		if (box->iframe) {
			float scale = browser_window_get_scale(box->iframe);

			if (browser_window_scroll_at_point(box->iframe,
							   (px - box_x) * scale,
							   (py - box_y) * scale,
							   scrx, scry) == true)
				return true;
		}

		/* Pass into textarea widget */
		if (box->gadget && (box->gadget->type == GADGET_TEXTAREA ||
				box->gadget->type == GADGET_PASSWORD ||
				box->gadget->type == GADGET_TEXTBOX) &&
				textarea_scroll(box->gadget->data.text.ta,
						scrx, scry) == true)
			return true;

		/* Pass into object */
		if (box->object != NULL && content_scroll_at_point(
				box->object, px - box_x, py - box_y,
				scrx, scry) == true)
			return true;

		/* Handle box scrollbars */
		{
			bool moved_y = box->scroll_y != NULL &&
					scrollbar_scroll(box->scroll_y, scry);

			/* telegram web: the message list is re-boxed every
			 * few hundred ms, and a notch that lands between the
			 * rebuild and its layout finds a scroller with no bar
			 * object yet (`WHEELBOX ... bar=0 moved=0`, then
			 * SCRLRESTORE). The notch was lost, so the list moved
			 * on some notches and not others. Bank it on the node
			 * instead; the restore applies it. */
			if (!moved_y && box->scroll_y == NULL &&
					box->style != NULL &&
					(box_used_overflow_y(box) ==
						CSS_OVERFLOW_AUTO ||
					 box_used_overflow_y(box) ==
						CSS_OVERFLOW_SCROLL) &&
					box_scroll_pos_nudge(box, scry)) {
				moved_y = true;
			}

			if (moved_y) {
				handled_scroll = true;
			}

			if (box->style != NULL &&
					(box->scroll_y != NULL ||
					 box_used_overflow_y(box) ==
						CSS_OVERFLOW_AUTO ||
					 box_used_overflow_y(box) ==
						CSS_OVERFLOW_SCROLL)) {
				nsk_wheel_note(box, moved_y ? 1 : 0);
			}
		}

		if (box->scroll_x && scrollbar_scroll(box->scroll_x, scrx))
			handled_scroll = true;

		if (handled_scroll == true) {
			html_scroll_snap(box);
			return true;
		}
	}

	return false;
}

/** Helper for file gadgets to store their filename unencoded on the
 * dom node associated with the gadget.
 *
 * \todo Get rid of this crap eventually
 */
static void html__dom_user_data_handler(dom_node_operation operation,
		dom_string *key, void *_data, struct dom_node *src,
		struct dom_node *dst)
{
	char *oldfile;
	char *data = (char *)_data;

	if (!dom_string_isequal(corestring_dom___ns_key_file_name_node_data,
				key) || data == NULL) {
		return;
	}

	switch (operation) {
	case DOM_NODE_CLONED:
		if (dom_node_set_user_data(dst,
					   corestring_dom___ns_key_file_name_node_data,
					   strdup(data), html__dom_user_data_handler,
					   &oldfile) == DOM_NO_ERR) {
			if (oldfile != NULL)
				free(oldfile);
		}
		break;

	case DOM_NODE_RENAMED:
	case DOM_NODE_IMPORTED:
	case DOM_NODE_ADOPTED:
		break;

	case DOM_NODE_DELETED:
		free(data);
		break;
	default:
		NSLOG(netsurf, INFO, "User data operation not handled.");
		assert(0);
	}
}

static void html__set_file_gadget_filename(struct content *c,
	struct form_control *gadget, const char *fn)
{
	nserror ret;
	char *utf8_fn, *oldfile = NULL;
	html_content *html = (html_content *)c;
	struct box *file_box = gadget->box;

	ret = guit->utf8->local_to_utf8(fn, 0, &utf8_fn);
	if (ret != NSERROR_OK) {
		assert(ret != NSERROR_BAD_ENCODING);
		NSLOG(netsurf, INFO,
		      "utf8 to local encoding conversion failed");
		/* Load was for us - just no memory */
		return;
	}

	form_gadget_update_value(gadget, utf8_fn);

	/* corestring_dom___ns_key_file_name_node_data
	 *
	 * Off the gadget's own node, not off its box: the picker can now be
	 * opened from script (see html_script_file_gadget_click()), and the
	 * commonest way to build an upload button is a file input the user
	 * never sees -- `display: none`, or a shim under a styled button.
	 * A display:none control has no box at all, and reading
	 * file_box->gadget->node faulted on the very controls this path
	 * exists to serve. */
	if (dom_node_set_user_data((dom_node *)gadget->node,
				   corestring_dom___ns_key_file_name_node_data,
				   strdup(fn), html__dom_user_data_handler,
				   &oldfile) == DOM_NO_ERR) {
		if (oldfile != NULL)
			free(oldfile);
	}

	/* A picked file is a user edit: file inputs fire input then change. */
	form_gadget_fire_input(gadget);
	form_gadget_fire_change(gadget);

	/* Redraw box (there is none for a hidden control). */
	if (file_box != NULL) {
		html__redraw_a_box(html, file_box);
	}
}

void html_set_file_gadget_filename(struct hlcache_handle *hl,
	struct form_control *gadget, const char *fn)
{
	return html__set_file_gadget_filename(hlcache_handle_get_content(hl),
		gadget, fn);
}

/**
 * Drop a file onto a content at a particular point, or determine if a file
 * may be dropped onto the content at given point.
 *
 * \param c	html content to look inside
 * \param x	x-coordinate of point of interest
 * \param y	y-coordinate of point of interest
 * \param file	path to file to be dropped, or NULL to know if drop allowed
 * \return true iff file drop has been handled, or if drop possible (NULL file)
 */
static bool html_drop_file_at_point(struct content *c, int x, int y, char *file)
{
	html_content *html = (html_content *) c;

	struct box *box = html->layout;
	struct box *next;
	struct box *file_box = NULL;
	struct box *text_box = NULL;
	int box_x = 0, box_y = 0;
	int fox, foy;

	html_fixed_offset(html, &fox, &foy);

	/* Scan box tree for boxes that can handle drop */
	while ((next = box_at_point(&html->unit_len_ctx, box, x, y,
			fox, foy, &box_x, &box_y)) != NULL) {
		int px, py;

		box = next;
		px = x - html_fixed_shift(box, fox);
		py = y - html_fixed_shift(box, foy);

		if (box->style &&
		    css_computed_visibility(box->style) == CSS_VISIBILITY_HIDDEN)
			continue;

		if (box->iframe) {
			float scale = browser_window_get_scale(box->iframe);
			return browser_window_drop_file_at_point(
				box->iframe,
				(px - box_x) * scale,
				(py - box_y) * scale,
				file);
		}

		if (box->object &&
		    content_drop_file_at_point(box->object,
					px - box_x, py - box_y, file) == true)
			return true;

		if (box->gadget) {
			switch (box->gadget->type) {
				case GADGET_FILE:
					file_box = box;
				break;

				case GADGET_TEXTBOX:
				case GADGET_TEXTAREA:
				case GADGET_PASSWORD:
					text_box = box;
					break;

				default:	/* appease compiler */
					break;
			}
		}
	}

	if (!file_box && !text_box)
		/* No box capable of handling drop */
		return false;

	if (file == NULL)
		/* There is a box capable of handling drop here */
		return true;

	/* Handle the drop */
	if (file_box) {
		/* File dropped on file input */
		html__set_file_gadget_filename(c, file_box->gadget, file);

	} else {
		/* File dropped on text input */

		size_t file_len;
		FILE *fp = NULL;
		char *buffer;
		char *utf8_buff;
		nserror ret;
		unsigned int size;
		int bx, by;

		/* Open file */
		fp = fopen(file, "rb");
		if (fp == NULL) {
			/* Couldn't open file, but drop was for us */
			return true;
		}

		/* Get filesize */
		fseek(fp, 0, SEEK_END);
		file_len = ftell(fp);
		fseek(fp, 0, SEEK_SET);

		if ((long)file_len == -1) {
			/* unable to get file length, but drop was for us */
			fclose(fp);
			return true;
		}

		/* Allocate buffer for file data */
		buffer = malloc(file_len + 1);
		if (buffer == NULL) {
			/* No memory, but drop was for us */
			fclose(fp);
			return true;
		}

		/* Stick file into buffer */
		if (file_len != fread(buffer, 1, file_len, fp)) {
			/* Failed, but drop was for us */
			free(buffer);
			fclose(fp);
			return true;
		}

		/* Done with file */
		fclose(fp);

		/* Ensure buffer's string termination */
		buffer[file_len] = '\0';

		/* TODO: Sniff for text? */

		/* Convert to UTF-8 */
		ret = guit->utf8->local_to_utf8(buffer, file_len, &utf8_buff);
		if (ret != NSERROR_OK) {
			/* bad encoding shouldn't happen */
			NSLOG(netsurf, ERROR,
			      "local to utf8 encoding failed (%s)",
			      messages_get_errorcode(ret));
			assert(ret != NSERROR_BAD_ENCODING);
			free(buffer);
			return true;
		}

		/* Done with buffer */
		free(buffer);

		/* Get new length */
		size = strlen(utf8_buff);

		/* Simulate a click over the input box, to place caret */
		box_coords(text_box, &bx, &by);
		textarea_mouse_action(text_box->gadget->data.text.ta,
				BROWSER_MOUSE_PRESS_1, x - bx, y - by);

		/* Paste the file as text */
		textarea_drop_text(text_box->gadget->data.text.ta,
				utf8_buff, size);

		free(utf8_buff);
	}

	return true;
}


/**
 * set debug status.
 *
 * \param c The content to debug
 * \param op The debug operation type
 */
static nserror
html_debug(struct content *c, enum content_debug op)
{
	html_redraw_debug = !html_redraw_debug;

	return NSERROR_OK;
}


/**
 * Dump debug info concerning the html_content
 *
 * \param c The content to debug
 * \param f The file to dump to
 * \param op The debug dump type
 */
static nserror
html_debug_dump(struct content *c, FILE *f, enum content_debug op)
{
	html_content *htmlc = (html_content *)c;
	dom_node *html;
	dom_exception exc; /* returned by libdom functions */
	nserror ret;

	assert(htmlc != NULL);

	if (op == CONTENT_DEBUG_RENDER) {
		assert(htmlc->layout != NULL);
		box_dump(&htmlc->unit_len_ctx, f, htmlc->layout, 0, true);
		ret = NSERROR_OK;
	} else {
		if (htmlc->document == NULL) {
			NSLOG(netsurf, INFO, "No document to dump");
			return NSERROR_DOM;
		}

		exc = dom_document_get_document_element(htmlc->document, (void *) &html);
		if ((exc != DOM_NO_ERR) || (html == NULL)) {
			NSLOG(netsurf, INFO, "Unable to obtain root node");
			return NSERROR_DOM;
		}

		ret = libdom_dump_structure(html, f, 0);

		NSLOG(netsurf, INFO, "DOM structure dump returning %d", ret);

		dom_node_unref(html);
	}

	return ret;
}


#if ALWAYS_DUMP_FRAMESET
/**
 * Print a frameset tree to stderr.
 */

static void
html_dump_frameset(struct content_html_frames *frame, unsigned int depth)
{
	unsigned int i;
	int row, col, index;
	const char *unit[] = {"px", "%", "*"};
	const char *scrolling[] = {"auto", "yes", "no"};

	assert(frame);

	fprintf(stderr, "%p ", frame);

	fprintf(stderr, "(%i %i) ", frame->rows, frame->cols);

	fprintf(stderr, "w%g%s ", frame->width.value, unit[frame->width.unit]);
	fprintf(stderr, "h%g%s ", frame->height.value,unit[frame->height.unit]);
	fprintf(stderr, "(margin w%i h%i) ",
			frame->margin_width, frame->margin_height);

	if (frame->name)
		fprintf(stderr, "'%s' ", frame->name);
	if (frame->url)
		fprintf(stderr, "<%s> ", frame->url);

	if (frame->no_resize)
		fprintf(stderr, "noresize ");
	fprintf(stderr, "(scrolling %s) ", scrolling[frame->scrolling]);
	if (frame->border)
		fprintf(stderr, "border %x ",
				(unsigned int) frame->border_colour);

	fprintf(stderr, "\n");

	if (frame->children) {
		for (row = 0; row != frame->rows; row++) {
			for (col = 0; col != frame->cols; col++) {
				for (i = 0; i != depth; i++)
					fprintf(stderr, "  ");
				fprintf(stderr, "(%i %i): ", row, col);
				index = (row * frame->cols) + col;
				html_dump_frameset(&frame->children[index],
						depth + 1);
			}
		}
	}
}

#endif

/**
 * Retrieve HTML document tree
 *
 * \param h  HTML content to retrieve document tree from
 * \return Pointer to document tree
 */
dom_document *html_get_document(hlcache_handle *h)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);

	return c->document;
}

/**
 * Retrieve box tree
 *
 * \param h  HTML content to retrieve tree from
 * \return Pointer to box tree
 *
 * \todo This API must die, as must all use of the box tree outside of
 *         HTML content handler
 */
struct box *html_get_box_tree(hlcache_handle *h)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);

	return c->layout;
}

/* Persistent on-disk debug log (frontends/kolibrios/kolibri_debug.c). */
extern void nsk_log(const char *str);

/**
 * One line per interesting box: how its declared width compares with the
 * width it actually got, and the intrinsic contributions that drove it.
 */
/* Subtree currently being dumped in full (see NSK_DUMP_SUBTREE). */
static int nsk_dump_all;

/* Class substring that switches the dump from "interesting boxes only" to
 * "every box, whatever it is" for that element and everything under it.
 * Empty string = keep the filtered dump everywhere.
 *
 * Left pointing at a Gitea-only class, this silently produced an empty dump on
 * every other site: nothing matched, so nsk_dump_all never flipped and F9 was
 * indistinguishable from a dead key. Keep it empty by default and set it only
 * while chasing one specific element. */
#define NSK_DUMP_SUBTREE ""

static void nsk_dump_box_widths_r(struct box *box, int depth, int *budget)
{
	static const char * const types[] = {
		/* must track box_type in html/box.h exactly */
		"BLOCK", "INLINE_CONTAINER", "INLINE", "TABLE", "TABLE_ROW",
		"TABLE_CELL", "TABLE_ROW_GROUP", "FLOAT_LEFT", "FLOAT_RIGHT",
		"INLINE_BLOCK", "BR", "TEXT", "INLINE_END", "NONE",
		"FLEX", "INLINE_FLEX"
	};
	struct box *child;
	char line[512];
	css_fixed cssw = 0;
	css_unit unit = CSS_UNIT_PX;
	enum css_width_e wtype = CSS_WIDTH_AUTO;
	bool interesting;
	int entered_subtree = 0;

	if (box == NULL || *budget <= 0)
		return;

	if (box->style != NULL)
		wtype = css_computed_width(box->style, &cssw, &unit);

	/* Entering the subtree of interest: dump everything below here. */
	if (NSK_DUMP_SUBTREE[0] != '\0' && nsk_dump_all == 0 &&
			box->node != NULL) {
		dom_string *cls = NULL;

		dom_element_get_attribute((dom_element *) box->node,
				corestring_dom_class, &cls);
		if (cls != NULL) {
			if (strstr(dom_string_data(cls),
					NSK_DUMP_SUBTREE) != NULL) {
				nsk_dump_all = 1;
				entered_subtree = 1;
			}
			dom_string_unref(cls);
		}
	}

	/* Boxes that declare a width, flex boxes (where a declared width most
	 * often fails to survive), and replaced boxes (images: their used size
	 * vs the declared aspect-ratio). */
	interesting = nsk_dump_all ||
			(wtype == CSS_WIDTH_SET) ||
			box->type == BOX_FLEX ||
			box->type == BOX_INLINE_FLEX ||
			box->type == BOX_GRID ||
			box->type == BOX_INLINE_GRID ||
			box->type == BOX_INLINE_CONTAINER ||
			box->object != NULL ||
			/* flex items: they carry the layout positions, and an
			 * auto-width wrapper between the container and the real
			 * card is exactly where a declared width gets lost. */
			(box->parent != NULL &&
			 (box->parent->type == BOX_FLEX ||
			  box->parent->type == BOX_INLINE_FLEX ||
			  box->parent->type == BOX_GRID ||
			  box->parent->type == BOX_INLINE_GRID));

	if (interesting) {
		char decl[40];

		if (wtype != CSS_WIDTH_SET) {
			snprintf(decl, sizeof(decl), "auto");
		} else if (unit == CSS_UNIT_PCT) {
			snprintf(decl, sizeof(decl), "%d%%", FIXTOINT(cssw));
		} else {
			snprintf(decl, sizeof(decl), "%dpx", FIXTOINT(cssw));
		}

		char extra[96];
		char why[48];

		/* Why a flex item's automatic minimum came out as it did:
		 * overflow (non-visible zeroes it per css-flexbox-1 4.5),
		 * an explicit min-width, and the box's position. */
		{
			css_fixed mv = 0;
			css_unit mu = CSS_UNIT_PX;
			int ovf = -1, mwt = -1, pos = -1;

			if (box->style != NULL) {
				ovf = (int) css_computed_overflow_x(box->style);
				mwt = (int) css_computed_min_width(box->style,
						&mv, &mu);
				pos = (int) css_computed_position(box->style);
			}
			snprintf(why, sizeof(why), " ovf=%d mw=%d pos=%d%s",
				ovf, mwt, pos,
				(box->parent != NULL &&
				 (box->parent->type == BOX_FLEX ||
				  box->parent->type == BOX_INLINE_FLEX ||
				  box->parent->type == BOX_GRID ||
				  box->parent->type == BOX_INLINE_GRID)) ?
					" FLEXITEM" : "");
		}

		extra[0] = '\0';
		if (box->object != NULL) {
			/* Declared aspect-ratio, as w/h * 1000 (-1 = auto),
			 * and the object's intrinsic size for comparison. */
			css_fixed arn = 0, ard = 0;
			long ar = -1;

			if (box->style != NULL &&
			    css_computed_aspect_ratio(box->style, &arn, &ard) ==
					CSS_ASPECT_RATIO_SET && ard > 0) {
				ar = (long) FIXTOINT(
					FDIV(FMUL(arn, INTTOFIX(1000)), ard));
			}
			snprintf(extra, sizeof(extra), " OBJ intr=%dx%d ar=%ld",
				content_get_width(box->object),
				content_get_height(box->object), ar);
		}

		/* The element's tag and class, so a box can be tied back to the
		 * markup without counting siblings. */
		char who[160];

		who[0] = '\0';
		if (box->node != NULL) {
			dom_node_type nt = DOM_ELEMENT_NODE;
			dom_string *tag = NULL, *cls = NULL;

			dom_node_get_node_type(box->node, &nt);
			if (nt != DOM_ELEMENT_NODE)
				goto no_node;

			dom_node_get_node_name(box->node, &tag);
			dom_element_get_attribute((dom_element *) box->node,
					corestring_dom_class, &cls);
			snprintf(who, sizeof(who), " <%.14s.%.48s>",
				tag != NULL ? dom_string_data(tag) : "?",
				cls != NULL ? dom_string_data(cls) : "");
			if (tag != NULL)
				dom_string_unref(tag);
			if (cls != NULL)
				dom_string_unref(cls);
		}
no_node:

		/* Declared height / min-height: which of them, if either, is
		 * what the used height ended up obeying. */
		{
			css_fixed hv = 0, mhv = 0;
			css_unit hu = CSS_UNIT_PX, mhu = CSS_UNIT_PX;
			char t[56];

			if (box->style != NULL &&
			    css_computed_height(box->style, &hv, &hu) ==
					CSS_HEIGHT_SET) {
				snprintf(t, sizeof(t), " dh=%d%s", FIXTOINT(hv),
					hu == CSS_UNIT_PCT ? "%" : "px");
				strncat(who, t, sizeof(who) - strlen(who) - 1);
			}
			if (box->style != NULL &&
			    css_computed_min_height(box->style, &mhv, &mhu) ==
					CSS_MIN_HEIGHT_SET) {
				snprintf(t, sizeof(t), " dmh=%d%s",
					FIXTOINT(mhv),
					mhu == CSS_UNIT_PCT ? "%" : "px");
				strncat(who, t, sizeof(who) - strlen(who) - 1);
			}
		}

		/* The translation part of `transform`, if any. */
		{
			const css_computed_transform_item *ti = NULL;

			if (box_transform_items(box, box->style, &ti)) {
				int k;

				for (k = 0; ti[k].type !=
						CSS_TRANSFORM_FN_END; k++) {
					char t[48];

					if (ti[k].type !=
					    CSS_TRANSFORM_FN_TRANSLATE)
						continue;

					snprintf(t, sizeof(t), " TR=%d/%d,%d/%d",
						FIXTOINT(ti[k].args[0]),
						ti[k].units[0],
						FIXTOINT(ti[k].args[1]),
						ti[k].units[1]);
					strncat(who, t,
						sizeof(who) - strlen(who) - 1);
				}
			}
		}

		/* desc_* are the descendant bboxes (valid post-layout): they
		 * say how far content actually reaches past the box, which is
		 * what decides scrollbar presence and what overlaps neighbours. */
		snprintf(line, sizeof(line),
			"BOXW d=%d %s decl=%s used=%d min=%d max=%d x=%d y=%d h=%d "
			"pad=%d,%d bor=%d,%d desc=%d,%d..%d,%d%s%s%s\n",
			depth,
			(box->type < (sizeof(types) / sizeof(types[0]))) ?
				types[box->type] : "?",
			decl, box->width, box->min_width, box->max_width,
			box->x, box->y, box->height,
			box->padding[TOP], box->padding[BOTTOM],
			box->border[TOP].width, box->border[BOTTOM].width,
			box->descendant_x0, box->descendant_y0,
			box->descendant_x1, box->descendant_y1,
			who, why, extra);
		nsk_log(line);
		(*budget)--;
	}

	for (child = box->children; child != NULL; child = child->next)
		nsk_dump_box_widths_r(child, depth + 1, budget);

	if (entered_subtree)
		nsk_dump_all = 0;
}

/* exported interface documented in html/html_save.h */
void nsk_dump_box_widths(hlcache_handle *h)
{
	struct box *root;
	int budget = 1400;	/* keep the log readable/bounded */

	if (h == NULL) {
		nsk_log("BOXW: no content\n");
		return;
	}

	root = html_get_box_tree(h);
	if (root == NULL) {
		nsk_log("BOXW: no box tree\n");
		return;
	}

	nsk_log("BOXW ==== box width dump start ====\n");
	nsk_dump_box_widths_r(root, 0, &budget);
	nsk_log("BOXW ==== box width dump end ====\n");
}


/** Upper bound on the fields the Tab cycle will visit on one page. */
#define NSK_MAX_TEXT_INPUTS 128

/**
 * Collect the page's laid-out text-entry fields in document order.
 */
static void
nsk_collect_text_inputs(struct box *box, struct box **list, int *count)
{
	struct box *child;

	if (box == NULL || *count >= NSK_MAX_TEXT_INPUTS)
		return;

	if (box->gadget != NULL &&
	    (box->gadget->type == GADGET_TEXTBOX ||
	     box->gadget->type == GADGET_TEXTAREA ||
	     box->gadget->type == GADGET_PASSWORD) &&
	    box->gadget->data.text.ta != NULL) {
		list[(*count)++] = box;
	}

	for (child = box->children; child != NULL; child = child->next)
		nsk_collect_text_inputs(child, list, count);

	/* Floated boxes hang off their own list, not off children, so a
	 * float:left search box would otherwise be skipped. */
	for (child = box->float_children; child != NULL;
	     child = child->next_float)
		nsk_collect_text_inputs(child, list, count);
}


/* exported interface documented in html/html_save.h */
bool nsk_focus_text_input(hlcache_handle *h, int dir, bool from_outside)
{
	html_content *htmlc;
	struct box *list[NSK_MAX_TEXT_INPUTS];
	int count = 0;
	int cur = -1;
	int i;

	if (h == NULL || content_get_type(h) != CONTENT_HTML)
		return false;

	htmlc = (html_content *) hlcache_handle_get_content(h);
	if (htmlc == NULL || htmlc->layout == NULL)
		return false;

	nsk_collect_text_inputs(htmlc->layout, list, &count);
	if (count == 0)
		return false;

	if (!from_outside && htmlc->focus_type == HTML_FOCUS_TEXTAREA) {
		/* Against the CURRENT box: a re-box since the field was focused
		 * left focus_owner naming a retired one, which matches nothing
		 * in the list and restarts the cycle from the top. */
		struct box *cur_box = html_focused_textarea_box(htmlc);

		for (i = 0; cur_box != NULL && i < count; i++) {
			if (list[i] == cur_box) {
				cur = i;
				break;
			}
		}
	}

	/* Entering the page (or tabbing from somewhere that is not a field at
	 * all) starts at the end the cycle is travelling towards. */
	i = (cur == -1) ? ((dir < 0) ? count - 1 : 0) : cur + dir;

	if (cur != -1)
		textarea_set_caret(list[cur]->gadget->data.text.ta, -1);

	if (i < 0 || i >= count)
		return false;	/* off the end: caller takes the focus back */

	textarea_set_caret(list[i]->gadget->data.text.ta, 0);

	return true;
}


/**
 * Run a snippet of JavaScript in the page's own thread (ColibriOS F7).
 *
 * Asking a loaded page a question -- did this framework mount, what does this
 * element look like now, is this global defined -- otherwise costs a rebuild
 * per question, and each rebuild answers exactly one. www.bbc.com executes its
 * entire bundle without an error and then changes nothing, which is a state
 * that can only be told apart from "never ran" by interrogating the live page.
 *
 * The snippet runs like any other classic script: its console output reaches
 * the log through the ordinary JSLOG path, and js_exec drains the microtask
 * queue on the way out, so promise continuations it starts do run.
 */
void nsk_js_probe(hlcache_handle *h, const char *src, size_t len)
{
	html_content *htmlc;

	if (h == NULL || content_get_type(h) != CONTENT_HTML) {
		nsk_log("PROBE no html content\n");
		return;
	}

	htmlc = (html_content *) hlcache_handle_get_content(h);
	if (htmlc == NULL) {
		nsk_log("PROBE no content\n");
		return;
	}

	/* No thread means scripting is off for this page, or nothing has
	 * needed one yet -- either way there is nothing to ask. */
	if (htmlc->jsthread == NULL) {
		nsk_log("PROBE no jsthread (JS disabled?)\n");
		return;
	}

	nsk_log("PROBE ==== begin ====\n");
	js_exec(htmlc->jsthread, (const uint8_t *) src, len, "probe.js");
	nsk_log("PROBE ==== end ====\n");
}


/* Write every inline <style> in the document to \a path.
 *
 * A page that inlines its route CSS -- chatgpt.com's mobile-web shell puts
 * 150 KB of it in two <style> elements -- is opaque from outside the VM: the
 * text never becomes a fetchable URL, it is not in the disc cache, and the
 * server hands a host client a different shell, so `curl` cannot get it
 * either. Without it a layout question ends at "some rule we cannot see must
 * say otherwise". The DOM still holds the text, so F8 can just write it out.
 *
 * External sheets are deliberately not dumped: those have URLs, and the URLs
 * are in the log.
 */
/* Ceiling on one F8 style dump, and how many distinct sheets it remembers.
 *
 * www.ibm.com/us-en mounts ~200 web components, and Carbon gives each its
 * own inline <style> -- overwhelmingly the SAME text over and over. The dump
 * wrote every copy: 81 MB, through newlib onto FAT16 in the guest, which is
 * where "F8 takes five minutes, far longer than on any other page" came
 * from. The box tree beside it is 2.4 MB and writes in seconds.
 *
 * So write each distinct sheet once and stop at the cap. Both limits are
 * about the dump being READ by a person; 8 MB is already more CSS than
 * anyone opens, and a page that needs more than 512 distinct sheets to
 * explain one box is not going to be explained by the 513th. */
#define NSK_STYLEDUMP_MAX_BYTES (8u * 1024u * 1024u)
#define NSK_STYLEDUMP_MAX_SEEN  512

/* FNV-1a over the sheet text: only ever compared against other hashes of
 * the same function, so a collision costs one skipped duplicate in a debug
 * dump -- which the "seen as #%u" line still points at. */
static uint32_t nsk_styledump_hash(const uint8_t *d, size_t len)
{
	uint32_t hv = 2166136261u;
	size_t k;

	for (k = 0; k < len; k++) {
		hv = (hv ^ d[k]) * 16777619u;
	}
	return hv;
}

/* \return the 1-based index this text was first written as, or 0 if it is
 * new (in which case it is recorded). */
static unsigned int nsk_styledump_seen(uint32_t *seen, unsigned int *n_seen,
				       uint32_t hv)
{
	unsigned int k;

	for (k = 0; k < *n_seen; k++) {
		if (seen[k] == hv) {
			return k + 1;
		}
	}
	if (*n_seen < NSK_STYLEDUMP_MAX_SEEN) {
		seen[(*n_seen)++] = hv;
	}
	return 0;
}

void nsk_dump_inline_styles(hlcache_handle *h, const char *path)
{
	html_content *htmlc;
	dom_nodelist *styles = NULL;
	dom_string *tag = NULL;
	uint32_t n = 0, i;
	FILE *f;
	uint32_t *seen;
	unsigned int n_seen = 0;
	unsigned int dup = 0, capped = 0;
	size_t written = 0;

	if (h == NULL || content_get_type(h) != CONTENT_HTML) {
		nsk_log("STYLEDUMP no html content\n");
		return;
	}

	htmlc = (html_content *) hlcache_handle_get_content(h);
	if (htmlc == NULL || htmlc->document == NULL) {
		nsk_log("STYLEDUMP no document\n");
		return;
	}

	if (dom_string_create((const uint8_t *) "style", 5, &tag) !=
			DOM_NO_ERR) {
		return;
	}

	if (dom_document_get_elements_by_tag_name(htmlc->document, tag,
			&styles) != DOM_NO_ERR || styles == NULL) {
		dom_string_unref(tag);
		nsk_log("STYLEDUMP no <style> elements\n");
		return;
	}
	dom_string_unref(tag);

	dom_nodelist_get_length(styles, &n);

	/* Failure just means no de-duplication; the cap still holds. */
	seen = calloc(NSK_STYLEDUMP_MAX_SEEN, sizeof(*seen));

	f = fopen(path, "wb");
	if (f == NULL) {
		char b[300];
		snprintf(b, sizeof(b), "STYLEDUMP cannot write %s\n", path);
		nsk_log(b);
		free(seen);
		dom_nodelist_unref(styles);
		return;
	}

	for (i = 0; i < n; i++) {
		dom_node *node = NULL;
		dom_string *text = NULL;

		if (dom_nodelist_item(styles, i, &node) != DOM_NO_ERR ||
				node == NULL)
			continue;

		if (dom_node_get_text_content(node, &text) == DOM_NO_ERR &&
				text != NULL) {
			/* Which tree the sheet is bound to. A <style> inside a
			 * shadow root is scoped to it and cannot reach the
			 * document, so "styles that are plainly there and
			 * plainly do not apply" is answered right here. */
			uint32_t sc = 0, hs = 0;
			uint32_t slots[CSS_MAX_SLOT_SCOPES];
			uint32_t n_slots = 0;

			size_t tlen = dom_string_byte_length(text);
			unsigned int first = 0;

			html_css_node_scope(node, &sc, &hs, slots, &n_slots);

			if (seen != NULL && tlen > 0) {
				first = nsk_styledump_seen(seen, &n_seen,
					nsk_styledump_hash(
						(const uint8_t *)
						dom_string_data(text), tlen));
			}

			fprintf(f, "/* ==== <style> %u of %u, %u bytes, "
				"scope=%u ==== */\n",
				(unsigned) i + 1, (unsigned) n,
				(unsigned) tlen, (unsigned) sc);

			if (first != 0) {
				fprintf(f, "/* identical to <style> #%u above "
					"-- not repeated */\n", first);
				dup++;
			} else if (written + tlen > NSK_STYLEDUMP_MAX_BYTES) {
				fputs("/* dump size cap reached "
				      "-- body omitted */\n", f);
				capped++;
			} else {
				fwrite(dom_string_data(text), 1, tlen, f);
				fputs("\n", f);
				written += tlen;
			}
			dom_string_unref(text);
		}

		dom_node_unref(node);
	}

	fclose(f);
	free(seen);

	{
		char b[160];

		snprintf(b, sizeof(b),
			 "STYLEDUMP styles=%u written=%uK dup=%u capped=%u\n",
			 (unsigned) n, (unsigned) (written / 1024), dup, capped);
		nsk_log(b);
	}

	/* Then every SLOT of the selection context, from the sheet content
	 * itself rather than from the DOM.
	 *
	 * The <style> walk above answers for text that is in the document,
	 * and that is not the same set: a CSS-in-JS runtime can hand libcss
	 * rules the element's text never held (insertRule into a sheet whose
	 * node was since removed, an @import'ed child, a sheet built and
	 * dropped inside one script), and an internal x-ns-css slot outlives
	 * the node it came from. www.airbnb.com is the case that asked for
	 * it: the log showed eight slots where the DOM showed three <style>
	 * elements, and the rule that put `width: 1rem` on every <div> was in
	 * none of the three. */
	if (htmlc->stylesheets != NULL) {
		unsigned int si;

		f = fopen(path, "ab");
		for (si = 0; f != NULL && si < htmlc->stylesheet_count; si++) {
			struct html_stylesheet *hs = &htmlc->stylesheets[si];
			const uint8_t *data;
			nsurl *surl;
			size_t dlen = 0;

			if (hs->sheet == NULL)
				continue;
			data = content_get_source_data(hs->sheet, &dlen);
			surl = hlcache_handle_get_url(hs->sheet);

			fprintf(f, "\n/* ==== sheet slot %u, %u bytes, "
				"unused=%d %.200s ==== */\n",
				si, (unsigned) dlen, (int) hs->unused,
				surl != NULL ? nsurl_access(surl) : "?");
			if (data != NULL && dlen > 0) {
				if (written + dlen > NSK_STYLEDUMP_MAX_BYTES) {
					fputs("/* dump size cap reached "
					      "-- body omitted */", f);
				} else {
					fwrite(data, 1, dlen, f);
					written += dlen;
				}
			}
			fputs("\n", f);
		}
		if (f != NULL)
			fclose(f);
	}

	dom_nodelist_unref(styles);

	{
		char b[300];
		snprintf(b, sizeof(b), "STYLEDUMP %u <style> + %u slots -> %s\n",
			(unsigned) n, (unsigned) htmlc->stylesheet_count, path);
		nsk_log(b);
	}
}

/**
 * Retrieve the charset of an HTML document
 *
 * \param c Content to retrieve charset from
 * \param op The content encoding operation to perform.
 * \return Pointer to charset, or NULL
 */
static const char *html_encoding(const struct content *c, enum content_encoding_type op)
{
	html_content *html = (html_content *) c;
	static char enc_token[10] = "Encoding0";

	assert(html != NULL);

	if (op == CONTENT_ENCODING_SOURCE) {
		enc_token[8] = '0' + html->encoding_source;
		return messages_get(enc_token);
	}

	return html->encoding;
}


/**
 * Retrieve framesets used in an HTML document
 *
 * \param h  Content to inspect
 * \return Pointer to framesets, or NULL if none
 */
struct content_html_frames *html_get_frameset(hlcache_handle *h)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);

	return c->frameset;
}

/**
 * Retrieve iframes used in an HTML document
 *
 * \param h  Content to inspect
 * \return Pointer to iframes, or NULL if none
 */
struct content_html_iframe *html_get_iframe(hlcache_handle *h)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);

	return c->iframe;
}

/* exported interface documented in html/html.h */
struct jsthread *html_get_jsthread(hlcache_handle *h)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	if (c == NULL || content_get_type(h) != CONTENT_HTML) {
		return NULL;
	}

	return c->jsthread;
}

/* exported interface documented in html/html.h */
bool html_box_conversion_active(hlcache_handle *h)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	if (c == NULL) {
		return false;
	}

	return c->box_conversion_context != NULL;
}

/**
 * Retrieve an HTML content's base URL
 *
 * \param h  Content to retrieve base target from
 * \return Pointer to URL
 */
nsurl *html_get_base_url(hlcache_handle *h)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);

	return c->base_url;
}

/**
 * Retrieve an HTML content's base target
 *
 * \param h  Content to retrieve base target from
 * \return Pointer to target, or NULL if none
 */
const char *html_get_base_target(hlcache_handle *h)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);

	return c->base_target;
}


/**
 * Retrieve layout coordinates of box with given id
 *
 * \param h        HTML document to search
 * \param frag_id  String containing an element id
 * \param x        Updated to global x coord iff id found
 * \param y        Updated to global y coord iff id found
 * \return  true iff id found
 */
bool html_get_id_offset(hlcache_handle *h, lwc_string *frag_id, int *x, int *y)
{
	struct box *pos;
	struct box *layout;

	if (content_get_type(h) != CONTENT_HTML)
		return false;

	layout = html_get_box_tree(h);

	if ((pos = box_find_by_id(layout, frag_id)) != 0) {
		box_coords(pos, x, y);
		return true;
	}
	return false;
}

/* ------------------------------------------------------------------ *
 * On-demand style selection for elements that generated no box.
 *
 * getComputedStyle() must answer for ANY element in a document --
 * <head>, children of display:none subtrees, elements in an iframe that
 * has not been laid out -- but the box tree only carries styles for the
 * rendered ones. When there is no box, the style is selected here
 * directly, composing against the parent element's style up the chain,
 * and cached on the node until the next restyle-worthy DOM change
 * (style_cache_generation, same clock the box style cache runs on).
 */

struct html_unboxed_style_cache {
	css_select_results *styles;
	uint32_t generation;
};

static void html_unboxed_style_user_data_handler(dom_node_operation operation,
		dom_string *key, void *data, struct dom_node *src,
		struct dom_node *dst)
{
	struct html_unboxed_style_cache *entry = data;

	(void)src;
	(void)dst;

	if (dom_string_isequal(
		    corestring_dom___ns_key_unboxed_style_node_data,
		    key) == false || entry == NULL)
		return;

	/* The cache is not carried across clones/imports; only tidy up
	 * when the owning node goes away. */
	if (operation == DOM_NODE_DELETED) {
		css_select_results_destroy(entry->styles);
		free(entry);
	}
}

/* exported interface documented in html/box_construct.h */
/* KNOWN GAP: only this element's entry. A descendant that was itself asked
 * about while boxless holds a style composed against the parent's OLD one, so
 * an inline write of an INHERITED property (font-size, color) on a boxless
 * ancestor still reads stale below it. Retiring the subtree here would put an
 * O(subtree) walk on the inline-style path, which React exercises on every
 * commit; html_style_cache_drop_tree() already covers the callers that can
 * afford it. */
void html_unboxed_style_drop(struct dom_node *n)
{
	struct html_unboxed_style_cache *entry = NULL;
	void *old = NULL;

	if (n == NULL)
		return;

	if (dom_node_get_user_data(n,
			corestring_dom___ns_key_unboxed_style_node_data,
			&entry) != DOM_NO_ERR || entry == NULL)
		return;

	/* The handler above only frees on DOM_NODE_DELETED, so a replacement
	 * (this one included) hands the old entry back to be freed here. */
	dom_node_set_user_data(n,
			corestring_dom___ns_key_unboxed_style_node_data,
			NULL, NULL, &old);

	css_select_results_destroy(entry->styles);
	free(entry);
}

/**
 * The selection context a cascade query should use.
 *
 * Normally the content's own, but before conversion finishes there is none,
 * and a script asking for a computed style then would otherwise be told the
 * element has no style at all.  A provisional context is built from the
 * sheets that HAVE arrived -- which during parsing is the UA sheet plus
 * whatever the head has already yielded, and that is what the cascade would
 * have said at that moment anyway.
 *
 * Rebuilt when the sheet count moves, so a <link> completing mid-parse is
 * picked up; thrown away the moment the real context appears, along with
 * every style selected against it (the cache generation moves with it).
 *
 * \param c  the content
 * \return the context to select with, or NULL if none can be had
 */
static css_select_ctx *html_probe_select_ctx(html_content *c)
{
	/* Re-entry guard.  Building a context collects the document's
	 * custom-property palette, and anything on that path that asked for
	 * a computed style would arrive back here with the context still
	 * unbuilt and start a second build -- which does not terminate.
	 * Nothing does today; the cost of being sure is one flag. */
	static bool building;
	css_select_ctx *fresh = NULL;

	if (c->select_ctx != NULL) {
		if (c->kos_probe_select_ctx != NULL) {
			css_select_ctx_destroy(c->kos_probe_select_ctx);
			c->kos_probe_select_ctx = NULL;
			html_style_cache_flush(c);
		}
		return c->select_ctx;
	}

	if (c->stylesheets == NULL ||
	    c->stylesheets[STYLESHEET_BASE].sheet == NULL) {
		/* Without the UA sheet there is no cascade worth the name;
		 * this is the same gate the real build applies. */
		return NULL;
	}

	/* A base sheet still in flight is skipped by the build (SELCTX
	 * skip-inflight), and its completion before conversion bumps no
	 * generation -- so a context built without default.css would be
	 * reused for the rest of the parse. Rebuild the moment the sheet is
	 * there. */
	if (c->kos_probe_select_ctx != NULL &&
	    c->kos_probe_sheet_gen == c->kos_sheet_generation &&
	    (c->kos_probe_had_base ||
	     content_get_status(c->stylesheets[STYLESHEET_BASE].sheet) !=
	     CONTENT_STATUS_DONE)) {
		return c->kos_probe_select_ctx;
	}

	/* @media conditions are evaluated while the context is built, so the
	 * viewport has to be known first -- the same ordering the real build
	 * documents. */
	html_get_dimensions(c);

	if (building) {
		return NULL;
	}

	building = true;
	if (html_css_new_selection_context(c, &fresh) != NSERROR_OK) {
		fresh = NULL;
	}
	building = false;

	if (fresh == NULL) {
		return NULL;
	}

	if (c->kos_probe_select_ctx != NULL) {
		css_select_ctx_destroy(c->kos_probe_select_ctx);
	}
	c->kos_probe_select_ctx = fresh;
	c->kos_probe_sheet_gen = c->kos_sheet_generation;
	c->kos_probe_had_base =
		(content_get_status(c->stylesheets[STYLESHEET_BASE].sheet) ==
		 CONTENT_STATUS_DONE);

	/* Anything selected against the previous provisional context was
	 * selected against fewer sheets. */
	html_style_cache_flush(c);

	return c->kos_probe_select_ctx;
}


/* Run the cascade for one element against \a parent_style / \a root_style,
 * inline `style` attribute included. The caller owns the result. */
static css_select_results *html_select_element_style(html_content *c,
		dom_node *node, css_select_ctx *select_ctx,
		const css_computed_style *parent_style,
		const css_computed_style *root_style)
{
	dom_string *s = NULL;
	css_stylesheet *inline_style = NULL;
	css_select_results *styles;
	nscss_select_ctx ctx;

	if (nsoption_bool(author_level_css)) {
		if (dom_element_get_attribute((dom_element *)node,
				corestring_dom_style, &s) != DOM_NO_ERR)
			s = NULL;
	}
	if (s != NULL) {
		inline_style = nscss_create_inline_style(
				(const uint8_t *)dom_string_data(s),
				dom_string_byte_length(s),
				c->encoding,
				nsurl_access(c->base_url),
				c->quirks != DOM_DOCUMENT_QUIRKS_MODE_NONE);
		dom_string_unref(s);
		if (inline_style == NULL)
			return NULL;
	}

	ctx.ctx = select_ctx;
	ctx.quirks = (c->quirks == DOM_DOCUMENT_QUIRKS_MODE_FULL);
	ctx.base_url = c->base_url;
	ctx.universal = c->universal;
	ctx.root_style = root_style;
	ctx.parent_style = parent_style;
	ctx.hover_node = c->hover_node;
	ctx.focus_node = html_get_focused_node(c);

	styles = nscss_get_style(&ctx, node, &c->media, &c->unit_len_ctx,
			inline_style);

	if (inline_style != NULL)
		css_stylesheet_destroy(inline_style);

	return styles;
}

static const css_computed_style *
html_unboxed_style_for_element(html_content *c, dom_node *node, int depth)
{
	struct box *box;
	dom_node_type type;
	struct html_unboxed_style_cache *entry = NULL;
	dom_node *parent = NULL;
	dom_document *doc = NULL;
	dom_element *root = NULL;
	const css_computed_style *parent_style = NULL;
	const css_computed_style *root_style = NULL;
	css_select_results *styles;
	css_select_ctx *select_ctx;

	if (node == NULL || depth > 128)
		return NULL;

	select_ctx = html_probe_select_ctx(c);
	if (select_ctx == NULL)
		return NULL;

	if (dom_node_get_node_type(node, &type) != DOM_NO_ERR ||
	    type != DOM_ELEMENT_NODE)
		return NULL;

	box = box_for_node(node);
	if (box != NULL && box->style != NULL)
		return box->style;

	if (dom_node_get_user_data(node,
			corestring_dom___ns_key_unboxed_style_node_data,
			&entry) == DOM_NO_ERR && entry != NULL &&
	    entry->generation == c->style_cache_generation)
		return entry->styles->styles[CSS_PSEUDO_ELEMENT_NONE];

	/* Parent element's style; NULL when this is the root element.
	 *
	 * The FLAT-tree parent (html/shadow.c), which is what inheritance
	 * runs over: a slotted node inherits from its slot, the top of a
	 * shadow tree from its host. The DOM parent of the latter is the
	 * template's content fragment -- not an element -- so this walk
	 * selected the node as if it were a root, with no parent style at
	 * all. reddit.com's "..." menu: its <rpl-popper> (display:contents,
	 * top of <rpl-dropdown>'s shadow) answered getComputedStyle() with
	 * "" for display and position, and floating-ui's composed
	 * offsetParent polyfill read '' !== 'static' as "positioned" and
	 * measured the popup against a box that does not exist. */
	parent = html_shadow_parent(node);
	if (parent != NULL) {
		dom_node_type ptype;

		if (dom_node_get_node_type(parent, &ptype) == DOM_NO_ERR &&
		    ptype == DOM_ELEMENT_NODE) {
			parent_style = html_unboxed_style_for_element(
					c, parent, depth + 1);
			if (parent_style == NULL) {
				dom_node_unref(parent);
				return NULL;
			}
		}
		dom_node_unref(parent);
	}

	/* Root element's style, for rem units and :root-relative bits. */
	if (parent_style != NULL &&
	    dom_node_get_owner_document(node, &doc) == DOM_NO_ERR &&
	    doc != NULL) {
		if (dom_document_get_document_element(doc, &root) ==
			    DOM_NO_ERR && root != NULL) {
			if ((dom_node *)root != node) {
				root_style = html_unboxed_style_for_element(
						c, (dom_node *)root,
						depth + 1);
			}
			dom_node_unref(root);
		}
		dom_node_unref(doc);
	}

	styles = html_select_element_style(c, node, select_ctx,
			parent_style, root_style);
	if (styles == NULL)
		return NULL;

	entry = malloc(sizeof(*entry));
	if (entry == NULL) {
		css_select_results_destroy(styles);
		return NULL;
	}
	entry->styles = styles;
	entry->generation = c->style_cache_generation;

	{
		void *old = NULL;

		if (dom_node_set_user_data(node,
				corestring_dom___ns_key_unboxed_style_node_data,
				entry, html_unboxed_style_user_data_handler,
				&old) != DOM_NO_ERR) {
			css_select_results_destroy(styles);
			free(entry);
			return NULL;
		}
		if (old != NULL) {
			struct html_unboxed_style_cache *stale = old;

			css_select_results_destroy(stale->styles);
			free(stale);
		}
	}

	return entry->styles->styles[CSS_PSEUDO_ELEMENT_NONE];
}

/* The html_content owning a node's document, or NULL. */
static html_content *html_content_for_node(struct dom_node *node)
{
	dom_document *doc = NULL;
	dom_node_type type;
	html_content *htmlc = NULL;

	if (dom_node_get_node_type(node, &type) == DOM_NO_ERR &&
	    type == DOM_DOCUMENT_NODE) {
		doc = (dom_document *)dom_node_ref(node);
	} else if (dom_node_get_owner_document(node, &doc) != DOM_NO_ERR) {
		return NULL;
	}
	if (doc == NULL)
		return NULL;

	if (dom_node_get_user_data((dom_node *)doc,
			corestring_dom___ns_key_html_content_data,
			&htmlc) != DOM_NO_ERR)
		htmlc = NULL;

	dom_node_unref(doc);
	return htmlc;
}

/* Whether node's tree root is its owner document (i.e. it is connected). */
static bool html_node_is_connected(struct dom_node *node)
{
	dom_node *cur = dom_node_ref(node);
	dom_document *doc = NULL;
	bool connected = false;

	if (dom_node_get_owner_document(node, &doc) != DOM_NO_ERR ||
	    doc == NULL) {
		dom_node_type type;

		dom_node_unref(cur);
		/* The document node itself. */
		return dom_node_get_node_type(node, &type) == DOM_NO_ERR &&
		       type == DOM_DOCUMENT_NODE;
	}

	while (cur != NULL) {
		dom_node *up = NULL;

		if (cur == (dom_node *)doc) {
			connected = true;
			break;
		}
		if (dom_node_get_parent_node(cur, &up) != DOM_NO_ERR) {
			up = NULL;
		}
		dom_node_unref(cur);
		cur = up;
	}
	if (cur != NULL)
		dom_node_unref(cur);
	dom_node_unref(doc);

	return connected;
}

/* exported function documented in html/html.h */
void html_note_parse_time_var(struct dom_node *node, bool empty)
{
	html_content *c = html_content_for_node(node);

	if (c == NULL || c->kos_ever_had_layout)
		return;

	c->kos_pt_var_reads++;
	if (empty)
		c->kos_pt_var_empty++;
}

/* How many elements, over every live document, are carrying a box style
 * older than their inline `style` attribute.
 *
 * Zero on all but a handful of pages, and the whole point of keeping it: a
 * getComputedStyle() otherwise has to find its document before it can ask
 * whether anything is stale, and Google Sheets makes hundreds of thousands
 * of those calls. */
static unsigned int html_stale_style_total;

/* Forget the memoised fresh cascade, if any. */
static void html_stale_style_forget(html_content *c)
{
	if (c->kos_stale_style_results != NULL) {
		css_select_results_destroy(c->kos_stale_style_results);
		c->kos_stale_style_results = NULL;
	}
	c->kos_stale_style_node = NULL;
}

/* exported function documented in html/html.h */
void html_note_stale_style(html_content *c, struct dom_node *node)
{
	unsigned int i;

	if (c == NULL || node == NULL)
		return;

	for (i = 0; i < c->kos_stale_style_count; i++) {
		if (c->kos_stale_style[i] == node)
			break;
	}
	if (i == c->kos_stale_style_count &&
	    c->kos_stale_style_count < HTML_STALE_STYLE_MAX) {
		c->kos_stale_style[c->kos_stale_style_count++] = node;
		html_stale_style_total++;
	}

	/* Whatever was memoised was selected before this write. */
	html_stale_style_forget(c);
}

/* exported function documented in html/html.h */
void html_clear_stale_styles(html_content *c)
{
	if (c == NULL)
		return;

	if (html_stale_style_total >= c->kos_stale_style_count)
		html_stale_style_total -= c->kos_stale_style_count;
	else
		html_stale_style_total = 0;
	c->kos_stale_style_count = 0;
	html_stale_style_forget(c);
}

/* The style \a node WOULD have if the pending re-box had run, or NULL when
 * the box's own style is current.
 *
 * Only elements html_restyle_element_inplace() refused are considered, so the
 * ordinary read costs one pointer scan over a list that is empty on nearly
 * every page. The cascade itself runs against the PARENT's box style: the
 * parent is not one of the stale elements (an inline style reaches no other
 * element's selectors, only what this one passes down), so its box is
 * authoritative. */
static const css_computed_style *html_stale_style_for_node(html_content *c,
		struct dom_node *node)
{
	css_select_ctx *select_ctx;
	const css_computed_style *parent_style = NULL;
	dom_node *parent = NULL;
	unsigned int i;
	bool stale = false;

	if (c == NULL || c->kos_stale_style_count == 0)
		return NULL;

	for (i = 0; i < c->kos_stale_style_count; i++) {
		if (c->kos_stale_style[i] == node) {
			stale = true;
			break;
		}
	}
	if (stale == false)
		return NULL;

	if (c->kos_stale_style_node == node &&
	    c->kos_stale_style_results != NULL) {
		return c->kos_stale_style_results->styles[
				CSS_PSEUDO_ELEMENT_NONE];
	}

	select_ctx = c->select_ctx;
	if (select_ctx == NULL)
		select_ctx = html_probe_select_ctx(c);
	if (select_ctx == NULL)
		return NULL;

	/* Through html_computed_style_for_node() rather than off the parent's
	 * box: a `display: contents` parent has no box, and taking NULL for
	 * its style would answer this element with the INITIAL value of every
	 * inherited property -- an inherited colour or font-size read back as
	 * black and 16px. That function answers from the box where there is
	 * one and selects on demand where there is not, and it no longer
	 * consults the stale list, so this cannot recurse. */
	/* The flat-tree parent, as for html_unboxed_style_for_element(): a
	 * node at the top of a shadow tree has the content fragment for a
	 * DOM parent, and selected with no parent style at all. */
	parent = html_shadow_parent(node);
	if (parent != NULL) {
		dom_node_type ptype;

		if (dom_node_get_node_type(parent, &ptype) == DOM_NO_ERR &&
		    ptype == DOM_ELEMENT_NODE)
			parent_style = html_computed_style_for_node(parent);

		dom_node_unref(parent);
	}

	html_stale_style_forget(c);
	c->kos_stale_style_results = html_select_element_style(c, node,
			select_ctx, parent_style,
			c->unit_len_ctx.root_style);
	if (c->kos_stale_style_results == NULL)
		return NULL;

	c->kos_stale_style_node = node;

	return c->kos_stale_style_results->styles[CSS_PSEUDO_ELEMENT_NONE];
}

/* exported function documented in html/html.h */
const css_computed_style *html_computed_style_fresh_for_node(
		struct dom_node *node)
{
	if (node == NULL || html_stale_style_total == 0)
		return NULL;

	return html_stale_style_for_node(html_content_for_node(node), node);
}

/* exported function documented in html/html.h */
const css_computed_style *html_computed_style_for_node(struct dom_node *node)
{
	struct box *box;
	dom_node_type type;
	html_content *htmlc;

	if (node == NULL)
		return NULL;

	/* A document has no style of its own; getComputedStyle(document) and
	 * the :root custom properties both mean the document element. */
	if (dom_node_get_node_type(node, &type) == DOM_NO_ERR &&
	    type == DOM_DOCUMENT_NODE) {
		dom_element *root = NULL;
		const css_computed_style *style = NULL;

		if (dom_document_get_document_element(
			    (dom_document *)node, &root) != DOM_NO_ERR ||
		    root == NULL)
			return NULL;

		style = html_computed_style_for_node((dom_node *)root);
		dom_node_unref(root);

		return style;
	}

	box = box_for_node(node);
	if (box != NULL && box->style != NULL)
		return box->style;

	/* A `display: contents` element has no box but does have a style:
	 * the carrier box_construct.c keeps for inheritance. Answer from it
	 * rather than selecting afresh -- it IS the cascade's answer, and
	 * the on-demand path below did not know the element's flat-tree
	 * parent until today, so for a shadow host it produced nothing. */
	{
		const css_computed_style *kept =
			box_contents_style_of_node(node);

		if (kept != NULL)
			return kept;
	}

	/* No box: select the style on demand, provided the node is an
	 * element actually connected to a styled document. */
	htmlc = html_content_for_node(node);
	if (htmlc == NULL)
		return NULL;
	/* Connected THROUGH the flat tree, not only the DOM one. A node inside
	 * a shadow root lives in the template's content fragment, and a
	 * fragment has no parent -- so the plain climb says "not connected"
	 * and every getComputedStyle() inside a shadow tree answered with an
	 * empty string. A <style> there then reported no display at all
	 * instead of `none`, which is how tests/shadowstyle.html found this.
	 * html_shadow_connected() is the same question asked over the flat
	 * tree, which is the one the cascade actually ran over. */
	if (!html_node_is_connected(node) && !html_shadow_connected(node))
		return NULL;

	/* NOT the place to trigger the provisional first layout, measured
	 * and reverted (2026-08-31): a style read comes far earlier in the
	 * parse than a geometry read, and laying out that early put the
	 * whole remaining parse under live re-box + repaint -- Draw went
	 * 1s -> 50s on Google Sheets. The per-element fallback below costs
	 * ~4s of boot there, and that is the cheaper side of the trade. */
	{
		const css_computed_style *style =
			html_unboxed_style_for_element(htmlc, node, 0);

		/* TEMPORARY (parse-time cascade survey): a read with no box
		 * before the first layout is a script asking about a document
		 * that has never been laid out -- exactly the case the
		 * provisional context exists for. Counted AFTER the selection,
		 * because the context is built by it: asking beforehand would
		 * call the first read of every page empty. */
		if (htmlc->kos_ever_had_layout == false) {
			htmlc->kos_pt_style_reads++;
			if (style == NULL || htmlc->kos_selctx_built == 0)
				htmlc->kos_pt_style_empty++;
		}

		return style;
	}
}


/**
 * The box a node was laid out as, resolving a document to its root element.
 *
 * Shares html_computed_style_for_node()'s rule for which box answers for a
 * node; that one wants the style, this one the used geometry.
 */
static struct box *html_box_for_node_or_root(struct dom_node *node)
{
	dom_node_type type;

	if (node == NULL)
		return NULL;

	if (dom_node_get_node_type(node, &type) == DOM_NO_ERR &&
	    type == DOM_DOCUMENT_NODE) {
		dom_element *root = NULL;
		struct box *box;

		if (dom_document_get_document_element(
			    (dom_document *)node, &root) != DOM_NO_ERR ||
		    root == NULL)
			return NULL;

		box = box_for_node((dom_node *)root);
		dom_node_unref(root);
		return box;
	}

	return box_for_node(node);
}


/**
 * Is this node in a document that has been laid out?
 *
 * Distinguishes "this element generated no box" from "nothing here has boxes
 * yet". Both leave a node without a style; only the first is an answer.
 */
static bool html_node_is_rendered_tree(struct dom_node *node)
{
	struct dom_node *n = dom_node_ref(node);
	bool connected = false;

	while (n != NULL) {
		struct dom_node *parent = NULL;
		dom_node_type type = DOM_ELEMENT_NODE;

		if (dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
		    type == DOM_DOCUMENT_NODE) {
			/* The document element having a box means layout has
			 * run; without that check an element queried before
			 * the first reflow would be reported as hidden. */
			connected = (html_computed_style_for_node(n) != NULL);
			dom_node_unref(n);
			break;
		}

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR)
			parent = NULL;
		dom_node_unref(n);
		n = parent;
	}

	return connected;
}


/* The keyword-valued properties, as one table: each entry maps a computed
 * enum value to the CSS text for it. Terminated by a NULL text. */
struct html_css_keyword {
	uint8_t value;
	const char *text;
};

static const struct html_css_keyword html_css_kw_display[] = {
	{ CSS_DISPLAY_INLINE, "inline" },
	{ CSS_DISPLAY_BLOCK, "block" },
	{ CSS_DISPLAY_LIST_ITEM, "list-item" },
	{ CSS_DISPLAY_RUN_IN, "run-in" },
	{ CSS_DISPLAY_INLINE_BLOCK, "inline-block" },
	{ CSS_DISPLAY_TABLE, "table" },
	{ CSS_DISPLAY_INLINE_TABLE, "inline-table" },
	{ CSS_DISPLAY_TABLE_ROW_GROUP, "table-row-group" },
	{ CSS_DISPLAY_TABLE_HEADER_GROUP, "table-header-group" },
	{ CSS_DISPLAY_TABLE_FOOTER_GROUP, "table-footer-group" },
	{ CSS_DISPLAY_TABLE_ROW, "table-row" },
	{ CSS_DISPLAY_TABLE_COLUMN_GROUP, "table-column-group" },
	{ CSS_DISPLAY_TABLE_COLUMN, "table-column" },
	{ CSS_DISPLAY_TABLE_CELL, "table-cell" },
	{ CSS_DISPLAY_TABLE_CAPTION, "table-caption" },
	{ CSS_DISPLAY_NONE, "none" },
	{ CSS_DISPLAY_FLEX, "flex" },
	{ CSS_DISPLAY_INLINE_FLEX, "inline-flex" },
	{ CSS_DISPLAY_GRID, "grid" },
	{ CSS_DISPLAY_INLINE_GRID, "inline-grid" },
	{ CSS_DISPLAY_CONTENTS, "contents" },
	{ CSS_DISPLAY_FLOW_ROOT, "flow-root" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_visibility[] = {
	{ CSS_VISIBILITY_VISIBLE, "visible" },
	{ CSS_VISIBILITY_HIDDEN, "hidden" },
	{ CSS_VISIBILITY_COLLAPSE, "collapse" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_position[] = {
	{ CSS_POSITION_STATIC, "static" },
	{ CSS_POSITION_RELATIVE, "relative" },
	{ CSS_POSITION_ABSOLUTE, "absolute" },
	{ CSS_POSITION_FIXED, "fixed" },
	{ CSS_POSITION_STICKY, "sticky" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_text_transform[] = {
	{ CSS_TEXT_TRANSFORM_CAPITALIZE, "capitalize" },
	{ CSS_TEXT_TRANSFORM_UPPERCASE, "uppercase" },
	{ CSS_TEXT_TRANSFORM_LOWERCASE, "lowercase" },
	{ CSS_TEXT_TRANSFORM_NONE, "none" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_cursor[] = {
	{ CSS_CURSOR_AUTO, "auto" },
	{ CSS_CURSOR_GRAB, "grab" },
	{ CSS_CURSOR_GRABBING, "grabbing" },
	{ CSS_CURSOR_ZOOM_IN, "zoom-in" },
	{ CSS_CURSOR_ZOOM_OUT, "zoom-out" },
	{ CSS_CURSOR_CROSSHAIR, "crosshair" },
	{ CSS_CURSOR_DEFAULT, "default" },
	{ CSS_CURSOR_POINTER, "pointer" },
	{ CSS_CURSOR_MOVE, "move" },
	{ CSS_CURSOR_E_RESIZE, "e-resize" },
	{ CSS_CURSOR_NE_RESIZE, "ne-resize" },
	{ CSS_CURSOR_NW_RESIZE, "nw-resize" },
	{ CSS_CURSOR_N_RESIZE, "n-resize" },
	{ CSS_CURSOR_SE_RESIZE, "se-resize" },
	{ CSS_CURSOR_SW_RESIZE, "sw-resize" },
	{ CSS_CURSOR_S_RESIZE, "s-resize" },
	{ CSS_CURSOR_W_RESIZE, "w-resize" },
	{ CSS_CURSOR_TEXT, "text" },
	{ CSS_CURSOR_WAIT, "wait" },
	{ CSS_CURSOR_HELP, "help" },
	{ CSS_CURSOR_PROGRESS, "progress" },
	{ CSS_CURSOR_NONE, "none" },
	{ CSS_CURSOR_CONTEXT_MENU, "context-menu" },
	{ CSS_CURSOR_CELL, "cell" },
	{ CSS_CURSOR_VERTICAL_TEXT, "vertical-text" },
	{ CSS_CURSOR_ALIAS, "alias" },
	{ CSS_CURSOR_COPY, "copy" },
	{ CSS_CURSOR_NO_DROP, "no-drop" },
	{ CSS_CURSOR_NOT_ALLOWED, "not-allowed" },
	{ CSS_CURSOR_EW_RESIZE, "ew-resize" },
	{ CSS_CURSOR_NS_RESIZE, "ns-resize" },
	{ CSS_CURSOR_NESW_RESIZE, "nesw-resize" },
	{ CSS_CURSOR_NWSE_RESIZE, "nwse-resize" },
	{ CSS_CURSOR_COL_RESIZE, "col-resize" },
	{ CSS_CURSOR_ROW_RESIZE, "row-resize" },
	{ CSS_CURSOR_ALL_SCROLL, "all-scroll" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_float[] = {
	{ CSS_FLOAT_LEFT, "left" },
	{ CSS_FLOAT_RIGHT, "right" },
	{ CSS_FLOAT_NONE, "none" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_overflow[] = {
	{ CSS_OVERFLOW_VISIBLE, "visible" },
	{ CSS_OVERFLOW_HIDDEN, "hidden" },
	{ CSS_OVERFLOW_SCROLL, "scroll" },
	{ CSS_OVERFLOW_AUTO, "auto" },
	{ CSS_OVERFLOW_CLIP, "clip" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_white_space[] = {
	{ CSS_WHITE_SPACE_NORMAL, "normal" },
	{ CSS_WHITE_SPACE_PRE, "pre" },
	{ CSS_WHITE_SPACE_NOWRAP, "nowrap" },
	{ CSS_WHITE_SPACE_PRE_WRAP, "pre-wrap" },
	{ CSS_WHITE_SPACE_PRE_LINE, "pre-line" },
	{ CSS_WHITE_SPACE_BREAK_SPACES, "break-spaces" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_text_align[] = {
	{ CSS_TEXT_ALIGN_LEFT, "left" },
	{ CSS_TEXT_ALIGN_RIGHT, "right" },
	{ CSS_TEXT_ALIGN_CENTER, "center" },
	{ CSS_TEXT_ALIGN_JUSTIFY, "justify" },
	{ CSS_TEXT_ALIGN_DEFAULT, "start" },
	{ CSS_TEXT_ALIGN_END, "end" },
	{ CSS_TEXT_ALIGN_LIBCSS_LEFT, "left" },
	{ CSS_TEXT_ALIGN_LIBCSS_CENTER, "center" },
	{ CSS_TEXT_ALIGN_LIBCSS_RIGHT, "right" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_text_decoration_style[] = {
	{ CSS_TEXT_DECORATION_STYLE_SOLID, "solid" },
	{ CSS_TEXT_DECORATION_STYLE_DOUBLE, "double" },
	{ CSS_TEXT_DECORATION_STYLE_DOTTED, "dotted" },
	{ CSS_TEXT_DECORATION_STYLE_DASHED, "dashed" },
	{ CSS_TEXT_DECORATION_STYLE_WAVY, "wavy" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_box_sizing[] = {
	{ CSS_BOX_SIZING_CONTENT_BOX, "content-box" },
	{ CSS_BOX_SIZING_BORDER_BOX, "border-box" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_direction[] = {
	{ CSS_DIRECTION_LTR, "ltr" },
	{ CSS_DIRECTION_RTL, "rtl" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_font_style[] = {
	{ CSS_FONT_STYLE_NORMAL, "normal" },
	{ CSS_FONT_STYLE_ITALIC, "italic" },
	{ CSS_FONT_STYLE_OBLIQUE, "oblique" },
	{ 0, NULL }
};

/* getComputedStyle() reports font-weight as a number, never as `bold`. */
static const struct html_css_keyword html_css_kw_font_weight[] = {
	{ CSS_FONT_WEIGHT_NORMAL, "400" },
	{ CSS_FONT_WEIGHT_BOLD, "700" },
	{ CSS_FONT_WEIGHT_BOLDER, "700" },
	{ CSS_FONT_WEIGHT_LIGHTER, "100" },
	{ CSS_FONT_WEIGHT_100, "100" },
	{ CSS_FONT_WEIGHT_200, "200" },
	{ CSS_FONT_WEIGHT_300, "300" },
	{ CSS_FONT_WEIGHT_400, "400" },
	{ CSS_FONT_WEIGHT_500, "500" },
	{ CSS_FONT_WEIGHT_600, "600" },
	{ CSS_FONT_WEIGHT_700, "700" },
	{ CSS_FONT_WEIGHT_800, "800" },
	{ CSS_FONT_WEIGHT_900, "900" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_font_variant[] = {
	{ CSS_FONT_VARIANT_NORMAL, "normal" },
	{ CSS_FONT_VARIANT_SMALL_CAPS, "small-caps" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_border_style[] = {
	{ CSS_BORDER_STYLE_NONE, "none" },
	{ CSS_BORDER_STYLE_HIDDEN, "hidden" },
	{ CSS_BORDER_STYLE_DOTTED, "dotted" },
	{ CSS_BORDER_STYLE_DASHED, "dashed" },
	{ CSS_BORDER_STYLE_SOLID, "solid" },
	{ CSS_BORDER_STYLE_DOUBLE, "double" },
	{ CSS_BORDER_STYLE_GROOVE, "groove" },
	{ CSS_BORDER_STYLE_RIDGE, "ridge" },
	{ CSS_BORDER_STYLE_INSET, "inset" },
	{ CSS_BORDER_STYLE_OUTSET, "outset" },
	/* outline-style only; no border-style computes to it */
	{ CSS_OUTLINE_STYLE_AUTO, "auto" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_clear[] = {
	{ CSS_CLEAR_NONE, "none" },
	{ CSS_CLEAR_LEFT, "left" },
	{ CSS_CLEAR_RIGHT, "right" },
	{ CSS_CLEAR_BOTH, "both" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_flex_direction[] = {
	{ CSS_FLEX_DIRECTION_ROW, "row" },
	{ CSS_FLEX_DIRECTION_ROW_REVERSE, "row-reverse" },
	{ CSS_FLEX_DIRECTION_COLUMN, "column" },
	{ CSS_FLEX_DIRECTION_COLUMN_REVERSE, "column-reverse" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_flex_wrap[] = {
	{ CSS_FLEX_WRAP_NOWRAP, "nowrap" },
	{ CSS_FLEX_WRAP_WRAP, "wrap" },
	{ CSS_FLEX_WRAP_WRAP_REVERSE, "wrap-reverse" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_justify_content[] = {
	{ CSS_JUSTIFY_CONTENT_FLEX_START, "flex-start" },
	{ CSS_JUSTIFY_CONTENT_FLEX_END, "flex-end" },
	{ CSS_JUSTIFY_CONTENT_CENTER, "center" },
	{ CSS_JUSTIFY_CONTENT_SPACE_BETWEEN, "space-between" },
	{ CSS_JUSTIFY_CONTENT_SPACE_AROUND, "space-around" },
	{ CSS_JUSTIFY_CONTENT_SPACE_EVENLY, "space-evenly" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_align_items[] = {
	{ CSS_ALIGN_ITEMS_STRETCH, "stretch" },
	{ CSS_ALIGN_ITEMS_FLEX_START, "flex-start" },
	{ CSS_ALIGN_ITEMS_FLEX_END, "flex-end" },
	{ CSS_ALIGN_ITEMS_CENTER, "center" },
	{ CSS_ALIGN_ITEMS_BASELINE, "baseline" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_align_self[] = {
	{ CSS_ALIGN_SELF_AUTO, "auto" },
	{ CSS_ALIGN_SELF_STRETCH, "stretch" },
	{ CSS_ALIGN_SELF_FLEX_START, "flex-start" },
	{ CSS_ALIGN_SELF_FLEX_END, "flex-end" },
	{ CSS_ALIGN_SELF_CENTER, "center" },
	{ CSS_ALIGN_SELF_BASELINE, "baseline" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_align_content[] = {
	{ CSS_ALIGN_CONTENT_STRETCH, "stretch" },
	{ CSS_ALIGN_CONTENT_FLEX_START, "flex-start" },
	{ CSS_ALIGN_CONTENT_FLEX_END, "flex-end" },
	{ CSS_ALIGN_CONTENT_CENTER, "center" },
	{ CSS_ALIGN_CONTENT_SPACE_BETWEEN, "space-between" },
	{ CSS_ALIGN_CONTENT_SPACE_AROUND, "space-around" },
	{ CSS_ALIGN_CONTENT_SPACE_EVENLY, "space-evenly" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_pointer_events[] = {
	{ CSS_POINTER_EVENTS_AUTO, "auto" },
	{ CSS_POINTER_EVENTS_NONE, "none" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_border_collapse[] = {
	{ CSS_BORDER_COLLAPSE_SEPARATE, "separate" },
	{ CSS_BORDER_COLLAPSE_COLLAPSE, "collapse" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_table_layout[] = {
	{ CSS_TABLE_LAYOUT_AUTO, "auto" },
	{ CSS_TABLE_LAYOUT_FIXED, "fixed" },
	{ 0, NULL }
};

static const struct html_css_keyword html_css_kw_list_style_position[] = {
	{ CSS_LIST_STYLE_POSITION_INSIDE, "inside" },
	{ CSS_LIST_STYLE_POSITION_OUTSIDE, "outside" },
	{ 0, NULL }
};

/* OverlayScrollbars measures a viewport's scroll range by scrolling it only
 * when its flow looks non-default -- `writing-mode` other than horizontal-tb
 * among the tests -- and otherwise takes 0..max as given. Unanswered, ""
 * read as non-default, the measurement ran on a still `overflow:hidden`
 * viewport that script scrolling cannot move, and open.spotify.com's
 * scrollbar handle sat at the top however far the page was scrolled. */
static const struct html_css_keyword html_css_kw_writing_mode[] = {
	{ CSS_WRITING_MODE_HORIZONTAL_TB, "horizontal-tb" },
	{ CSS_WRITING_MODE_VERTICAL_RL, "vertical-rl" },
	{ CSS_WRITING_MODE_VERTICAL_LR, "vertical-lr" },
	{ 0, NULL }
};

/* The keyword-valued properties whose accessor takes nothing but the style,
 * as one table: name -> accessor + value mapping. Everything with a more
 * involved shape (a length, a colour, a list) is handled by hand below. */
struct html_css_kw_prop {
	const char *name;
	uint8_t (*get)(const css_computed_style *style);
	const struct html_css_keyword *table;
};

static const struct html_css_kw_prop html_css_kw_props[] = {
	{ "box-sizing", css_computed_box_sizing, html_css_kw_box_sizing },
	{ "direction", css_computed_direction, html_css_kw_direction },
	{ "writing-mode", css_computed_writing_mode, html_css_kw_writing_mode },
	{ "font-style", css_computed_font_style, html_css_kw_font_style },
	{ "font-weight", css_computed_font_weight, html_css_kw_font_weight },
	{ "font-variant", css_computed_font_variant, html_css_kw_font_variant },
	{ "text-transform", css_computed_text_transform,
		html_css_kw_text_transform },
	{ "clear", css_computed_clear, html_css_kw_clear },
	{ "flex-direction", css_computed_flex_direction,
		html_css_kw_flex_direction },
	{ "flex-wrap", css_computed_flex_wrap, html_css_kw_flex_wrap },
	{ "justify-content", css_computed_justify_content,
		html_css_kw_justify_content },
	{ "align-items", css_computed_align_items, html_css_kw_align_items },
	{ "align-self", css_computed_align_self, html_css_kw_align_self },
	{ "align-content", css_computed_align_content,
		html_css_kw_align_content },
	{ "pointer-events", css_computed_pointer_events,
		html_css_kw_pointer_events },
	{ "border-collapse", css_computed_border_collapse,
		html_css_kw_border_collapse },
	{ "table-layout", css_computed_table_layout, html_css_kw_table_layout },
	{ "list-style-position", css_computed_list_style_position,
		html_css_kw_list_style_position },
	{ "border-top-style", css_computed_border_top_style,
		html_css_kw_border_style },
	{ "border-right-style", css_computed_border_right_style,
		html_css_kw_border_style },
	{ "border-bottom-style", css_computed_border_bottom_style,
		html_css_kw_border_style },
	{ "border-left-style", css_computed_border_left_style,
		html_css_kw_border_style },
	{ "outline-style", css_computed_outline_style,
		html_css_kw_border_style },
	{ NULL, NULL, NULL }
};

/* The length-valued properties, likewise: the accessor either reports a
 * length (`set`) or one keyword (`other`), which is all any of these have. */
struct html_css_len_prop {
	const char *name;
	uint8_t (*get)(const css_computed_style *style,
		       css_fixed *length, css_unit *unit);
	uint8_t set;
	const char *other;
};

/* CSS Scroll Snap 1: the side is an argument of the libcss getter. */
static uint8_t computed_scroll_margin_top(const css_computed_style *s,
		css_fixed *l, css_unit *u)
{ return css_computed_scroll_margin(s, 0, l, u); }
static uint8_t computed_scroll_margin_right(const css_computed_style *s,
		css_fixed *l, css_unit *u)
{ return css_computed_scroll_margin(s, 1, l, u); }
static uint8_t computed_scroll_margin_bottom(const css_computed_style *s,
		css_fixed *l, css_unit *u)
{ return css_computed_scroll_margin(s, 2, l, u); }
static uint8_t computed_scroll_margin_left(const css_computed_style *s,
		css_fixed *l, css_unit *u)
{ return css_computed_scroll_margin(s, 3, l, u); }
static uint8_t computed_scroll_padding_top(const css_computed_style *s,
		css_fixed *l, css_unit *u)
{ return css_computed_scroll_padding(s, 0, l, u); }
static uint8_t computed_scroll_padding_right(const css_computed_style *s,
		css_fixed *l, css_unit *u)
{ return css_computed_scroll_padding(s, 1, l, u); }
static uint8_t computed_scroll_padding_bottom(const css_computed_style *s,
		css_fixed *l, css_unit *u)
{ return css_computed_scroll_padding(s, 2, l, u); }
static uint8_t computed_scroll_padding_left(const css_computed_style *s,
		css_fixed *l, css_unit *u)
{ return css_computed_scroll_padding(s, 3, l, u); }

static const struct html_css_len_prop html_css_len_props[] = {
	{ "outline-offset", css_computed_outline_offset,
		CSS_OUTLINE_OFFSET_SET, "0px" },
	{ "perspective", css_computed_perspective,
		CSS_PERSPECTIVE_SET, "none" },
	{ "scroll-margin-top", computed_scroll_margin_top,
		CSS_SCROLL_MARGIN_SET, "0px" },
	{ "scroll-margin-right", computed_scroll_margin_right,
		CSS_SCROLL_MARGIN_SET, "0px" },
	{ "scroll-margin-bottom", computed_scroll_margin_bottom,
		CSS_SCROLL_MARGIN_SET, "0px" },
	{ "scroll-margin-left", computed_scroll_margin_left,
		CSS_SCROLL_MARGIN_SET, "0px" },
	{ "scroll-padding-top", computed_scroll_padding_top,
		CSS_SCROLL_PADDING_SET, "auto" },
	{ "scroll-padding-right", computed_scroll_padding_right,
		CSS_SCROLL_PADDING_SET, "auto" },
	{ "scroll-padding-bottom", computed_scroll_padding_bottom,
		CSS_SCROLL_PADDING_SET, "auto" },
	{ "scroll-padding-left", computed_scroll_padding_left,
		CSS_SCROLL_PADDING_SET, "auto" },
	{ "top", css_computed_top, CSS_TOP_SET, "auto" },
	{ "right", css_computed_right, CSS_RIGHT_SET, "auto" },
	{ "bottom", css_computed_bottom, CSS_BOTTOM_SET, "auto" },
	{ "left", css_computed_left, CSS_LEFT_SET, "auto" },
	{ "min-width", css_computed_min_width, CSS_MIN_WIDTH_SET, "auto" },
	{ "min-height", css_computed_min_height, CSS_MIN_HEIGHT_SET, "auto" },
	{ "max-width", css_computed_max_width, CSS_MAX_WIDTH_SET, "none" },
	{ "max-height", css_computed_max_height, CSS_MAX_HEIGHT_SET, "none" },
	{ "letter-spacing", css_computed_letter_spacing,
		CSS_LETTER_SPACING_SET, "normal" },
	{ "word-spacing", css_computed_word_spacing,
		CSS_WORD_SPACING_SET, "normal" },
	{ "text-indent", css_computed_text_indent, CSS_TEXT_INDENT_SET, "0px" },
	/* `from-font` also reports as "auto": this port has no underline
	 * metric to read, so the two are the same used value. */
	{ "text-decoration-thickness", css_computed_text_decoration_thickness,
		CSS_TEXT_DECORATION_THICKNESS_SET, "auto" },
	{ "column-gap", css_computed_column_gap, CSS_COLUMN_GAP_SET, "normal" },
	{ "row-gap", css_computed_row_gap, CSS_ROW_GAP_SET, "normal" },
	{ "gap", css_computed_row_gap, CSS_ROW_GAP_SET, "normal" },
	/* The pre-`gap` spellings are still what scripts written against grid
	 * ask for; Chrome answers them from the same computed value. */
	{ "grid-column-gap", css_computed_column_gap,
		CSS_COLUMN_GAP_SET, "normal" },
	{ "grid-row-gap", css_computed_row_gap, CSS_ROW_GAP_SET, "normal" },
	{ "grid-gap", css_computed_row_gap, CSS_ROW_GAP_SET, "normal" },
	{ "flex-basis", css_computed_flex_basis, CSS_FLEX_BASIS_SET, "auto" },
	{ "outline-width", css_computed_outline_width,
		CSS_OUTLINE_WIDTH_WIDTH, "0px" },
	{ NULL, NULL, 0, NULL }
};

/* The colour-valued properties. A border colour may be `currentColor`, in
 * which case the answer is the element's own colour -- which is what a real
 * getComputedStyle() resolves it to. */
struct html_css_colour_prop {
	const char *name;
	uint8_t (*get)(const css_computed_style *style, css_color *colour);
	uint8_t current;
};

static const struct html_css_colour_prop html_css_colour_props[] = {
	{ "border-top-color", css_computed_border_top_color,
		CSS_BORDER_COLOR_CURRENT_COLOR },
	{ "border-right-color", css_computed_border_right_color,
		CSS_BORDER_COLOR_CURRENT_COLOR },
	{ "border-bottom-color", css_computed_border_bottom_color,
		CSS_BORDER_COLOR_CURRENT_COLOR },
	{ "border-left-color", css_computed_border_left_color,
		CSS_BORDER_COLOR_CURRENT_COLOR },
	{ "outline-color", css_computed_outline_color,
		CSS_OUTLINE_COLOR_CURRENT_COLOR },
	/* css_computed_text_decoration_color() resolves currentColor itself,
	 * so the `current` sentinel here never fires -- it is only listed for
	 * symmetry with the rest of the table. */
	{ "text-decoration-color", css_computed_text_decoration_color,
		CSS_TEXT_DECORATION_COLOR_CURRENT_COLOR },
	{ NULL, NULL, 0 }
};

static const char *html_css_unit_text(css_unit unit)
{
	switch (unit) {
	case CSS_UNIT_PX:	return "px";
	case CSS_UNIT_EX:	return "ex";
	case CSS_UNIT_EM:	return "em";
	case CSS_UNIT_IN:	return "in";
	case CSS_UNIT_CM:	return "cm";
	case CSS_UNIT_MM:	return "mm";
	case CSS_UNIT_PT:	return "pt";
	case CSS_UNIT_PC:	return "pc";
	case CSS_UNIT_CH:	return "ch";
	case CSS_UNIT_REM:	return "rem";
	case CSS_UNIT_VH:	return "vh";
	case CSS_UNIT_VW:	return "vw";
	case CSS_UNIT_Q:	return "q";
	case CSS_UNIT_PCT:	return "%";
	default:		return NULL;
	}
}

/* A computed length as CSS text. The cascade has already made lengths
 * absolute, so in practice this is px or a percentage; anything else is
 * spelled out with its unit rather than converted with a context this
 * function does not have. */
static bool html_css_length_text(css_fixed value, css_unit unit,
				 char *buf, size_t buflen)
{
	const char *suffix = html_css_unit_text(unit);

	if (suffix == NULL)
		return false;

	snprintf(buf, buflen, "%g%s", FIXTOFLT(value), suffix);
	return true;
}

/* One breadth of a track sizing function, as CSS text. */
static bool html_css_track_breadth_text(uint8_t type, css_fixed value,
		css_unit unit, char *buf, size_t buflen)
{
	switch (type) {
	case CSS_GRID_TRACK_LENGTH:
		return html_css_length_text(value, unit, buf, buflen);
	case CSS_GRID_TRACK_FR:
		snprintf(buf, buflen, "%gfr", FIXTOFLT(value));
		return true;
	case CSS_GRID_TRACK_AUTO:
		snprintf(buf, buflen, "auto");
		return true;
	case CSS_GRID_TRACK_MIN_CONTENT:
		snprintf(buf, buflen, "min-content");
		return true;
	case CSS_GRID_TRACK_MAX_CONTENT:
		snprintf(buf, buflen, "max-content");
		return true;
	default:
		return false;
	}
}

/* A track list (grid-auto-rows / grid-auto-columns) as CSS text. Every
 * track is held in its minmax() form, so the single-breadth spellings have
 * to be recovered: `minmax(0px, 0px)` was written `0`, and `minmax(auto,
 * 1fr)` was written `1fr`.
 *
 * linux.org's article masonry is why this is answered at all. Its layout
 * script sets `grid-auto-rows: 0` on the container, then sizes each card
 * with `gridRowEnd = "span " + ceil((cardHeight + gap) / (autoRow + gap))`
 * -- an unanswered property makes that `span NaN`, which is dropped. Every
 * card then sat in one zero-height row and the eight of them were painted
 * on top of each other. */
static bool html_css_tracks_text(const css_computed_grid_track *tracks,
		char *buf, size_t buflen)
{
	const css_computed_grid_track *t;
	size_t used = 0;

	buf[0] = '\0';

	for (t = tracks; t != NULL && t->min_type != CSS_GRID_TRACK_END; t++) {
		char lo[48], hi[48], one[112];
		size_t len;

		if (!html_css_track_breadth_text(t->min_type, t->min_value,
				t->min_unit, lo, sizeof(lo)) ||
		    !html_css_track_breadth_text(t->max_type, t->max_value,
				t->max_unit, hi, sizeof(hi)))
			return false;

		if (t->min_type == t->max_type && strcmp(lo, hi) == 0)
			snprintf(one, sizeof(one), "%s", lo);
		else if (t->min_type == CSS_GRID_TRACK_AUTO &&
				t->max_type == CSS_GRID_TRACK_FR)
			snprintf(one, sizeof(one), "%s", hi);
		else
			snprintf(one, sizeof(one), "minmax(%s, %s)", lo, hi);

		len = strlen(one);
		if (used + len + (used > 0 ? 1 : 0) >= buflen)
			return false;
		if (used > 0)
			buf[used++] = ' ';
		strcpy(buf + used, one);
		used += len;
	}

	return used > 0;
}

static bool html_css_keyword_text(const struct html_css_keyword *table,
				  uint8_t value, char *buf, size_t buflen)
{
	size_t i;

	for (i = 0; table[i].text != NULL; i++) {
		if (table[i].value == value) {
			if (strlen(table[i].text) >= buflen)
				return false;
			strcpy(buf, table[i].text);
			return true;
		}
	}

	return false;
}

/* getComputedStyle() reports colours as rgb()/rgba(), never as the hex or
 * keyword the author wrote. */
static void html_css_colour_text(css_color c, char *buf, size_t buflen)
{
	unsigned a = (c >> 24) & 0xff;
	unsigned r = (c >> 16) & 0xff;
	unsigned g = (c >> 8) & 0xff;
	unsigned b = c & 0xff;

	if (a == 0xff) {
		snprintf(buf, buflen, "rgb(%u, %u, %u)", r, g, b);
	} else if (a == 0) {
		/* Fully transparent is spelled out, as browsers do. */
		snprintf(buf, buflen, "rgba(0, 0, 0, 0)");
	} else {
		snprintf(buf, buflen, "rgba(%u, %u, %u, %.3g)",
			 r, g, b, (double)a / 255.0);
	}
}

/* exported function documented in html/html.h */
bool html_input_pattern_mismatch(struct dom_node *node)
{
	html_content *htmlc;

	if (node == NULL)
		return false;

	htmlc = html_content_for_node(node);
	if (htmlc == NULL || htmlc->jsthread == NULL)
		return false;

	return js_input_pattern_mismatch(htmlc->jsthread, node);
}

/**
 * One entry of a computed `background-image` list.
 *
 * A gradient is synthesised from the interned descriptor rather than kept as
 * source text: there is none to keep. Only the kind and the stop colours are
 * written, which is enough for the two things pages do with this value --
 * test it against "none", and count the layers -- and honest about what the
 * cascade actually retained.
 */
static size_t bg_image_entry(lwc_string *url, uint32_t gradient,
		char *buf, size_t buflen)
{
	const css_gradient *g = NULL;
	size_t n = 0;
	uint32_t i;

	if (url != NULL) {
		return snprintf(buf, buflen, "url(\"%.*s\")",
				(int) lwc_string_length(url),
				lwc_string_data(url));
	}

	if (gradient == 0 || css_gradient_get(gradient, &g) != CSS_OK ||
			g == NULL) {
		return snprintf(buf, buflen, "none");
	}

	n += snprintf(buf + n, (n < buflen) ? buflen - n : 0, "%s%s-gradient(",
		      g->repeating ? "repeating-" : "",
		      (g->kind == CSS_GRADIENT_RADIAL) ? "radial" :
		      (g->kind == CSS_GRADIENT_CONIC) ? "conic" : "linear");

	for (i = 0; i < g->n_stops && n < buflen; i++) {
		if (g->stops[i].is_hint)
			continue;
		n += snprintf(buf + n, (n < buflen) ? buflen - n : 0,
			      "%srgb(%u, %u, %u)", (i == 0) ? "" : ", ",
			      (unsigned) ((g->stops[i].color >> 16) & 0xff),
			      (unsigned) ((g->stops[i].color >> 8) & 0xff),
			      (unsigned) (g->stops[i].color & 0xff));
	}

	n += snprintf(buf + n, (n < buflen) ? buflen - n : 0, ")");
	return n;
}

/**
 * Computed `background-image`, all layers.
 *
 * The top layer lives in the ordinary background-* values and the rest in
 * CSS_PROP_BACKGROUND_LAYERS, so a comma-separated background used to
 * serialise as its first layer alone -- and a gradient the cascade interned
 * for itself (a var()-built one; see background_layers.c) serialised as
 * `none`, because css_computed_background_image() only ever answers about a
 * url. A page testing `backgroundImage !== "none"` to decide whether an
 * element is decorated got the wrong answer on every Tailwind gradient.
 */
static bool background_image_text(const css_computed_style *style,
		char *buf, size_t buflen)
{
	const css_computed_bg_layer *layers = NULL;
	lwc_string *url = NULL;
	size_t n;

	if (css_computed_background_image(style, &url) !=
			CSS_BACKGROUND_IMAGE_IMAGE) {
		url = NULL;
	}

	n = bg_image_entry(url, css_computed_background_gradient(style),
			   buf, buflen);
	if (n >= buflen)
		return false;

	if (css_computed_background_layers(style, &layers) ==
			CSS_BACKGROUND_LAYERS_SET) {
		const css_computed_bg_layer *l;

		for (l = layers; l->set != 0; l++) {
			lwc_string *li = NULL;

			if ((l->set & CSS_BG_LAYER_IMAGE) != 0 &&
			    l->image_type == CSS_BACKGROUND_IMAGE_IMAGE)
				li = l->image;

			n += snprintf(buf + n, buflen - n, ", ");
			if (n >= buflen)
				return false;
			n += bg_image_entry(li, l->gradient, buf + n,
					    buflen - n);
			if (n >= buflen)
				return false;
		}
	}

	return true;
}

/**
 * getComputedStyle() geometry for a node that has no box.
 *
 * Only absolute lengths are resolved -- see the call site in
 * html_computed_style_text() for why anything else must stay unanswered.
 *
 * \param node      Node the style belongs to (for the unit context).
 * \param style     The node's computed style.
 * \param property  CSS property name.
 * \param buf       Buffer for the "<n>px" text.
 * \param buflen    Size of buf.
 * 
eturn true if the property was answered.
 */
static bool html_computed_length_text(struct dom_node *node,
				      const css_computed_style *style,
				      const char *property,
				      char *buf, size_t buflen)
{
	static const struct {
		const char *name;
		uint8_t (*get)(const css_computed_style *style,
			       css_fixed *length, css_unit *unit);
		uint8_t set;
	} lengths[] = {
		{ "width",	    css_computed_width,		CSS_WIDTH_SET },
		{ "height",	    css_computed_height,	CSS_HEIGHT_SET },
		{ "padding-top",    css_computed_padding_top,	CSS_PADDING_SET },
		{ "padding-right",  css_computed_padding_right,	CSS_PADDING_SET },
		{ "padding-bottom", css_computed_padding_bottom, CSS_PADDING_SET },
		{ "padding-left",   css_computed_padding_left,	CSS_PADDING_SET },
		{ "margin-top",	    css_computed_margin_top,	CSS_MARGIN_SET },
		{ "margin-right",   css_computed_margin_right,	CSS_MARGIN_SET },
		{ "margin-bottom",  css_computed_margin_bottom,	CSS_MARGIN_SET },
		{ "margin-left",    css_computed_margin_left,	CSS_MARGIN_SET },
	};
	html_content *htmlc;
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	size_t i;

	htmlc = html_content_for_node(node);
	if (htmlc == NULL)
		return false;

	for (i = 0; i < NOF_ELEMENTS(lengths); i++) {
		if (strcmp(property, lengths[i].name) != 0)
			continue;

		if (lengths[i].get(style, &len, &unit) != lengths[i].set)
			return false;

		switch (unit) {
		case CSS_UNIT_PX:
		case CSS_UNIT_IN:
		case CSS_UNIT_CM:
		case CSS_UNIT_MM:
		case CSS_UNIT_PT:
		case CSS_UNIT_PC:
		case CSS_UNIT_Q:
			break;
		default:
			return false;
		}

		snprintf(buf, buflen, "%dpx",
			 FIXTOINT(css_unit_len2device_px(style,
					&htmlc->unit_len_ctx, len, unit)));

		return true;
	}

	return false;
}


/* exported function documented in html/html.h */
/* One (length, unit) of a clip-path shape as CSS text. */
static int clip_len_text(char *buf, size_t buflen, css_fixed v, uint8_t unit)
{
	if (unit == CSS_UNIT_PCT)
		return snprintf(buf, buflen, "%g%%", FIXTOFLT(v));
	return snprintf(buf, buflen, "%gpx", FIXTOFLT(v));
}

static const char *const clip_box_names[] = {
	"content-box", "padding-box", "border-box", "margin-box",
	"fill-box", "stroke-box", "view-box", "no-clip"
};

/**
 * Serialise the computed clip-path (CSS Masking 1 section 5, CSS Shapes 1
 * section 5 for the functions).
 */
static bool clip_path_text(const css_computed_style *style, char *buf,
		size_t buflen)
{
	const css_computed_clip_path *cp = css_computed_clip_path_get(style);
	size_t n = 0;
	int i;

	if (cp == NULL) {
		if (buflen <= 4)
			return false;
		strcpy(buf, "none");
		return true;
	}

#define PUT(...) do { \
	int _w = snprintf(buf + n, buflen > n ? buflen - n : 0, __VA_ARGS__); \
	if (_w < 0) return false; n += (size_t) _w; } while (0)
#define LEN(idx) do { \
	int _w = clip_len_text(buf + n, buflen > n ? buflen - n : 0, \
			cp->v[idx], cp->u[idx]); \
	if (_w < 0) return false; n += (size_t) _w; } while (0)

	switch (cp->type) {
	case CSS_CLIP_PATH_URI:
		PUT("url(\"%s\")", lwc_string_data(cp->uri));
		break;
	case CSS_CLIP_PATH_INSET:
		PUT("inset(");
		for (i = 0; i < 4; i++) {
			if (i > 0) PUT(" ");
			LEN(i);
		}
		for (i = 4; i < 12; i++)
			if (cp->v[i] != 0)
				break;
		if (i < 12) {
			PUT(" round ");
			for (i = 0; i < 4; i++) {
				if (i > 0) PUT(" ");
				LEN(4 + 2 * i);
			}
			PUT(" / ");
			for (i = 0; i < 4; i++) {
				if (i > 0) PUT(" ");
				LEN(5 + 2 * i);
			}
		}
		PUT(")");
		break;
	case CSS_CLIP_PATH_CIRCLE:
		PUT("circle(");
		if (cp->radius_kind[0] == CSS_CLIP_RADIUS_LENGTH)
			LEN(0);
		else
			PUT("%s", cp->radius_kind[0] == CSS_CLIP_RADIUS_CLOSEST_SIDE ?
					"closest-side" : "farthest-side");
		PUT(" at ");
		LEN(1);
		PUT(" ");
		LEN(2);
		PUT(")");
		break;
	case CSS_CLIP_PATH_ELLIPSE:
		PUT("ellipse(");
		for (i = 0; i < 2; i++) {
			if (i > 0) PUT(" ");
			if (cp->radius_kind[i] == CSS_CLIP_RADIUS_LENGTH)
				LEN(i);
			else
				PUT("%s", cp->radius_kind[i] ==
					CSS_CLIP_RADIUS_CLOSEST_SIDE ?
					"closest-side" : "farthest-side");
		}
		PUT(" at ");
		LEN(2);
		PUT(" ");
		LEN(3);
		PUT(")");
		break;
	case CSS_CLIP_PATH_POLYGON:
		PUT("polygon(%s", cp->fill_rule == CSS_CLIP_FILL_EVENODD ?
				"evenodd, " : "");
		for (i = 0; i + 1 < cp->n; i += 2) {
			if (i > 0) PUT(", ");
			LEN(i);
			PUT(" ");
			LEN(i + 1);
		}
		PUT(")");
		break;
	case CSS_CLIP_PATH_PATH:
		PUT("path(%s\"%s\")", cp->fill_rule == CSS_CLIP_FILL_EVENODD ?
				"evenodd, " : "", lwc_string_data(cp->uri));
		break;
	case CSS_CLIP_PATH_BOX:
		break;
	default:
		return false;
	}

	if (cp->box != CSS_MASK_BOX_NONE && cp->box < 8) {
		if (cp->type != CSS_CLIP_PATH_BOX)
			PUT(" ");
		PUT("%s", clip_box_names[cp->box]);
	}
#undef PUT
#undef LEN

	return n < buflen;
}

/** Append a keyword to a space-separated list in buf. */
static void kw_append(char *buf, size_t buflen, const char *kw)
{
	size_t n = strlen(buf);

	if (n + strlen(kw) + 2 > buflen)
		return;
	if (n > 0)
		buf[n++] = ' ';
	strcpy(buf + n, kw);
}

/**
 * The computed value text of the CSS Fonts 3/4 properties kept in the
 * rare block: keyword sets, OpenType settings lists, and the rest.
 */
static bool font_property_text(const css_computed_style *style,
		const char *property, char *buf, size_t buflen)
{
	buf[0] = '\0';

	if (strcmp(property, "font-variant-caps") == 0) {
		/* Only the small-caps case is stored (the legacy property);
		 * the others are parsed and dropped by this port. */
		strncpy(buf, css_computed_font_variant(style) ==
				CSS_FONT_VARIANT_SMALL_CAPS ? "small-caps" :
				"normal", buflen - 1);
		buf[buflen - 1] = '\0';
		return true;
	}

	if (strcmp(property, "font-variant-ligatures") == 0) {
		uint16_t v = css_computed_font_variant_ligatures(style);

		if (v & CSS_FONT_VARIANT_LIGATURES_NONE) {
			strcpy(buf, "none");
			return true;
		}
		if (v & CSS_FONT_VARIANT_LIGATURES_COMMON)
			kw_append(buf, buflen, "common-ligatures");
		if (v & CSS_FONT_VARIANT_LIGATURES_NO_COMMON)
			kw_append(buf, buflen, "no-common-ligatures");
		if (v & CSS_FONT_VARIANT_LIGATURES_DISCRETIONARY)
			kw_append(buf, buflen, "discretionary-ligatures");
		if (v & CSS_FONT_VARIANT_LIGATURES_NO_DISCRETIONARY)
			kw_append(buf, buflen, "no-discretionary-ligatures");
		if (v & CSS_FONT_VARIANT_LIGATURES_HISTORICAL)
			kw_append(buf, buflen, "historical-ligatures");
		if (v & CSS_FONT_VARIANT_LIGATURES_NO_HISTORICAL)
			kw_append(buf, buflen, "no-historical-ligatures");
		if (v & CSS_FONT_VARIANT_LIGATURES_CONTEXTUAL)
			kw_append(buf, buflen, "contextual");
		if (v & CSS_FONT_VARIANT_LIGATURES_NO_CONTEXTUAL)
			kw_append(buf, buflen, "no-contextual");
		if (buf[0] == '\0')
			strcpy(buf, "normal");
		return true;
	}

	if (strcmp(property, "font-variant-numeric") == 0) {
		uint8_t v = css_computed_font_variant_numeric(style);

		if (v & CSS_FONT_VARIANT_NUMERIC_LINING)
			kw_append(buf, buflen, "lining-nums");
		if (v & CSS_FONT_VARIANT_NUMERIC_OLDSTYLE)
			kw_append(buf, buflen, "oldstyle-nums");
		if (v & CSS_FONT_VARIANT_NUMERIC_PROPORTIONAL)
			kw_append(buf, buflen, "proportional-nums");
		if (v & CSS_FONT_VARIANT_NUMERIC_TABULAR)
			kw_append(buf, buflen, "tabular-nums");
		if (v & CSS_FONT_VARIANT_NUMERIC_DIAGONAL)
			kw_append(buf, buflen, "diagonal-fractions");
		if (v & CSS_FONT_VARIANT_NUMERIC_STACKED)
			kw_append(buf, buflen, "stacked-fractions");
		if (v & CSS_FONT_VARIANT_NUMERIC_ORDINAL)
			kw_append(buf, buflen, "ordinal");
		if (v & CSS_FONT_VARIANT_NUMERIC_SLASHED_ZERO)
			kw_append(buf, buflen, "slashed-zero");
		if (buf[0] == '\0')
			strcpy(buf, "normal");
		return true;
	}

	if (strcmp(property, "font-variant-east-asian") == 0) {
		static const char *const variants[] = { NULL, "jis78", "jis83",
			"jis90", "jis04", "simplified", "traditional", NULL };
		uint8_t v = css_computed_font_variant_east_asian(style);

		if ((v & 0x7) != 0 && variants[v & 0x7] != NULL)
			kw_append(buf, buflen, variants[v & 0x7]);
		if (v & CSS_FONT_VARIANT_EAST_ASIAN_FULL_WIDTH)
			kw_append(buf, buflen, "full-width");
		if (v & CSS_FONT_VARIANT_EAST_ASIAN_PROPORTIONAL_WIDTH)
			kw_append(buf, buflen, "proportional-width");
		if (v & CSS_FONT_VARIANT_EAST_ASIAN_RUBY)
			kw_append(buf, buflen, "ruby");
		if (buf[0] == '\0')
			strcpy(buf, "normal");
		return true;
	}

	if (strcmp(property, "font-feature-settings") == 0 ||
	    strcmp(property, "font-variation-settings") == 0) {
		bool feature = property[5] == 'f';
		const css_font_settings *s = feature ?
				css_computed_font_feature_settings(style) :
				css_computed_font_variation_settings(style);
		size_t n = 0;
		uint32_t i;

		if (s == NULL || s->n == 0) {
			strcpy(buf, "normal");
			return true;
		}
		for (i = 0; i < s->n; i++) {
			uint32_t tag = s->e[i].tag;
			int w = snprintf(buf + n, buflen > n ? buflen - n : 0,
				"%s\"%c%c%c%c\" %g", i > 0 ? ", " : "",
				(int) (tag >> 24) & 0xff, (int) (tag >> 16) & 0xff,
				(int) (tag >> 8) & 0xff, (int) tag & 0xff,
				FIXTOFLT(s->e[i].value));
			if (w < 0)
				return false;
			n += (size_t) w;
		}
		return n < buflen;
	}

	if (strcmp(property, "font-language-override") == 0) {
		lwc_string *s = css_computed_font_language_override(style);

		if (s == NULL)
			strcpy(buf, "normal");
		else
			snprintf(buf, buflen, "\"%s\"", lwc_string_data(s));
		return true;
	}

	if (strcmp(property, "font-palette") == 0) {
		lwc_string *name = NULL;

		switch (css_computed_font_palette(style, &name)) {
		case CSS_FONT_PALETTE_LIGHT: strcpy(buf, "light"); break;
		case CSS_FONT_PALETTE_DARK: strcpy(buf, "dark"); break;
		case CSS_FONT_PALETTE_NAMED:
			snprintf(buf, buflen, "%s", name != NULL ?
					lwc_string_data(name) : "normal");
			break;
		default: strcpy(buf, "normal"); break;
		}
		return true;
	}

	if (strcmp(property, "font-size-adjust") == 0) {
		static const char *const metrics[] = { "ex-height",
			"cap-height", "ch-width", "ic-width", "ic-height" };
		uint8_t metric = 0;
		bool from_font = false;
		css_fixed value = 0;

		if (css_computed_font_size_adjust(style, &metric, &from_font,
				&value) != CSS_FONT_SIZE_ADJUST_SET) {
			strcpy(buf, "none");
			return true;
		}
		if (metric > 4)
			metric = 0;
		if (from_font)
			snprintf(buf, buflen, "%s from-font", metrics[metric]);
		else if (metric == 0)
			snprintf(buf, buflen, "%g", FIXTOFLT(value));
		else
			snprintf(buf, buflen, "%s %g", metrics[metric],
					FIXTOFLT(value));
		return true;
	}

	return false;
}

static void html_fixed_text(css_fixed v, char *buf, size_t buflen);

/* One <easing-function> as getComputedStyle() spells it. */
static void html_timing_text(const css_timing_function *f, char *buf,
		size_t buflen)
{
	static const char *const names[] = { "ease", "linear", "ease-in",
		"ease-out", "ease-in-out", "step-start", "step-end" };
	static const char *const positions[] = { "end", "start", "jump-none",
		"jump-both" };

	if (f->type == CSS_TIMING_CUBIC_BEZIER) {
		char a[32], b[32], c[32], d[32];

		html_fixed_text(f->p[0], a, sizeof(a));
		html_fixed_text(f->p[1], b, sizeof(b));
		html_fixed_text(f->p[2], c, sizeof(c));
		html_fixed_text(f->p[3], d, sizeof(d));
		snprintf(buf, buflen, "cubic-bezier(%s, %s, %s, %s)", a, b, c, d);
	} else if (f->type == CSS_TIMING_STEPS) {
		snprintf(buf, buflen, "steps(%d, %s)", (int) f->steps,
				positions[f->step_position & 3]);
	} else {
		snprintf(buf, buflen, "%s", names[f->type < 7 ? f->type : 0]);
	}
}

/* A css_fixed number as text: three decimals, trailing zeros dropped, so
 * the 10-bit fraction's 0.0996 reads back as the 0.1 the sheet said. */
static void html_fixed_text(css_fixed v, char *buf, size_t buflen)
{
	char *dot;

	snprintf(buf, buflen, "%.3f", FIXTOFLT(v));
	dot = strchr(buf, '.');
	if (dot != NULL) {
		char *end = buf + strlen(buf);

		while (end > dot + 1 && end[-1] == '0')
			*--end = '\0';
		if (end == dot + 1)
			*dot = '\0';
	}
	if (strcmp(buf, "-0") == 0)
		strcpy(buf, "0");
}

static double html_angle_degrees(css_fixed v, css_unit unit)
{
	double deg = FIXTOFLT(v);

	if (unit == CSS_UNIT_GRAD)
		deg *= 0.9;
	else if (unit == CSS_UNIT_RAD)
		deg *= 57.2957795;
	else if (unit == CSS_UNIT_TURN)
		deg *= 360.0;

	return deg;
}

/* An angle in degrees, whatever unit the sheet used. */
static void html_angle_text(css_fixed v, css_unit unit, char *buf,
		size_t buflen)
{
	char num[32];

	html_fixed_text(FLTTOFIX(html_angle_degrees(v, unit)), num,
			sizeof(num));
	snprintf(buf, buflen, "%sdeg", num);
}

/* A time in seconds, the way getComputedStyle() spells it: `0s`, `0.3s`. */
static void html_time_text(css_fixed ms, char *buf, size_t buflen)
{
	char num[32];

	html_fixed_text(FLTTOFIX(FIXTOFLT(ms) / 1000.0), num, sizeof(num));
	snprintf(buf, buflen, "%ss", num);
}

/* Append `text` to `buf`, with a separator when something is there already. */
static void html_text_append(char *buf, size_t buflen, const char *sep,
		const char *text)
{
	size_t used = strlen(buf);

	if (used > 0 && sep != NULL) {
		snprintf(buf + used, buflen - used, "%s", sep);
		used = strlen(buf);
	}
	snprintf(buf + used, buflen - used, "%s", text);
}

/* A border-image side value: a number, a percentage, a length or auto. */
static void html_bi_side_text(char *buf, size_t buflen, uint8_t kind,
		css_fixed v, css_unit unit, bool number)
{
	char one[48];

	if (kind == CSS_BORDER_IMAGE_WIDTH_AUTO) {
		snprintf(one, sizeof(one), "auto");
	} else if (number) {
		snprintf(one, sizeof(one), "%g", FIXTOFLT(v));
	} else {
		html_css_length_text(v, unit, one, sizeof(one));
	}
	html_text_append(buf, buflen, " ", one);
}

/*
 * The computed text of the addmisc.py properties (CSS UI 3/4, Text 3,
 * Containment, Images 3, Backgrounds 3 longhands, Transitions/Animations
 * timing, Transforms 2 individual properties).
 */
static bool html_misc_style_text(const css_computed_style *style,
		const char *property, char *buf, size_t buflen)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	css_color colour = 0;
	uint32_t i;

	if (strcmp(property, "text-overflow") == 0) {
		static const char *const kw[] = { "clip", "ellipsis", NULL,
			"fade", NULL };
		uint8_t ends[2];
		lwc_string *strings[2];
		css_fixed lengths[2];
		css_unit units[2];

		css_computed_text_overflow(style, &ends[0], &ends[1], strings,
				lengths, units);
		buf[0] = '\0';
		for (i = 0; i < 2; i++) {
			char one[96];

			/* one value is enough when the start edge clips */
			if (i == 0 && ends[0] == CSS_TEXT_OVERFLOW_END_CLIP)
				continue;
			if (ends[i] == CSS_TEXT_OVERFLOW_END_STRING) {
				snprintf(one, sizeof(one), "\"%s\"",
						strings[i] != NULL ?
						lwc_string_data(strings[i]) : "");
			} else if (ends[i] == CSS_TEXT_OVERFLOW_END_FADE_LENGTH) {
				char len[48];

				html_css_length_text(lengths[i], units[i], len,
						sizeof(len));
				snprintf(one, sizeof(one), "fade(%s)", len);
			} else {
				snprintf(one, sizeof(one), "%s",
						kw[ends[i] < 5 ? ends[i] : 0]);
			}
			html_text_append(buf, buflen, " ", one);
		}
		return true;
	}

	if (strcmp(property, "caret-color") == 0) {
		css_color colour = 0;
		uint8_t type = css_computed_caret_color(style, &colour);

		if (type == CSS_CARET_COLOR_COLOR)
			html_css_colour_text(colour, buf, buflen);
		else if (type == CSS_CARET_COLOR_CURRENT_COLOR)
			snprintf(buf, buflen, "currentcolor");
		else
			snprintf(buf, buflen, "auto");
		return true;
	}

	if (strcmp(property, "will-change") == 0) {
		lwc_string **idents = NULL;

		if (css_computed_will_change(style, &idents) !=
				CSS_WILL_CHANGE_SET || idents == NULL) {
			snprintf(buf, buflen, "auto");
			return true;
		}
		buf[0] = '\0';
		for (i = 0; idents[i] != NULL; i++)
			html_text_append(buf, buflen, ", ",
					lwc_string_data(idents[i]));
		return true;
	}

	if (strcmp(property, "contain") == 0) {
		uint8_t bits = css_computed_contain(style);

		if (bits == CSS_CONTAIN_NONE || bits == CSS_CONTAIN_INHERIT) {
			snprintf(buf, buflen, "none");
			return true;
		}
		/* Chrome spells the expanded keywords out longhand */
		buf[0] = '\0';
		if (bits & CSS_CONTAIN_SIZE)
			html_text_append(buf, buflen, " ", "size");
		if (bits & CSS_CONTAIN_INLINE_SIZE)
			html_text_append(buf, buflen, " ", "inline-size");
		if (bits & CSS_CONTAIN_LAYOUT)
			html_text_append(buf, buflen, " ", "layout");
		if (bits & CSS_CONTAIN_STYLE)
			html_text_append(buf, buflen, " ", "style");
		if (bits & CSS_CONTAIN_PAINT)
			html_text_append(buf, buflen, " ", "paint");
		return true;
	}

	/* OverlayScrollbars decides whether it may hide native scrollbars by
	 * adding `scrollbar-width:none` to a probe and reading it back here.
	 * Unanswered, open.spotify.com's player kept our 16px bars, which
	 * shrank the viewport it was measuring, and it re-measured, toggled
	 * overflow and re-created the bars until React gave up with "Something
	 * went wrong". */
	if (strcmp(property, "scrollbar-width") == 0) {
		static const char *const kw[] = { "auto", "auto", "thin",
			"none" };

		snprintf(buf, buflen, "%s",
				kw[css_computed_scrollbar_width(style) & 3]);
		return true;
	}

	if (strcmp(property, "content-visibility") == 0) {
		static const char *const kw[] = { "visible", "visible", "auto",
			"hidden" };

		snprintf(buf, buflen, "%s",
				kw[css_computed_content_visibility(style) & 3]);
		return true;
	}

	if (strcmp(property, "tab-size") == 0) {
		if (css_computed_tab_size(style, &value, &unit) ==
				CSS_TAB_SIZE_LENGTH)
			return html_css_length_text(value, unit, buf, buflen);
		html_fixed_text(value, buf, buflen);
		return true;
	}

	if (strcmp(property, "image-orientation") == 0) {
		uint8_t type = css_computed_image_orientation(style, &value,
				&unit);

		if (type == CSS_IMAGE_ORIENTATION_NONE) {
			snprintf(buf, buflen, "none");
		} else if (type == CSS_IMAGE_ORIENTATION_ANGLE ||
				type == CSS_IMAGE_ORIENTATION_ANGLE_FLIP) {
			char one[48];

			html_angle_text(value, unit, one, sizeof(one));
			snprintf(buf, buflen, "%s%s", one, type ==
					CSS_IMAGE_ORIENTATION_ANGLE_FLIP ?
						" flip" : "");
		} else {
			snprintf(buf, buflen, "from-image");
		}
		return true;
	}

	if (strcmp(property, "counter-set") == 0 ||
			strcmp(property, "counter-reset") == 0 ||
			strcmp(property, "counter-increment") == 0) {
		const css_computed_counter *c = NULL;
		uint8_t type;

		if (property[8] == 's')
			type = css_computed_counter_set(style, &c);
		else if (property[8] == 'r')
			type = css_computed_counter_reset(style, &c);
		else
			type = css_computed_counter_increment(style, &c);
		if (type == 0 || c == NULL) {
			snprintf(buf, buflen, "none");
			return true;
		}
		buf[0] = '\0';
		for (; c->name != NULL; c++) {
			char one[96];

			snprintf(one, sizeof(one), "%s %d",
					lwc_string_data(c->name),
					FIXTOINT(c->value));
			html_text_append(buf, buflen, " ", one);
		}
		return true;
	}

	if (strncmp(property, "border-image-", 13) == 0) {
		const css_computed_border_image *b =
				css_computed_border_image_get(style);
		const char *part = property + 13;

		buf[0] = '\0';
		if (strcmp(part, "source") == 0) {
			if (b == NULL || b->source_type ==
					CSS_BORDER_IMAGE_SOURCE_NONE)
				snprintf(buf, buflen, "none");
			else if (b->source_type == CSS_BORDER_IMAGE_SOURCE_URI)
				snprintf(buf, buflen, "url(\"%s\")",
						b->source_uri != NULL ?
						lwc_string_data(b->source_uri) :
						"");
			else
				snprintf(buf, buflen, "linear-gradient()");
			return true;
		}
		if (strcmp(part, "slice") == 0) {
			for (i = 0; i < 4; i++) {
				char one[48];

				if (b == NULL)
					snprintf(one, sizeof(one), "100%%");
				else if (b->slice_pct & (1u << i))
					snprintf(one, sizeof(one), "%g%%",
							FIXTOFLT(b->slice[i]));
				else
					snprintf(one, sizeof(one), "%g",
							FIXTOFLT(b->slice[i]));
				html_text_append(buf, buflen, " ", one);
			}
			if (b != NULL && b->fill)
				html_text_append(buf, buflen, " ", "fill");
			return true;
		}
		if (strcmp(part, "width") == 0) {
			for (i = 0; i < 4; i++) {
				if (b == NULL)
					html_text_append(buf, buflen, " ", "1");
				else
					html_bi_side_text(buf, buflen,
						b->width_kind[i], b->width[i],
						(css_unit) b->width_unit[i],
						b->width_kind[i] ==
						CSS_BORDER_IMAGE_WIDTH_NUMBER);
			}
			return true;
		}
		if (strcmp(part, "outset") == 0) {
			for (i = 0; i < 4; i++) {
				if (b == NULL)
					html_text_append(buf, buflen, " ", "0");
				else
					html_bi_side_text(buf, buflen,
						CSS_BORDER_IMAGE_WIDTH_LENGTH,
						b->outset[i],
						(css_unit) b->outset_unit[i],
						b->outset_number[i] != 0);
			}
			return true;
		}
		if (strcmp(part, "repeat") == 0) {
			static const char *const kw[] = { "stretch", "repeat",
				"round", "space" };
			uint8_t h = b != NULL ? b->repeat[0] : 0;
			uint8_t v = b != NULL ? b->repeat[1] : 0;

			if (h == v)
				snprintf(buf, buflen, "%s", kw[h & 3]);
			else
				snprintf(buf, buflen, "%s %s", kw[h & 3],
						kw[v & 3]);
			return true;
		}
		return false;
	}

	if (strncmp(property, "transition-", 11) == 0) {
		const css_computed_transitions *t =
				css_computed_transitions_get(style);
		const char *part = property + 11;
		char one[96];

		buf[0] = '\0';
		if (strcmp(part, "property") == 0) {
			if (t == NULL || t->property_type ==
					CSS_TRANSITION_PROPERTY_ALL)
				snprintf(buf, buflen, "all");
			else if (t->property_type ==
					CSS_TRANSITION_PROPERTY_NONE)
				snprintf(buf, buflen, "none");
			else
				for (i = 0; i < t->n_property; i++)
					html_text_append(buf, buflen, ", ",
						lwc_string_data(t->property[i]));
			return true;
		}
		if (strcmp(part, "timing-function") == 0) {
			if (t == NULL || t->n_timing == 0) {
				snprintf(buf, buflen, "ease");
				return true;
			}
			for (i = 0; i < t->n_timing; i++) {
				html_timing_text(&t->timing[i], one,
						sizeof(one));
				html_text_append(buf, buflen, ", ", one);
			}
			return true;
		}
		if (strcmp(part, "delay") == 0) {
			if (t == NULL || t->n_delay == 0) {
				snprintf(buf, buflen, "0s");
				return true;
			}
			for (i = 0; i < t->n_delay; i++) {
				html_time_text(t->delay_ms[i], one, sizeof(one));
				html_text_append(buf, buflen, ", ", one);
			}
			return true;
		}
		if (strcmp(part, "duration") == 0) {
			css_fixed ms = 0;

			css_computed_transition_duration(style, &ms);
			html_time_text(ms, buf, buflen);
			return true;
		}
		return false;
	}

	if (strncmp(property, "animation-", 10) == 0) {
		const css_computed_animation_list *l =
				css_computed_animations(style);
		uint32_t n = (l != NULL) ? css_computed_animation_count(l) : 0;
		const char *part = property + 10;
		int which;
		char one[96];

		if (strcmp(part, "duration") == 0)
			which = 0;
		else if (strcmp(part, "delay") == 0)
			which = 1;
		else if (strcmp(part, "timing-function") == 0)
			which = 2;
		else if (strcmp(part, "iteration-count") == 0)
			which = 3;
		else
			return false;

		buf[0] = '\0';
		if (n == 0) {
			/* no animation: the initial value, once */
			static const char *const initial[] = { "0s", "0s",
				"ease", "1" };

			snprintf(buf, buflen, "%s", initial[which]);
			return true;
		}
		for (i = 0; i < n; i++) {
			css_fixed count;

			switch (which) {
			case 0:
				html_time_text(
					css_computed_animation_duration_at(l, i),
					one, sizeof(one));
				break;
			case 1:
				html_time_text(
					css_computed_animation_delay_at(l, i),
					one, sizeof(one));
				break;
			case 2:
				html_timing_text(
					css_computed_animation_timing_at(l, i),
					one, sizeof(one));
				break;
			default:
				count = css_computed_animation_iteration_count_at(
						l, i);
				if (count < 0)
					snprintf(one, sizeof(one), "infinite");
				else
					html_fixed_text(count, one, sizeof(one));
				break;
			}
			html_text_append(buf, buflen, ", ", one);
		}
		return true;
	}

	if (strcmp(property, "background-repeat") == 0) {
		static const char *const axis[] = { "repeat", "no-repeat",
			"space", "round" };
		uint8_t rep = css_computed_background_repeat(style);
		uint8_t rx, ry;

		css_background_repeat_axes(rep, &rx, &ry);
		if (rx == ry)
			snprintf(buf, buflen, "%s", axis[rx & 3]);
		else if (rx == CSS_BG_REPEAT_AXIS_REPEAT &&
				ry == CSS_BG_REPEAT_AXIS_NO_REPEAT)
			snprintf(buf, buflen, "repeat-x");
		else if (rx == CSS_BG_REPEAT_AXIS_NO_REPEAT &&
				ry == CSS_BG_REPEAT_AXIS_REPEAT)
			snprintf(buf, buflen, "repeat-y");
		else
			snprintf(buf, buflen, "%s %s", axis[rx & 3], axis[ry & 3]);
		return true;
	}

	if (strcmp(property, "unicode-bidi") == 0) {
		static const char *const kw[] = { "normal", "normal", "embed",
			"bidi-override", "isolate", "isolate-override",
			"plaintext" };
		uint8_t v = css_computed_unicode_bidi(style);

		snprintf(buf, buflen, "%s", kw[v < 7 ? v : 0]);
		return true;
	}

	if (strcmp(property, "break-before") == 0 ||
			strcmp(property, "break-after") == 0 ||
			strcmp(property, "break-inside") == 0) {
		static const char *const kw[] = { "auto", "auto", "avoid",
			"always", "left", "right", "page", "column",
			"avoid-page", "avoid-column", "recto", "verso",
			"region", "avoid-region" };
		uint8_t v = property[6] == 'b' ?
				css_computed_break_before(style) :
				property[6] == 'a' ?
				css_computed_break_after(style) :
				css_computed_break_inside(style);

		snprintf(buf, buflen, "%s", kw[v < 14 ? v : 0]);
		return true;
	}

	if (strcmp(property, "flex-basis") == 0) {
		char one[48];

		switch (css_computed_flex_basis(style, &value, &unit)) {
		case CSS_FLEX_BASIS_SET:
			return html_css_length_text(value, unit, buf, buflen);
		case CSS_FLEX_BASIS_FIT_CONTENT_LEN:
			html_css_length_text(value, unit, one, sizeof(one));
			snprintf(buf, buflen, "fit-content(%s)", one);
			return true;
		case CSS_FLEX_BASIS_CONTENT:
			snprintf(buf, buflen, "content");
			return true;
		case CSS_FLEX_BASIS_MIN_CONTENT:
			snprintf(buf, buflen, "min-content");
			return true;
		case CSS_FLEX_BASIS_MAX_CONTENT:
			snprintf(buf, buflen, "max-content");
			return true;
		case CSS_FLEX_BASIS_FIT_CONTENT:
			snprintf(buf, buflen, "fit-content");
			return true;
		case CSS_FLEX_BASIS_STRETCH:
			snprintf(buf, buflen, "stretch");
			return true;
		default:
			snprintf(buf, buflen, "auto");
			return true;
		}
	}

	if (strcmp(property, "text-underline-position") == 0) {
		uint8_t v = css_computed_text_underline_position(style);

		buf[0] = '\0';
		if (v & CSS_TEXT_UNDERLINE_POSITION_FROM_FONT)
			html_text_append(buf, buflen, " ", "from-font");
		if (v & CSS_TEXT_UNDERLINE_POSITION_UNDER)
			html_text_append(buf, buflen, " ", "under");
		if (v & CSS_TEXT_UNDERLINE_POSITION_LEFT)
			html_text_append(buf, buflen, " ", "left");
		if (v & CSS_TEXT_UNDERLINE_POSITION_RIGHT)
			html_text_append(buf, buflen, " ", "right");
		if (buf[0] == '\0')
			snprintf(buf, buflen, "auto");
		return true;
	}

	if (strcmp(property, "text-emphasis-style") == 0 ||
			strcmp(property, "text-emphasis") == 0) {
		static const char *const shapes[] = { "circle", "dot", "circle",
			"double-circle", "triangle", "sesame" };
		uint8_t fill = 0, shape = 0;
		lwc_string *str = NULL;
		uint8_t type = css_computed_text_emphasis_style(style, &fill,
				&shape, &str);

		if (type == CSS_TEXT_EMPHASIS_STYLE_STRING && str != NULL) {
			snprintf(buf, buflen, "\"%.*s\"",
					(int) lwc_string_length(str),
					lwc_string_data(str));
		} else if (type == CSS_TEXT_EMPHASIS_STYLE_KEYWORD) {
			/* `filled` is the default and is not serialised */
			if (fill == CSS_TEXT_EMPHASIS_OPEN)
				snprintf(buf, buflen, "open %s",
						shapes[shape < 6 ? shape : 0]);
			else
				snprintf(buf, buflen, "%s",
						shapes[shape < 6 ? shape : 0]);
		} else {
			snprintf(buf, buflen, "none");
		}
		if (property[13] == '\0') {
			/* the shorthand: style then colour */
			char col[40];

			if (css_computed_text_emphasis_color(style, &colour) !=
					CSS_TEXT_EMPHASIS_COLOR_COLOR)
				css_computed_color(style, &colour);
			html_css_colour_text(colour, col, sizeof(col));
			html_text_append(buf, buflen, " ", col);
		}
		return true;
	}

	if (strcmp(property, "text-emphasis-color") == 0) {
		if (css_computed_text_emphasis_color(style, &colour) !=
				CSS_TEXT_EMPHASIS_COLOR_COLOR)
			css_computed_color(style, &colour);
		html_css_colour_text(colour, buf, buflen);
		return true;
	}

	if (strcmp(property, "text-emphasis-position") == 0) {
		uint8_t v = css_computed_text_emphasis_position(style);

		/* `right` is the default side and is not serialised, as
		 * Chromium has it: "over", "under left" */
		snprintf(buf, buflen, "%s%s",
				(v & CSS_TEXT_EMPHASIS_POSITION_UNDER) ?
					"under" : "over",
				(v & CSS_TEXT_EMPHASIS_POSITION_LEFT) ?
					" left" : "");
		return true;
	}

	if (strcmp(property, "touch-action") == 0) {
		static const struct { uint16_t bit; const char *text; } bits[] = {
			{ CSS_TOUCH_ACTION_PAN_X, "pan-x" },
			{ CSS_TOUCH_ACTION_PAN_LEFT, "pan-left" },
			{ CSS_TOUCH_ACTION_PAN_RIGHT, "pan-right" },
			{ CSS_TOUCH_ACTION_PAN_Y, "pan-y" },
			{ CSS_TOUCH_ACTION_PAN_UP, "pan-up" },
			{ CSS_TOUCH_ACTION_PAN_DOWN, "pan-down" },
			{ CSS_TOUCH_ACTION_PINCH_ZOOM, "pinch-zoom" },
			{ 0, NULL } };
		uint16_t v = css_computed_touch_action(style);

		if (v == CSS_TOUCH_ACTION_AUTO) {
			snprintf(buf, buflen, "auto");
		} else if (v == CSS_TOUCH_ACTION_NONE) {
			snprintf(buf, buflen, "none");
		} else if (v == CSS_TOUCH_ACTION_MANIPULATION) {
			snprintf(buf, buflen, "manipulation");
		} else {
			buf[0] = '\0';
			for (i = 0; bits[i].text != NULL; i++) {
				if (v & bits[i].bit)
					html_text_append(buf, buflen, " ",
							bits[i].text);
			}
		}
		return true;
	}

	if (strcmp(property, "color-scheme") == 0) {
		lwc_string **idents = NULL;
		uint8_t v = css_computed_color_scheme(style, &idents);

		if (v == CSS_COLOR_SCHEME_NORMAL) {
			snprintf(buf, buflen, "normal");
			return true;
		}
		buf[0] = '\0';
		if (v & CSS_COLOR_SCHEME_LIGHT)
			html_text_append(buf, buflen, " ", "light");
		if (v & CSS_COLOR_SCHEME_DARK)
			html_text_append(buf, buflen, " ", "dark");
		for (i = 0; idents != NULL && idents[i] != NULL; i++)
			html_text_append(buf, buflen, " ",
					lwc_string_data(idents[i]));
		if (v & CSS_COLOR_SCHEME_ONLY)
			html_text_append(buf, buflen, " ", "only");
		return true;
	}

	if (strcmp(property, "scrollbar-color") == 0) {
		css_color thumb = 0, track = 0;
		uint8_t types[2];
		char a[40], b[40];

		if (css_computed_scrollbar_color(style, &thumb, &track,
				types) != CSS_SCROLLBAR_COLOR_COLORS) {
			snprintf(buf, buflen, "auto");
			return true;
		}
		if (types[0] == CSS_SCROLLBAR_COLOUR_CURRENT_COLOR)
			css_computed_color(style, &thumb);
		if (types[1] == CSS_SCROLLBAR_COLOUR_CURRENT_COLOR)
			css_computed_color(style, &track);
		html_css_colour_text(thumb, a, sizeof(a));
		html_css_colour_text(track, b, sizeof(b));
		snprintf(buf, buflen, "%s %s", a, b);
		return true;
	}

	if (strcmp(property, "overflow-wrap") == 0 ||
			strcmp(property, "word-wrap") == 0) {
		static const char *const kw[] = { "normal", "normal",
			"break-word", "anywhere" };

		snprintf(buf, buflen, "%s",
				kw[css_computed_overflow_wrap(style) & 3]);
		return true;
	}

	if (strcmp(property, "translate") == 0) {
		css_fixed v[3];
		css_unit u[3];
		char one[48];

		if (css_computed_translate(style, v, u) != CSS_TRANSLATE_SET) {
			snprintf(buf, buflen, "none");
			return true;
		}
		buf[0] = '\0';
		for (i = 0; i < 3; i++) {
			if (i == 2 && v[2] == 0)
				break;
			html_css_length_text(v[i], u[i], one, sizeof(one));
			html_text_append(buf, buflen, " ", one);
		}
		return true;
	}

	if (strcmp(property, "scale") == 0) {
		css_fixed v[3];
		char one[48];

		if (css_computed_scale(style, v) != CSS_SCALE_SET) {
			snprintf(buf, buflen, "none");
			return true;
		}
		buf[0] = '\0';
		for (i = 0; i < 3; i++) {
			if (i == 2 && v[2] == F_1)
				break;
			if (i == 1 && v[1] == v[0] && v[2] == F_1)
				break;
			html_fixed_text(v[i], one, sizeof(one));
			html_text_append(buf, buflen, " ", one);
		}
		return true;
	}

	if (strcmp(property, "rotate") == 0) {
		css_fixed axis[3], angle;

		if (css_computed_rotate(style, axis, &angle, &unit) !=
				CSS_ROTATE_SET) {
			snprintf(buf, buflen, "none");
			return true;
		}
		buf[0] = '\0';
		if (axis[0] == F_1 && axis[1] == 0 && axis[2] == 0)
			snprintf(buf, buflen, "x ");
		else if (axis[0] == 0 && axis[1] == F_1 && axis[2] == 0)
			snprintf(buf, buflen, "y ");
		else if (!(axis[0] == 0 && axis[1] == 0 && axis[2] == F_1))
			snprintf(buf, buflen, "%g %g %g ", FIXTOFLT(axis[0]),
					FIXTOFLT(axis[1]), FIXTOFLT(axis[2]));
		{
			char one[48];
			size_t used = strlen(buf);

			html_angle_text(angle, unit, one, sizeof(one));
			snprintf(buf + used, buflen - used, "%s", one);
		}
		return true;
	}

	if (strcmp(property, "perspective-origin") == 0) {
		css_fixed h, v;
		css_unit hu, vu;
		char a[48], b[48];

		css_computed_perspective_origin(style, &h, &hu, &v, &vu);
		html_css_length_text(h, hu, a, sizeof(a));
		html_css_length_text(v, vu, b, sizeof(b));
		snprintf(buf, buflen, "%s %s", a, b);
		return true;
	}

	if (strcmp(property, "font-style") == 0) {
		uint8_t fs = css_computed_font_style(style);
		css_fixed angle = css_computed_font_style_angle(style);

		if (fs == CSS_FONT_STYLE_OBLIQUE && angle != 0 &&
				angle != INTTOFIX(14)) {
			snprintf(buf, buflen, "oblique %gdeg", FIXTOFLT(angle));
			return true;
		}
		return false;	/* the keyword table has the rest */
	}

	return false;
}

/* One number of a matrix(): three decimals, trailing zeros dropped. Not
 * html_fixed_text(), because a translation leaves libcss's 22.10 fixed point
 * long before it leaves the page -- a skip link parked at translateX(-10000%)
 * is thousands of pixels out, and saturating it there would be a lie about
 * where the box is.
 */
static void html_double_text(double v, char *buf, size_t buflen)
{
	char *dot;

	snprintf(buf, buflen, "%.3f", v);
	dot = strchr(buf, '.');
	if (dot != NULL) {
		char *end = buf + strlen(buf);

		while (end > dot + 1 && end[-1] == '0')
			*--end = '\0';
		if (end == dot + 1)
			*dot = '\0';
	}
	if (strcmp(buf, "-0") == 0)
		strcpy(buf, "0");
}

/**
 * `transform` the way getComputedStyle() means it: one matrix.
 *
 * The resolved value of `transform` is never the function list the author
 * wrote -- CSSOM says it is `matrix(a, b, c, d, e, f)` -- and a script reading
 * it back assumes exactly that shape. imgur.com's home page animates with
 * popmotion, which measures an element's x by matching
 *
 *     transform.match(/^matrix[(](.+)[)]$/)[1]
 *
 * against the computed style. Answering with the inline text instead (which is
 * what falling through to the declaration did) makes the match null and the
 * subscript a TypeError -- thrown inside a React render, so React unmounted
 * the whole tree: the page painted and then went to a flat #2e3035, because
 * nothing was left inside <div id="root">.
 *
 * Percentages resolve against the border box, which is what the property means
 * and the reason the computed value keeps the function list rather than a
 * matrix in the first place.
 *
 * rotateX/rotateY contribute only their foreshortening (cos of the angle, on
 * the axis they turn about) and perspective() drops out, which is what this
 * port PAINTS: the matrix says what the box does here, not what a compositor
 * elsewhere would do with the same list.
 */
static bool html_transform_matrix_text(struct dom_node *node,
		const struct box *box, const css_computed_style *style,
		char *buf, size_t buflen)
{
	const css_computed_transform_item *items = NULL;
	html_content *htmlc = html_content_for_node(node);
	double a = 1.0, b = 0.0, c = 0.0, d = 1.0, e = 0.0, f = 0.0;
	char n[6][32];
	int bw = 0, bh = 0;
	int i;

	if (box_transform_items(NULL, style, &items) == false)
		return false;

	if (box != NULL) {
		bw = box->border[LEFT].width + box->padding[LEFT] +
				box->width + box->padding[RIGHT] +
				box->border[RIGHT].width;
		bh = box->border[TOP].width + box->padding[TOP] +
				box->height + box->padding[BOTTOM] +
				box->border[BOTTOM].width;
	}

	for (i = 0; items[i].type != CSS_TRANSFORM_FN_END; i++) {
		const css_computed_transform_item *it = &items[i];
		double fa = 1.0, fb = 0.0, fc = 0.0, fd = 1.0;
		double fe = 0.0, ff = 0.0;
		double na, nb, nc, nd, ne, nf;
		double rad;

		switch (it->type) {
		case CSS_TRANSFORM_FN_MATRIX:
			fa = FIXTOFLT(it->args[0]);
			fb = FIXTOFLT(it->args[1]);
			fc = FIXTOFLT(it->args[2]);
			fd = FIXTOFLT(it->args[3]);
			fe = FIXTOFLT(it->args[4]);
			ff = FIXTOFLT(it->args[5]);
			break;

		case CSS_TRANSFORM_FN_TRANSLATE:
			/* Anything but a plain px length needs the unit
			 * context, and a percentage needs the box as well;
			 * without them the honest answer is no answer
			 * rather than an unshifted matrix. */
			if (htmlc == NULL)
				return false;
			fe = FIXTOFLT(nscss_len2fx_pct(style,
					&htmlc->unit_len_ctx, it->args[0],
					(css_unit) it->units[0], bw));
			ff = FIXTOFLT(nscss_len2fx_pct(style,
					&htmlc->unit_len_ctx, it->args[1],
					(css_unit) it->units[1], bh));
			break;

		case CSS_TRANSFORM_FN_SCALE:
			fa = FIXTOFLT(it->args[0]);
			fd = FIXTOFLT(it->args[1]);
			break;

		case CSS_TRANSFORM_FN_ROTATE:
			rad = html_angle_degrees(it->args[0],
					(css_unit) it->units[0]) *
					M_PI / 180.0;
			fa = cos(rad);
			fb = sin(rad);
			fc = -fb;
			fd = fa;
			break;

		case CSS_TRANSFORM_FN_SKEW:
			/* skew(ax, ay) shears x by the first angle and y by
			 * the second: matrix(1, tan(ay), tan(ax), 1, 0, 0). */
			fc = tan(html_angle_degrees(it->args[0],
					(css_unit) it->units[0]) *
					M_PI / 180.0);
			fb = tan(html_angle_degrees(it->args[1],
					(css_unit) it->units[1]) *
					M_PI / 180.0);
			break;

		case CSS_TRANSFORM_FN_ROTATE_X:
			fd = cos(html_angle_degrees(it->args[0],
					(css_unit) it->units[0]) *
					M_PI / 180.0);
			break;

		case CSS_TRANSFORM_FN_ROTATE_Y:
			fa = cos(html_angle_degrees(it->args[0],
					(css_unit) it->units[0]) *
					M_PI / 180.0);
			break;

		case CSS_TRANSFORM_FN_PERSPECTIVE:
		default:
			continue;
		}

		/* The functions apply left to right, so each one multiplies
		 * in on the right of what has been accumulated. */
		na = a * fa + c * fb;
		nb = b * fa + d * fb;
		nc = a * fc + c * fd;
		nd = b * fc + d * fd;
		ne = a * fe + c * ff + e;
		nf = b * fe + d * ff + f;

		a = na; b = nb; c = nc; d = nd; e = ne; f = nf;
	}

	html_double_text(a, n[0], sizeof(n[0]));
	html_double_text(b, n[1], sizeof(n[1]));
	html_double_text(c, n[2], sizeof(n[2]));
	html_double_text(d, n[3], sizeof(n[3]));
	html_double_text(e, n[4], sizeof(n[4]));
	html_double_text(f, n[5], sizeof(n[5]));

	/* The separator is ", " and nothing else: the numbers are read back
	 * with split(", "). */
	if ((size_t) snprintf(buf, buflen, "matrix(%s, %s, %s, %s, %s, %s)",
			n[0], n[1], n[2], n[3], n[4], n[5]) >= buflen)
		return false;

	return true;
}


bool html_computed_style_text(struct dom_node *node, const char *property,
			      char *buf, size_t buflen)
{
	const css_computed_style *style;
	struct box *box;
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	css_color colour = 0;

	if (node == NULL || property == NULL || buf == NULL || buflen == 0)
		return false;

	buf[0] = '\0';

	/* A prefixed spelling cascades through the unprefixed property's
	 * bytecode -- the alias shares its parser, see propstrings.h -- so
	 * the computed value lives under the unprefixed name and asking for
	 * it under the prefixed one must not fall through to the inline
	 * attribute. Every browser answers the two identically. */
	{
		const char *aliased = nscss_fx_property_alias(property);

		if (aliased != NULL)
			property = aliased;
	}

	style = html_computed_style_for_node(node);

	/* A value this element's own script has just written, which only a
	 * re-box can put on the box. See html_stale_style_for_node(). */
	{
		const css_computed_style *fresh =
			html_computed_style_fresh_for_node(node);

		if (fresh != NULL)
			style = fresh;
	}

	if (style == NULL) {
		/* No box. For a node that IS in a laid-out document that is
		 * not missing information -- it is the answer: the element
		 * generated no box, so it is not rendered. Reporting "" for
		 * `display` here is worse than useless, because the question
		 * scripts ask getComputedStyle() most often is exactly "is
		 * this hidden?", and "" fails an === 'none' test the same way
		 * "flex" would. Nothing else can be inferred from a missing
		 * box, so only display is answered. */
		if (strcmp(property, "display") == 0 &&
		    html_node_is_rendered_tree(node)) {
			if (buflen <= strlen("none"))
				return false;
			strcpy(buf, "none");
			return true;
		}
		return false;
	}

	box = html_box_for_node_or_root(node);

	/* ...unless it has never been laid out, in which case it holds no
	 * used values to report: every margin and padding is still zero and
	 * box->width is UNKNOWN_WIDTH. That is the state a computed read
	 * leaves behind itself -- kos_computed_flush() above re-boxes so the
	 * cascade is current, and the reformat that would fill the numbers in
	 * runs later -- so the box a script reads right after changing a class
	 * is a fresh empty one, and answering off it reports margins of 0 and
	 * a width of 2147483647.
	 *
	 * linux.org's nav is the case in hand. XenForo hides its horizontal
	 * scrollbar by padding it out of view and taking the same amount back
	 * off the bottom margin: it adds `is-calculated` (`margin-bottom:
	 * -30px`), reads the margin back, subtracts the scrollbar height and
	 * writes the total. The read answered `0px`, so the strip kept 16px
	 * it should have given back and Log in / Register / Search sat a
	 * scrollbar below the menu beside them.
	 *
	 * The no-box path below answers from the cascade, which is exactly
	 * what is wanted here, so take it. */
	if (box != NULL && box_unlaid(box)) {
		box = NULL;
	}

	/* ...and the same when the box is laid out but the style being
	 * reported is NOT the one it was laid out with: html_stale_style_for_
	 * node() has just re-selected this element because a class or a style
	 * attribute moved and the re-box that would apply it is still
	 * debounced. The used values belong to the old cascade; reporting one
	 * of them next to a computed value from the new one is the worst of
	 * both. */
	if (box != NULL && box->style != NULL && style != box->style) {
		box = NULL;
	}

	/* Geometry is reported as the USED value in px -- that is what
	 * getComputedStyle() means by width/height, and the whole reason
	 * scripts call it instead of reading the rule back. It comes off the
	 * box rather than the style, so it needs one to have been laid out. */
	if (box != NULL) {
		/* ...and in the element's OWN box-sizing. `box->width` is
		 * always the content width, but what getComputedStyle reports
		 * is the used value of the `width` PROPERTY, and under
		 * `box-sizing: border-box` that property means the border box.
		 * Measured in Chrome (tests/boxsizewidth.html):
		 *
		 *   border-box  width:33.333% of 977, padding 0 10px
		 *      -> computed 325.656px, offsetWidth 326
		 *   content-box width:33.333% of 977, padding 0 10px
		 *      -> computed 325.656px, offsetWidth 346
		 *
		 * i.e. the same number for a different box, chosen by
		 * box-sizing. Answering with the content width either way made
		 * a border-box element read 20px narrower than it is, and
		 * thegoodocs.com's card grid is exactly that: masonry takes
		 * its columnWidth from get-size, which prefers the computed
		 * width over offsetWidth, so it laid three 325px cards out on
		 * a 305px pitch and every column overlapped its neighbour by
		 * 20px (2026-08-30). */
		bool border_box = (box->style != NULL &&
			css_computed_box_sizing(box->style) ==
					CSS_BOX_SIZING_BORDER_BOX);

		if (strcmp(property, "width") == 0) {
			int w = box->width;

			if (border_box) {
				w += box->padding[LEFT] + box->padding[RIGHT] +
					box->border[LEFT].width +
					box->border[RIGHT].width;
			}
			snprintf(buf, buflen, "%dpx", w);
			return true;
		}
		if (strcmp(property, "height") == 0) {
			int h = box->height;

			if (border_box) {
				h += box->padding[TOP] + box->padding[BOTTOM] +
					box->border[TOP].width +
					box->border[BOTTOM].width;
			}
			snprintf(buf, buflen, "%dpx", h);
			return true;
		}
		if (strcmp(property, "margin-top") == 0) {
			snprintf(buf, buflen, "%dpx", box->margin[TOP]);
			return true;
		}
		if (strcmp(property, "margin-right") == 0) {
			snprintf(buf, buflen, "%dpx", box->margin[RIGHT]);
			return true;
		}
		if (strcmp(property, "margin-bottom") == 0) {
			snprintf(buf, buflen, "%dpx", box->margin[BOTTOM]);
			return true;
		}
		if (strcmp(property, "margin-left") == 0) {
			snprintf(buf, buflen, "%dpx", box->margin[LEFT]);
			return true;
		}
		if (strcmp(property, "padding-top") == 0) {
			snprintf(buf, buflen, "%dpx", box->padding[TOP]);
			return true;
		}
		if (strcmp(property, "padding-right") == 0) {
			snprintf(buf, buflen, "%dpx", box->padding[RIGHT]);
			return true;
		}
		if (strcmp(property, "padding-bottom") == 0) {
			snprintf(buf, buflen, "%dpx", box->padding[BOTTOM]);
			return true;
		}
		if (strcmp(property, "padding-left") == 0) {
			snprintf(buf, buflen, "%dpx", box->padding[LEFT]);
			return true;
		}
		if (strcmp(property, "border-top-width") == 0) {
			snprintf(buf, buflen, "%dpx", box->border[TOP].width);
			return true;
		}
		if (strcmp(property, "border-right-width") == 0) {
			snprintf(buf, buflen, "%dpx", box->border[RIGHT].width);
			return true;
		}
		if (strcmp(property, "border-bottom-width") == 0) {
			snprintf(buf, buflen, "%dpx",
				 box->border[BOTTOM].width);
			return true;
		}
		if (strcmp(property, "border-left-width") == 0) {
			snprintf(buf, buflen, "%dpx", box->border[LEFT].width);
			return true;
		}
	}

	/* No box to measure. A length declared in absolute units is knowable
	 * without layout, and answering it is what a real browser does too --
	 * Chrome reports the declared width for a `display:none` element, and
	 * forces a synchronous reflow rather than answering 0 for one that
	 * simply has not been laid out yet. This port never lays out during
	 * the parse (see nsk_parse_time_style_rect() in nsk_boxmetrics.c for
	 * the same reasoning applied to gBCR/offset*), and DOMContentLoaded
	 * fires before the first layout, so without this every
	 * `$(el).width()` in a DOMContentLoaded handler reads 0: jQuery asks
	 * getComputedStyle() first and only falls back to offsetWidth when
	 * the answer is "auto". snowballs sizes its canvases from exactly
	 * that read, so the whole game drew into an unsized 300x150 canvas.
	 *
	 * Percentages, the em family, viewport units and keywords still bail
	 * to the old "no answer": they need a containing block, i.e. a
	 * layout. A conservative miss is invisible; a wrong number is a lie.
	 */
	if (box == NULL) {
		if (html_computed_length_text(node, style, property,
					      buf, buflen))
			return true;
	}

	if (strcmp(property, "display") == 0) {
		/* The RAW value, not ns_computed_display_static(): that
		 * wrapper folds `contents` into `block` for the box_map, and
		 * here it told script that a display:contents shadow host is
		 * a block. floating-ui's composed offsetParent polyfill walks
		 * the flat tree skipping `display: contents` ancestors, took
		 * reddit.com's <rpl-popper> (block, said we) as the popup's
		 * offset parent, and measured against a rect that no box
		 * backs: the "..." menu landed 600px right of its button. */
		return html_css_keyword_text(html_css_kw_display,
				css_computed_display_static(style),
				buf, buflen);
	}
	if (strcmp(property, "visibility") == 0) {
		return html_css_keyword_text(html_css_kw_visibility,
				css_computed_visibility(style), buf, buflen);
	}
	if (strcmp(property, "position") == 0) {
		return html_css_keyword_text(html_css_kw_position,
				css_computed_position(style), buf, buflen);
	}
	if (strcmp(property, "float") == 0 ||
	    strcmp(property, "cssFloat") == 0) {
		return html_css_keyword_text(html_css_kw_float,
				css_computed_float(style), buf, buflen);
	}
	if (strcmp(property, "text-transform") == 0 ||
	    strcmp(property, "textTransform") == 0) {
		return html_css_keyword_text(html_css_kw_text_transform,
				css_computed_text_transform(style),
				buf, buflen);
	}
	if (strcmp(property, "cursor") == 0) {
		lwc_string **cursor_urls = NULL;

		return html_css_keyword_text(html_css_kw_cursor,
				css_computed_cursor(style, &cursor_urls),
				buf, buflen);
	}
	if (strcmp(property, "overflow-x") == 0 ||
	    strcmp(property, "overflow") == 0) {
		return html_css_keyword_text(html_css_kw_overflow,
				css_computed_overflow_x(style), buf, buflen);
	}
	if (strcmp(property, "overflow-y") == 0) {
		return html_css_keyword_text(html_css_kw_overflow,
				css_computed_overflow_y(style), buf, buflen);
	}
	if (strcmp(property, "white-space") == 0) {
		return html_css_keyword_text(html_css_kw_white_space,
				css_computed_white_space(style), buf, buflen);
	}
	if (strcmp(property, "text-align") == 0) {
		return html_css_keyword_text(html_css_kw_text_align,
				css_computed_text_align(style), buf, buflen);
	}
	if (strcmp(property, "text-decoration-style") == 0) {
		return html_css_keyword_text(html_css_kw_text_decoration_style,
				css_computed_text_decoration_style(style),
				buf, buflen);
	}

	if (strcmp(property, "color") == 0) {
		css_computed_color(style, &colour);
		html_css_colour_text(colour, buf, buflen);
		return true;
	}
	if (strcmp(property, "background-color") == 0) {
		css_computed_background_color(style, &colour);
		html_css_colour_text(colour, buf, buflen);
		return true;
	}

	if (strcmp(property, "zoom") == 0) {
		/* Not a property this engine implements, and not one libcss
		 * parses -- so the cascade can never hold anything but the
		 * initial value, and the truthful computed answer is 1.
		 *
		 * It has to be SAID, though. Falling through left the read
		 * to the inline declaration, which answered "", and the
		 * idiom every popup library uses is
		 *
		 *   zoom *= Number(getComputedStyle(el).zoom)
		 *
		 * walked up the ancestor chain -- Number("") is 0, so the
		 * first ancestor zeroed the product and the caller divided
		 * by it. Lexical's DropDown does exactly this before placing
		 * its menu: `top / zoom` came out Infinity, "Infinitypx" is
		 * not a length, so style.top and style.left were never
		 * assigned at all. The menu stayed at its static position --
		 * appended to <body>, it landed at y=998 on a 637px
		 * viewport, i.e. below the page -- and playground.lexical.dev
		 * looked like no toolbar button opened anything
		 * (2026-09-16). */
		if (buflen <= strlen("1"))
			return false;
		strcpy(buf, "1");
		return true;
	}


	if (strcmp(property, "opacity") == 0) {
		if (css_computed_opacity(style, &value) != CSS_OPACITY_SET)
			value = INTTOFIX(1);
		snprintf(buf, buflen, "%.3g", FIXTOFLT(value));
		return true;
	}

	if (html_misc_style_text(style, property, buf, buflen))
		return true;

	if (strcmp(property, "z-index") == 0) {
		int32_t z = 0;

		if (css_computed_z_index(style, &z) != CSS_Z_INDEX_SET) {
			snprintf(buf, buflen, "auto");
		} else {
			/* A plain integer: css__cascade_z_index() converts
			 * the bytecode's css_fixed once, on the way into the
			 * computed style. Converting again here divided every
			 * z-index by another 1024 -- `z-index: 5` read back
			 * as "0", `z-index: 12345` as "12" -- which is what
			 * Acid3 33-43 measure: selectorTest() probes every
			 * selector by giving the matched rule `z-index: N`
			 * and comparing getComputedStyle().zIndex against N,
			 * so all eleven failed with "expected '1' but got
			 * '0'" (97 -> 86). */
			snprintf(buf, buflen, "%d", (int) z);
		}
		return true;
	}

	/* The cascade leaves font-size absolute, so it is already px by the
	 * time it gets here; anything else would need the document's unit
	 * context, which a bare node does not carry, and a wrong number is
	 * worse than no answer. */
	if (strcmp(property, "font-size") == 0) {
		if (css_computed_font_size(style, &value, &unit) ==
				CSS_FONT_SIZE_DIMENSION &&
		    unit == CSS_UNIT_PX) {
			snprintf(buf, buflen, "%gpx", FIXTOFLT(value));
			return true;
		}
		return false;
	}

	/* The tabulated properties. These are the bulk of what a script asks
	 * for beyond geometry -- a UI library reading back the flex direction
	 * it set, a script deciding whether an element is underlined -- and
	 * every one of them used to answer "" here, which reads as "unset"
	 * rather than as "this port does not know". */
	{
		size_t i;

		for (i = 0; html_css_kw_props[i].name != NULL; i++) {
			if (strcmp(property, html_css_kw_props[i].name) == 0) {
				return html_css_keyword_text(
					html_css_kw_props[i].table,
					html_css_kw_props[i].get(style),
					buf, buflen);
			}
		}

		for (i = 0; html_css_len_props[i].name != NULL; i++) {
			const struct html_css_len_prop *p =
					&html_css_len_props[i];

			if (strcmp(property, p->name) != 0)
				continue;

			if (p->get(style, &value, &unit) == p->set)
				return html_css_length_text(value, unit,
							    buf, buflen);

			if (strlen(p->other) >= buflen)
				return false;
			strcpy(buf, p->other);
			return true;
		}

		for (i = 0; html_css_colour_props[i].name != NULL; i++) {
			const struct html_css_colour_prop *p =
					&html_css_colour_props[i];

			if (strcmp(property, p->name) != 0)
				continue;

			if (p->get(style, &colour) == p->current)
				css_computed_color(style, &colour);
			html_css_colour_text(colour, buf, buflen);
			return true;
		}
	}

	/* grid-auto-rows / grid-auto-columns report the specified track list,
	 * which is what a script setting them reads back. */
	if (strcmp(property, "grid-auto-rows") == 0 ||
	    strcmp(property, "grid-auto-columns") == 0) {
		const css_computed_grid_track *tracks = NULL;
		uint8_t type;

		if (strcmp(property, "grid-auto-rows") == 0)
			type = css_computed_grid_auto_rows(style, &tracks);
		else
			type = css_computed_grid_auto_columns(style, &tracks);

		if (type != CSS_GRID_TEMPLATE_SET ||
		    html_css_tracks_text(tracks, buf, buflen) == false) {
			if (buflen <= strlen("auto"))
				return false;
			strcpy(buf, "auto");
		}
		return true;
	}

	/* line-height computes to either a number or a length, but its
	 * resolved value is the used one: Chrome and Firefox both read
	 * `line-height: 1.4` on a 14px font back as "19.6px", and so must we.
	 *
	 * udemy.com's promo bar decides whether its one clamped line was cut
	 * off with `scrollHeight / parseFloat(lineHeight)`: against "1.4" the
	 * 23px line counted as sixteen, and a "Show more" button nobody
	 * needed appeared under the text. A percentage is the same thing. */
	if (strcmp(property, "line-height") == 0) {
		uint8_t lh_type = css_computed_line_height(style, &value, &unit);
		css_fixed fs_value;
		css_unit fs_unit;

		if ((lh_type == CSS_LINE_HEIGHT_NUMBER ||
		     (lh_type == CSS_LINE_HEIGHT_DIMENSION &&
		      unit == CSS_UNIT_PCT)) &&
		    css_computed_font_size(style, &fs_value, &fs_unit) ==
				CSS_FONT_SIZE_DIMENSION &&
		    fs_unit == CSS_UNIT_PX) {
			float px = FIXTOFLT(value) * FIXTOFLT(fs_value);

			if (lh_type != CSS_LINE_HEIGHT_NUMBER)
				px /= 100;
			snprintf(buf, buflen, "%gpx", px);
			return true;
		}

		switch (lh_type) {
		case CSS_LINE_HEIGHT_NUMBER:
			snprintf(buf, buflen, "%g", FIXTOFLT(value));
			return true;
		case CSS_LINE_HEIGHT_DIMENSION: {
			/* A length computes to an absolute one, so it reads
			 * back in px -- libcss keeps `1.5rem` as written, and
			 * handing that out verbatim makes parseFloat() see 1.5.
			 *
			 * chatgpt.com's composer decides whether it holds one
			 * line with `scrollHeight > parseFloat(lineHeight) *
			 * 1.5`: against 2.25px every keystroke counted as a
			 * second line, the form went to its two-row
			 * `data-expanded` layout and covered the "ChatGPT is
			 * AI" line under it. A percentage stays as it is. */
			html_content *lh_htmlc = html_content_for_node(node);

			if (unit != CSS_UNIT_PCT && lh_htmlc != NULL) {
				snprintf(buf, buflen, "%gpx",
					 FIXTOFLT(css_unit_len2device_px(style,
						&lh_htmlc->unit_len_ctx,
						value, unit)));
				return true;
			}
			return html_css_length_text(value, unit, buf, buflen);
		}
		default:
			if (buflen <= strlen("normal"))
				return false;
			strcpy(buf, "normal");
			return true;
		}
	}

	if (strcmp(property, "flex-grow") == 0) {
		if (css_computed_flex_grow(style, &value) != CSS_FLEX_GROW_SET)
			value = 0;
		snprintf(buf, buflen, "%g", FIXTOFLT(value));
		return true;
	}
	if (strcmp(property, "flex-shrink") == 0) {
		if (css_computed_flex_shrink(style, &value) !=
				CSS_FLEX_SHRINK_SET)
			value = INTTOFIX(1);
		snprintf(buf, buflen, "%g", FIXTOFLT(value));
		return true;
	}
	if (strcmp(property, "order") == 0) {
		int32_t order = 0;

		css_computed_order(style, &order);
		snprintf(buf, buflen, "%d", (int)order);
		return true;
	}

	/* text-decoration is a bit set, and the spec's serialisation is the
	 * lines in this order, space separated. */
	if (strcmp(property, "text-decoration") == 0 ||
	    strcmp(property, "text-decoration-line") == 0) {
		uint8_t deco = css_computed_text_decoration(style);
		size_t used = 0;
		size_t i;
		static const struct html_css_keyword lines[] = {
			{ CSS_TEXT_DECORATION_UNDERLINE, "underline" },
			{ CSS_TEXT_DECORATION_OVERLINE, "overline" },
			{ CSS_TEXT_DECORATION_LINE_THROUGH, "line-through" },
			{ CSS_TEXT_DECORATION_BLINK, "blink" },
			{ 0, NULL }
		};

		buf[0] = '\0';
		for (i = 0; lines[i].text != NULL; i++) {
			if ((deco & lines[i].value) == 0)
				continue;
			if (used + strlen(lines[i].text) + 2 > buflen)
				break;
			if (used > 0)
				buf[used++] = ' ';
			strcpy(buf + used, lines[i].text);
			used += strlen(lines[i].text);
		}
		if (used == 0) {
			if (buflen <= strlen("none"))
				return false;
			strcpy(buf, "none");
		}
		return true;
	}

	if (strcmp(property, "font-family") == 0) {
		lwc_string **names = NULL;
		uint8_t generic = css_computed_font_family(style, &names);
		size_t used = 0;

		buf[0] = '\0';
		while (names != NULL && *names != NULL) {
			size_t len = lwc_string_length(*names);

			if (used + len + 2 > buflen)
				break;
			if (used > 0) {
				buf[used++] = ',';
				buf[used++] = ' ';
			}
			memcpy(buf + used, lwc_string_data(*names), len);
			used += len;
			buf[used] = '\0';
			names++;
		}
		if (used == 0) {
			const char *gen;

			switch (generic) {
			case CSS_FONT_FAMILY_SERIF:	gen = "serif"; break;
			case CSS_FONT_FAMILY_SANS_SERIF: gen = "sans-serif";
							break;
			case CSS_FONT_FAMILY_CURSIVE:	gen = "cursive"; break;
			case CSS_FONT_FAMILY_FANTASY:	gen = "fantasy"; break;
			case CSS_FONT_FAMILY_MONOSPACE:	gen = "monospace";
							break;
			default:			return false;
			}
			if (buflen <= strlen(gen))
				return false;
			strcpy(buf, gen);
		}
		return true;
	}

	if (strcmp(property, "background-image") == 0) {
		return background_image_text(style, buf, buflen);
	}

	if (strcmp(property, "clip-path") == 0) {
		return clip_path_text(style, buf, buflen);
	}

	if (strcmp(property, "font-variant-ligatures") == 0 ||
	    strcmp(property, "font-variant-numeric") == 0 ||
	    strcmp(property, "font-variant-east-asian") == 0 ||
	    strcmp(property, "font-variant-caps") == 0 ||
	    strcmp(property, "font-feature-settings") == 0 ||
	    strcmp(property, "font-variation-settings") == 0 ||
	    strcmp(property, "font-language-override") == 0 ||
	    strcmp(property, "font-palette") == 0 ||
	    strcmp(property, "font-size-adjust") == 0) {
		return font_property_text(style, property, buf, buflen);
	}

	if (strcmp(property, "transform") == 0) {
		const css_computed_transform_item *items = NULL;

		/* A style that has been freed under us answers "none" here
		 * rather than handing the caller a pointer into it. */
		if (box_transform_items(NULL, style, &items) == false) {
			if (buflen <= strlen("none"))
				return false;
			strcpy(buf, "none");
			return true;
		}
		return html_transform_matrix_text(node, box, style, buf,
				buflen);
	}

	return false;
}


/**
 * Fire a window-targetted event in this document's JS thread.
 *
 * The delivery itself lives in the JS glue (js_fire_window_event); this is
 * only the hop from a content handle to the jsthread the core cannot see.
 */
static bool html_fire_window_event(struct content *c, const char *type,
		const char *state_json)
{
	html_content *htmlc = (html_content *)c;

	if (htmlc->jsthread == NULL) {
		/* No script has run, so nobody can be listening */
		return false;
	}

	return js_fire_window_event(htmlc->jsthread, type, state_json);
}

bool html_exec(struct content *c, const char *src, size_t srclen)
{
	html_content *htmlc = (html_content *)c;
	bool result = false;
	dom_exception err;
	/* Splicing a <script> into <body> to run it is enormously more
	 * expensive than running it: the insertion and the removal are two
	 * child-list changes on <body>, and a child-list change on <body> is
	 * what any :last-child/:nth-last-* rule in any sheet keys on, so the
	 * whole document's style cache is dropped and every element
	 * re-selected. On a plain carousel page (rpground, ~800 elements)
	 * one `javascript:` arrow click cost 798 selections, 720ms, for a
	 * handler that touches three elements. Run it in the thread directly
	 * when there is one; the DOM route stays for the case where no
	 * script has ever run, since that is what creates the thread. */
	if (htmlc->jsthread != NULL) {
		return js_exec(htmlc->jsthread, (const uint8_t *) src, srclen,
			       "javascript: url");
	}

	dom_html_body_element *body_node;
	dom_string *dom_src;
	dom_text *text_node;
	dom_node *spare_node;
	dom_html_script_element *script_node;

	if (htmlc->document == NULL) {
		NSLOG(netsurf, DEEPDEBUG, "Unable to exec, no document");
		goto out_no_string;
	}

	err = dom_string_create((const uint8_t *)src, srclen, &dom_src);
	if (err != DOM_NO_ERR) {
		NSLOG(netsurf, DEEPDEBUG, "Unable to exec, could not create string");
		goto out_no_string;
	}

	err = dom_html_document_get_body(htmlc->document, &body_node);
	if (err != DOM_NO_ERR || body_node == NULL) {
		/* NULL: a document with neither <body> nor <frameset> --
		 * nowhere to splice the <script> into. */
		NSLOG(netsurf, DEEPDEBUG, "Unable to retrieve body element");
		goto out_no_body;
	}

	err = dom_document_create_text_node(htmlc->document, dom_src, &text_node);
	if (err != DOM_NO_ERR) {
		NSLOG(netsurf, DEEPDEBUG, "Unable to exec, could not create text node");
		goto out_no_text_node;
	}

	err = dom_document_create_element(htmlc->document, corestring_dom_SCRIPT, &script_node);
	if (err != DOM_NO_ERR) {
		NSLOG(netsurf, DEEPDEBUG, "Unable to exec, could not create script node");
		goto out_no_script_node;
	}

	err = dom_node_append_child(script_node, text_node, &spare_node);
	if (err != DOM_NO_ERR) {
		NSLOG(netsurf, DEEPDEBUG, "Unable to exec, could not insert code node into script node");
		goto out_unparented;
	}
	dom_node_unref(spare_node); /* We do not need the spare ref at all */

	err = dom_node_append_child(body_node, script_node, &spare_node);
	if (err != DOM_NO_ERR) {
		NSLOG(netsurf, DEEPDEBUG, "Unable to exec, could not insert script node into document body");
		goto out_unparented;
	}
	dom_node_unref(spare_node); /* Again no need for the spare ref */

	/* We successfully inserted the node into the DOM */

	result = true;

	/* Now we unwind, starting by removing the script from wherever it
	 * ended up parented
	 */

	err = dom_node_get_parent_node(script_node, &spare_node);
	if (err == DOM_NO_ERR && spare_node != NULL) {
		dom_node *second_spare;
		err = dom_node_remove_child(spare_node, script_node, &second_spare);
		if (err == DOM_NO_ERR) {
			dom_node_unref(second_spare);
		}
		dom_node_unref(spare_node);
	}

out_unparented:
	dom_node_unref(script_node);
out_no_script_node:
	dom_node_unref(text_node);
out_no_text_node:
	dom_node_unref(body_node);
out_no_body:
	dom_string_unref(dom_src);
out_no_string:
	return result;
}

/* See \ref content_saw_insecure_objects */
static bool
html_saw_insecure_objects(struct content *c)
{
	html_content *htmlc = (html_content *)c;
	struct content_html_object *obj = htmlc->object_list;

	/* Check through the object list */
	while (obj != NULL) {
		if (obj->content != NULL) {
			if (content_saw_insecure_objects(obj->content))
				return true;
		}
		obj = obj->next;
	}

	/* Now check the script list */
	if (html_saw_insecure_scripts(htmlc)) {
		return true;
	}

	/* Now check stylesheets */
	if (html_css_saw_insecure_stylesheets(htmlc)) {
		return true;
	}

	return false;
}

/**
 * Compute the type of a content
 *
 * \return CONTENT_HTML
 */
static content_type html_content_type(void)
{
	return CONTENT_HTML;
}


static void html_fini(void)
{
	html_css_fini();
}

/**
 * Finds all occurrences of a given string in an html box
 *
 * \param pattern   the string pattern to search for
 * \param p_len     pattern length
 * \param cur       pointer to the current box
 * \param case_sens whether to perform a case sensitive search
 * \param context   The search context to add the entry to.
 * \return true on success, false on memory allocation failure
 */
static nserror
find_occurrences_html_box(const char *pattern,
			  int p_len,
			  struct box *cur,
			  bool case_sens,
			  struct textsearch_context *context)
{
	struct box *a;
	nserror res = NSERROR_OK;

	/* ignore this box, if there's no visible text */
	if (!cur->object && cur->text) {
		const char *text = cur->text;
		unsigned length = cur->length;

		while (length > 0) {
			unsigned match_length;
			unsigned match_offset;
			const char *new_text;
			const char *pos;

			pos = content_textsearch_find_pattern(text,
					   length,
					   pattern,
					   p_len,
					   case_sens,
					   &match_length);
			if (!pos)
				break;

			/* found string in box => add to list */
			match_offset = pos - cur->text;

			res = content_textsearch_add_match(context,
					cur->byte_offset + match_offset,
					cur->byte_offset + match_offset + match_length,
					cur,
					cur);
			if (res != NSERROR_OK) {
				return res;
			}

			new_text = pos + match_length;
			length -= (new_text - text);
			text = new_text;
		}
	}

	/* and recurse */
	for (a = cur->children; a; a = a->next) {
		res = find_occurrences_html_box(pattern,
						p_len,
						a,
						case_sens,
						context);
		if (res != NSERROR_OK) {
			return res;
		}
	}

	return res;
}

/**
 * Finds all occurrences of a given string in the html box tree
 *
 * \param pattern   the string pattern to search for
 * \param p_len     pattern length
 * \param c The content to search
 * \param csens whether to perform a case sensitive search
 * \param context   The search context to add the entry to.
 * \return true on success, false on memory allocation failure
 */
static nserror
html_textsearch_find(struct content *c,
		     struct textsearch_context *context,
		     const char *pattern,
		     int p_len,
		     bool csens)
{
	html_content *html = (html_content *)c;

	if (html->layout == NULL) {
		return NSERROR_INVALID;
	}

	return find_occurrences_html_box(pattern,
					 p_len,
					 html->layout,
					 csens,
					 context);
}


static nserror
html_textsearch_bounds(struct content *c,
		       unsigned start_idx,
		       unsigned end_idx,
		       struct box *start_box,
		       struct box *end_box,
		       struct rect *bounds)
{
	/* get box position and jump to it */
	box_coords(start_box, &bounds->x0, &bounds->y0);
	/* \todo: move x0 in by correct idx */
	box_coords(end_box, &bounds->x1, &bounds->y1);
	/* \todo: move x1 in by correct idx */
	bounds->x1 += end_box->width;
	bounds->y1 += end_box->height;

	return NSERROR_OK;
}


/**
 * HTML content handler function table
 */
static const content_handler html_content_handler = {
	.fini = html_fini,
	.create = html_create,
	.process_data = html_process_data,
	.data_complete = html_convert,
	.reformat = html_reformat,
	.destroy = html_destroy,
	.stop = html_stop,
	.mouse_track = html_mouse_track,
	.mouse_action = html_mouse_action,
	.keypress = html_keypress,
	.keyup = html_keyup,
	.redraw = html_redraw,
	.open = html_open,
	.close = html_close,
	.get_selection = html_get_selection,
	.clear_selection = html_clear_selection,
	.get_contextual_content = html_get_contextual_content,
	.scroll_at_point = html_scroll_at_point,
	.drop_file_at_point = html_drop_file_at_point,
	.debug_dump = html_debug_dump,
	.debug = html_debug,
	.clone = html_clone,
	.get_encoding = html_encoding,
	.type = html_content_type,
	.exec = html_exec,
	.fire_window_event = html_fire_window_event,
	.saw_insecure_objects = html_saw_insecure_objects,
	.textsearch_find = html_textsearch_find,
	.textsearch_bounds = html_textsearch_bounds,
	.textselection_redraw = html_textselection_redraw,
	.textselection_copy = html_textselection_copy,
	.textselection_get_end = html_textselection_get_end,
	.no_share = true,
};


/* exported function documented in html/html.h */
nserror html_init(void)
{
	uint32_t i;
	nserror error;

	error = html_css_init();
	if (error != NSERROR_OK)
		goto error;

	/* Events propagate over the composed tree (html/shadow.c). */
	html_shadow_install_event_hook();

	for (i = 0; i < NOF_ELEMENTS(html_types); i++) {
		error = content_factory_register_handler(html_types[i],
				&html_content_handler);
		if (error != NSERROR_OK)
			goto error;
	}

	return NSERROR_OK;

error:
	html_fini();

	return error;
}


/* exported interface documented in html/html.h */
bool html_scrollbar_colours(struct content *c, colour *thumb, colour *track)
{
	html_content *html = (html_content *) c;
	const css_computed_style *root;
	css_color ct = 0, ck = 0, cur = 0;
	uint8_t types[2];

	if (html == NULL || html->unit_len_ctx.root_style == NULL)
		return false;
	root = html->unit_len_ctx.root_style;
	if (css_computed_scrollbar_color(root, &ct, &ck, types) !=
			CSS_SCROLLBAR_COLOR_COLORS)
		return false;

	/* CSS Scrollbars 1 section 2.1: the viewport's scrollbar takes the
	 * root element's value; currentcolor is the root's `color`. */
	css_computed_color(root, &cur);
	if (types[0] == CSS_SCROLLBAR_COLOUR_CURRENT_COLOR)
		ct = cur;
	if (types[1] == CSS_SCROLLBAR_COLOUR_CURRENT_COLOR)
		ck = cur;
	*thumb = nscss_color_to_ns(ct);
	*track = nscss_color_to_ns(ck);
	return true;
}
