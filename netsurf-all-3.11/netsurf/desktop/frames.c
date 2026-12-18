/*
 * Copyright 2006 Richard Wilson <info@tinct.net>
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

/** \file
 * Frame and frameset creation and manipulation (implementation).
 */

#include <assert.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <math.h>

#include "utils/log.h"
#include "utils/utils.h"
#include "utils/nsurl.h"
#include "netsurf/content.h"
#include "content/content.h"
#include "content/hlcache.h"
#include "html/html.h"
#include "html/box.h"
#include "html/box_inspect.h"

#include "desktop/browser_private.h"
#include "desktop/frames.h"
#include "desktop/scrollbar.h"

/** maximum frame resize margin */
#define FRAME_RESIZE 6

static bool browser_window_resolve_frame_dimension(struct browser_window *bw,
		struct browser_window *sibling, int x, int y, bool width,
		bool height);


/**
 * Callback for (i)frame scrollbars.
 */
void browser_window_scroll_callback(void *client_data,
		struct scrollbar_msg_data *scrollbar_data)
{
	struct browser_window *bw = client_data;

	switch(scrollbar_data->msg) {
	case SCROLLBAR_MSG_MOVED:
		if (bw->browser_window_type == BROWSER_WINDOW_IFRAME) {
			/* Through the guarded entry point, not straight into
			 * html_redraw_a_box(): an iframe whose box has been
			 * freed by an unfinished re-box still owns its
			 * scrollbars, and scrollbar_set_extents() reports
			 * MOVED as soon as it clamps the offset. That handed
			 * box_coords() a NULL box, which on ColibriOS does
			 * not fault -- address 0 is the MENUET02 header, so
			 * the walk read `type` as 'MENU' and climbed to a
			 * `parent` invented out of the header -- and died one
			 * level up in scrollbar_get_offset(). youtube.com's
			 * watch page, once fixed boxes started getting a real
			 * height and its iframes real scrollbars. */
			browser_window_invalidate_iframe(bw);
		} else {
			struct rect rect;

			rect.x0 = scrollbar_get_offset(bw->scroll_x);
			rect.y0 = scrollbar_get_offset(bw->scroll_y);
			rect.x1 = rect.x0 + bw->width;
			rect.y1 = rect.y0 + bw->height;

			browser_window_invalidate_rect(bw, &rect);
		}
		break;
	case SCROLLBAR_MSG_SCROLL_START:
	{
		struct rect rect = {
			.x0 = scrollbar_data->x0,
			.y0 = scrollbar_data->y0,
			.x1 = scrollbar_data->x1,
			.y1 = scrollbar_data->y1
		};

		if (scrollbar_is_horizontal(scrollbar_data->scrollbar))
			browser_window_set_drag_type(bw, DRAGGING_SCR_X, &rect);
		else
			browser_window_set_drag_type(bw, DRAGGING_SCR_Y, &rect);
	}
		break;
	case SCROLLBAR_MSG_SCROLL_FINISHED:
		browser_window_set_drag_type(bw, DRAGGING_NONE, NULL);

		browser_window_set_pointer(bw, BROWSER_POINTER_DEFAULT);
		break;
	}
}

/* exported interface, documented in browser.h */
void browser_window_handle_scrollbars(struct browser_window *bw)
{
	struct hlcache_handle *h = bw->current_content;
	bool scroll_x;
	bool scroll_y;
	bool changed;
	int c_width = 0;
	int c_height = 0;
	/* Re-entrancy/oscillation guard for the re-layout at the end. */
	static int relayout_depth = 0;

	assert(!bw->window); /* Core-handled windows only */

	if (h != NULL) {
		c_width  = content_get_width(h);
		c_height = content_get_height(h);
	}

	if (bw->scrolling == BW_SCROLLING_YES) {
		scroll_x = true;
		scroll_y = true;
	} else if (bw->scrolling == BW_SCROLLING_AUTO &&
			bw->current_content) {
		int bw_width = bw->width;
		int bw_height = bw->height;

		/* subtract existing scrollbar width */
		bw_width -= bw->scroll_y ? SCROLLBAR_WIDTH : 0;
		bw_height -= bw->scroll_x ? SCROLLBAR_WIDTH : 0;

		scroll_y = (c_height > bw_height) ? true : false;
		scroll_x = (c_width > bw_width) ? true : false;
	} else {
		/* No scrollbars */
		scroll_x = false;
		scroll_y = false;
	}

	changed = (scroll_x != (bw->scroll_x != NULL)) ||
		  (scroll_y != (bw->scroll_y != NULL));

	if (changed) {
		extern void nsk_log(const char *);
		char b[192];

		snprintf(b, sizeof b,
			 "BWSCRL bw=%p type=%d bw_wh=%dx%d content_wh=%dx%d "
			 "x:%d->%d y:%d->%d\n",
			 (void *) bw, (int) bw->browser_window_type,
			 bw->width, bw->height, c_width, c_height,
			 (int) (bw->scroll_x != NULL), (int) scroll_x,
			 (int) (bw->scroll_y != NULL), (int) scroll_y);
		nsk_log(b);
	}

	if (!scroll_x && bw->scroll_x != NULL) {
		scrollbar_destroy(bw->scroll_x);
		bw->scroll_x = NULL;
	}

	if (!scroll_y && bw->scroll_y != NULL) {
		scrollbar_destroy(bw->scroll_y);
		bw->scroll_y = NULL;
	}

	if (scroll_y) {
		int length = bw->height;
		int visible = bw->height - (scroll_x ? SCROLLBAR_WIDTH : 0);

		if (bw->scroll_y == NULL) {
			/* create vertical scrollbar */
			if (scrollbar_create(false, length, c_height, visible,
					     bw, browser_window_scroll_callback,
					     &(bw->scroll_y)) != NSERROR_OK) {
				return;
			}
		} else {
			/* update vertical scrollbar */
			scrollbar_set_extents(bw->scroll_y, length,
					visible, c_height);
		}
	}

	if (scroll_x) {
		int length = bw->width - (scroll_y ? SCROLLBAR_WIDTH : 0);
		int visible = length;

		if (bw->scroll_x == NULL) {
			/* create horizontal scrollbar */
			if (scrollbar_create(true, length, c_width, visible,
					     bw, browser_window_scroll_callback,
					     &(bw->scroll_x)) != NSERROR_OK) {
				return;
			}
		} else {
			/* update horizontal scrollbar */
			scrollbar_set_extents(bw->scroll_x, length,
					visible, c_width);
		}
	}

	if (scroll_x && scroll_y)
		scrollbar_make_pair(bw->scroll_x, bw->scroll_y);

	/* The viewport a core-managed window lays its content out in is
	 * bw->width/height MINUS whatever scrollbars existed when
	 * browser_window_reformat() ran -- and this is the only place that set
	 * ever changes. Changing it here and leaving the content alone leaves
	 * a layout sized for the old set: the frame's own document keeps a
	 * 16px strip reserved for a bar that is no longer there (or overflows
	 * one that now is), and nothing corrects it until the PARENT lays out
	 * again for some unrelated reason.
	 *
	 * bbc.com's consent dialog is the case. Sourcepoint's fixed,
	 * full-viewport iframe measures 997x637, its document was laid out at
	 * 981x621 for a pair of scrollbars this function then dropped, and the
	 * dialog's veil -- `width:100%; height:100%` -- stopped 16px short of
	 * the frame down the right and along the bottom, leaving an undimmed
	 * white band. Scrolling the page fixed it, because that is what
	 * finally re-laid the parent out.
	 *
	 * So re-run the layout at the size the new set implies. The second
	 * pass may flip the set once more (a frame that only overflows once a
	 * bar takes its 16px) and the reformat broadcasts back into here, so
	 * bound the whole thing to one nested pass -- CSS 2.1 does not define
	 * a convergent answer for that case either, and a stable 16px strip
	 * beats a redraw loop. */
	if (changed && bw->current_content != NULL && relayout_depth == 0 &&
	    (content_get_status(bw->current_content) == CONTENT_STATUS_READY ||
	     content_get_status(bw->current_content) == CONTENT_STATUS_DONE) &&
	    bw->width > 0 && bw->height > 0) {
		relayout_depth++;
		browser_window_reformat(bw, true, bw->width, bw->height);
		relayout_depth--;
	}
}

