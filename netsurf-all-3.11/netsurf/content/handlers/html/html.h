/*
 * Copyright 2004 James Bursa <bursa@users.sourceforge.net>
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
 * Interface to text/html content handler.
 *
 * These functions should in general be called via the content interface.
 */

#ifndef NETSURF_HTML_HTML_H
#define NETSURF_HTML_HTML_H

#include <stdbool.h>
#include <stdint.h>
#include <libcss/computed.h>

#include "netsurf/types.h"
#include "netsurf/content_type.h"
#include "netsurf/browser_window.h"
#include "netsurf/mouse.h"
#include "desktop/frame_types.h"
#include "html/object.h"

struct fetch_multipart_data;
struct box;
struct rect;
struct browser_window;
struct content;
struct hlcache_handle;
struct http_parameter;
struct imagemap;
struct object_params;
struct plotters;
struct textarea;
struct scrollbar;
struct scrollbar_msg_data;
struct search_context;
struct selection;
struct nsurl;
struct plot_font_style;
struct css_stylesheet;
struct jsthread;
struct html_content;

/**
 * Container for stylesheets used by an HTML document
 */
struct html_stylesheet {
	struct dom_node *node; /**< dom node associated with sheet */
	struct hlcache_handle *sheet;
	bool modified;
	bool unused;
	/** A failed fetch for this slot has already been retried once. */
	bool retried;
	/** This slot was charged against the script-stylesheet budget when it
	 * was created, and pays it back when it is dropped or removed: the
	 * budget bounds LIVE sheets, not ever-created ones. A framework that
	 * churns <style> elements (create, restyle, remove -- WcpConsent's
	 * consent banner re-renders this way) would otherwise burn the whole
	 * budget on nodes that no longer exist, and the drops start landing on
	 * the styles the page actually keeps. */
	bool script_counted;
	/** "load"/"error" has already been fired at \a node. */
	bool load_event_fired;
	/** This slot's source has been fed to nscss_customprops_collect() in
	 * its FINAL form, so the next selection-context build can skip it.
	 *
	 * The custom-property palette is document-wide and the map is never
	 * cleared mid-document, so re-scanning a sheet only rewrites entries
	 * with the values they already hold. ibm.com ends up with 126 live
	 * sheets and rebuilds its context twelve times; the rescan cost 3.2s
	 * a build even on the builds that compiled no new sheet at all.
	 *
	 * Only set once the fetch is CONTENT_STATUS_DONE -- a build that runs
	 * while a sheet is still arriving collects from the partial text, and
	 * that text must not be mistaken for the whole sheet. Cleared when a
	 * CSSOM edit replaces the slot's sheet. */
	bool cp_collected;
	/** Sheet rebuilt with CSS custom properties (var()) resolved; used in
	 * the selection context in place of \a sheet when non-NULL. */
	struct css_stylesheet *resolved;
	/** Tree scope this sheet belongs to, 0 for the document. Non-zero for
	 * a <style> inside a declarative shadow root; see
	 * html_css_shadow_scope(). */
	uint32_t scope;

	/** The compiled-sheet cache key for which html_css_rewrite_sheet()
	 * answered "nothing to change", or 0 for "not known".
	 *
	 * Such a slot keeps `resolved == NULL` and so is reconsidered on
	 * every context build: the key is recomputed, the cache misses (a
	 * sheet that was never rewritten was never stored), and the whole
	 * text pass runs again for the same answer. ibm.com rebuilds its
	 * context 24 times and has 16 such slots -- one 43KB and fifteen
	 * under 600 bytes -- for 0.88MB of pointless rewriting a load, all
	 * of it invisible because each pass is under the profiler's 10ms
	 * clock step.
	 *
	 * The key already encodes every input the rewrite depends on
	 * (the bytes, viewport, scripting, quirks, shadow, dark mode and the
	 * palette where a gradient can read it), so an equal key means an
	 * equal answer. Only meaningful for cacheable slots -- one with
	 * @import has no key. */
	uint64_t kos_rw_nil_key;

