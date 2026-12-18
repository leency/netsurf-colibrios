/*
 * Copyright 2013 Vincent Sanders <vince@netsurf-browser.org>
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
 * Processing for html content object operations.
 */

#include <assert.h>
#include <ctype.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <nsutils/time.h>

#include "utils/corestrings.h"
#include "utils/config.h"
#include "utils/log.h"
#include "utils/nsoption.h"
#include "netsurf/content.h"
#include "netsurf/misc.h"
#include "content/hlcache.h"
#include "css/utils.h"
#include "desktop/scrollbar.h"
#include "desktop/gui_internal.h"

#include "kolibrios/kolibri_prof.h"

#include "html/html.h"
#include "html/private.h"
#include "html/interaction.h"
#include "html/box.h"
#include "html/box_inspect.h"
#include "html/box_special.h"
#include "html/dom_event.h"
#include "html/object.h"
#include "image/video.h"

/* break reference loop */
static void html_object_refresh(void *p);

/**
 * Retrieve objects used by HTML document
 *
 * \param h  Content to retrieve objects from
 * \param n  Pointer to location to receive number of objects
 * \return Pointer to list of objects
 */
struct content_html_object *html_get_objects(hlcache_handle *h, unsigned int *n)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);
	assert(n != NULL);

	*n = c->num_objects;

	return c->object_list;
}

/**
 * Handle object fetching or loading failure.
 *
 * The one kind with somewhere to fall back to is a <video>'s media. Its
 * poster was deliberately not fetched alongside it -- the box holds a single
 * object and while the media is in flight that object is the media -- so the
 * fetch has to be made here, once the media is known to have failed. Every
 * other kind either has its fallback in the box tree already (an <object>'s
 * children, an <img>'s alt text) or has nothing to show (a background).
 *
 * The failure is a common one and not an exotic one. vimeo.com's front page
 * serves mp4 URLs that answer text/html; a <source> may be the only one the
 * page offers and name a codec no build has; a CDN 404s. In each case the
 * author put a poster on the element for exactly this, and until now the box
 * painted the placeholder over it.
 *
 * \param  box      box containing object which failed to load
 * \param  content  document of type CONTENT_HTML
 * \param  kind     what the failed object was to be used for
 */

static void
html_object_failed(struct box *box, html_content *content,
		enum html_object_kind kind)
{
	if (kind != HTML_OBJECT_MEDIA || box == NULL || content == NULL) {
		return;
	}

	/* VIDEO_HOLDER says the box is a <video> that was given its media and
	 * has nothing else to paint; VIDEO_POSTER, that this has already been
	 * done once. The poster is fetched onto the same box as the media it
	 * replaces, so it arrives back here if it fails in turn -- and the
	 * latch is what stops it asking for itself for ever. */
	if ((box->flags & VIDEO_HOLDER) == 0 ||
			(box->flags & VIDEO_POSTER) != 0) {
		return;
	}
	box->flags |= VIDEO_POSTER;

	if (box_video_poster_fetch(box, content)) {
		box->flags |= IS_REPLACED;
		return;
	}

	/* No poster either, so the next fallback in the list is the element's
	 * own children -- and they are not in the box tree, because the media
	 * fetch was started with `convert_children` false. Mark the element
	 * and ask for a re-box: box_video() then skips the media it now knows
	 * cannot play and converts the children, which is what HTML says
	 * fallback content is for. `vidhold.html` case 3 is the shape --
	 * a <source> that 404s over an <a> the author put there to be shown.
	 *
	 * Only when there IS fallback: an element whose only children are
	 * <source> and <track> has nothing to show, and re-boxing it would
	 * cost a document rebuild to arrive back at the same placeholder. */
	if (box_video_fallback_after_failure(box, content)) {
		box->flags &= ~(VIDEO_HOLDER | IS_REPLACED);
		html_kos_schedule_reconvert_urgent_noted(content, box->node);
	}
}

/**
 * Update a box whose content has completed rendering.
 */

static void
html_object_done(struct box *box,
		 hlcache_handle *object,
		 enum html_object_kind kind,
		 unsigned int bg_layer)
{
	struct box *b;

	if (kind == HTML_OBJECT_BACKGROUND) {
		box->background = object;
		return;
	}

	if (kind == HTML_OBJECT_BACKGROUND_LAYER) {
		/* The array is sized by box construction; a fetch that
		 * outlives a re-box has nowhere to land. */
		if (bg_layer < box->n_bg_layers)
			box->bg_layers[bg_layer].content = object;
		return;
	}

	if (kind == HTML_OBJECT_MASK) {
		box->mask = object;
		return;
	}

	box->object = object;

	/* Normalise the box type, now it has been replaced. */
	switch (box->type) {
	case BOX_TABLE:
		box->type = BOX_BLOCK;
		break;
	default:
		/* TODO: Any other box types need mapping? */
		break;
	}

	if (!(box->flags & REPLACE_DIM)) {
		/* invalidate parent min, max widths */
		for (b = box; b; b = b->parent)
			b->max_width = UNKNOWN_MAX_WIDTH;

		/* delete any clones of this box */
		while (box->next && (box->next->flags & CLONE)) {
			/* box_free_box(box->next); */
			box->next = box->next->next;
		}
	}
}


/**
 * Callback for hlcache_handle_retrieve() for objects with no box.
 */
static nserror
html_object_nobox_callback(hlcache_handle *object,
			   const hlcache_event *event,
			   void *pw)
{
	struct content_html_object *chobject = pw;

	switch (event->type) {
	case CONTENT_MSG_ERROR:
		hlcache_handle_release(object);

		chobject->content = NULL;
		break;

	default:
		break;
	}

	return NSERROR_OK;
}


/**
 * Callback for hlcache_handle_retrieve() for objects with a box.
 */
/**
 * Run a reflow that the incremental-reflow rate limiter deferred.
 */
static void html_deferred_reflow(void *pw)
{
	html_content *c = pw;

	/* Not while a box conversion is in flight -- see
	 * html_reflow_held_by_conversion(). Come back when it is done.
	 * A conversion yields to the scheduler every few elements, so
	 * this is a short wait and never a spin. */
	if (c->box_conversion_context != NULL || c->kos_in_reconvert) {
		guit->misc->schedule(10, html_deferred_reflow, c);
		return;
	}

	if (c->base.status == CONTENT_STATUS_READY ||
	    c->base.status == CONTENT_STATUS_DONE) {
		uint64_t t0 = nsk_prof_begin();
		content__reformat(&c->base, false,
				  c->base.available_width,
				  c->base.available_height);
		nsk_prof_end(NSK_PROF_RFL_LATE, t0);
	}
}


/**
 * Is a reflow being asked for from INSIDE a box conversion?
 *
 * An object callback can land in the middle of box construction: the
 * conversion registers the object (box_image(), box_start_style_fetches())
 * and an object already in the cache is delivered synchronously, from the
 * llcache catch-up, on that very stack. Reflowing there lays out a box tree
 * that is half-built and -- worse -- not yet normalised: convert_xml_to_box()
 * appends to the LIVE tree as it goes and only calls box_normalise_block()
 * when the walk ends, so layout sees flex containers whose children have
 * had no anonymous items put round them. That is where brave.com's
 * "Bad flex item back type" came from (FLEXFIX in layout_flex.c reports
 * the containers, and the log has them landing between an IMGBOX and an
 * LLCCATCH -- inside the conversion, exactly).
 *
 * The reflow is deferred rather than dropped: a dropped one is never
 * re-run, and an AUTO-sized replaced box would keep the collapsed size it
 * had while its object was loading. A conversion yields to the scheduler
 * every few elements, so the wait is short.
 *
 * The incremental re-box is a conversion too, and the pointer does not see
 * it: dom_to_box_subtree_sync() keeps its context in a local of the caller,
 * so c->box_conversion_context stays NULL for the whole splice. The new
 * boxes hang off the LIVE tree during that walk and box_normalise_subtree()
 * only runs after it returns, so a reflow from in there meets the same
 * unnormalised flex items. kos_in_reconvert covers the whole splice loop.
 *
 * Counted as NSK_PROF_RFL_INCONV: non-zero says the window is real on
 * this page.
 *
 * \param c  Content whose reflow is being considered
 *
eturn true if the reflow was deferred and must NOT be run now
 */