/* exported function documented in desktop/frames.h */
nserror browser_window_invalidate_iframe(struct browser_window *bw)
{
	/* A frame nothing paints -- display:none, visibility:hidden, or one
	 * whose box has been freed by a re-box that has not finished -- has
	 * nowhere on screen to invalidate. It still fetches and still runs
	 * scripts, so this is a normal state, not an error. */
	if (bw->box == NULL || bw->parent == NULL ||
	    bw->parent->current_content == NULL) {
		return NSERROR_OK;
	}

	html_redraw_a_box(bw->parent->current_content, bw->box);
	return NSERROR_OK;
}

/**
 * Build one iframe window from its descriptor.
 *
 * The window is heap-allocated on its own so that it can outlive a change to
 * the set of iframes: see the note on browser_window::iframes.
 *
 * \param bw  The parent browser window.
 * \param cur The descriptor the window is being made for.
 * \return the new window, or NULL on allocation failure.
 */
static struct browser_window *
browser_window_iframe_create_one(struct browser_window *bw,
				 struct content_html_iframe *cur)
{
	struct browser_window *window;

	window = calloc(1, sizeof(*window));
	if (window == NULL) {
		return NULL;
	}

	/* Initialise common parts */
	browser_window_initialise_common(BW_CREATE_NONE, window, NULL);

	/* window characteristics */
	window->browser_window_type = BROWSER_WINDOW_IFRAME;
	window->scrolling = cur->scrolling;
	window->border = cur->border;
	window->border_colour = cur->border_colour;
	window->no_resize = true;
	window->margin_width = cur->margin_width;
	window->margin_height = cur->margin_height;
	window->scale = bw->scale;
	if (cur->name != NULL) {
		window->name = strdup(cur->name);
		if (window->name == NULL) {
			free(window);
			return NULL;
		}
	}

	window->parent = bw;

	return window;
}


/**
 * Point an iframe window at its box in the current tree and take its geometry.
 *
 * Every re-box hands out fresh boxes, so this runs for surviving windows as
 * well as new ones. A descriptor with no box -- `display: none`, or simply
 * not laid out yet -- is the ordinary case for
 * a frame that exists only to run script: the window keeps its browsing
 * context and its zero size, and nothing plots it.
 */
static void
browser_window_iframe_link_box(struct browser_window *window,
			       struct content_html_iframe *cur)
{
	struct rect rect;

	if (window == NULL) {
		return;
	}

	if (window->box != cur->box) {
		if (window->box != NULL && window->box->iframe == window) {
			window->box->iframe = NULL;
		}
		window->box = cur->box;
		if (cur->box != NULL) {
			cur->box->iframe = window;
		}
	}

	if (window->box == NULL) {
		browser_window_set_position(window, 0, 0);
		browser_window_set_dimensions(window, 0, 0);
		return;
	}

	/* A box the layout has not reached yet has no geometry to give: its
	 * width is still box_create()'s UNKNOWN_WIDTH (INT_MAX), and
	 * box_bounds() would hand that on as a real number. Treat it as the
	 * no-box case above and leave the window at the size it already has
	 * -- 0x0 for a new one -- until a layout supplies a real one.
	 *
	 * box_construct.c severs the link for a box it abandons, so the usual
	 * reason to be here is timing: browser_window_sync_iframes() also runs
	 * on demand from script (contentWindow, window.length), which can fall
	 * between a re-box and the layout that measures it. Sizing the frame
	 * INT_MAX there was not a transient either -- browser_window_set_
	 * dimensions() only reformats on a CHANGE, so the bogus size stuck. */
	if (window->box->width == UNKNOWN_WIDTH) {
		return;
	}

	box_bounds(window->box, &rect);

	browser_window_set_position(window, rect.x0, rect.y0);
	browser_window_set_dimensions(window, rect.x1 - rect.x0,
			rect.y1 - rect.y0);
}


/* exported interface documented in desktop/frames.h */
void browser_window_iframe_forget_box(struct browser_window *bw,
				      struct box *box)
{
	if (bw == NULL || box == NULL || bw->box != box) {
		return;
	}

	bw->box = NULL;
}