	/** Append-only change detection for the incremental re-box: length
	 * and FNV-1a of the text this slot was last compiled from. A
	 * modification whose new text extends the old one by nothing but
	 * class-led rules (the CSS-in-JS insertRule pattern) does not need
	 * the full-document rebuild a sheet change normally forces. */
	size_t kos_prev_len;
	uint32_t kos_prev_fnv;
	/** The synchronous completion spin in
	 * html_css_flush_pending_styles() has already run for this slot and
	 * did not finish it: its DONE waits on something no crank delivers
	 * (a network @import, typically), and cranking again on every
	 * computed-style read is a busy-wait. One bounded attempt per
	 * sheet, ever. */
	bool kos_spin_tried;

	/** The compiled sheet this slot contributed to the LIVE selection
	 * context (what the last context build appended, NULL when none).
	 * A late-sheet context rebuild compares against it to know which
	 * slots actually changed, so the style-cache invalidation can be
	 * scoped to the changed sheets' subject keys instead of flushing
	 * every cached selection. Comparison only -- never dereferenced
	 * outside the rebuild, where the outgoing sheet is still alive
	 * (retired sheets are parked until after the context swap). */
	struct css_stylesheet *kos_last_in_ctx;

	/** Monotonic ms at which a paint first found this inline slot still
	 * in flight (edited but not recompiled, or recompiled but not DONE);
	 * 0 while the slot is settled. html_css_inline_sheet_inflight() uses
	 * it to bound how long the pre-paint re-box defers to the sheet. */
	uint64_t kos_inflight_ms;

	/** Freeze-merge bookkeeping (html_css_new_selection_context).
	 *
	 * A run of settled inline <style> slots is compiled into ONE
	 * css_stylesheet and appended to the selection context in place of
	 * its members: libcss probes every sheet's selector hash for every
	 * element (tag, each class, id, universal, each attribute key), so
	 * speedtest.net's 86 emotion SSR tags cost 2.2 ms of matching per
	 * element against 0.4 ms for the same document with 9 sheets.
	 * Firefox (Stylo) and WebKit flatten author sheets the same way.
	 *
	 * "Settled" is source unchanged across builds for a quiet period:
	 * length + FNV of the text as last observed, and when that
	 * observation was first made. A CSS-in-JS tag that is still
	 * receiving rules never settles and stays a sheet of its own, so
	 * the per-slot compile cache and the append-safe delta keep
	 * working for it. */
	size_t kos_seen_len;
	uint32_t kos_seen_fnv;
	uint64_t kos_seen_ms;

	/** Memoised fingerprint of this slot's source text.
	 *
	 * Every selection-context build used to walk each slot's bytes end
	 * to end several times over: the duplicate-slot scan memcmp'd whole
	 * sources against every later slot, the freeze-merge test ran four
	 * substring passes plus an FNV, and the compiled-sheet cache key ran
	 * an FNV plus the two palette-key searches. All of those are pure
	 * functions of the bytes, which do not change between builds -- and
	 * ibm.com rebuilds its context two dozen times over 25MB of source.
	 *
	 * Computed at most once per (handle, source pointer, length), in
	 * three independently-taken groups so that a build never pays for a
	 * scan it does not use.  kos_fp_flags carries both which groups
	 * are present and what they found; see the KOS_FP_* bits in css.c. */
	const struct hlcache_handle *kos_fp_handle;
	const uint8_t *kos_fp_src;
	size_t kos_fp_len;
	uint64_t kos_fp_hash;
	uint16_t kos_fp_flags;
	/** On the first slot of a merged run: the merged compiled sheet
	 * (owned like \a resolved: retired through the same parking list),
	 * the cache key it was built under, and how many slots it covers. */
	struct css_stylesheet *kos_group_sheet;
	uint64_t kos_group_key;
	unsigned int kos_group_n;
};

/**
 * An @import'ed stylesheet, rebuilt with the author rewrites applied.
 *
 * Cached per document: the same sheet is commonly imported from several
 * places, and rewriting is not cheap.
 */
struct html_rebuilt_import {
	struct hlcache_handle *handle;	/**< Content of the imported sheet */
	struct css_stylesheet *sheet;	/**< Rebuilt sheet, NULL while in
					 *   progress or if not rewritten */
};


/**
 * Container for scripts used by an HTML document
 */