static bool html_reflow_held_by_conversion(html_content *c)
{
	if (c->box_conversion_context == NULL && !c->kos_in_reconvert) {
		return false;
	}

	nsk_prof_count(NSK_PROF_RFL_INCONV);

	guit->misc->schedule(-1, html_deferred_reflow, c);
	guit->misc->schedule(10, html_deferred_reflow, c);

	return true;
}

/**
 * Reflow the page for a newly sized object, honouring the rate limiter.
 *
 * The limiter lives in c->base.reformat_time, which html_reformat() pushes
 * out to three times however long the last reflow took. Callers that reflow
 * directly defeat it, and there is one full page reflow per object at stake:
 * brave.com is 51 inline SVGs, every one of which is an AUTO-sized replaced
 * box, and the page was laid out 82 times during that load against 2 times
 * for redhat.com's 131 images (which carry their dimensions, so none of this
 * fires). Deferring instead of dropping matters as much as the limit: a
 * dropped reflow is never re-run, and an AUTO-sized box keeps the collapsed
 * size it had while its object was still loading.
 */
static void html_object_reflow_soon(html_content *c)
{
	uint64_t ms_now;

	if (c->base.status != CONTENT_STATUS_READY &&
			c->base.status != CONTENT_STATUS_DONE) {
		return;
	}

	if (html_reflow_held_by_conversion(c)) {
		return;
	}

	nsu_getmonotonic_ms(&ms_now);
	guit->misc->schedule(-1, html_deferred_reflow, c);

	if (ms_now > c->base.reformat_time) {
		uint64_t t0 = nsk_prof_begin();
		content__reformat(&c->base, false,
				c->base.available_width,
				c->base.available_height);
		nsk_prof_end(NSK_PROF_RFL_OBJSIZE, t0);
	} else {
		nsk_prof_count(NSK_PROF_RFL_HELD);
		guit->misc->schedule(
				(int) (c->base.reformat_time - ms_now) + 1,
				html_deferred_reflow, c);
	}
}


/* exported interface documented in html/object.h */
/* See the census in redraw.c (html_redraw_box, <img> branch); zeroed by
 * the frontend after it prints them. */
int nsk_imgdraw_drawn, nsk_imgdraw_nosize, nsk_imgdraw_noobj;

void html_object_refund_active(struct content_html_object *o)
{
	html_content *c;

	if (o == NULL || o->active_counted == false)
		return;

	o->active_counted = false;

	c = (html_content *) o->parent;
	c->base.active--;
	NSLOG(netsurf, INFO, "%d fetches active", c->base.active);
}

/**
 * Finish a content whose last outstanding fetch was refunded rather than
 * completed. Runs from the scheduler: see html_object_settle_if_idle().
 */
static void html_object_settle_cb(void *pw)
{
	html_content *c = pw;

	if (c->base.status == CONTENT_STATUS_READY && c->base.active == 0) {
		content_set_done(&c->base);
		return;
	}

	/* Still LOADING: the conversion gate is shut and the objects are what
	 * shut it. html_can_begin_conversion() is polled from the css, script
	 * and module callbacks -- the three things that were ever expected to
	 * hold `active` above zero during a parse. An object never polled it,
	 * because objects were only ever requested by the conversion itself,
	 * i.e. after the gate had already opened.
	 *
	 * That stopped being true with the provisional layout: a script that
	 * measures geometry mid-parse gets a box tree built for it, and the
	 * re-box that builds it asks for every image on the page. vogons.org
	 * (2026-08-30) is the shape -- all.min.js runs while the parser is
	 * paused, the provisional re-box starts 38 image fetches, and when the
	 * script returns script.c's html_can_begin_conversion() sees
	 * active = 38 and declines. The images then all completed, active fell
	 * back to zero, and nothing asked again: the document stayed LOADING
	 * for good, never became the window's current content, and the
	 * throbber said "Connecting..." over a fully painted page.
	 *
	 * active == 0 also means html_convert() has run (the html fetch counts
	 * itself), so completing the parse here is safe -- it is the same
	 * condition css.c and script.c open the gate on. */
	if (c->base.status == CONTENT_STATUS_LOADING &&
	    html_can_begin_conversion(c)) {
		{ extern void nsk_log(const char *); static int budget = 20;
		  if (budget > 0) { budget--;
			nsk_log("CONVGATE reopened by object\n"); } }
		html_begin_conversion(c);
	}
}

/* exported interface documented in html/object.h */
void html_object_settle_if_idle(html_content *c)
{
	/* A refund can be what finally settles the page: an object disposed of
	 * before its DONE arrived may be the last thing the load was waiting
	 * for, and the gate in html_object_callback() cannot see it -- the
	 * event it keys on is the very thing being dropped. Deliberately
	 * separate from the refund itself so callers finish laying the page
	 * out before it goes DONE, rather than broadcasting over a tree that
	 * is still being rebuilt. */
	if (c->base.active != 0) {
		return;
	}

	if (c->base.status == CONTENT_STATUS_READY ||
	    c->base.status == CONTENT_STATUS_LOADING) {
		guit->misc->schedule(0, html_object_settle_cb, c);
	}
}

/**
 * Fire "load" or "error" at the element an object belongs to, once.
 *
 * Nothing in the port fired these: an <img> announced its arrival to the
 * layout and to nobody else. Scripts that wait for an image -- galleries,
 * lazy-loaders, anything measuring naturalWidth, and React components that
 * swap a placeholder for the real picture on onLoad -- therefore waited for
 * an event that was never coming.
 *
 * www.bbc.com is the case in hand. Every card renders two stacked <img>: a
 * grey placeholder, positioned absolutely over the photo, and the photo
 * itself. The photo loads fine here; the placeholder is only taken away when
 * its onLoad runs, so the page kept its grey rectangles with the real
 * pictures sitting loaded underneath them.
 *
 * Queued, never fired inline. The handler is page script: it may mutate the
 * DOM, force a synchronous re-box, and free the very box tree its caller is
 * standing in -- and a DONE can arrive in the middle of a conversion, when
 * the tree is half built and the object may not even have a box yet (a
 * re-box parks every object by clearing its box before rebuilding). Firing
 * from a task instead is both what the spec asks for and the only way to
 * make the two safe.
 */
static void
html_object_fire_load(html_content *c, struct content_html_object *o, bool ok)
{
	/* Only a real element gets one: a background image or a CSS mask has
	 * no element of its own to notify. A <video> does have one, and a
	 * scripted player waits on it, so MEDIA is included even though it is
	 * the one kind that does not delay the load event. */
	if ((o->kind != HTML_OBJECT_CONTENT && o->kind != HTML_OBJECT_MEDIA) ||
	    o->load_event_fired) {
		return;
	}

	o->load_event_pending = true;
	o->load_event_pending_ok = ok;
	html_object_arm_pending_loads(c);
}


/**
 * Deliver the queued load/error events. Runs from the scheduler.
 */
static void html_object_pending_loads_cb(void *pw)
{
	html_content *c = pw;
	int guard;

	c->kos_object_loads_deferred = false;

	if (c->aborted)
		return;

	/* Re-scan from the head every round: a handler may mutate the DOM,
	 * and the re-box that follows replaces the whole object list, so no
	 * pointer into it survives a fire. An object still without a box is
	 * left queued -- the tree being rebuilt around it will re-claim it,
	 * and html_object_arm_pending_loads() runs again after that.
	 *
	 * The guard bounds one TASK, not the work: a handler whose script
	 * keeps adding images could otherwise pin this loop for ever.
	 * Whatever is still queued when it trips is re-armed below, so the
	 * remainder is delivered from the next task rather than dropped. */
	for (guard = 0; guard < 256; guard++) {
		struct content_html_object *o = c->object_list;
		struct dom_node *node;
		bool ok;

		while (o != NULL &&
		       (o->load_event_pending == false ||
			(o->box == NULL && o->node == NULL) ||
			(o->box != NULL && o->box->node == NULL))) {
			o = o->next;
		}
		if (o == NULL)
			break;

		/* A script-owned image has no box; it carries its element. */
		node = (o->box != NULL) ? o->box->node : o->node;
		ok = o->load_event_pending_ok;
		o->load_event_pending = false;
		o->load_event_fired = true;

		/* One event per ELEMENT, not per object. A re-box can bring
		 * this object back under a different <img> -- that one has
		 * heard nothing and is usually the one waiting -- while the
		 * same element must not be told twice, or a page that counts
		 * image loads counts one picture as two. */
		if (o->load_event_node == node) {
			continue;
		}
		if (o->load_event_node != NULL)
			dom_node_unref(o->load_event_node);
		o->load_event_node = dom_node_ref(node);

		/* Failures bypass the budget: they are rare, and the one that
		 * matters (a media element's `error`) comes long after sixty
		 * image loads have used it up. */
		{ extern void nsk_log(const char *); static int budget = 60;
		  if (budget > 0 || ok == false) { char b[180];
			if (budget > 0) budget--;
			snprintf(b, sizeof(b),
			  "OBJLOAD fire node=%p ok=%d js=%d %.90s\n",
			  (void *) node, (int) ok, c->jsthread != NULL,
			  o->url != NULL ? nsurl_access(o->url) : "-");
			nsk_log(b); } }

		if (c->jsthread == NULL)
			continue;

		fire_generic_dom_event(ok ? corestring_dom_load :
					    corestring_dom_error,
				       node, false, false);
	}

	if (guard == 256) {
		struct content_html_object *o;

		for (o = c->object_list; o != NULL; o = o->next) {
			if (o->load_event_pending) {
				html_object_arm_pending_loads(c);
				break;
			}
		}
	}
}


