/*
 * Copyright 2020 Vincent Sanders <vince@netsurf-browser.org>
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
 * HTML content object interface
 */

#ifndef NETSURF_HTML_OBJECT_H
#define NETSURF_HTML_OBJECT_H

#include <stdbool.h>

struct html_content;
struct browser_window;
struct box;
struct nsurl;
struct dom_node;

/** What a fetched object is used for. */
enum html_object_kind {
	HTML_OBJECT_CONTENT = 0,	/**< Replaced content of the box. */
	HTML_OBJECT_BACKGROUND,		/**< CSS background-image. */
	HTML_OBJECT_MASK,		/**< CSS mask-image. */
	HTML_OBJECT_BACKGROUND_LAYER,	/**< A background layer past the
					     first; which one is in the
					     object's bg_layer. */
	HTML_OBJECT_MEDIA		/**< A <video>'s media. Replaced
					     content like CONTENT, but it does
					     not delay the document's load;
					     see html_object_kind_blocks(). */
};

/**
 * Does an object of this kind hold the document in LOADING until it arrives?
 *
 * Everything the page is made of does: an image whose size the layout needs,
 * a background, a mask. A media resource does NOT -- HTML only lets a media
 * element delay the load event while it is fetching enough to know its
 * dimensions, never for the whole file, and every other engine fires load
 * with the video still buffering.
 *
 * We used to block on it, and the cost was not theoretical. nytimes.com's
 * home page carries three `<video preload="none">` whose first listed source
 * is a 1080p AV1 mp4; each is several megabytes on a link that delivers a few
 * hundred KB/s, and all three were counted in `active`. The page stayed in
 * LOADING with "Loading files: 3 files..." for as long as they took --
 * minutes -- so nothing that waits for a settled document (the load event,
 * the autotest's screenshot, the "Done Ns" breakdown) happened until then.
 * The same shape is on every news front page that autoplays a clip.
 *
 * Web fonts are kept out of `active` for exactly this reason already; see the
 * head of html/webfont.c. The video still fetches, still decodes and still
 * plays -- it just stops being something the page is waiting for.
 */
static inline bool html_object_kind_blocks(enum html_object_kind kind)
{
	return kind != HTML_OBJECT_MEDIA;
}

/**
 * Start a fetch for an object required by a page.
 *
 * The created content object is added to the HTML content which is
 *  updated as the fetch progresses. The box (if any) is updated when
 *  the object content becomes done.
 *
 * \param c content of type CONTENT_HTML
 * \param url URL of object to fetch
 * \param box box that will contain the object or NULL if none
 * \param permitted_types bitmap of acceptable types
 * \param kind what the object will be used for
 * \return true on success, false on memory exhaustion
 */
bool html_fetch_object(struct html_content *c, struct nsurl *url, struct box *box, content_type permitted_types, enum html_object_kind kind);

/**
 * Fetch an image on behalf of an element that has no box.
 *
 * `new Image()` builds an element that is never inserted into the document,
 * so box construction never sees it and nothing fetched its src: the load and
 * error events could not fire at all, and any script waiting on one waited for
 * ever. html5test's webp/avif/jxl/heic probes do exactly that, and its whole
 * run hung on them.
 *
 * The object is kept in the content's object list like any other, but with
 * `node` instead of `box`, and stays out of the `active` fetch tally.
 *
 * \param c                content to fetch for
 * \param url              URL of object to fetch
 * \param node             element to fire load/error at
 * \param permitted_types  bitmap of acceptable types
 * \return true on success, false on memory exhaustion
 */
bool html_fetch_object_for_node(struct html_content *c, struct nsurl *url,
		struct dom_node *node, content_type permitted_types);


/**
 * Stop the fetch a detached `src` assignment started, now that box
 * construction has picked a different URL for the same element.
 *
 * Setting `src` on an <img> that is not in the document starts a fetch by
 * hand (HTMLImageElement's setter and the setAttribute path), because box
 * construction only ever walks the document and would never fetch for it.
 * That is right for an element that stays detached -- `new Image()` as a
 * preloader or a format probe -- but a script that builds an <img>, points
 * it at a URL and THEN inserts it has only described a fallback: once the
 * element is in the tree, the selection over <picture>/<source>/srcset runs
 * and usually answers with a different, far smaller variant.
 *
 * Both fetches then ran to completion, one of them for a picture no box
 * would ever show. abcnews.go.com fetched 97 of its 98 photographs twice
 * that way -- the master image from `src` and a `?w=128` or `?w=384` variant
 * from the <source> -- which is 71.7 MB down the wire instead of 7.3 MB, and
 * enough to push the page past a 60 second load (2026-09-10).
 *
 * Called from box_image() with the URL the selection settled on. An entry
 * whose URL agrees is left alone: that is one llcache object with two users,
 * not two fetches.
 *
 * \param c     content the element belongs to
 * \param node  the <img> element being boxed
 * \param url   the URL box construction is about to fetch for it
 */
void html_object_abandon_script_fetch(struct html_content *c,
		struct dom_node *node, struct nsurl *url);


/**
 * The media a box-less <audio>/<video> element has, if any.
 *
 * Looks for an entry html_fetch_object_for_node() made for \a node whose
 * content has arrived and is media (image/video.c). An <audio> without
 * `controls` has no box, so this is the only place its decoder can be.
 *
 * \param c          content the element belongs to
 * \param node       the media element
 * \param in_flight  set true if such a fetch is running but not done
 * \return the handle, or NULL
 */
struct hlcache_handle *html_object_media_for_node(struct html_content *c,
		struct dom_node *node, bool *in_flight);