struct html_script {
	/** Type of script */
	enum html_script_type { HTML_SCRIPT_INLINE,
				HTML_SCRIPT_SYNC,
				HTML_SCRIPT_DEFER,
				HTML_SCRIPT_ASYNC } type;
	union {
		struct hlcache_handle *handle;
		struct dom_string *string;
	} data;	/**< Script data */
	struct dom_string *mimetype;
	struct dom_string *encoding;
	/** The <script> element this entry came from, or NULL.  Held for the
	 * life of the content so it can be handed to document.currentScript
	 * while the script runs.  Owns a reference. */
	struct dom_node *node;
	bool already_started;
	/** The load (or error) event has been fired at #node.  Nothing else
	 * distinguishes "finished" from "gave up" for the error paths, which
	 * are reached again on every later pass through the queue. */
	bool load_event_fired;
	bool parser_inserted;
	bool force_async;
	bool ready_exec;
	bool async;
	bool defer;
	/** type="module".  Module scripts are deferred whether or not they say
	 * so, inline ones included, and additionally wait for their import
	 * graph to finish fetching. */
	bool module;
};


/**
 * An ES module fetched for a document.
 *
 * One per URL in the import graph, entry points included.  The handle is kept
 * open for the life of the content because the JS module loader reads the
 * source straight back out of it, synchronously, while linking.
 */
struct html_module {
	struct nsurl *url;		/**< Absolute URL of the module */
	struct hlcache_handle *handle;	/**< Content, NULL if the fetch failed */
	bool scanned;			/**< Imports have been walked */
};


/**
 * A dynamic import parked until the module graph closes.
 *
 * The JS engine cannot wait for a fetch inside its module loader, so an
 * import() whose specifier was not prefetched is handed back to the document,
 * which fetches it and calls this back when the loader can answer.
 */
struct html_module_waiter {
	struct html_module_waiter *next;
	void (*cb)(void *pw);	/**< Resumes the parked import(s) */
	void *pw;		/**< Private data for cb, and the cancel key */
};


/**
 * An object (img, object, etc. tag) in a CONTENT_HTML document.
 */
struct content_html_object {
	struct content *parent;		/**< Parent document */
	struct content_html_object *next; /**< Next in chain */

	struct hlcache_handle *content;  /**< Content, or 0. */
	/** The URL this object was fetched BY, fragment and all.
	 *
	 * Not the content's own URL: the low-level cache defragments before
	 * it keys an object, so one sprite file backs every
	 * `sprite.svg#icon;fill=` that points into it and
	 * hlcache_handle_get_url() answers the same fragmentless URL for all
	 * of them. The ColibriOS re-box pool matches a parked object to a
	 * fresh box by URL, and matching on that answer handed every icon on
	 * chatgpt.com whichever sprite symbol was nearest the head of the
	 * pool -- the right icons, all in the wrong places. Owned
	 * reference. */
	struct nsurl *url;
	struct box *box;  /**< Node in box tree containing it. */
	/** The element to notify when there is no box: an <img> that script
	 * built with `new Image()` and never inserted.
	 *
	 * Such an element is never reached by box construction, so nothing
	 * fetched its src and its load/error event could never fire -- and
	 * `new Image()` with an onload handler is how half the web preloads a
	 * picture, and how html5test probes whether webp/avif/jxl/heic decode
	 * at all. Owned reference; NULL for every boxed object. */
	struct dom_node *node;
	/** Bitmap of acceptable content types */
	content_type permitted_types;
	/** What the object is for: content, background image, or CSS mask. */
	enum html_object_kind kind;
	/** For HTML_OBJECT_BACKGROUND_LAYER, which of the box's extra
	 * background layers this is. Zero otherwise. */
	unsigned int bg_layer;
	/** This object holds one count of the parent's `active` fetch tally
	 * and still owes it back.
	 *
	 * The tally used to be inferred from `box != NULL` at the point of
	 * disposal, and from the *content's* status. Neither survives the
	 * ColibriOS re-box: it parks an object by clearing its box, and a
	 * second handle onto an already-loaded content (four `<img>` on one
	 * data: URL) reads DONE while this handle's own DONE event is still
	 * queued in llcache. Releasing such an object dropped the callback
	 * that owed the decrement, so `active` never returned to zero, the
	 * page stayed READY forever and the throbber never stopped. */
	bool active_counted;
	/** The load (or error) event has been fired at the object's element.
	 *
	 * One object can report DONE more than once -- a re-box re-claims it,
	 * and a second handle onto an already-loaded content reads DONE while
	 * this handle's own event is still queued -- and a page that counts
	 * image loads must not be told twice. */
	bool load_event_fired;
	/** The element the load (or error) event was last delivered to.
	 *
	 * "Once" above means once PER ELEMENT, not once per object. A re-box
	 * parks an object and the rebuilt tree claims it back by URL -- and
	 * the box it comes back to may hang off a DIFFERENT <img>, because
	 * the script that caused the re-box replaced the element rather than
	 * mutating it. That new element has never been told anything, and it
	 * is usually the one waiting: a component fades its picture in from
	 * onload, so a missing event leaves the image loaded, laid out, and
	 * painted at `opacity: 0`.
	 *
	 * tv.apple.com's hero artwork is exactly that -- svelte re-creates
	 * the <img> when it hydrates, the pool hands the decoded webp
	 * straight to the new box, and `artwork-component--downloaded` was
	 * never added, so the poster stayed invisible over its placeholder
	 * colour. Owned reference, NULL until the first event. */
	struct dom_node *load_event_node;
	/** The previous generation's image of the same element, shown in the
	 * box until THIS fetch lands (html_object_adopt_interim). Owned; the
	 * handle's callback has been re-pointed at this entry, which ignores
	 * its events. NULL otherwise. */
	struct hlcache_handle *interim;
	/** While parked in the re-box pool: the element whose box this object
	 * came from, so a rebuilt box for the same element can adopt the old
	 * picture as its stand-in. Owned reference; NULL otherwise. */
	struct dom_node *stale_node;
	/** The object finished (or failed) while it had no element to notify,
	 * and still owes that notification.
	 *
	 * A re-box parks every object by clearing its box; a fetch that
	 * completes in that window has nowhere to fire and would otherwise
	 * lose the event for good, because the re-attach path takes the
	 * object straight out of the pool in CONTENT_STATUS_DONE. The event
	 * is replayed once the new box tree is in place. */
	bool load_event_pending;
	/** Whether the pending event above is "load" (true) or "error". */
	bool load_event_pending_ok;
};