/* The <img> a <source> speaks for: its <picture> parent's image child.
 *
 * A responsive image writes its candidates on the <source> elements, not on
 * the <img> -- svelte's hydration of tv.apple.com's artwork sets srcset and
 * sizes there and leaves the <img> pointing at a 1x1 placeholder gif -- so
 * an attribute watcher looking only at <img> sees nothing at all. Writing
 * any of them restarts source selection for the image the <picture> owns,
 * which is the element that gets the event. Returns a BORROWED node.
 */
static dom_node *html_object_picture_img(dom_node *source)
{
	dom_node *parent = NULL, *child = NULL;
	dom_html_element_type tag;

	if (dom_node_get_parent_node(source, &parent) != DOM_NO_ERR ||
	    parent == NULL) {
		return NULL;
	}
	if (dom_html_element_get_tag_type(parent, &tag) != DOM_NO_ERR ||
	    tag != DOM_HTML_ELEMENT_TYPE_PICTURE) {
		dom_node_unref(parent);
		return NULL;
	}

	if (dom_node_get_first_child(parent, &child) != DOM_NO_ERR) {
		child = NULL;
	}
	while (child != NULL) {
		dom_node *next = NULL;

		if (dom_html_element_get_tag_type(child, &tag) == DOM_NO_ERR &&
		    tag == DOM_HTML_ELEMENT_TYPE_IMG) {
			dom_node_unref(child);	/* borrowed: the tree owns it */
			dom_node_unref(parent);
			return child;
		}
		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(child);
		child = next;
	}

	dom_node_unref(parent);
	return NULL;
}

/* exported interface documented in html/object.h */
void html_object_replay_load(html_content *c, dom_node *node)
{
	struct content_html_object *o;

	dom_html_element_type tag;

	if (c == NULL || node == NULL) {
		return;
	}

	if (dom_html_element_get_tag_type(node, &tag) == DOM_NO_ERR &&
	    tag == DOM_HTML_ELEMENT_TYPE_SOURCE) {
		node = html_object_picture_img(node);
		if (node == NULL) {
			return;
		}
	}

	for (o = c->object_list; o != NULL; o = o->next) {
		dom_node *owner = (o->box != NULL) ? o->box->node : o->node;

		if (owner != node || o->content == NULL) {
			continue;
		}
		if (content_get_status(o->content) != CONTENT_STATUS_DONE) {
			/* Still in flight: the event it owes is the replay. */
			continue;
		}

		{ extern void nsk_log(const char *); static int budget = 30;
		  if (budget > 0) { char b[160]; budget--;
			snprintf(b, sizeof(b),
			  "OBJLOAD replay node=%p was=%p %.90s\n",
			  (void *) node, (void *) o->load_event_node,
			  o->url != NULL ? nsurl_access(o->url) : "-");
			nsk_log(b); } }

		/* A replay is for THIS element, even if it heard the first
		 * one: re-setting src is a page asking to be told again. */
		if (o->load_event_node != NULL) {
			dom_node_unref(o->load_event_node);
			o->load_event_node = NULL;
		}
		o->load_event_fired = false;
		html_object_fire_load(c, o,
				content_get_http_code(o->content) < 400);
		return;
	}
}

/* exported interface documented in html/object.h */
void html_object_arm_pending_loads(html_content *c)
{
	if (c->kos_object_loads_deferred)
		return;

	c->kos_object_loads_deferred = true;
	guit->misc->schedule(0, html_object_pending_loads_cb, c);
}


/* exported interface documented in html/object.h */
void html_object_cancel_pending_loads(html_content *c)
{
	if (c->kos_object_loads_deferred == false)
		return;

	c->kos_object_loads_deferred = false;
	guit->misc->schedule(-1, html_object_pending_loads_cb, c);
}


/**
 * Hand a decoded <video> the attributes of the element it belongs to.
 *
 * `loop` is the one that has to be here rather than in box construction:
 * the content it applies to is created by the fetch, which finishes long
 * after the box does. `autoplay` is deliberately NOT read -- playback is
 * governed by the video_autoplay option, because on this machine an
 * autoplaying video is not a decoration but the whole CPU.
 */
static void html_object_media_attrs(struct dom_node *node,
		struct hlcache_handle *object)
{
	struct content *c = hlcache_handle_get_content(object);
	bool loop = false;

	if (node == NULL || nsvideo_is_video(c) == false) {
		return;
	}

	if (dom_element_has_attribute(node, corestring_dom_loop,
			&loop) != DOM_NO_ERR) {
		loop = false;
	}

	nsvideo_set_loop(c, loop);
	nsvideo_set_node(c, node);
}


/* exported interface documented in html/object.h */
struct hlcache_handle *
html_object_media_for_node(html_content *c, struct dom_node *node,
		bool *in_flight)
{
	struct content_html_object *o;

	*in_flight = false;

	if (c == NULL || node == NULL) {
		return NULL;
	}

	for (o = c->object_list; o != NULL; o = o->next) {
		struct content *mc;

		if (o->content == NULL || (o->kind != HTML_OBJECT_CONTENT &&
					   o->kind != HTML_OBJECT_MEDIA)) {
			continue;
		}
		/* The entries html_fetch_object_for_node() made carry the
		 * element; a boxed one is reached through its box. Either
		 * way it is this element's resource. */
		if (o->node != node &&
		    (o->box == NULL || o->box->node != node)) {
			continue;
		}

		mc = hlcache_handle_get_content(o->content);

		/* DONE, or sound that is playable before it is done
		 * (image/video.c opens it on the first 64 KB). */
		if (content_get_status(o->content) == CONTENT_STATUS_DONE ||
		    nsvideo_has_decoder(mc)) {
			if (nsvideo_is_video(mc)) {
				return o->content;
			}
			/* Done, but not media: the URL answered with
			 * something else. Not ours to play. */
			continue;
		}

		*in_flight = true;
	}

	return NULL;
}


static void html_object_drop_interim_box(struct content_html_object *o,
					 struct box *box);