/**
 * Sever every descriptor of \a bw's documents that names \a window.
 *
 * The claim test in browser_window_sync_iframes() only consults ONE of the
 * parent's documents -- current_content when there is one, loading_content
 * otherwise -- but windows are made against whichever of the two was the
 * authority at the time. A parent whose current_content arrives after its
 * frames were built against the loading one therefore destroys windows that
 * the OTHER document's descriptors still point at, and those descriptors
 * outlive the window: an html_content survives in the cache, and a script
 * holding a node of it reads contentWindow, which walks straight into freed
 * memory. That is nike.com's fault (2026-09-07): browser_window 0x3631280,
 * struck from the handle table at `BWID forget id=8`, read back as
 * bw->current_content = 6a130000 and page-faulted in
 * hlcache_handle_get_content.
 *
 * Both documents, then, every time a window goes.
 */
static void
browser_window_iframe_forget_window(struct browser_window *bw,
				    struct browser_window *window)
{
	struct hlcache_handle *pages[2];
	int i;

	if (bw == NULL || window == NULL) {
		return;
	}

	pages[0] = bw->current_content;
	pages[1] = bw->loading_content;

	for (i = 0; i < 2; i++) {
		struct content_html_iframe *cur;

		if (pages[i] == NULL ||
		    content_get_type(pages[i]) != CONTENT_HTML) {
			continue;
		}
		for (cur = html_get_iframe(pages[i]); cur != NULL;
		     cur = cur->next) {
			if (cur->window == window) {
				cur->window = NULL;
				if (cur->loaded_url != NULL) {
					nsurl_unref(cur->loaded_url);
					cur->loaded_url = NULL;
				}
			}
		}
	}
}


/**
 * Tear one iframe window down, box link included.
 *
 * \return true if the window was still loading, so the caller owes the root
 *         a browser_window_settle_throbber() once its iframes array no
 *         longer names this window.
 */
static bool browser_window_iframe_destroy_one(struct browser_window *window)
{
	bool throbbing;

	if (window == NULL) {
		return false;
	}

	browser_window_iframe_forget_window(window->parent, window);

	if (window->box != NULL) {
		if (window->box->iframe == window) {
			window->box->iframe = NULL;
		}
		window->box = NULL;
	}

	throbbing = window->throbbing;

	browser_window_destroy_internal(window);
	free(window);

	return throbbing;
}


#ifdef _KOLIBRIOS
extern void nsk_log(const char *);

/**
 * Hold back a Cloudflare Turnstile challenge nested two frames deep.
 *
 * Its VM is ~60 s of obfuscated JS on the guest, run in the page worker,
 * so the whole tab freezes -- osnews.com did, for a ko-fi donation widget
 * in its sidebar (2026-10-03), and Turnstile then timed out and retried.
 * A challenge inside a third-party frame only guards that frame's form, so
 * it waits for the reader to touch the frame (sticky activation, set in
 * browser_window_mouse_click_internal() / browser_window_key_press()).
 * A challenge on the site itself (the page's own frame) is never held.
 */
static bool browser_window_iframe_defer(struct browser_window *bw, nsurl *url)
{
	lwc_string *host, *path;
	bool hit = false;

	if (bw->browser_window_type != BROWSER_WINDOW_IFRAME ||
	    bw->nsk_activated) {
		return false;
	}
	host = nsurl_get_component(url, NSURL_HOST);
	path = nsurl_get_component(url, NSURL_PATH);
	if (host != NULL && path != NULL &&
	    lwc_string_length(host) == 25 &&
	    strncasecmp(lwc_string_data(host), "challenges.cloudflare.com",
			25) == 0 &&
	    strncmp(lwc_string_data(path), "/cdn-cgi/challenge-platform/",
		    28) == 0) {
		hit = true;
	}
	if (host != NULL) {
		lwc_string_unref(host);
	}
	if (path != NULL) {
		lwc_string_unref(path);
	}
	return hit;
}

/* What a held-back challenge frame shows meanwhile. */
static nsurl *browser_window_iframe_parked_url(void)
{
	static nsurl *url;

	if (url == NULL) {
		nsurl_create("data:text/html;charset=utf-8,"
			     "%3Cbody%20style%3D%22margin%3A4px%3B"
			     "font%3A12px%20sans-serif%3Bcolor%3A%23777%22%3E"
			     "Cloudflare%20check%20starts%20when%20you%20"
			     "use%20this%20form%3C%2Fbody%3E", &url);
	}
	return url;
}
#endif

/**
 * Point a descriptor's window at the URL the descriptor now carries.
 *
 * \return true if a navigation was started.
 */
static bool
browser_window_iframe_navigate(struct browser_window *bw,
			       struct hlcache_handle *page,
			       struct content_html_iframe *cur)
{
	/* The referer and parent are the page the descriptor belongs to --
	 * handed in, because browser_window_sync_iframes() answers for the
	 * document loading behind the displayed one as well as for the
	 * displayed one, and the two have different URLs. */
	if (cur->window == NULL || cur->url == NULL || page == NULL) {
		return false;
	}

	/* Already there, or already on the way there. */
	if (cur->loaded_url != NULL &&
	    nsurl_compare(cur->loaded_url, cur->url, NSURL_COMPLETE)) {
		return false;
	}

#ifdef _KOLIBRIOS
	if (browser_window_iframe_defer(bw, cur->url)) {
		nsurl *parked = browser_window_iframe_parked_url();

		bw->nsk_ts_parked = true;
		if (parked == NULL || (cur->loaded_url != NULL &&
		    nsurl_compare(cur->loaded_url, parked, NSURL_COMPLETE))) {
			return false;
		}
		{
			char b[300];

			snprintf(b, sizeof(b), "TSPARK %.260s\n",
				 nsurl_access(cur->url));
			nsk_log(b);
		}
		if (cur->loaded_url != NULL) {
			nsurl_unref(cur->loaded_url);
		}
		cur->loaded_url = nsurl_ref(parked);
		browser_window_navigate(cur->window, parked, NULL,
					BW_NAVIGATE_UNVERIFIABLE,
					NULL, NULL, page);
		return true;
	}
#endif

	if (cur->loaded_url != NULL) {
		nsurl_unref(cur->loaded_url);
	}
	cur->loaded_url = nsurl_ref(cur->url);

	browser_window_navigate(cur->window,
			cur->url,
			hlcache_handle_get_url(page),
			BW_NAVIGATE_UNVERIFIABLE,
			NULL,
			NULL,
			page);

	return true;
}