/**
 * Frame tree (frameset or frame tag)
 */
struct content_html_frames {
	int cols;	/** number of columns in frameset */
	int rows;	/** number of rows in frameset */

	struct frame_dimension width;	/** frame width */
	struct frame_dimension height;	/** frame width */
	int margin_width;	/** frame margin width */
	int margin_height;	/** frame margin height */

	char *name;	/** frame name (for targetting) */
	struct nsurl *url;	/** frame url */

	bool no_resize;	/** frame is not resizable */
	browser_scrolling scrolling;	/** scrolling characteristics */
	bool border;	/** frame has a border */
	colour border_colour;	/** frame border colour */

	struct content_html_frames *children; /** [cols * rows] children */
};

/**
 * Inline frame list (iframe tag)
 *
 * One entry per <iframe> element that is IN the document, made when the
 * element is inserted and destroyed when it leaves -- not when a box is built
 * for it. A browsing context is a property of the element, not of its
 * rendering: `display: none` iframes have no box at all, and the cross-domain
 * storage / payment / OAuth frames that make up most of the web's iframe use
 * are hidden exactly that way. Keying the list on the element also survives a
 * re-box for free, where the old box-built list had to be rebuilt and matched
 * up by URL.
 */
struct content_html_iframe {
	/** The <iframe> element, owned ref. Identity of this entry. */
	struct dom_node *node;

	/** Box that paints the frame, or NULL when nothing does: not laid
	 * out yet, `display: none`, or `visibility: hidden`. */
	struct box *box;

	/** Child browsing context, owned by the parent browser_window's
	 * iframes array. NULL until browser_window_sync_iframes() runs. */
	struct browser_window *window;

	/** URL \a window was last navigated to, owned ref. Compared against
	 * \a url to notice a src= change. */
	struct nsurl *loaded_url;

	/** ColibriOS: the initial about:blank was cranked to completion from
	 * script once already (see nsk_iframe_document()). One attempt per
	 * descriptor -- a frame that did not finish then will not finish by
	 * being asked again, and the getter is on a hot path. */
	bool kos_blank_spun;

	int margin_width;	/** frame margin width */
	int margin_height;	/** frame margin height */