static nserror
html_object_callback(hlcache_handle *object,
		     const hlcache_event *event,
		     void *pw)
{
	struct content_html_object *o = pw;
	html_content *c = (html_content *) o->parent;
	int x, y;
	struct box *box;

	box = o->box;

	/* An event from the stand-in image (html_object_adopt_interim): it was
	 * DONE before it was adopted, so this can only be a REDRAW from an
	 * animated one, and the real fetch repaints the box soon enough. */
	if (o->interim != NULL && object == o->interim)
		return NSERROR_OK;

	if (box == NULL) {
		/* Object parked by a re-box: either its element is currently
		 * display:none, or the re-box ran while this fetch was still
		 * in flight. Every branch below updates or measures the box,
		 * and an animated image would happily drive a REDRAW through
		 * a NULL one, so there is nothing to do for it here -- but
		 * the fetch accounting is not optional. Dropping it is what
		 * used to leave c->base.active stuck above zero, and with it
		 * a page that never finished loading. */
		switch (event->type) {
		case CONTENT_MSG_DONE:
			{ extern void nsk_log(const char *);
			  static int budget = 60;
			  if (budget > 0) { char b[120]; budget--;
				snprintf(b, sizeof(b),
					 "OBJPARKDONE http=%d node=%p %.60s\n",
					 (int) content_get_http_code(object),
					 (void *) o->node,
					 o->url ? nsurl_access(o->url) : "?");
				nsk_log(b); } }
			if (content_get_http_code(object) >= 400) {
				/* Completed, but as an HTTP error: the body
				 * decoded (a 404 page can carry a real PNG --
				 * Acid3 test 16 does exactly that) yet it must
				 * not be shown, nor be re-claimable from the
				 * pool as if it were the resource. */
				hlcache_handle_release(object);
				o->content = NULL;
			}
			html_object_refund_active(o);
			html_object_release_interim(o);
			break;

		case CONTENT_MSG_ERROR:
			hlcache_handle_release(object);
			o->content = NULL;
			html_object_refund_active(o);
			html_object_release_interim(o);
			break;

		default:
			break;
		}
		/* This branch returns before the "all objects have arrived"
		 * test at the foot of the function, so a parked object that
		 * happens to be the last outstanding fetch has to settle the
		 * page itself. */
		html_object_settle_if_idle(c);
		return NSERROR_OK;
	}

	switch (event->type) {
	case CONTENT_MSG_LOADING:
		if (c->base.status != CONTENT_STATUS_LOADING && c->bw != NULL)
			content_open(object,
					c->bw, &c->base,
					box->object_params);
		break;

	case CONTENT_MSG_READY:
		if (content_can_reformat(object)) {
			uint64_t t0 = nsk_prof_begin();
			/* TODO: avoid knowledge of box internals here */
			content_reformat(object, false,
					box->max_width != UNKNOWN_MAX_WIDTH ?
							box->width : 0,
					box->max_width != UNKNOWN_MAX_WIDTH ?
							box->height : 0);
			nsk_prof_end(NSK_PROF_RFL_OBJECT, t0);

			/* Adjust parent content for new object size */
			html_object_done(box, object, o->kind, o->bg_layer);
			/* Through the limiter: only SVG has a reformat
			 * handler, so content_can_reformat() above is really
			 * "is this an SVG", and a page built out of inline
			 * SVGs got one unthrottled full reflow per icon. */
			html_object_reflow_soon(c);
		}
		/* Sound opened before its fetch is done (image/video.c):
		 * an <audio controls> element gets its decoder here rather
		 * than at DONE. A no-op for everything else. */
		html_object_media_attrs(box->node, object);
		break;

	case CONTENT_MSG_DONE:
		/* Only if this object was ever counted. An object that never
		 * held the document in LOADING -- a <video>'s media, see
		 * html_object_kind_blocks() -- still gets a DONE or an ERROR
		 * here, and the old unconditional decrement charged the page
		 * for a fetch it had never been credited with. `active` is
		 * unsigned, so the first such object underflowed it to
		 * ~4 billion and the "all objects have arrived" test below
		 * could never be true again: the content stayed READY and the
		 * throbber said "Connecting..." for ever.
		 *
		 * vimeo.com's front page (2026-08-28) is the shape: eight
		 * <video> whose mp4 URLs answer text/html, so every one of
		 * them errors, and the page finished with active = -12. */
		html_object_refund_active(o);

		if (content_get_http_code(object) >= 400) {
			/* The fetch completed, but as an HTTP error. The body
			 * may well have decoded -- an error page can carry a
			 * displayable image (Acid3 test 16 serves a decoy PNG
			 * with its 404) -- but per spec a non-ok status means
			 * the resource failed: an <object> shows its fallback
			 * children, an <img> its alt text, a background
			 * nothing. Same disposal as CONTENT_MSG_ERROR. */
			hlcache_handle_release(object);
			o->content = NULL;

			html_object_drop_interim_box(o, box);
			html_object_failed(box, c, o->kind);

			html_object_fire_load(c, o, false);
			break;
		}

		html_object_done(box, object, o->kind, o->bg_layer);
		/* The stand-in has done its job: the real image is on the box. */
		html_object_release_interim(o);

		/* A <video>'s content attributes can only be applied now:
		 * the decoder is what holds the playback state, and it did
		 * not exist when the box was built. */
		html_object_media_attrs(box->node, object);

		if (c->base.status != CONTENT_STATUS_LOADING &&
				(box->flags & REPLACE_DIM) == 0 &&
				c->had_initial_layout &&
				content_can_reformat(object) &&
				nsoption_fast_off(incremental_reflow) == false &&
				html_reflow_held_by_conversion(c) == false) {
			/* An AUTO-sized replaced box: its used size depends on
			 * the object's intrinsic dimensions, which are only
			 * known now that the object has converted -- and for
			 * data: URLs (inline <svg>) that is AFTER the page's
			 * first layout. Without a reflow the box keeps its
			 * object-less fallback size forever (BBC's SPORT
			 * masthead svg, height:1.75rem + width:auto, stayed
			 * stretched across the full container).
			 *
			 * Only when incremental reflow is off. With it on --
			 * the default -- the rate-limited block at the end of
			 * this function already covers exactly this case
			 * (DONE, a box without REPLACE_DIM), so this was a
			 * second full reflow of the page per object that also
			 * bypassed the limiter the block below respects. */
			uint64_t t0 = nsk_prof_begin();
			content__reformat(&c->base, false,
					c->base.available_width,
					c->base.available_height);
			nsk_prof_end(NSK_PROF_RFL_AUTOSZ, t0);
		}

		/* The redraw is a repaint optimisation and nothing more: it
		 * used to `break` out of the case when the box had no
		 * geometry yet or was invisible, which also skipped the load
		 * event below. An <object>/<img> carrying explicit dimensions
		 * (REPLACE_DIM) that finished while a re-box had the geometry
		 * gate shut, or one sitting in an `opacity: 0` subtree, then
		 * never told script it had loaded -- Acid3's test 65 fixture
		 * is exactly that: seven helpers in a `.removed` block, and
		 * the <object> among them was the one load event that never
		 * arrived. */
		/* ...and it is owed while the page is still LOADING, too.
		 * This used to be gated on status != LOADING, on the theory
		 * that a loading page repaints often enough anyway. It did,
		 * as long as every DOM insertion re-boxed a whole PARENT and
		 * the repaint band that followed ran from that parent's top:
		 * an icon whose object finished during load was repainted
		 * by the next such band as a side effect. Insertions now
		 * re-box the inserted node alone (dom_event.c, the
		 * html_kos_insertion_moves_others() rule) and their bands
		 * start at the node -- nothing above them repaints for
		 * free, and youtube's guide and masthead icons (inline
		 * <svg>s, i.e. data: URL objects finishing mid-load) stayed
		 * invisible until a hover, an F8, or a late stylesheet's
		 * full re-box painted the screen. A rectangle repaint is
		 * exactly what a finished object costs; do it. */
		{ extern void nsk_log(const char *); static int budget = 2000;
		  const char *u = nsurl_access(hlcache_handle_get_url(object));
		  if (budget > 0 && strncmp(u, "data:image/svg", 14) == 0) {
			int bx = 0, by = 0; char b[160];
			budget--;
			/* The very box_coords() this block exists to study
			 * can hit an unplaced float mid-re-box -- it did, on
			 * bbc.com F5 -- and a debug line must not assert. */
			if (box_coords_safe(box, &bx, &by) == false) {
				bx = by = -1;
			}
			snprintf(b, sizeof(b),
				 "OBJDONE box=%p dim=%d init=%d vis=%d at=%d,%d "
				 "wh=%dx%d st=%d%s",
				 (void *) box, (int) ((box->flags & REPLACE_DIM) != 0),
				 (int) c->had_initial_layout, (int) box_visible(box),
				 bx, by, box->width, box->height,
				 (int) c->base.status, "\n");
			nsk_log(b); } }

		/* And regardless of REPLACE_DIM. An AUTO-sized box (62 of the
		 * 64 inline-svg icons on youtube's search page) is reflowed
		 * for its intrinsic size by the rate-limited path at the end
		 * of this function, and that reflow repaints -- but the
		 * limiter holds it for three times the last reflow's cost,
		 * seconds on a page this size, and until then the box sits
		 * on screen at its fallback size with its content assigned
		 * (html_object_done() above) and unpainted. Painting what
		 * fits now is right whether or not a reflow follows. */
		if (c->had_initial_layout &&
				box_visible(box) &&
				box_coords_safe(box, &x, &y)) {
			/* An unplaced float on the walk skips the repaint:
			 * there is nothing meaningful on screen there yet,
			 * and the reflow the re-box scheduled repaints. */
			union content_msg_data data;

			data.redraw.x = x + box->padding[LEFT];
			data.redraw.y = y + box->padding[TOP];
			data.redraw.width = box->width;
			data.redraw.height = box->height;

			content_broadcast(&c->base, CONTENT_MSG_REDRAW, &data);
		}

		/* Last: the handler is page script and may reflow or rebuild
		 * the box tree, so `box` must not be used after this. */
		html_object_fire_load(c, o, true);
		break;

	case CONTENT_MSG_ERROR:
		hlcache_handle_release(object);

		o->content = NULL;

		html_object_refund_active(o);

		html_object_drop_interim_box(o, box);
		html_object_failed(box, c, o->kind);

		html_object_fire_load(c, o, false);
		break;

	case CONTENT_MSG_REDRAW:
		if (c->base.status != CONTENT_STATUS_LOADING) {
			union content_msg_data data = event->data;

			if (c->had_initial_layout == false) {
				break;
			}

			if (!box_visible(box))
				break;

			if (box_coords_safe(box, &x, &y) == false)
				break;

			if (object == box->mask ||
			    o->kind == HTML_OBJECT_BACKGROUND_LAYER) {
				/* The mask clips the box's own background,
				 * and a background layer is positioned like
				 * one; neither is scaled to the box the way
				 * the non-background case below assumes, so
				 * redraw the padding box. */
				content__request_redraw(&c->base, x, y,
						box->padding[LEFT] + box->width +
						box->padding[RIGHT],
						box->padding[TOP] + box->height +
						box->padding[BOTTOM]);
				break;
			}

			if (object == box->background) {
				/* Redraw request is for background */
				css_fixed hpos = 0, vpos = 0;
				css_unit hunit = CSS_UNIT_PX;
				css_unit vunit = CSS_UNIT_PX;
				int width = box->padding[LEFT] + box->width +
						box->padding[RIGHT];
				int height = box->padding[TOP] + box->height +
						box->padding[BOTTOM];
				int t, h, l, w;

				/* Need to know background-position */
				css_computed_background_position(box->style,
						&hpos, &hunit, &vpos, &vunit);

				w = content_get_width(box->background);
				l = nscss_len2px_pct(box->style,
						&c->unit_len_ctx, hpos,
						hunit, width - w);

				h = content_get_height(box->background);
				t = nscss_len2px_pct(box->style,
						&c->unit_len_ctx, vpos,
						vunit, height - h);

				/* Redraw area depends on background-repeat */
				switch (css_computed_background_repeat(
						box->style)) {
				case CSS_BACKGROUND_REPEAT_REPEAT:
					data.redraw.x = 0;
					data.redraw.y = 0;
					data.redraw.width = box->width;
					data.redraw.height = box->height;
					break;

				case CSS_BACKGROUND_REPEAT_REPEAT_X:
					data.redraw.x = 0;
					data.redraw.y += t;
					data.redraw.width = box->width;
					break;

				case CSS_BACKGROUND_REPEAT_REPEAT_Y:
					data.redraw.x += l;
					data.redraw.y = 0;
					data.redraw.height = box->height;
					break;

				case CSS_BACKGROUND_REPEAT_NO_REPEAT:
					data.redraw.x += l;
					data.redraw.y += t;
					break;

				default:
					break;
				}

				/* Add offset to box */
				data.redraw.x += x;
				data.redraw.y += y;

			} else {
				/* Non-background case */
				int w = content_get_width(object);
				int h = content_get_height(object);

				if (w != 0 && box->width != w) {
					/* Not showing image at intrinsic
					 * width; need to scale the redraw
					 * request area. */
					data.redraw.x = data.redraw.x *
							box->width / w;
					data.redraw.width =
							data.redraw.width *
							box->width / w;
				}

				if (h != 0 && box->height != w) {
					/* Not showing image at intrinsic
					 * height; need to scale the redraw
					 * request area. */
					data.redraw.y = data.redraw.y *
							box->height / h;
					data.redraw.height =
							data.redraw.height *
							box->height / h;
				}

				data.redraw.x += x + box->padding[LEFT];
				data.redraw.y += y + box->padding[TOP];
			}

			content_broadcast(&c->base, CONTENT_MSG_REDRAW, &data);
		}
		break;

	case CONTENT_MSG_REFRESH:
		if (content_get_type(object) == CONTENT_HTML) {
			/* only for HTML objects */
			guit->misc->schedule(event->data.delay * 1000,
					html_object_refresh, o);
		}

		break;

	case CONTENT_MSG_LINK:
		/* Don't care about favicons that aren't on top level content */
		break;

	case CONTENT_MSG_GETTHREAD:
		/* Objects don't have JS threads */
		*(event->data.jsthread) = NULL;
		break;

	case CONTENT_MSG_GETDIMS:
		*(event->data.getdims.viewport_width) =
				content__get_width(&c->base);
		*(event->data.getdims.viewport_height) =
				content__get_height(&c->base);
		break;

	case CONTENT_MSG_SCROLL:
		if (box->scroll_x != NULL)
			scrollbar_set(box->scroll_x, event->data.scroll.x0,
					false);
		if (box->scroll_y != NULL)
			scrollbar_set(box->scroll_y, event->data.scroll.y0,
					false);
		break;

	case CONTENT_MSG_DRAGSAVE:
	{
		union content_msg_data msg_data;
		if (event->data.dragsave.content == NULL)
			msg_data.dragsave.content = object;
		else
			msg_data.dragsave.content =
					event->data.dragsave.content;

		content_broadcast(&c->base, CONTENT_MSG_DRAGSAVE, &msg_data);
	}
		break;

	case CONTENT_MSG_SAVELINK:
	case CONTENT_MSG_POINTER:
	case CONTENT_MSG_SELECTMENU:
	case CONTENT_MSG_GADGETCLICK:
		/* These messages are for browser window layer.
		 * we're not interested, so pass them on. */
		content_broadcast(&c->base, event->type, &event->data);
		break;

	case CONTENT_MSG_CARET:
	{
		union html_focus_owner focus_owner;
		focus_owner.content = box;

		switch (event->data.caret.type) {
		case CONTENT_CARET_REMOVE:
		case CONTENT_CARET_HIDE:
			html_set_focus(c, HTML_FOCUS_CONTENT, focus_owner,
					true, 0, 0, 0, NULL);
			break;
		case CONTENT_CARET_SET_POS:
			html_set_focus(c, HTML_FOCUS_CONTENT, focus_owner,
					false, event->data.caret.pos.x,
					event->data.caret.pos.y,
					event->data.caret.pos.height,
					event->data.caret.pos.clip);
			break;
		}
	}
		break;

	case CONTENT_MSG_DRAG:
	{
		html_drag_type drag_type = HTML_DRAG_NONE;
		union html_drag_owner drag_owner;
		drag_owner.content = box;

		switch (event->data.drag.type) {
		case CONTENT_DRAG_NONE:
			drag_type = HTML_DRAG_NONE;
			drag_owner.no_owner = true;
			break;
		case CONTENT_DRAG_SCROLL:
			drag_type = HTML_DRAG_CONTENT_SCROLL;
			break;
		case CONTENT_DRAG_SELECTION:
			drag_type = HTML_DRAG_CONTENT_SELECTION;
			break;
		}
		html_set_drag_type(c, drag_type, drag_owner,
				event->data.drag.rect);
	}
		break;

	case CONTENT_MSG_SELECTION:
	{
		html_selection_type sel_type;
		union html_selection_owner sel_owner;

		if (event->data.selection.selection) {
			sel_type = HTML_SELECTION_CONTENT;
			sel_owner.content = box;
		} else {
			sel_type = HTML_SELECTION_NONE;
			sel_owner.none = true;
		}
		html_set_selection(c, sel_type, sel_owner,
				event->data.selection.read_only);
	}
		break;

	default:
		break;
	}

	/* One line per content message per object: 2752 lines on a seznam.cz
	 * load, and every re-box replays the whole set. Flushed writes at
	 * ~0.5ms each, so this belongs in the hot sink with the rest of the
	 * per-object churn (see nsk_log_hot). */
	{ extern void nsk_log_hot(const char *); char b[120];
	  snprintf(b, sizeof(b),
	    "OBJEV type=%d box=%p status=%d active=%d\n",
	    (int) event->type, (void *) box,
	    (int) c->base.status, (int) c->base.active); nsk_log_hot(b); }

	if (c->base.status == CONTENT_STATUS_READY &&
	    c->base.active == 0 &&
	    (event->type == CONTENT_MSG_LOADING ||
	     event->type == CONTENT_MSG_DONE ||
	     event->type == CONTENT_MSG_ERROR)) {
		/* all objects have arrived */
		if (html_reflow_held_by_conversion(c) == false) {
			uint64_t t0 = nsk_prof_begin();
			content__reformat(&c->base, false,
				  c->base.available_width,
				  c->base.available_height);
			nsk_prof_end(NSK_PROF_RFL_ALLDONE, t0);
		}
		content_set_done(&c->base);
	} else if (nsoption_fast_off(incremental_reflow) &&
		   event->type == CONTENT_MSG_DONE &&
		   box != NULL &&
		   !(box->flags & REPLACE_DIM) &&
		   (c->base.status == CONTENT_STATUS_READY ||
		    c->base.status == CONTENT_STATUS_DONE) &&
		   html_reflow_held_by_conversion(c) == false) {
		/* 1) the configuration option to reflow pages while
		 *      objects are fetched is set
		 * 2) an object is newly fetched & converted,
		 * 3) the box's dimensions need to change due to being replaced
		 * 4) the object's parent HTML is ready for reformat,
		 */
		uint64_t ms_now;

		nsu_getmonotonic_ms(&ms_now);
		guit->misc->schedule(-1, html_deferred_reflow, c);
		if (ms_now > c->base.reformat_time) {
			/* The time since the previous reformat is
			 *  more than the configured minimum time
			 *  between reformats so reformat the page to
			 *  display newly fetched objects
			 */
			uint64_t t0 = nsk_prof_begin();
			content__reformat(&c->base,
					  false,
					  c->base.available_width,
					  c->base.available_height);
			nsk_prof_end(NSK_PROF_RFL_INCR, t0);
		} else {
			nsk_prof_count(NSK_PROF_RFL_HELD);
			/* Too soon after the last reflow. Dropping the
			 * reflow outright (the old behaviour) loses it for
			 * good: nothing re-runs layout later, so an AUTO
			 * sized replaced box keeps the collapsed size it had
			 * while the object was still loading. That is what
			 * blanked kolibrios.org's carousel slides -- a class
			 * change reflows the page and arms the limiter, then
			 * the object's DONE lands a few ms later (instant for
			 * a 304, hence only *some* slides) and was thrown
			 * away. Defer it to when the window opens instead. */
			guit->misc->schedule(
				(int) (c->base.reformat_time - ms_now) + 1,
				html_deferred_reflow, c);
		}
	}

	/* The boxed path needs the same settle the parked one gets above: an
	 * object that finishes while the document is still LOADING may be the
	 * last thing holding the conversion gate shut (html_object_settle_cb).
	 * A no-op unless `active` has just reached zero. */
	html_object_settle_if_idle(c);

	return NSERROR_OK;
}