/* exported function documented in desktop/frames.h */
nserror browser_window_create_iframes(struct browser_window *bw)
{
	/* Nothing distinguishes the first build from any later one now that
	 * the descriptors are made when the elements enter the document
	 * rather than when boxes are built for them. */
	return browser_window_sync_iframes(bw);
}


/* exported function documented in desktop/frames.h */
void browser_window_recalculate_iframes(struct browser_window *bw)
{
	struct browser_window *window;
	int index;

	for (index = 0; index < bw->iframe_count; index++) {
		window = bw->iframes[index];

		if (window != NULL) {
			browser_window_handle_scrollbars(window);
		}
	}
}


/* exported function documented in desktop/frames.h */
nserror browser_window_destroy_iframes(struct browser_window *bw)
{
	int i;

	/* Sever the descriptors' back-pointers before the windows go. The
	 * content outlives them -- it may be cached and shown again -- and a
	 * descriptor still holding a freed window would hand it straight back
	 * out to the next postMessage or contentWindow access. */
	{
		struct hlcache_handle *pages[2];
		int pi;

		pages[0] = bw->current_content;
		pages[1] = bw->loading_content;

		for (pi = 0; pi < 2; pi++) {
			struct content_html_iframe *cur;

			if (pages[pi] == NULL ||
			    content_get_type(pages[pi]) != CONTENT_HTML) {
				continue;
			}
			for (cur = html_get_iframe(pages[pi]); cur != NULL;
			     cur = cur->next) {
				cur->window = NULL;
				if (cur->loaded_url != NULL) {
					nsurl_unref(cur->loaded_url);
					cur->loaded_url = NULL;
				}
			}
		}
	}

	if (bw->iframes != NULL) {
		bool throbbing = false;

		for (i = 0; i < bw->iframe_count; i++) {
			throbbing |= browser_window_iframe_destroy_one(
					bw->iframes[i]);
		}
		free(bw->iframes);
		bw->iframes = NULL;
		bw->iframe_count = 0;

		/* Only worth asking once the array is gone -- and only when
		 * this window survives the call; when it is itself being
		 * destroyed the root is mid-teardown and has no throbber
		 * left to settle. */
		if (throbbing && bw->current_content != NULL) {
			browser_window_settle_throbber(bw);
		}
	}
	return NSERROR_OK;
}


/* exported function documented in desktop/frames.h */
nserror browser_window_sync_iframes(struct browser_window *bw)
{
	/* The documents whose <iframe> descriptors this window answers for.
	 *
	 * pages[0] is the authority: the displayed content, or -- while
	 * nothing is displayed -- the loading one (a document that is still
	 * LOADING has its descriptors too, made as the elements enter the
	 * DOM, and a script running during that parse is entitled to a
	 * browsing context for a frame it just appended; dailymotion.com's
	 * player document builds its IMA frame that way).
	 *
	 * pages[1] is the document loading BEHIND a displayed one, and it
	 * gets browsing contexts on the same grounds. It used to be ignored
	 * while a content was displayed, and stackoverflow.com's Cloudflare
	 * challenge (2026-09-10) is what that cost: the challenge page was
	 * loading_content with discord.com still in current_content when the
	 * orchestrator script appended a hidden frame to borrow pristine
	 * natives from and read contentWindow. The sync consulted discord's
	 * descriptors, made a window for one of THOSE, and the getter came
	 * back `no-window-after-sync` -- twice. The script's
	 * Function.prototype.toString read then failed, `eE is not a
	 * function` took the whole timer down, and "Performing security
	 * verification" spun for ever.
	 *
	 * Both lists claim windows, so a reformat of the displayed page
	 * cannot destroy what the loading one has just built, and the READY
	 * switch finds the new document's frames already there. Only the
	 * authority's frames are linked to boxes: the other document has no
	 * layout on screen, and its windows stay 0x0 until it is shown. */
	struct hlcache_handle *pages[2];
	struct content_html_iframe *cur;
	struct browser_window **windows;
	int count = 0;
	int index;
	int old;
	int i;

	pages[0] = (bw->current_content != NULL) ?
		bw->current_content : bw->loading_content;
	pages[1] = (bw->current_content != NULL) ? bw->loading_content : NULL;

	if (pages[0] == NULL || content_get_type(pages[0]) != CONTENT_HTML) {
		if (bw->iframe_count != 0) {
			return browser_window_destroy_iframes(bw);
		}
		return NSERROR_OK;
	}
	if (pages[1] != NULL && content_get_type(pages[1]) != CONTENT_HTML) {
		pages[1] = NULL;
	}

	/* A re-box in flight has cleared every descriptor's box pointer, and
	 * box_iframe() only refills them as the walk reaches each <iframe>.
	 * Taking geometry now would collapse frames that simply have not been
	 * laid out yet. So during a conversion no geometry is touched:
	 * html_kos_reconvert_done() reformats, and that reformat brings us
	 * straight back. Windows are still MADE: a frame a script appends and
	 * reads in one task needs one now, not after the conversion --
	 * rutracker's Cloudflare orchestrator did exactly that mid-parse, got
	 * the stand-in, and threw (`IFRAMEWHY no-window-after-sync`). */
	bool converting = html_box_conversion_active(pages[0]);

	/* Elements that have left the document lose their browsing context;
	 * the windows they were holding fall out as orphans below. */
	for (i = 0; i < 2; i++) {
		if (pages[i] == NULL) {
			continue;
		}
		html_iframes_prune(pages[i]);
		for (cur = html_get_iframe(pages[i]); cur != NULL;
		     cur = cur->next) {
			count++;
		}
	}

	/* Destroy any window no descriptor is claiming any more. The
	 * descriptor owns the back-pointer, so this needs no URL matching:
	 * an <iframe> that is still in the document keeps exactly the window
	 * it had, whatever the box tree did in between. */
	{
		bool throbbing = false;

		for (old = 0; old < bw->iframe_count; old++) {
			struct browser_window *window = bw->iframes[old];
			bool claimed = false;

			if (window == NULL) {
				continue;
			}
			for (i = 0; i < 2 && claimed == false; i++) {
				if (pages[i] == NULL) {
					continue;
				}
				for (cur = html_get_iframe(pages[i]);
				     cur != NULL; cur = cur->next) {
					if (cur->window == window) {
						claimed = true;
						break;
					}
				}
			}
			if (claimed == false) {
				throbbing |=
					browser_window_iframe_destroy_one(
						window);
				bw->iframes[old] = NULL;
			}
		}

		/* An <iframe> dropped mid-fetch takes its share of the
		 * throbber with it: notebookcheck.com re-boxes while its
		 * forum frame is still loading, so the spinner ran for ever
		 * once the page stopped navigating away by itself. */
		if (throbbing) {
			browser_window_settle_throbber(bw);
		}
	}

	if (count == 0) {
		free(bw->iframes);
		bw->iframes = NULL;
		bw->iframe_count = 0;
		return NSERROR_OK;
	}

	windows = calloc(count, sizeof(*windows));
	if (windows == NULL) {
		return NSERROR_NOMEM;
	}

	/* Build the new array in document order -- the displayed document's
	 * frames first -- making a window for any descriptor that has yet to
	 * be given one. A surviving window keeps its address, which is what
	 * makes this safe: its content callbacks, its scrollbars and its
	 * children all hold that pointer. */
	index = 0;
	for (i = 0; i < 2; i++) {
		if (pages[i] == NULL) {
			continue;
		}
		for (cur = html_get_iframe(pages[i]); cur != NULL;
		     cur = cur->next, index++) {
			if (cur->window == NULL) {
				cur->window = browser_window_iframe_create_one(
						bw, cur);
			} else {
				/* The name is only read at creation, but
				 * script sets it whenever it likes -- and a
				 * frame that exists to be a form's target is
				 * usually named after it is in the tree. A
				 * stale name here means the target lookup
				 * misses and the submission lands in the
				 * whole tab. */
				const char *had = cur->window->name;
				const char *now = cur->name;

				if ((had == NULL) != (now == NULL) ||
				    (had != NULL && strcmp(had, now) != 0)) {
					free(cur->window->name);
					cur->window->name = (now != NULL) ?
						strdup(now) : NULL;
				}
			}
			windows[index] = cur->window;
			if (i == 0 && !converting) {
				browser_window_iframe_link_box(cur->window,
							       cur);
			}
		}
	}

	free(bw->iframes);
	bw->iframes = windows;
	bw->iframe_count = count;

	if (!converting) {
		browser_window_update_extent(bw);
		browser_window_recalculate_iframes(bw);
	}

	/* Navigate last, and only where the descriptor's URL has moved away
	 * from what the window was last pointed at: a script handler is free
	 * to mutate the DOM, and the array above must be consistent before
	 * any of that can run. */
	for (i = 0; i < 2; i++) {
		if (pages[i] == NULL) {
			continue;
		}
		for (cur = html_get_iframe(pages[i]); cur != NULL;
		     cur = cur->next) {
			browser_window_iframe_navigate(bw, pages[i], cur);
		}
	}

	return NSERROR_OK;
}