/**
 * html_fetch_object() for one of a box's extra background layers.
 *
 * Same in every respect except that the completed object is attached to
 * box->bg_layers[bg_layer] rather than to box->background.
 *
 * \param c                Content requesting the object
 * \param url              URL of the object to fetch (copied)
 * \param box              Box the layer belongs to
 * \param permitted_types  Bitmap of acceptable content types
 * \param bg_layer         Index into box->bg_layers
 * \return true on success, false on memory exhaustion
 */
bool html_fetch_object_bg_layer(struct html_content *c, struct nsurl *url,
		struct box *box, content_type permitted_types,
		unsigned int bg_layer);

/**
 * Point a box's background back at an object it already has for \a url.
 *
 * A paint-only restyle (hover.c) swaps background images without a re-box,
 * so the object pool is empty and every swap used to fetch a fresh object:
 * `a { background: url(a.png) } a:hover { background: url(b.png) }` added an
 * entry to object_list on every pointer crossing. This looks for an object
 * of the same box, kind, layer and URL first.
 *
 * \return true when one exists (applied if loaded, else left to finish),
 *         false when the caller has to fetch
 */
bool html_object_reuse_background(struct html_content *c, struct nsurl *url,
		struct box *box, enum html_object_kind kind,
		unsigned int bg_layer);

struct content_html_object;

/**
 * Give back the parent's `active` fetch count held by an object.
 *
 * Call before disposing of an object that may never deliver its DONE, i.e.
 * from every path that releases one outside html_object_callback(). A no-op
 * for an object that has already been accounted for, and it finishes the
 * parent content if the refund is what brings `active` to zero.
 *
 * \param o object about to be released
 */
void html_object_refund_active(struct content_html_object *o);

/**
 * Show the previous generation's image of an element until its new fetch lands.
 *
 * A re-box of a replaced element whose URL changed -- an inline <svg>
 * re-serialised after a mutation inside it -- starts a fresh fetch, and until
 * that fetch is DONE the box has no object: it lays out at width 0 and paints
 * nothing, so an icon animated by script blinks once per frame. A real
 * browser never shows that gap. If the pool still holds the element's old
 * image (parked by the same re-box), this moves it onto the new fetch's entry
 * as a stand-in: box->object shows it, the DONE of the new fetch replaces it.
 * A no-op when the box already has an object (pool hit) or nothing is parked
 * for the element.
 *
 * \param c     the document
 * \param box   the freshly built replaced box, its fetch just issued
 * \param node  the element the box belongs to (box->node is not set yet)
 */
void html_object_adopt_interim(struct html_content *c, struct box *box,
			       struct dom_node *node);

/** Release an entry's stand-in image, if any. */
void html_object_release_interim(struct content_html_object *o);

/** Drop an entry's remembered element, if any. */
void html_object_forget_stale_node(struct content_html_object *o);

/**
 * Finish the content if nothing is outstanding any more.
 *
 * Call after html_object_refund_active(), once the caller has finished
 * whatever rebuilding it was doing: the refund alone cannot finish the page
 * safely because the tree may still be half-built at that point.
 *
 * \param c content of type CONTENT_HTML
 */
void html_object_settle_if_idle(struct html_content *c);

/**
 * Schedule delivery of the load/error events objects still owe their
 * elements.
 *
 * Called for every object that completes, and again after a re-box: a
 * fetch finishing while the tree is being rebuilt has no box to notify,
 * and the re-attach path takes the object back out of the pool already
 * DONE, so without a second look the event would be lost for good.
 *
 * \param c content of type CONTENT_HTML
 */
void html_object_arm_pending_loads(struct html_content *c);

/**
 * Re-deliver an image object's load event to its element.
 *
 * Assigning to an <img>'s src (or srcset/sizes) restarts "update the
 * image data" even when the value does not change, and a resource already
 * in cache completes that restart at once -- so the element gets a fresh
 * `load`. Pages depend on it: a component that hydrates markup the parser
 * already fetched wires up its onload only at hydration, long after the
 * original event, and re-setting the attributes is how it collects the one
 * it missed.
 *
 * tv.apple.com's hero artwork is the case: svelte re-applies alt, sizes,
 * srcset and src as it hydrates, and without a second event its
 * `loading` flag never cleared, leaving the poster painted at
 * `opacity: 0` over its placeholder colour.
 *
 * Does nothing if the node owns no object, or its object has not arrived.
 *
 * \param c     The html content that owns the object
 * \param node  The <img> element whose attribute was written
 */
void html_object_replay_load(struct html_content *c, struct dom_node *node);

/**
 * Drop any scheduled load/error delivery for this content.
 *
 * \param c content of type CONTENT_HTML
 */
void html_object_cancel_pending_loads(struct html_content *c);

/**
 * release memory of content objects associated with a HTML content
 *
 * The content objects contents should have been previously closed
 *  with html_object_close_objects().
 *
 * \param html The html content to release the objects from.
 * \return NSERROR_OK on success else appropriate error code.
 */
nserror html_object_free_objects(struct html_content *html);

/**
 * close content of content objects associated with a HTML content
 *
 * \param html The html content to close the objects from.
 * \return NSERROR_OK on success else appropriate error code.
 */
nserror html_object_close_objects(struct html_content *html);


/**
 * open content of content objects associated with a HTML content
 *
 * \param html The html content to open the objects from.
 * \param bw Browser window handle to open contents with.
 * \return NSERROR_OK on success else appropriate error code.
 */
nserror html_object_open_objects(struct html_content *html, struct browser_window *bw);


/**
 * abort any content objects that have not completed fetching.
 *
 * \param html The html content to abort the objects from.
 * \return NSERROR_OK on success else appropriate error code.
 */
nserror html_object_abort_objects(struct html_content *html);

extern int nsk_imgdraw_drawn, nsk_imgdraw_nosize, nsk_imgdraw_noobj;

#endif