	char *name;	/** frame name (for targetting) */
	struct nsurl *url;	/** frame url */

	/** Registration naming this frame's srcdoc body in the about:
	 * fetcher, or 0 when the element has no srcdoc. When it is set,
	 * \a url is `about:srcdoc?<srcdoc_id>`; see
	 * content/fetchers/about/srcdoc.h. */
	uint32_t srcdoc_id;

	browser_scrolling scrolling;	/** scrolling characteristics */
	bool border;	/** frame has a border */
	colour border_colour;	/** frame border colour */

	struct content_html_iframe *next;
};

/* entries in stylesheet_content */
#define STYLESHEET_BASE		0	/* base style sheet */
#define STYLESHEET_QUIRKS	1	/* quirks mode stylesheet */
#define STYLESHEET_ADBLOCK	2	/* adblocking stylesheet */
#define STYLESHEET_USER		3	/* user stylesheet */
#define STYLESHEET_START	4	/* start of document stylesheets */

/**
 * initialise content handler
 *
 * \return NSERROR_OK on success otherwise appropriate error code
 */
nserror html_init(void);

/**
 * redraw a specific box
 *
 * used by core browser
 */
void html_redraw_a_box(struct hlcache_handle *h, struct box *box);

/**
 * obtain html frame content from handle
 *
 * used by core browser
 */
struct content_html_frames *html_get_frameset(struct hlcache_handle *h);

/**
 * obtain html iframe content from handle
 *
 * used by core browser
 */
struct content_html_iframe *html_get_iframe(struct hlcache_handle *h);

/**
 * Drop iframe descriptors whose element has left the document.
 *
 * Removal is noticed here rather than from a DOM event because libdom
 * dispatches DOMNodeRemoved for the removed node only, never for the elements
 * under it: an <iframe> that goes away inside a discarded subtree -- which is
 * how a framework unmounts one -- fires nothing of its own. Asking each
 * element whether it is still connected catches that, and moves between
 * parents as well, at the cost of one walk per sync.
 *
 * Used by the core browser immediately before html_get_iframe().
 */
void html_iframes_prune(struct hlcache_handle *h);

/**
 * Is the content's box tree being rebuilt right now?
 *
 * The descriptors themselves survive a re-box -- they belong to the elements,
 * not to the boxes -- but their box pointers are cleared at the start of the
 * conversion and only refilled as the walk reaches each <iframe>. Any reformat
 * broadcast in that window (an object completing, a deferred reflow) reaches
 * browser_window_sync_iframes(), which would take the geometry of frames that
 * have none yet and collapse every one of them to 0x0. Used by the core
 * browser to leave the set alone until the conversion has finished; the
 * reformat that follows it syncs for real.
 */
bool html_box_conversion_active(struct hlcache_handle *h);

/**
 * The JS thread running this document's scripts, or NULL if it has none.
 *
 * Used by the core browser to hand a cross-document message to the target
 * document: a message is routed through the browser_window tree, but only the
 * document's own JS thread can turn it back into a MessageEvent.
 */
struct jsthread *html_get_jsthread(struct hlcache_handle *h);

/**
 * Fire a non-bubbling, non-cancelable "load" event at the element that
 * generated \a box.
 *
 * Used by the core browser when an iframe's child browser window
 * finishes loading (whatever the child's content type; error pages
 * included -- browsers fire load on the iframe element even for a
 * parse-errored document). The handler is page script and may mutate
 * the DOM, so callers must not touch \a box afterwards.
 */
void html_box_fire_load_event(struct box *box);

/**
 * Fire a non-bubbling, non-cancelable "load" event at the <iframe> element
 * that made \a child.
 *
 * The element is found through the iframe descriptor rather than through a
 * box, because a frame that nothing paints -- `display: none`, which is how
 * the cross-domain frames a page talks to are written -- has no box and would
 * never fire load at all. A page that arms its conversation from
 * `iframe.onload` (the usual shape) waits forever on that.
 *
 * The handler is page script and may take \a child down with it, so callers
 * must not touch it afterwards.
 *
 * \param parent The parent document's content
 * \param child  The child browsing context that finished loading
 */
void html_iframe_fire_load_event(struct hlcache_handle *parent,
				 struct browser_window *child);