/**
 * Start a fetch for an object required by a page, replacing an existing object.
 *
 * \param  object          Object to replace
 * \param  url             URL of object to fetch (copied)
 * \return  true on success, false on memory exhaustion
 */
static bool html_replace_object(struct content_html_object *object, nsurl *url)
{
	html_content *c;
	hlcache_child_context child;
	html_content *page;
	nserror error;

	assert(object != NULL);
	assert(object->box != NULL);

	c = (html_content *) object->parent;

	child.charset = c->encoding;
	child.quirks = c->base.quirks;

	if (object->content != NULL) {
		/* remove existing object */
		if (object->active_counted) {
			object->active_counted = false;
			c->base.active--;
			NSLOG(netsurf, INFO, "%d fetches active",
			      c->base.active);
		}

		hlcache_handle_release(object->content);
		object->content = NULL;

		object->box->object = NULL;
	}

	/* initialise fetch */
	error = hlcache_handle_retrieve(url, HLCACHE_RETRIEVE_SNIFF_TYPE,
			content_get_url(&c->base), NULL,
			html_object_callback, object, &child,
			object->permitted_types,
			&object->content);

	if (error != NSERROR_OK)
		return false;

	/* The refund in html_object_callback() is conditional on this flag,
	 * so the increment below has to raise it -- otherwise a refreshed
	 * object's DONE would leave the tally one too high and hold the page
	 * in READY. */
	object->active_counted = true;

	for (page = c; page != NULL; page = page->page) {
		page->base.active++;
		NSLOG(netsurf, INFO, "%d fetches active", c->base.active);

		page->base.status = CONTENT_STATUS_READY;
	}

	return true;
}