/* exported function documented in desktop/frames.h */
void browser_window_iframes_drop_page(struct browser_window *bw,
				      struct hlcache_handle *page)
{
	struct content_html_iframe *cur;
	bool throbbing = false;
	int i;

	if (bw == NULL || page == NULL ||
	    content_get_type(page) != CONTENT_HTML) {
		return;
	}

	for (cur = html_get_iframe(page); cur != NULL; cur = cur->next) {
		struct browser_window *window = cur->window;

		if (window == NULL) {
			continue;
		}
		for (i = 0; i < bw->iframe_count; i++) {
			if (bw->iframes[i] == window) {
				bw->iframes[i] = NULL;
			}
		}
		/* browser_window_iframe_destroy_one() severs the descriptors
		 * of the window's current and loading documents; this page
		 * is one of them at every call site, but sever by hand so
		 * the order there does not matter. */
		throbbing |= browser_window_iframe_destroy_one(window);
		cur->window = NULL;
		if (cur->loaded_url != NULL) {
			nsurl_unref(cur->loaded_url);
			cur->loaded_url = NULL;
		}
	}

	if (throbbing && bw->current_content != NULL) {
		browser_window_settle_throbber(bw);
	}
}


/**
 * Recalculate frameset positions following a resize.
 *
 * \param bw The browser window to reposition framesets for
 */