/**
 * Log what an HTML content's base.active tally is still owed by.
 *
 * A document that finished converting but never reached DONE holds its
 * browser window's throbber open for ever, and from the outside that is
 * indistinguishable from a slow fetch: the window says "Connecting..."
 * with the page already drawn. CONVWAIT only reports before the first
 * conversion, so a content stuck in READY said nothing at all -- which is
 * exactly the state tomshardware.com's about:blank CMP frame ended in
 * (2026-09-05). Called from the throbber report; a no-op for any content
 * that is not HTML.
 *
 * \param c Content to describe (may be NULL)
 */
void html_log_debt(struct content *c);

/**
 * Fire a `scroll` event at a document whose viewport has just moved.
 *
 * Nothing fired one before, and "load what is now on screen" is written
 * against exactly this event: samsung.com's lazy loader registers
 * `document.addEventListener("scroll", ...)` and only ever requests an
 * image once the element is inside the viewport, so every picture below the
 * first screen stayed blank no matter how far the user scrolled.
 *
 * Per CSSOM-view the event is not cancelable, and one aimed at the document
 * bubbles (so window listeners see it too -- js_fire_window_dom_event()
 * covers those, Window not being a DOM node here).
 */
void html_fire_scroll_event(struct content *c);

/**
 * Does this document hold any `position: fixed` box?
 *
 * A front end that scrolls by blitting the pixels it already has and
 * repainting only the newly exposed strip must not do that here: a fixed
 * box stays on the viewport while everything under it moves, so the blit
 * would smear it across the page. Repaint the whole viewport instead.
 *
 * False for a non-HTML content, and for an HTML one that has not been laid
 * out yet.
 */
bool html_has_fixed_boxes(struct content *c);

/**
 * An area of the viewport that does not move when the document scrolls: a
 * `position: fixed` box, or a `position: sticky` one stuck to the viewport.
 *
 * x0..y1 is where it sits while pinned, in device pixels from the viewport's
 * top left. It is pinned while the document scroll is within
 * scroll_min..scroll_max, and moves with the document outside that.
 */
struct html_pinned_rect {
	int x0, y0, x1, y1;
	int scroll_min, scroll_max;
};

/**
 * The pinned areas of an HTML content, as its last paint to the window left
 * them. For a front end that scrolls by moving pixels it already has.
 *
 * \return how many were written to OUT (at most MAX)
 */
int html_get_pinned_rects(struct content *c, struct html_pinned_rect *out,
		int max);


/**
 * Fire a `scroll` event at an element whose own scrollbox has just moved.
 *
 * An element's scroll event does not bubble, so the document one above is
 * invisible to a listener on an overflow container -- and that is where
 * every windowed list keeps it: react-window's grid is an
 * `overflow-y:scroll` div with an onScroll that maps the new scrollTop to
 * the rows it should render, and an InfiniteLoader hanging off that asks
 * for the next page. Without this event the grid renders whatever the
 * first pass decided and never grows (skins.webamp.org: past the third
 * screen the museum is blank, and no second /graphql ever goes out).
 *
 * Asynchronous and coalesced per element, for the reasons the document
 * one is.
 */
void html_fire_element_scroll_event(struct content *c, struct dom_node *node);

/**
 * Fire a `resize` event at a document whose window has changed size.
 *
 * Targets the Window and does not bubble, per UI Events -- so it goes
 * straight to the window listeners rather than through the document.
 * Responsive scripts recompute breakpoints here, and a page that had never
 * seen one kept whatever layout it decided on at load.
 */
void html_fire_resize_event(struct content *c);

/**
 * Tell script that this document's tab moved on or off screen.
 *
 * Drives the Page Visibility API: polyfill.js turns it into a
 * `visibilitychange` at the document and updates document.hidden /
 * document.visibilityState to match. Cheap for a page nobody wrote a
 * listener for, and the difference between a stopped background carousel
 * and one that animates forever for a page that did.
 *
 * \param c       the content whose tab changed
 * \param hidden  true when the tab has just left the screen
 */
void html_set_page_visibility(struct content *c, bool hidden);

/**
 * Tell script that a layout has just finished.
 *
 * Delivers this port's own `__nsreflow` at the Window, coalesced and only
 * when script has switched it on with ___nsLayoutNotify(). ResizeObserver
 * is the reason it exists: the alternative -- the polling sweep of
 * getBoundingClientRect that page-supplied polyfills use -- is the pattern
 * that pegged the CPU on paypal.com.
 */