/**
 * schedule callback for object refresh
 */
static void html_object_refresh(void *p)
{
	struct content_html_object *object = p;
	nsurl *refresh_url;

	assert(content_get_type(object->content) == CONTENT_HTML);

	refresh_url = content_get_refresh_url(object->content);

	/* Ignore if refresh URL has gone
	 * (may happen if fetch errored) */
	if (refresh_url == NULL)
		return;

	content_invalidate_reuse_data(object->content);

	if (!html_replace_object(object, refresh_url)) {
		/** \todo handle memory exhaustion */
	}
}


/* exported interface documented in html/object.h */
nserror html_object_open_objects(html_content *html, struct browser_window *bw)
{
	struct content_html_object *object, *next;

	for (object = html->object_list; object != NULL; object = next) {
		next = object->next;

		if (object->content == NULL || object->box == NULL)
			continue;

		if (content_get_type(object->content) == CONTENT_NONE)
			continue;

		content_open(object->content,
			     bw,
			     &html->base,
			     object->box->object_params);
	}
	return NSERROR_OK;
}


/* exported interface documented in html/object.h */
nserror html_object_abort_objects(html_content *htmlc)
{
	struct content_html_object *object;

	for (object = htmlc->object_list;
	     object != NULL;
	     object = object->next) {
		if (object->content == NULL)
			continue;

		switch (content_get_status(object->content)) {
		case CONTENT_STATUS_DONE:
			/* already loaded: do nothing */
			break;

		case CONTENT_STATUS_READY:
			hlcache_handle_abort(object->content);
			/* Active count will be updated when
			 * html_object_callback receives
			 * CONTENT_MSG_DONE from this object
			 */
			break;

		default:
			hlcache_handle_abort(object->content);
			hlcache_handle_release(object->content);
			object->content = NULL;
			if (object->active_counted) {
				object->active_counted = false;
				htmlc->base.active--;
				NSLOG(netsurf, INFO, "%d fetches active",
				      htmlc->base.active);
			}
			break;

		}
	}

	return NSERROR_OK;
}


/* exported interface documented in html/object.h */
nserror html_object_close_objects(html_content *html)
{
	struct content_html_object *object, *next;

	for (object = html->object_list; object != NULL; object = next) {
		next = object->next;

		if (object->content == NULL || object->box == NULL)
			continue;

		if (content_get_type(object->content) == CONTENT_NONE)
			continue;

		if (content_get_type(object->content) == CONTENT_HTML) {
			guit->misc->schedule(-1, html_object_refresh, object);
		}

		content_close(object->content);
	}
	return NSERROR_OK;
}


/* exported interface documented in html/object.h */
nserror html_object_free_objects(html_content *html)
{
	/* A deferred reflow holds a bare pointer to this content. */
	guit->misc->schedule(-1, html_deferred_reflow, html);
	guit->misc->schedule(-1, html_object_settle_cb, html);
	html_object_cancel_pending_loads(html);

	while (html->object_list != NULL) {
		struct content_html_object *victim = html->object_list;

		victim->active_counted = false;

		if (victim->content != NULL) {
			NSLOG(netsurf, INFO, "object %p", victim->content);

			if (content_get_type(victim->content) == CONTENT_HTML) {
				guit->misc->schedule(-1, html_object_refresh, victim);
			}
			hlcache_handle_release(victim->content);
		}

		if (victim->node != NULL) {
			dom_node_unref(victim->node);
			victim->node = NULL;
		}

		if (victim->load_event_node != NULL) {
			dom_node_unref(victim->load_event_node);
			victim->load_event_node = NULL;
		}
		html_object_release_interim(victim);
		html_object_forget_stale_node(victim);

		if (victim->url != NULL) {
			nsurl_unref(victim->url);
			victim->url = NULL;
		}

		html->object_list = victim->next;
		free(victim);
	}
	return NSERROR_OK;
}


/**
 * Start a fetch for an object, naming which background layer it belongs to.
 *
 * The two exported entry points are thin wrappers; only a background layer
 * past the first has an index worth carrying.
 */