static void browser_window_recalculate_frameset_internal(struct browser_window *bw)
{
	int widths[bw->cols][bw->rows];
	int heights[bw->cols][bw->rows];
	int bw_width, bw_height;
	int avail_width, avail_height;
	int row, row2, col, index;
	struct browser_window *window;
	float relative;
	int size, extent, applied;
	int x, y;
	int new_width, new_height;

	assert(bw);

	/* window dimensions */
	if (!bw->parent) {
		browser_window_get_dimensions(bw, &bw_width, &bw_height);
		bw_width /= bw->scale;
		bw_height /= bw->scale;
		bw->x = 0;
		bw->y = 0;
		bw->width = bw_width;
		bw->height = bw_height;
	} else {
		bw_width = bw->width;
		bw_height = bw->height;
	}
	bw_width++;
	bw_height++;

	/* widths */
	for (row = 0; row < bw->rows; row++) {
		avail_width = bw_width;
		relative = 0;
		for (col = 0; col < bw->cols; col++) {
			index = (row * bw->cols) + col;
			window = &bw->children[index];

			switch (window->frame_width.unit) {
			case FRAME_DIMENSION_PIXELS:
				widths[col][row] = window->frame_width.value *
						window->scale;
				if (window->border) {
					if (col != 0)
						widths[col][row] += 1;
					if (col != bw->cols - 1)
						widths[col][row] += 1;
				}
				break;
			case FRAME_DIMENSION_PERCENT:
				widths[col][row] = bw_width *
						window->frame_width.value / 100;
				break;
			case FRAME_DIMENSION_RELATIVE:
				widths[col][row] = 0;
				relative += window->frame_width.value;
				break;
			default:
				/* unknown frame dimension unit */
				assert(window->frame_width.unit ==
						FRAME_DIMENSION_PIXELS ||
						window->frame_width.unit ==
						FRAME_DIMENSION_PERCENT ||
						window->frame_width.unit ==
						FRAME_DIMENSION_RELATIVE);
				break;
			}
			avail_width -= widths[col][row];
		}

		/* Redistribute to fit window */
		if ((relative > 0) && (avail_width > 0)) {
			/* Expand the relative sections to fill remainder */
			for (col = 0; col < bw->cols; col++) {
				index = (row * bw->cols) + col;
				window = &bw->children[index];

				if (window->frame_width.unit ==
						FRAME_DIMENSION_RELATIVE) {
					size = avail_width * window->
							frame_width.value /
							relative;
					avail_width -= size;
					relative -= window->frame_width.value;
					widths[col][row] += size;
				}
			}
		} else if (bw_width != avail_width) {
			/* proportionally distribute error */
			extent = avail_width;
			applied = 0;
			for (col = 0; col < bw->cols; col++) {
				if (col == bw->cols - 1) {
					/* Last cell, use up remainder */
					widths[col][row] += extent - applied;
					widths[col][row] =
							widths[col][row] < 0 ?
							0 : widths[col][row];
				} else {
					/* Find size of cell adjustment */
					size = (widths[col][row] * extent) /
							(bw_width - extent);
					/* Modify cell */
					widths[col][row] += size;
					applied += size;
				}
			}
		}
	}

	/* heights */
	for (col = 0; col < bw->cols; col++) {
		avail_height = bw_height;
		relative = 0;
		for (row = 0; row < bw->rows; row++) {
			index = (row * bw->cols) + col;
			window = &bw->children[index];

			switch (window->frame_height.unit) {
			case FRAME_DIMENSION_PIXELS:
				heights[col][row] = window->frame_height.value *
						window->scale;
				if (window->border) {
					if (row != 0)
						heights[col][row] += 1;
					if (row != bw->rows - 1)
						heights[col][row] += 1;
				}
				break;
			case FRAME_DIMENSION_PERCENT:
				heights[col][row] = bw_height *
						window->frame_height.value / 100;
				break;
			case FRAME_DIMENSION_RELATIVE:
				heights[col][row] = 0;
				relative += window->frame_height.value;
				break;
			default:
				/* unknown frame dimension unit */
				assert(window->frame_height.unit ==
						FRAME_DIMENSION_PIXELS ||
						window->frame_height.unit ==
						FRAME_DIMENSION_PERCENT ||
						window->frame_height.unit ==
						FRAME_DIMENSION_RELATIVE);
				break;
			}
			avail_height -= heights[col][row];
		}

		if (avail_height == 0)
			continue;

		/* Redistribute to fit window */
		if ((relative > 0) && (avail_height > 0)) {
			/* Expand the relative sections to fill remainder */
			for (row = 0; row < bw->rows; row++) {
				index = (row * bw->cols) + col;
				window = &bw->children[index];

				if (window->frame_height.unit ==
						FRAME_DIMENSION_RELATIVE) {
					size = avail_height * window->
							frame_height.value /
							relative;
					avail_height -= size;
					relative -= window->frame_height.value;
					heights[col][row] += size;
				}
			}
		} else if (bw_height != avail_height) {
			/* proportionally distribute error */
			extent = avail_height;
			applied = 0;
			for (row = 0; row < bw->rows; row++) {
				if (row == bw->rows - 1) {
					/* Last cell, use up remainder */
					heights[col][row] += extent - applied;
					heights[col][row] =
							heights[col][row] < 0 ?
							0 : heights[col][row];
				} else {
					/* Find size of cell adjustment */
					size = (heights[col][row] * extent) /
							(bw_height - extent);
					/* Modify cell */
					heights[col][row] += size;
					applied += size;
				}
			}
		}
	}

	/* position frames and calculate children */
	for (row = 0; row < bw->rows; row++) {
		x = 0;
		for (col = 0; col < bw->cols; col++) {
			index = (row * bw->cols) + col;
			window = &bw->children[index];

			y = 0;
			for (row2 = 0; row2 < row; row2++)
				y+= heights[col][row2];

			window->x = x;
			window->y = y;

			new_width = widths[col][row] - 1;
			new_height = heights[col][row] - 1;

			if (window->width != new_width ||
					window->height != new_height) {
				/* Change in frame size */
				browser_window_reformat(window, false,
						new_width * bw->scale,
						new_height * bw->scale);
				window->width = new_width;
				window->height = new_height;

				browser_window_handle_scrollbars(window);
			}

			x += widths[col][row];

			if (window->children)
				browser_window_recalculate_frameset_internal(window);
		}
	}
}


/**
 * Create and open a frameset for a browser window.
 *
 * \param[in,out] bw The browser window to create the frameset for
 * \param[in] frameset The frameset to create
 * \return NSERROR_OK or error code on faliure
 */
static nserror
browser_window_create_frameset_internal(struct browser_window *bw,
					struct content_html_frames *frameset)
{
	int row, col, index;
	struct content_html_frames *frame;
	struct browser_window *window;
	hlcache_handle *parent;

	assert(bw && frameset);

	/* 1. Create children */
	assert(bw->children == NULL);
	assert(frameset->cols + frameset->rows != 0);

	bw->children = calloc((frameset->cols * frameset->rows), sizeof(*bw));
	if (!bw->children) {
		return NSERROR_NOMEM;
	}

	bw->cols = frameset->cols;
	bw->rows = frameset->rows;
	for (row = 0; row < bw->rows; row++) {
		for (col = 0; col < bw->cols; col++) {
			index = (row * bw->cols) + col;
			frame = &frameset->children[index];
			window = &bw->children[index];

			/* Initialise common parts */
			browser_window_initialise_common(BW_CREATE_NONE,
					window, NULL);

			/* window characteristics */
			if (frame->children)
				window->browser_window_type =
						BROWSER_WINDOW_FRAMESET;
			else
				window->browser_window_type =
						BROWSER_WINDOW_FRAME;
			window->scrolling = frame->scrolling;
			window->border = frame->border;
			window->border_colour = frame->border_colour;
			window->no_resize = frame->no_resize;
			window->frame_width = frame->width;
			window->frame_height = frame->height;
			window->margin_width = frame->margin_width;
			window->margin_height = frame->margin_height;
			if (frame->name) {
				window->name = strdup(frame->name);
				if (!window->name) {
					free(bw->children);
					bw->children = NULL;
					return NSERROR_NOMEM;
				}
			}

			window->scale = bw->scale;

			/* linking */
			window->parent = bw;

			if (window->name)
				NSLOG(netsurf, INFO, "Created frame '%s'",
				      window->name);
			else
				NSLOG(netsurf, INFO,
				      "Created frame (unnamed)");
		}
	}

	/* 2. Calculate dimensions */
	browser_window_update_extent(bw);
	browser_window_recalculate_frameset_internal(bw);