void html_fire_layout_event(struct content *c);

/**
 * A custom element definition has just been registered.
 *
 * `:defined` (and the `x-foo:not(:defined)` fallback rules design systems
 * ship) changes what it matches without any DOM mutation to announce it, so
 * the registry says so here. Costs nothing on a document whose sheets never
 * mention the pseudo-class; otherwise retires the cached selections and asks
 * for a re-box, debounced like every other style change.
 *
 * \param c  the document whose script defined the element (any content
 *           type; a non-HTML one is ignored)
 */
void html_note_custom_element_defined(struct content *c,
				      const char *name, size_t name_len);

/**
 * obtain html base target from handle
 *
 * used by core browser
 */
const char *html_get_base_target(struct hlcache_handle *h);

/**
 * set filename on a file gadget
 *
 * used by core browser
 */
void html_set_file_gadget_filename(struct hlcache_handle *hl,
	struct form_control *gadget, const char *fn);

/**
 * Right-button press/release: DOM mousedown+contextmenu / mouseup.
 *
 * \return true if the page cancelled contextmenu (no native menu)
 */
bool html_mouse_contextmenu(struct hlcache_handle *h,
	struct browser_window *bw, bool press, int x, int y);

/**
 * Retrieve stylesheets used by HTML document
 *
 * \param h Content to retrieve stylesheets from
 * \param n Pointer to location to receive number of sheets
 * \return Pointer to array of stylesheets
 */
struct html_stylesheet *html_get_stylesheets(struct hlcache_handle *h,
		unsigned int *n);

/**
 * Retrieve objects used by HTML document
 *
 * \param h Content to retrieve objects from
 * \param n Pointer to location to receive number of objects
 * \return Pointer to array of objects
 */
struct content_html_object *html_get_objects(struct hlcache_handle *h,
		unsigned int *n);

/**
 * get the offset within the docuemnt of a fragment id
 */
bool html_get_id_offset(struct hlcache_handle *h, lwc_string *frag_id,
		int *x, int *y);

/**
 * Get the computed style a node was laid out with.
 *
 * This is the cascade's answer for the node, which is what getComputedStyle()
 * needs and what the JS bindings must not go digging into the box tree for
 * themselves.  A document node resolves to its document element.
 *
 * The style lives on the node's box, so a node that has no box -- display:none,
 * or a tree that has not been laid out yet -- has no computed style to report.
 *
 * \param node The DOM node
 * \return The computed style, or NULL if the node has none
 */
const css_computed_style *html_computed_style_for_node(struct dom_node *node);

/**
 * TEMPORARY (parse-time cascade survey, 2026-08-26): note one
 * getComputedStyle().getPropertyValue("--x") read made while the document
 * is still parsing, and whether it came back with nothing.
 */
void html_note_parse_time_var(struct dom_node *node, bool empty);

/**
 * Render one computed property of a node as the CSS text getComputedStyle()
 * would report.
 *
 * The declaration binding cannot do this itself: keyword properties need the
 * computed enums, and the geometry ones are used values that live on the box,
 * which the bindings must not go looking for.  Geometry is answered in px
 * from the box; keywords, colours and the rest from the cascade.
 *
 * Not every property is covered -- there is no computed-to-text mapping for
 * the whole of CSS here.  An uncovered property returns false so the caller
 * can fall back to the inline style rather than report a made-up value.
 *
 * \param node     The DOM node
 * \param property Property name, CSS spelling ("background-color")
 * \param buf      Receives the value text
 * \param buflen   Size of \a buf
 * \return true if a value was written
 */
bool html_computed_style_text(struct dom_node *node, const char *property,
			      char *buf, size_t buflen);

/**
 * Remember that  node's box carries a style older than its inline `style`
 * attribute, because only a re-box can apply the difference.
 *
 * getComputedStyle() on such an element answers from a fresh cascade instead
 * of from the box, so a script always reads back the value it just wrote --
 * however long the debounced re-box takes to arrive, and whether or not the
 * flush budget lets it run early.
 */
void html_note_stale_style(struct html_content *c, struct dom_node *node);