static bool
html_fetch_object_i(html_content *c,
		  nsurl *url,
		  struct box *box,
		  content_type permitted_types,
		  enum html_object_kind kind,
		  unsigned int bg_layer)
{
	struct content_html_object *object;
	hlcache_handle_callback object_callback;
	hlcache_child_context child;
	nserror error;

	/* If we've already been aborted, don't bother attempting the fetch */
	if (c->aborted)
		return true;

	/* ColibriOS dynamic-DOM re-box: reuse an already-loaded object of the
	 * same URL from the previous generation instead of re-fetching, so a
	 * class/style toggle doesn't reload every image. The pool is only
	 * populated during a re-box, so normal page loads take the path below
	 * unchanged. */
	if (c->kos_object_pool != NULL) {
		struct content_html_object *prev = NULL;
		struct content_html_object *pool = c->kos_object_pool;

		while (pool != NULL) {
			nsurl *purl;
			bool done;

			/* An object whose fetch is still IN FLIGHT is
			 * reclaimed too -- active_counted is exactly "the
			 * callback is still owed", so its DONE will arrive in
			 * the box attached here, the same as if no re-box had
			 * happened. Matching only DONE turned paypal.com into
			 * a live-lock: two slow image fetches were parked by
			 * every re-box and refetched by the rebuilt tree
			 * (active +2 per pass), each arrival scheduled the
			 * next re-box, and a measurement flushed it
			 * synchronously -- REBOX every ~150ms with `active`
			 * climbing for ever, so the page never left READY.
			 * An errored object has been refunded
			 * (active_counted false) and deliberately falls
			 * through to a fresh fetch. */
			done = pool->content != NULL &&
				content_get_status(pool->content) ==
				CONTENT_STATUS_DONE;

			if (pool->content != NULL && pool->box == NULL &&
			    pool->node == NULL &&
			    pool->kind == kind &&
			    pool->bg_layer == bg_layer &&
			    (done || pool->active_counted) &&
			    (purl = pool->url) != NULL &&
			    nsurl_compare(purl, url, NSURL_WITH_FRAGMENT)) {
				/* unlink from pool */
				if (prev != NULL)
					prev->next = pool->next;
				else
					c->kos_object_pool = pool->next;
				/* re-attach to the fresh box + object list */
				pool->box = box;
				pool->next = c->object_list;
				c->object_list = pool;
				c->num_objects++;
				{ extern void nsk_log(const char *); char b[140];
				  snprintf(b, sizeof(b),
				    "OBJPOOL hit box=%p done=%d interim=%d "
				    "active=%d %.60s\n",
				    (void *) box, (int) done,
				    pool->interim != NULL ? 1 : 0,
				    (int) c->base.active,
				    nsurl_access(url)); nsk_log(b); }
				if (box != NULL && !done && pool->interim != NULL &&
				    kind == HTML_OBJECT_CONTENT) {
					/* Reclaimed mid-flight: the stand-in it was
					 * carrying keeps the box painted until its
					 * DONE arrives in the new box. */
					box->object = pool->interim;
				} else {
					html_object_release_interim(pool);
				}
				if (box != NULL && done) {
					html_object_done(box, pool->content,
							 pool->kind,
							 pool->bg_layer);

					/* Queue the event unconditionally. The box is
					 * claimed here, but its DOM node is not
					 * attached until box construction finishes, so
					 * "is this a NEW element?" cannot be answered
					 * yet -- box->node reads NULL for every hit
					 * (OBJPOOL load node=0x0 in the log). The
					 * delivery loop asks it instead, where the node
					 * is known, and drops a repeat to the same one.
					 */
					pool->load_event_fired = false;
					html_object_fire_load(c, pool,
					    content_get_http_code(
						pool->content) < 400);
				}
				return true;
			}
			prev = pool;
			pool = pool->next;
		}
	}

	child.charset = c->encoding;
	child.quirks = c->base.quirks;

	object = calloc(1, sizeof(struct content_html_object));
	if (object == NULL) {
		return false;
	}

	if (box == NULL) {
		object_callback = html_object_nobox_callback;
	} else {
		object_callback = html_object_callback;
	}

	object->parent = (struct content *) c;
	object->next = NULL;
	object->content = NULL;
	object->url = nsurl_ref(url);
	object->box = box;
	object->permitted_types = permitted_types;
	object->kind = kind;
	object->bg_layer = bg_layer;

	error = hlcache_handle_retrieve(url,
					HLCACHE_RETRIEVE_SNIFF_TYPE,
					content_get_url(&c->base),
					NULL,
					object_callback,
					object,
					&child,
					object->permitted_types,
					&object->content);
	if (error != NSERROR_OK) {
		nsurl_unref(object->url);
		free(object);
		return error != NSERROR_NOMEM;
	}

	/* add to content object list */
	object->next = c->object_list;
	c->object_list = object;

	c->num_objects++;
	if (box != NULL && html_object_kind_blocks(kind)) {
		object->active_counted = true;
		c->base.active++;
		NSLOG(netsurf, INFO, "%d fetches active", c->base.active);
	}

	{ extern void nsk_log(const char *); char b[160];
	  snprintf(b, sizeof(b),
	    "OBJFETCH new obj=%p box=%p hl=%p active=%d %.60s\n",
	    (void *) object, (void *) box, (void *) object->content,
	    (int) c->base.active, nsurl_access(url)); nsk_log(b); }

	return true;
}


/**
 * hlcache callback for an image that script owns and the box tree does not.
 *
 * There is no box to lay out, resize or repaint, so the only thing this has
 * to do is what the boxed callback does last: turn the outcome into a load or
 * error event at the element. It also stays out of the parent's `active`
 * tally deliberately -- a detached `new Image()` must not hold the page in
 * LOADING, and the tally is what the throbber and the "STUCK" diagnosis read.
 */
static nserror
html_object_script_callback(hlcache_handle *object,
			    const hlcache_event *event,
			    void *pw)
{
	struct content_html_object *o = pw;
	html_content *c;

	if (o == NULL || o->parent == NULL) {
		return NSERROR_OK;
	}
	c = (html_content *) o->parent;

	switch (event->type) {
	case CONTENT_MSG_DONE:
		{ extern void nsk_log(const char *); char b[100];
		  snprintf(b, sizeof(b),
		    "OBJSCRIPT done obj=%p code=%d ty=%d %dx%d\n",
		    (void *) o, (int) content_get_http_code(object),
		    (int) content_get_type(object),
		    content_get_width(object), content_get_height(object));
		  nsk_log(b); }
		if (content_get_http_code(object) >= 400) {
			hlcache_handle_release(object);
			o->content = NULL;
			html_object_fire_load(c, o, false);
			break;
		}
		/* Media fetched for a box-less <audio>/<video> (the
		 * HTMLMediaElement binding's fetch): the element is what the
		 * readiness run, `ended` and a deferred play() are addressed
		 * to, exactly as for a boxed one above. */
		html_object_media_attrs(o->node, object);
		html_object_fire_load(c, o, true);
		break;

	case CONTENT_MSG_READY:
		/* Sound opened before its fetch is done (image/video.c):
		 * the element gets its decoder now, and with it the
		 * readiness run and any play() it has been waiting on. The
		 * load event stays with DONE. */
		html_object_media_attrs(o->node, object);
		break;

	case CONTENT_MSG_ERROR:
		{ extern void nsk_log(const char *); char b[64];
		  snprintf(b, sizeof(b), "OBJSCRIPT error obj=%p\n",
		    (void *) o); nsk_log(b); }
		hlcache_handle_release(object);
		o->content = NULL;
		html_object_fire_load(c, o, false);
		break;

	default:
		break;
	}

	return NSERROR_OK;
}