	/* 3. Recurse for grandchildren */
	for (row = 0; row < bw->rows; row++) {
		for (col = 0; col < bw->cols; col++) {
			index = (row * bw->cols) + col;
			frame = &frameset->children[index];
			window = &bw->children[index];

			if (frame->children)
				browser_window_create_frameset_internal(window, frame);
		}
	}

	/* Use the URL of the first ancestor window containing html content
	 * as the referer */
	for (window = bw; window->parent; window = window->parent) {
		if (window->current_content &&
				content_get_type(window->current_content) ==
				CONTENT_HTML)
			break;
	}

	parent = window->current_content;

	/* 4. Launch content */
	for (row = 0; row < bw->rows; row++) {
		for (col = 0; col < bw->cols; col++) {
			index = (row * bw->cols) + col;
			frame = &frameset->children[index];
			window = &bw->children[index];

			if (frame->url) {
				browser_window_navigate(window,
					frame->url,
					hlcache_handle_get_url(parent),
					BW_NAVIGATE_HISTORY |
					BW_NAVIGATE_UNVERIFIABLE,
					NULL,
					NULL,
					parent);
			}
		}
	}

	return NSERROR_OK;
}


/* exported interface documented in desktop/frames.h */
nserror browser_window_create_frameset(struct browser_window *bw)
{
	struct content_html_frames *frameset;

	if (content_get_type(bw->current_content) != CONTENT_HTML) {
		return NSERROR_OK;
	}

	frameset = html_get_frameset(bw->current_content);
	if (frameset == NULL) {
		return NSERROR_OK;
	}

	return browser_window_create_frameset_internal(bw, frameset);
}




/**
 * Recalculate frameset positions following a resize.
 *
 * \param bw The browser window to reposition framesets for
 */

void browser_window_recalculate_frameset(struct browser_window *bw)
{
	if (content_get_type(bw->current_content) != CONTENT_HTML) {
		return;
	}

	if (html_get_frameset(bw->current_content) == NULL) {
		return;
	}

	browser_window_recalculate_frameset_internal(bw);
}


/**
 * Resize a browser window that is a frame.
 *
 * \param bw The browser window to resize
 * \param x The new width to set.
 * \param y The new height to set.
 */

void browser_window_resize_frame(struct browser_window *bw, int x, int y)
{
	struct browser_window *parent;
	struct browser_window *sibling;
	int col = -1, row = -1, i;
	bool change = false;

	parent = bw->parent;
	assert(parent);

	/* get frame location */
	for (i = 0; i < (parent->cols * parent->rows); i++) {
		if (&parent->children[i] == bw) {
			col = i % parent->cols;
			row = i / parent->cols;
		 }
	}
	assert((col >= 0) && (row >= 0));

	sibling = NULL;
	if (bw->drag.resize_left) {
		sibling = &parent->children[row * parent->cols + (col - 1)];
	} else if (bw->drag.resize_right) {
		sibling = &parent->children[row * parent->cols + (col + 1)];
	}
	if (sibling) {
		change |= browser_window_resolve_frame_dimension(bw, sibling,
				x, y, true, false);
	}

	sibling = NULL;
	if (bw->drag.resize_up) {
		sibling = &parent->children[(row - 1) * parent->cols + col];
	} else if (bw->drag.resize_down) {
		sibling = &parent->children[(row + 1) * parent->cols + col];
	}

	if (sibling) {
		change |= browser_window_resolve_frame_dimension(bw, sibling,
				x, y, false, true);
	}

	if (change) {
		browser_window_recalculate_frameset_internal(parent);
	}
}


bool browser_window_resolve_frame_dimension(struct browser_window *bw,
		struct browser_window *sibling,
		int x, int y, bool width, bool height)
{
	int bw_dimension, sibling_dimension;
	int bw_pixels, sibling_pixels;
	struct frame_dimension *bw_d, *sibling_d;
	float total_new;
	int frame_size;

	assert(!(width && height));

	/* extend/shrink the box to the pointer */
	if (width) {
		if (bw->drag.resize_left) {
			bw_dimension = bw->x + bw->width - x;
		} else {
			bw_dimension = x - bw->x;
		}
		bw_pixels = bw->width;
		sibling_pixels = sibling->width;
		bw_d = &bw->frame_width;
		sibling_d = &sibling->frame_width;
		frame_size = bw->parent->width;
	} else {
		if (bw->drag.resize_up) {
			bw_dimension = bw->y + bw->height - y;
		} else {
			bw_dimension = y - bw->y;
		}
		bw_pixels = bw->height;
		sibling_pixels = sibling->height;
		bw_d = &bw->frame_height;
		sibling_d = &sibling->frame_height;
		frame_size = bw->parent->height;
	}
	sibling_dimension = bw_pixels + sibling_pixels - bw_dimension;

	/* check for no change or no frame size*/
	if ((bw_dimension == bw_pixels) || (frame_size == 0))
		return false;
	/* check for both being 0 */
	total_new = bw_dimension + sibling_dimension;
	if ((bw_dimension + sibling_dimension) == 0)
		return false;

	/* our frame dimensions are now known to be:
	 *
	 * <--		    frame_size		    --> [VISIBLE PIXELS]
	 * |<--  bw_pixels -->|<--  sibling_pixels -->|	[VISIBLE PIXELS, BEFORE RESIZE]
	 * |<-- bw_d->value-->|<-- sibling_d->value-->| [SPECIFIED UNITS, BEFORE RESIZE]
	 * |<--bw_dimension-->|<--sibling_dimension-->|	[VISIBLE PIXELS, AFTER RESIZE]
	 * |<--		     total_new		   -->|	[VISIBLE PIXELS, AFTER RESIZE]
	 *
	 * when we resize, we must retain the original unit specification such that any
	 * subsequent resizing of the parent window will recalculate the page as the
	 * author specified.
	 *
	 * if the units of both frames are the same then we can resize the values simply
	 * by updating the values to be a percentage of the original widths.
	 */
	if (bw_d->unit == sibling_d->unit) {
		float total_specified = bw_d->value + sibling_d->value;
		bw_d->value = (total_specified * bw_dimension) / total_new;
		sibling_d->value = total_specified - bw_d->value;
		return true;
	}

	/* if one of the sizes is relative then we don't alter the relative width and
	 * just let it reflow across. the non-relative (pixel/percentage) value can
	 * simply be resolved to the specified width that will result in the required
	 * dimension.
	 */
	if (bw_d->unit == FRAME_DIMENSION_RELATIVE) {
		if ((sibling_pixels == 0) && (bw_dimension == 0))
			return false;
		if (fabs(sibling_d->value) < 0.0001)
			bw_d->value = 1;
		if (sibling_pixels == 0)
			sibling_d->value = (sibling_d->value * bw_pixels) / bw_dimension;
		else
			sibling_d->value =
					(sibling_d->value * sibling_dimension) / sibling_pixels;

		/* todo: the availble resize may have changed, update the drag box */
		return true;
	} else if (sibling_d->unit == FRAME_DIMENSION_RELATIVE) {
		if ((bw_pixels == 0) && (sibling_dimension == 0))
			return false;
		if (fabs(bw_d->value) < 0.0001)
			bw_d->value = 1;
		if (bw_pixels == 0)
			bw_d->value = (bw_d->value * sibling_pixels) / sibling_dimension;
		else
			bw_d->value = (bw_d->value * bw_dimension) / bw_pixels;

		/* todo: the availble resize may have changed, update the drag box */
		return true;
	}

	/* finally we have a pixel/percentage mix. unlike relative values, percentages
	 * can easily be backwards-calculated as they can simply be scaled like pixel
	 * values
	 */
	if (bw_d->unit == FRAME_DIMENSION_PIXELS) {
		float total_specified = bw_d->value + frame_size * sibling_d->value / 100;
		bw_d->value = (total_specified * bw_dimension) / total_new;
		sibling_d->value = (total_specified - bw_d->value) * 100 / frame_size;
		return true;
	} else if (sibling_d->unit == FRAME_DIMENSION_PIXELS) {
		float total_specified = bw_d->value * frame_size / 100 + sibling_d->value;
		sibling_d->value = (total_specified * sibling_dimension) / total_new;
		bw_d->value = (total_specified - sibling_d->value) * 100 / frame_size;
		return true;
	}
	assert(!"Invalid frame dimension unit");
	return false;
}