/**
 * Forget every element noted by html_note_stale_style(): the re-box that
 * applies their writes has run, so their boxes are current again.
 */
void html_clear_stale_styles(struct html_content *c);

/**
 * The style \a node WOULD have if the pending re-box had run, or NULL when
 * the box's own style is current.
 *
 * For the paths that answer a computed VALUE. Geometry keeps reading the box
 * it was laid out as, which is what getBoundingClientRect() means.
 */
const css_computed_style *html_computed_style_fresh_for_node(
		struct dom_node *node);

/**
 * Does an `<input>`'s value fail its `pattern` attribute?
 *
 * Constraint validation is otherwise answered inside the CSS selection
 * handler, but a regular expression needs the script engine -- and the
 * selection handler has no route to it, its `pw` being a bare
 * `nscss_select_ctx`. This finds the content through the node's owner
 * document, the way the script bindings do, and asks its thread.
 *
 * False whenever there is no pattern, no value, no script thread, or the
 * pattern does not compile: the constraint then simply does not apply, which
 * is both what the spec says for a bad pattern and the safe answer for the
 * rest.
 *
 * \param node The `<input>`
 * \return true if the value is present and does not match
 */
bool html_input_pattern_mismatch(struct dom_node *node);

/**
 * The viewport scrollbar colours the document asks for (`scrollbar-color`
 * on the root element, CSS Scrollbars 1).
 *
 * \param c      the HTML content
 * \param thumb  receives the thumb (and button) colour
 * \param track  receives the track colour
 * \return true if the root sets colours, false for `auto`
 */
bool html_scrollbar_colours(struct content *c, colour *thumb, colour *track);

/**
 * Does this content have a box tree that has been laid out at least once?
 *
 * True for a READY/DONE document and for a LOADING one that got a
 * provisional layout (html_kos_provisional_layout). False for anything
 * that is not HTML.
 */
bool html_kos_has_layout(struct hlcache_handle *h);

/**
 * Give a LOADING document a layout now if it has none.
 *
 * The provisional layout (html_kos_provisional_layout) was built so a
 * script measuring the page mid-load gets numbers; this is the same pass
 * asked for by the front end, so a page held up by a long script can be
 * PAINTED mid-load. Refuses (false) whenever that pass does: parser on the
 * stack, a conversion in flight, empty body, not HTML.
 *
 * \return true if the content has a layout on return
 */
bool html_kos_ensure_layout(struct hlcache_handle *h);

/**
 * Is this document still going to change what is on screen?
 *
 * The throbber only tracks the NETWORK, and it stops as soon as the last
 * fetch of the moment lands. Everything a modern page does after that --
 * hydration attaching the images it just pulled, a lazy-load observer
 * firing, a framework mounting the second half of the document -- happens
 * with the throbber off, and is reported here instead: a sub-resource in
 * flight, a re-box already queued, or a box conversion part way down the
 * tree. The autotest driver waits this out before it captures.
 *
 * \param h        content handle (may be NULL or non-HTML: answers false)
 * \param active   filled with the in-flight sub-resource count, or NULL
 * \param rebox    filled with "a re-box is queued or running", or NULL
 * \return true if more visible work is already committed to
 */
bool html_kos_still_working(struct hlcache_handle *h,
			    unsigned int *active, bool *rebox);

/**
 * Note the window a content is loading into, ahead of content_open().
 *
 * html_content::bw is only set at READY (html_open), so anything a script
 * does during the parse sees a content with no window -- and an <iframe>
 * created then can never be given a browsing context, because the sync that
 * builds one needs the parent's window. This records it as soon as the
 * navigation starts, for that lookup alone; ::bw keeps its meaning of "this
 * content is on display".
 *
 * \param c   Content being loaded (ignored unless it is CONTENT_HTML)
 * \param bw  Window it is loading into
 */
void html_kos_note_owner_window(struct content *c, struct browser_window *bw);

/**
 * The window a content belongs to, whether or not it has been opened yet.
 *
 * \param c  html_content to ask about
 * 
eturn the open window, else the one it is loading into, else NULL
 */
struct browser_window *html_kos_owner_window(struct html_content *c);

bool nsk_clipboard_read_allowed(void);
void nsk_dump_inline_styles(struct hlcache_handle *h, const char *path);
extern struct dom_event *nsk_pointer_click_evt;

#endif