/* exported interface documented in html/object.h */
bool
html_fetch_object_for_node(html_content *c,
			   nsurl *url,
			   struct dom_node *node,
			   content_type permitted_types)
{
	struct content_html_object *object;
	hlcache_child_context child;
	nserror error;

	if (c->aborted || node == NULL) {
		return true;
	}

	child.charset = c->encoding;
	child.quirks = c->base.quirks;

	object = calloc(1, sizeof(struct content_html_object));
	if (object == NULL) {
		return false;
	}

	object->parent = (struct content *) c;
	object->next = NULL;
	object->content = NULL;
	object->url = nsurl_ref(url);
	object->box = NULL;
	object->node = dom_node_ref(node);
	object->permitted_types = permitted_types;
	object->kind = HTML_OBJECT_CONTENT;
	object->bg_layer = 0;

	error = hlcache_handle_retrieve(url,
					HLCACHE_RETRIEVE_SNIFF_TYPE,
					content_get_url(&c->base),
					NULL,
					html_object_script_callback,
					object,
					&child,
					object->permitted_types,
					&object->content);
	if (error != NSERROR_OK) {
		dom_node_unref(object->node);
		nsurl_unref(object->url);
		free(object);
		return error != NSERROR_NOMEM;
	}

	object->next = c->object_list;
	c->object_list = object;
	c->num_objects++;

	{ extern void nsk_log(const char *); char b[160];
	  snprintf(b, sizeof(b),
	    "OBJSCRIPT new obj=%p node=%p hl=%p len=%u %.40s\n",
	    (void *) object, (void *) node, (void *) object->content,
	    (unsigned) strlen(nsurl_access(url)),
	    nsurl_access(url)); nsk_log(b); }

	return true;
}


/* exported interface documented in html/object.h */
void
html_object_abandon_script_fetch(html_content *c,
				 struct dom_node *node,
				 nsurl *url)
{
	struct content_html_object *o;

	if (c == NULL || node == NULL || url == NULL) {
		return;
	}

	for (o = c->object_list; o != NULL; o = o->next) {
		struct hlcache_handle *h;

		/* Only the entries html_fetch_object_for_node() made: those
		 * carry the element instead of a box. */
		if (o->node != node || o->box != NULL ||
		    o->kind != HTML_OBJECT_CONTENT) {
			continue;
		}

		/* The selection agreed with the assignment. One URL, one
		 * llcache object, nothing on the wire twice. */
		if (o->url != NULL &&
		    nsurl_compare(o->url, url, NSURL_WITH_FRAGMENT)) {
			continue;
		}

		{ extern void nsk_log(const char *); char b[220];
		  snprintf(b, sizeof(b),
		    "IMGSUPERSEDE node=%p was=%.90s now=%.90s\n",
		    (void *) node,
		    o->url != NULL ? nsurl_access(o->url) : "-",
		    nsurl_access(url)); nsk_log(b); }

		h = o->content;
		o->content = NULL;

		if (h != NULL) {
			/* The abort can deliver CONTENT_MSG_ERROR straight
			 * back into html_object_script_callback, which
			 * releases the handle itself and fires `error` at the
			 * element -- a second release of h, and a broken-image
			 * event at an <img> that is about to be given a real
			 * picture. Take this entry off the handle first; the
			 * callback's own o == NULL guard then makes the
			 * re-entry a no-op. */
			hlcache_handle_replace_callback(h,
					html_object_script_callback, NULL);
			hlcache_handle_abort(h);
			hlcache_handle_release(h);
		}

		/* The element is in the document now, and the object
		 * box_image() is about to make for it owes it the load
		 * event. This entry owes nothing and has nobody to notify. */
		o->load_event_pending = false;
		o->load_event_fired = true;
		dom_node_unref(o->node);
		o->node = NULL;
	}
}


/* exported interface documented in html/object.h */
bool
html_fetch_object(html_content *c,
		  nsurl *url,
		  struct box *box,
		  content_type permitted_types,
		  enum html_object_kind kind)
{
	return html_fetch_object_i(c, url, box, permitted_types, kind, 0);
}


/* exported interface documented in html/object.h */
bool
html_fetch_object_bg_layer(html_content *c,
		  nsurl *url,
		  struct box *box,
		  content_type permitted_types,
		  unsigned int bg_layer)
{
	return html_fetch_object_i(c, url, box, permitted_types,
			HTML_OBJECT_BACKGROUND_LAYER, bg_layer);
}


/* exported interface documented in html/object.h */
bool
html_object_reuse_background(html_content *c,
		nsurl *url,
		struct box *box,
		enum html_object_kind kind,
		unsigned int bg_layer)
{
	struct content_html_object *o;

	/* A fetch of this box's PREVIOUS image that is still in flight would
	 * land after the swap and put that image back: hover in and out
	 * before a.png arrives, and its DONE overwrote b.png. Park it -- a
	 * parked object (box NULL) settles in html_object_callback's own
	 * branch and never touches a box. */
	for (o = c->object_list; o != NULL; o = o->next) {
		if (o->box == box && o->kind == kind &&
		    (kind != HTML_OBJECT_BACKGROUND_LAYER ||
		     o->bg_layer == bg_layer) &&
		    o->url != NULL &&
		    nsurl_compare(o->url, url, NSURL_COMPLETE) == false &&
		    (o->content == NULL ||
		     content_get_status(o->content) != CONTENT_STATUS_DONE)) {
			o->box = NULL;
		}
	}

	for (o = c->object_list; o != NULL; o = o->next) {
		if (o->box != box || o->kind != kind ||
		    (kind == HTML_OBJECT_BACKGROUND_LAYER &&
		     o->bg_layer != bg_layer) ||
		    o->url == NULL ||
		    nsurl_compare(o->url, url, NSURL_COMPLETE) == false) {
			continue;
		}
		if (o->content != NULL &&
		    content_get_status(o->content) == CONTENT_STATUS_DONE) {
			html_object_done(box, o->content, kind, bg_layer);
		}
		/* Still loading: its DONE lands on this box anyway. */
		return true;
	}

	return false;
}


/* ---- stand-in image across a re-box ----------------------------------- */

/* exported interface documented in html/object.h */
void html_object_release_interim(struct content_html_object *o)
{
	if (o->interim != NULL) {
		hlcache_handle_release(o->interim);
		o->interim = NULL;
	}
}

/* exported interface documented in html/object.h */
void html_object_forget_stale_node(struct content_html_object *o)
{
	if (o->stale_node != NULL) {
		dom_node_unref(o->stale_node);
		o->stale_node = NULL;
	}
}

/* The fetch failed: the stand-in must not outlive it on the box. */
static void html_object_drop_interim_box(struct content_html_object *o,
					 struct box *box)
{
	if (box != NULL && o->interim != NULL && box->object == o->interim)
		box->object = NULL;
	html_object_release_interim(o);
}

/* exported interface documented in html/object.h */
void html_object_adopt_interim(html_content *c, struct box *box,
			       struct dom_node *node)
{
	struct content_html_object *o;
	struct content_html_object **pp;

	if (box == NULL || node == NULL || box->object != NULL)
		return;

	/* The entry html_fetch_object() just made for this box. */
	for (o = c->object_list; o != NULL; o = o->next) {
		if (o->box == box && o->kind == HTML_OBJECT_CONTENT)
			break;
	}
	if (o == NULL || o->content == NULL || o->interim != NULL ||
	    content_get_status(o->content) == CONTENT_STATUS_DONE)
		return;

	for (pp = &c->kos_object_pool; *pp != NULL; pp = &(*pp)->next) {
		struct content_html_object *p = *pp;

		bool done;

		if (p->stale_node != node || p->box != NULL ||
		    p->node != NULL || p->kind != HTML_OBJECT_CONTENT)
			continue;

		done = p->content != NULL && p->active_counted == false &&
			content_get_status(p->content) == CONTENT_STATUS_DONE;

		if (done) {
			/* Move the picture over. The handle's callback still
			 * points at p, which is about to be freed: re-point it
			 * at o, which ignores the stand-in's events
			 * (html_object_callback). */
			*pp = p->next;
			o->interim = p->content;
			p->content = NULL;
			html_object_release_interim(p);
			html_object_forget_stale_node(p);
			if (p->load_event_node != NULL) {
				dom_node_unref(p->load_event_node);
				p->load_event_node = NULL;
			}
			if (p->url != NULL)
				nsurl_unref(p->url);
			free(p);
		} else if (p->interim != NULL) {
			/* Still in flight -- the element was rebuilt again
			 * before its previous fetch landed. Its own stand-in is
			 * the last picture that did; take that over and leave p
			 * in the pool to finish (a pool hit may still claim it,
			 * and its DONE keeps the accounting straight). */
			o->interim = p->interim;
			p->interim = NULL;
		} else {
			continue;
		}
		hlcache_handle_replace_callback(o->interim, html_object_callback,
						o);
		box->object = o->interim;

		{ extern void nsk_log(const char *); static int budget = 3000;
		  if (budget > 0) { budget--; char b[96];
			snprintf(b, sizeof(b), "OBJINTERIM box=%p obj=%p %s\n",
				 (void *) box, (void *) o,
				 done ? "done" : "inflight");
			nsk_log(b); } }
		return;
	}
}