static bool browser_window_resize_frames(struct browser_window *bw,
		browser_mouse_state mouse, int x, int y,
		browser_pointer_shape *pointer)
{
	struct browser_window *parent;
	bool left, right, up, down;
	int i, resize_margin;

	if ((x < bw->x) || (x > bw->x + bw->width) ||
			(y < bw->y) || (y > bw->y + bw->height))
		return false;

	parent = bw->parent;
	if ((!bw->no_resize) && parent) {
		resize_margin = FRAME_RESIZE;
		if (resize_margin * 2 > bw->width)
			resize_margin = bw->width / 2;
		left = (x < bw->x + resize_margin);
		right = (x > bw->x + bw->width - resize_margin);
		resize_margin = FRAME_RESIZE;
		if (resize_margin * 2 > bw->height)
			resize_margin = bw->height / 2;
		up = (y < bw->y + resize_margin);
		down = (y > bw->y + bw-> height - resize_margin);

		/* check if the edges can actually be moved */
		if (left || right || up || down) {
			int row = -1, col = -1;
			switch (bw->browser_window_type) {
				case BROWSER_WINDOW_NORMAL:
				case BROWSER_WINDOW_IFRAME:
					assert(0);
					break;
				case BROWSER_WINDOW_FRAME:
				case BROWSER_WINDOW_FRAMESET:
					break;
			}
			for (i = 0; i < (parent->cols * parent->rows); i++) {
				if (&parent->children[i] == bw) {
					col = i % parent->cols;
					row = i / parent->cols;
					break;
				}
			}
			assert((row >= 0) && (col >= 0));

			/* check the sibling frame is within bounds */
			left &= (col > 0);
			right &= (col < parent->cols - 1);
			up &= (row > 0);
			down &= (row < parent->rows - 1);

			/* check the sibling frames can be resized */
			if (left)
				left &= !parent->children[row *
						parent->cols + (col - 1)].
						no_resize;
			if (right)
				right &= !parent->children[row *
						parent->cols + (col + 1)].
						no_resize;
			if (up)
				up &= !parent->children[(row - 1) *
						parent->cols + col].
						no_resize;
			if (down)
				down &= !parent->children[(row + 1) *
						parent->cols + col].
						no_resize;

			/* can't have opposite directions simultaneously */
			if (up)
				down = false;
			if (left)
				right = false;
		}

		if (left || right || up || down) {
			if (left) {
				if (down)
					*pointer = BROWSER_POINTER_LD;
				else if (up)
					*pointer = BROWSER_POINTER_LU;
				else
					*pointer = BROWSER_POINTER_LEFT;
			} else if (right) {
				if (down)
					*pointer = BROWSER_POINTER_RD;
				else if (up)
					*pointer = BROWSER_POINTER_RU;
				else
					*pointer = BROWSER_POINTER_RIGHT;
			} else if (up) {
				*pointer = BROWSER_POINTER_UP;
			} else {
				*pointer = BROWSER_POINTER_DOWN;
			}
			if (mouse & (BROWSER_MOUSE_DRAG_1 |
					BROWSER_MOUSE_DRAG_2)) {

				/* TODO: Pass appropriate rectangle to allow
				 *	 front end to clamp pointer range */
				browser_window_set_drag_type(bw,
						DRAGGING_FRAME, NULL);
				bw->drag.start_x = x;
				bw->drag.start_y = y;
				bw->drag.resize_left = left;
				bw->drag.resize_right = right;
				bw->drag.resize_up = up;
				bw->drag.resize_down = down;
			}
			return true;
		}
	}

	if (bw->children) {
		for (i = 0; i < (bw->cols * bw->rows); i++)
			if (browser_window_resize_frames(&bw->children[i],
					mouse, x, y, pointer))
				return true;
	}
	if (bw->iframes) {
		for (i = 0; i < bw->iframe_count; i++)
			if (bw->iframes[i] != NULL &&
					browser_window_resize_frames(
						bw->iframes[i],
						mouse, x, y, pointer))
				return true;
	}
	return false;
}


bool browser_window_frame_resize_start(struct browser_window *bw,
		browser_mouse_state mouse, int x, int y,
		browser_pointer_shape *pointer)
{
	struct browser_window *root = browser_window_get_root(bw);
	int offx, offy;

	browser_window_get_position(bw, true, &offx, &offy);

	return browser_window_resize_frames(root, mouse,
			x + offx, y + offy, pointer);
}
