/*
 * Copyright 2003 Phil Mellor <monkeyson@users.sourceforge.net>
 * Copyright 2006 James Bursa <bursa@users.sourceforge.net>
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
 * Browser window creation and manipulation interface.
 */

#ifndef NETSURF_BROWSER_WINDOW_H_
#define NETSURF_BROWSER_WINDOW_H_

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "utils/errors.h"
#include "netsurf/mouse.h"
#include "netsurf/console.h"

struct browser_window;
struct content;
struct hlcache_handle;
struct gui_window;
struct history;
struct selection;
struct fetch_multipart_data;
struct form_control;
struct nsurl;
struct rect;
struct redraw_context;
struct cert_chain;
enum content_debug;

/**
 * type of browser window drag in progess
 */
typedef enum {
	DRAGGING_NONE,
	DRAGGING_SELECTION,
	DRAGGING_PAGE_SCROLL,
	DRAGGING_FRAME,
	DRAGGING_SCR_X,
	DRAGGING_SCR_Y,
	DRAGGING_CONTENT_SCROLLBAR,
	DRAGGING_OTHER
} browser_drag_type;

/**
 * Browser window page information states
 */
typedef enum {
	PAGE_STATE_UNKNOWN,		/**< Unable to determine */
	PAGE_STATE_INTERNAL,		/**< Page loaded from internal handler */
	PAGE_STATE_LOCAL,		/**< Page loaded from file:/// etc */
	PAGE_STATE_INSECURE,		/**< Insecure page load */
	PAGE_STATE_SECURE_OVERRIDE,	/**< Secure load, but had to override */
	PAGE_STATE_SECURE_ISSUES,	/**< Secure load, but has insecure elements */
	PAGE_STATE_SECURE,		/**< Secure load */
	PAGE_STATE__COUNT,		/**< Count of number of valid page states */
} browser_window_page_info_state;

typedef enum {
	BW_EDITOR_NONE		=  0,		/**< No selection, no editing */
	BW_EDITOR_CAN_COPY	= (1 << 0),	/**< Have selection */
	BW_EDITOR_CAN_CUT  	= (1 << 1),	/**< Selection not read-only */
	BW_EDITOR_CAN_PASTE	= (1 << 2)	/**< Can paste, input */
} browser_editor_flags;

typedef enum {
	BW_SCROLLING_AUTO,
	BW_SCROLLING_YES,
	BW_SCROLLING_NO
} browser_scrolling;

/** flags to browser_window_create */
enum browser_window_create_flags {
	/** No flags set */
	BW_CREATE_NONE			= 0,

	/** this will form a new history node (don't set for back/reload/etc) */
	BW_CREATE_HISTORY		= (1 << 0),

	/** New gui_window to be tab in same window as "existing" gui_window */
	BW_CREATE_TAB			= (1 << 1),

	/** New gui_window to be clone of "existing" gui_window */
	BW_CREATE_CLONE			= (1 << 2),

	/** Window not opened by user interaction (e.g. JS popup)
	 *
	 * rfc2965:
	 *    A transaction is verifiable if the user, or a
	 *    user-designated agent, has the option to review
	 *    the request-URI prior to its use in the transaction.
	 *    A transaction is unverifiable if the user does not
	 *    have that option.
	 */
	BW_CREATE_UNVERIFIABLE		= (1 << 3),

	/** Request foreground opening. */
	BW_CREATE_FOREGROUND		= (1 << 4),

	/** Request location bar focus. */
	BW_CREATE_FOCUS_LOCATION	= (1 << 5),
};

/** flags to browser_window_navigate  */
enum browser_window_nav_flags {
	/** No flags set */
	BW_NAVIGATE_NONE		= 0,

	/** this will form a new history node (don't set for back/reload/etc) */
	BW_NAVIGATE_HISTORY		= (1 << 0),

	/** download rather than render the uri */
	BW_NAVIGATE_DOWNLOAD		= (1 << 1),

	/** Transation not caused by user interaction (e.g. JS-caused)
	 *
	 * rfc2965:
	 *    A transaction is verifiable if the user, or a
	 *    user-designated agent, has the option to review
	 *    the request-URI prior to its use in the transaction.
	 *    A transaction is unverifiable if the user does not
	 *    have that option.
	 */
	BW_NAVIGATE_UNVERIFIABLE	= (1 << 2),

	/** suppress initial history updates (used by back/fwd/etc) */
	BW_NAVIGATE_NO_TERMINAL_HISTORY_UPDATE = (1 << 3),

	/** Internal navigation (set only by core features using such) */
	BW_NAVIGATE_INTERNAL            = (1 << 4),

	/** The target came from a fragment-only href ("#", "#foo" or "").
	 *
	 * Such a navigation is same-document and must never refetch. The
	 * URL alone cannot express this for the empty-fragment forms: nsurl
	 * drops a trailing '#', so <a href="#"> joins to exactly the current
	 * document URL with no fragment component, which is indistinguishable
	 * from a link back to the same page (which does reload).
	 */
	BW_NAVIGATE_FRAGMENT            = (1 << 5)
};

/**
 * Page features at a specific spatial location.
 */
struct browser_window_features {
	/** URL of a link or NULL. */
	struct nsurl *link;

	/** Object at position or NULL. */
	struct hlcache_handle *object;

	/** handle of top level content. */
	struct hlcache_handle *main;

	/** type of form feature. */
	enum {
		CTX_FORM_NONE,
		CTX_FORM_TEXT,
		CTX_FORM_FILE
	} form_features;
};

/**
 * Create and open a new root browser window with the given page.
 *
 * \param flags		Flags to control operation
 * \param url		URL to fetch in the new window or NULL for blank
 * \param referrer	The referring uri or NULL if none
 * \param existing	The an existing bw or NULL, required for some flags.
 * \param bw		Updated to created browser window or untouched on error.
 * \return NSERROR_OK, or appropriate error otherwise.
 */
nserror browser_window_create(enum browser_window_create_flags flags,
		struct nsurl *url, struct nsurl *referrer,
		struct browser_window *existing,
		struct browser_window **bw);

/**
 * Start fetching a page in a browser window.
 *
 * \param bw		  browser window
 * \param url		  URL to start fetching
 * \param flags           Flags to control operation
 * \param referrer	  The referring uri or NULL if none
 * \param post_urlenc	  url encoded post data or NULL if none
 * \param post_multipart  multipart post data or NULL if none
 * \param parent	  Parent content or NULL if none
 *
 * Any existing fetches in the window are aborted.
 *
 * If post_urlenc and post_multipart are NULL the url is fetched using
 * GET rather than POST.
 *
 */
nserror browser_window_navigate(struct browser_window *bw,
			     struct nsurl *url,
			     struct nsurl *referrer,
			     enum browser_window_nav_flags flags,
			     char *post_urlenc,
			     struct fetch_multipart_data *post_multipart,
			     struct hlcache_handle *parent);

/**
 * Return true if a browser window can navigate upwards.
 *
 * \param bw the browser window to test.
 * \return true if navigation up is possible otherwise false.
 */
bool browser_window_up_available(struct browser_window *bw);

/**
 * Navigate to a browser_window's parent URL.
 *
 * \param bw		browser window
 * \param new_window	whether to open parent in a new window, or existing
 */
nserror browser_window_navigate_up(struct browser_window *bw, bool new_window);

/**
 * Access a browser window's URL.  This URL is always without any fragment.
 *
 * \param bw browser window
 * \return pointer to nsurl. Doesn't create a ref for caller.
 *
 * \note guaranteed to return a valid nsurl ptr, never returns NULL.
 */
struct nsurl* browser_window_access_url(const struct browser_window *bw);

/**
 * Access the address the loaded document currently claims.
 *
 * The same as browser_window_access_url() except after history.pushState(),
 * which moves a document's address without refetching it. Anything reporting
 * the address to the page -- location, document.URL, the URL bar -- wants
 * this; anything about the fetch itself wants browser_window_access_url().
 *
 * \param bw browser window
 * \return pointer to nsurl. Doesn't create a ref for caller.
 *
 * \note guaranteed to return a valid nsurl ptr, never returns NULL.
 */
struct nsurl* browser_window_access_document_url(const struct browser_window *bw);

/**
 * Should a script-initiated navigation to \a url be refused?
 *
 * The request blocker only sees subresource fetches, which is the whole
 * story for an ad or a beacon but not for an anti-adblock loader: block its
 * script and the page's inline stub answers by driving the TOP window to the
 * vendor's report host. notebookcheck.com does exactly that, and the target
 * does not even resolve, so the reader is left on an error page. This is the
 * gate for that -- the same blocklist, applied to a navigation the user did
 * not ask for.
 *
 * Only ever consulted for navigations JS started. A typed address or a
 * clicked link is the user asking by name and is never refused, whatever the
 * lists say.
 *
 * \param bw   window the script is navigating
 * \param url  where it wants to go
 * \return true if the caller should silently do nothing
 */
bool browser_window_nav_blocked(struct browser_window *bw, struct nsurl *url);

/**
 * Whether the window's address and history speak for this content.
 *
 * True for the content on display, and also for one that is still parsing once
 * it has opened its own history entry -- which is what lets a script running
 * during the parse read its own document's address rather than the address of
 * the page it is replacing.
 *
 * \param bw browser window
 * \param c  content to test
 * \return true if browser_window_access_document_url() describes `c`.
 */
bool browser_window_is_current_document(const struct browser_window *bw,
					struct content *c);

/**
 * Access the URL that referred the browser window to its current page.
 *
 * This is the referrer of the committed navigation, which is what
 * document.referrer must report.
 *
 * \param bw browser window
 * \return pointer to nsurl, or NULL if the page was not reached from another.
 *         Doesn't create a ref for caller.
 */
struct nsurl* browser_window_access_referrer(const struct browser_window *bw);

/**
 * Access a browser window's URL.
 *
 * \param[in]  bw        browser window
 * \param[in]  fragment  Whether to include any URL fragment.
 * \param[out] url_out   Returns a ref to the URL on success.
 * \return NSERROR_OK, or appropriate error otherwise.
 */
nserror browser_window_get_url(
		struct browser_window *bw,
		bool fragment,
		struct nsurl** url_out);

/**
 * Get the title of a browser_window.
 *
 * \param bw The browser window.
 */
const char* browser_window_get_title(struct browser_window *bw);

/**
 * Get a browser window's history object.
 *
 * \param bw	  browser window
 * \return pointer browser window's history object
 *
 * Clients need history object to make use of the history_* functions.
 */
struct history * browser_window_get_history(struct browser_window *bw);

/**
 * Get a browser window's content extents.
 *
 * \param bw	  browser window
 * \param scaled  whether to apply current browser window scale
 * \param width   updated to content width extent in px
 * \param height  updated to content height extent in px
 * \return NSERROR_OK, or appropriate error otherwise.
 */
nserror browser_window_get_extents(struct browser_window *bw, bool scaled,
		int *width, int *height);

/**
 * Find out if a browser window is currently showing a content.
 *
 * \param bw	  browser window
 * \return true iff browser window is showing a content, else false.
 */
bool browser_window_has_content(struct browser_window *bw);

/**
 * Get a cache handle for the content within a browser window.
 */
struct hlcache_handle *browser_window_get_content(struct browser_window *bw);

/**
 * ColibriOS: the content a browser window is still loading, or NULL.
 *
 * A freshly appended <iframe>'s about:blank sits here, fetched and parsed,
 * until the scheduled box conversion makes it READY -- which never happens
 * from inside the script that appended it. The frame getters use this to
 * finish that conversion by hand.
 */
struct hlcache_handle *browser_window_get_loading_content(
		struct browser_window *bw);

/**
 * ColibriOS: the content a redraw of this window paints -- the loading
 * content once it has a layout (see browser_window_redraw), else the
 * current one. NULL when the window shows nothing.
 */
struct hlcache_handle *browser_window_kos_paint_content(struct browser_window *bw);

/**
 * ColibriOS: the content the window is loading, or the current one when
 * no load is in flight. The handle to ask for a mid-load layout on.
 */
struct hlcache_handle *browser_window_kos_load_content(struct browser_window *bw);

/**
 * ColibriOS: the content THIS window is fetching for itself, or NULL when
 * it is not navigating -- even if a child frame under it is. The throbber
 * cannot tell the two apart: it starts on the root for any frame in the
 * tree, and a recaptcha or ad iframe that appears after the page said
 * Done restarted the load timing and left the status bar (and the
 * autotest's .sts) describing that iframe's 0.4 s instead of the page's
 * 34 s. Only the root's own navigation opens a measurement.
 */
struct hlcache_handle *browser_window_kos_navigating(struct browser_window *bw);

/**
 * ColibriOS: record that a redraw of this window reached the SCREEN.
 *
 * Called by the front end after its own browser_window_redraw(), and not
 * by the screenshot path -- rendering into a buffer nobody looked at is
 * not the page being up. Feeds browser_window_kos_longrun_wanted().
 */
void browser_window_kos_note_painted(struct browser_window *bw);

/**
 * ColibriOS: is the next redraw the FIRST to show a newly loading document?
 *
 * True from the moment the loading content gains a layout until a redraw
 * reaches the screen with it. The front end resets its scroll offsets at
 * that point, so the new page never appears at the old page's position.
 */
bool browser_window_kos_first_paint_pending(struct browser_window *bw);

/**
 * ColibriOS: may a long-running script's interrupt lay this window out and
 * paint it?
 *
 * True while the window is not yet showing the document that is running --
 * a load in flight, or a content that became current without ever being
 * redrawn. False once the page is on screen: painting from inside one JS
 * callback would show the DOM's transient states.
 */
bool browser_window_kos_longrun_wanted(struct browser_window *bw);

/**
 * Is the document shown in this window (or the top-level window above it)
 * the OUTGOING one of a navigation in flight?
 *
 * True from the moment the top-level window starts fetching a replacement
 * until that replacement becomes current (or the fetch is stopped). The
 * content on display -- and every iframe under it -- is doomed for that
 * whole span; a content that has not been opened yet (the replacement
 * itself) has no window and never answers true.
 *
 * \param bw  browser window, top-level or iframe; NULL answers false
 */
bool browser_window_is_replacing(struct browser_window *bw);


/**
 * Get the dimensions of the area a browser window occupies.
 *
 * Also declared in desktop/browser_private.h, which the content handlers
 * cannot include; layout needs it to tell whether an iframe's box actually
 * changed size before paying for a reformat.
 *
 * \param  bw      The browser window to get dimensions of
 * \param  width   Updated to the browser window viewport width
 * \param  height  Updated to the browser window viewport height
 * \return NSERROR_OK and width and height updated otherwise error code
 */
nserror browser_window_get_dimensions(struct browser_window *bw,
		int *width, int *height);

/**
 * Get the browser window an iframe or frame is embedded in.
 *
 * A nested document's viewport is decided by its parent's layout, so anything
 * that has to be up to date before the child can be measured -- a pending
 * re-box, a scripted resize -- lives up here.
 *
 * \param bw  browser window
 * \return the parent window, or NULL for a top-level one
 */
struct browser_window *browser_window_get_parent(struct browser_window *bw);

/**
 * Get the number of child browsing contexts (iframes) a window has.
 *
 * \param bw browser window
 * \return the child count, 0 if there are none
 */
int browser_window_get_child_count(struct browser_window *bw);

/**
 * Get one of a window's child browsing contexts.
 *
 * \param bw    browser window
 * \param index child index, in document order
 * \return the child window, or NULL if \a index is out of range
 */
struct browser_window *browser_window_get_child(struct browser_window *bw,
						int index);

/**
 * Get a window's stable handle, assigning one if it has none yet.
 *
 * The handle identifies the window for as long as it exists and is never
 * reused afterwards, so it can be held by things that outlive the window --
 * notably JS objects, which must never be given a raw browser_window pointer.
 *
 * \param bw browser window
 * \return the handle, or 0 if \a bw is NULL or none could be assigned
 */
uint32_t browser_window_get_id(struct browser_window *bw);

/**
 * Resolve a handle from browser_window_get_id() back to a window.
 *
 * \param id a handle
 * \return the window, or NULL if it has been destroyed
 */
struct browser_window *browser_window_from_id(uint32_t id);

/**
 * Whether \a bw is a window that exists right now: initialised and not yet
 * destroyed. For code holding a raw pointer that may have outlived it.
 */
bool browser_window_is_live(const struct browser_window *bw);


/**
 * Set the dimensions of the area a browser window occupies
 *
 * \param  bw      The browser window to set dimensions of
 * \param  width   Width in pixels
 * \param  height  Height in pixels
 */
void browser_window_set_dimensions(struct browser_window *bw,
		int width, int height);


/**
 * Get the scroll offset of a browser window's viewport.
 *
 * The offset lives in the front end (or in the core scrollbars for a
 * core-managed window), which is why it is not readable from the content.
 * Needed to turn the document coordinates the box tree works in into the
 * viewport coordinates CSSOM-view APIs report.
 *
 * \param  bw  The browser window to get the scroll offset of
 * \param  sx  Updated to the horizontal scroll offset in pixels
 * \param  sy  Updated to the vertical scroll offset in pixels
 * \return NSERROR_OK, or NSERROR_NOT_IMPLEMENTED with sx and sy zeroed
 *         if the front end does not report scroll offsets
 */
nserror browser_window_get_scroll(struct browser_window *bw,
		int *sx, int *sy);


/**
 * Scroll a browser window's viewport to an absolute offset.
 *
 * The counterpart of browser_window_get_scroll(), for the scripted scrolling
 * APIs: window.scrollTo(), documentElement.scrollTop and scrollIntoView() all
 * come down to "put the viewport here". Negative offsets are clamped to zero;
 * offsets past the end of the document are clamped by the front end.
 *
 * \param  bw  The browser window to scroll
 * \param  sx  Horizontal scroll offset in pixels
 * \param  sy  Vertical scroll offset in pixels
 * \return NSERROR_OK on success or appropriate error code.
 */
nserror browser_window_set_scroll_offset(struct browser_window *bw,
		int sx, int sy);


/**
 * Stop all fetching activity in a browser window.
 *
 * \param bw The browser window to stop activity in.
 */
void browser_window_stop(struct browser_window *bw);


/**
 * Reload the page in a browser window.
 *
 * \param bw browser window
 * \param all whether to reload all objects associated with the page
 * \return NSERROR_OK on success else error code.
 */
nserror browser_window_reload(struct browser_window *bw, bool all);


/**
 * Close and destroy a browser window.
 *
 * \param  bw  browser window
 */
void browser_window_destroy(struct browser_window *bw);


/**
 * Reformat a browser window contents to a new width or height.
 *
 * This API is not safe to call from all contexts and care must be used.
 *
 * \warning This API is generally only useful within the browser core
 * and is only exposed for historical reasons. A frontend almost
 * certianly actually wants browser_window_schedule_reformat() and not
 * this.
 *
 * \param bw         The browser window to reformat.
 * \param background Reformat in the background.
 * \param width      new width
 * \param height     new height
 */
void browser_window_reformat(struct browser_window *bw, bool background, int width, int height);


/**
 * Sets the scale of a browser window.
 *
 * \param bw The browser window to scale.
 * \param scale The new scale.
 * \param absolute If the scale value is absolute or relative to current value
 * \return NSERROR_OK and scale applied else other error code caused by reflow etc.
 */
nserror browser_window_set_scale(struct browser_window *bw, float scale, bool absolute);


/**
 * Gets the scale of a browser window
 *
 * \param bw The browser window to get the scale of.
 * \return The scale of the window.
 */
float browser_window_get_scale(struct browser_window *bw);


/**
 * Get access to any page features at the given coordinates.
 *
 * Fetches page features like content, link URLs and objects (images)
 * at the specified co-ordinates within the browsing context.
 *
 * Fields within the supplied features structure are updated with
 * pointers to any relevent content, or set to NULL if none.
 *
 * \param[in] bw browser window to examine.
 * \param[in] x x-coordinate of point of interest
 * \param[in] y y-coordinate of point of interest
 * \param[out] data Feature structure to update.
 * \return NSERROR_OK or appropriate error code on faliure.
 */
nserror browser_window_get_features(struct browser_window *bw,
		int x, int y, struct browser_window_features *data);


/**
 * Send a scroll request to a browser window at a particular point.  The
 * 'deepest' scrollable object which can be scrolled in the requested
 * direction at the given point will consume the scroll.
 *
 * \param bw	browser window to look inside
 * \param x	x-coordinate of point of interest
 * \param y	y-coordinate of point of interest
 * \param scrx	number of px try to scroll something in x direction
 * \param scry	number of px try to scroll something in y direction
 * \return true iff scroll request has been consumed
 */
bool browser_window_scroll_at_point(struct browser_window *bw,
		int x, int y, int scrx, int scry);


/**
 * Drop a file onto a browser window at a particular point, or determine if a
 * file may be dropped onto the content at given point.
 *
 * \param bw	browser window to look inside
 * \param x	x-coordinate of point of interest
 * \param y	y-coordinate of point of interest
 * \param file	path to file to be dropped, or NULL to know if drop allowed
 * \return true iff file drop has been handled, or if drop possible (NULL file)
 */
bool browser_window_drop_file_at_point(struct browser_window *bw,
		int x, int y, char *file);


/**
 * set filename on form control.
 *
 * \param bw browser window to look inside.
 * \param gadget form control.
 * \param fn filename to set.
 */
void browser_window_set_gadget_filename(struct browser_window *bw,
		struct form_control *gadget, const char *fn);


/**
 * Update URL bar for a given browser window to bw's content's URL
 *
 * \param bw Browser window to update URL bar for.
 */
nserror browser_window_refresh_url_bar(struct browser_window *bw);


/**
 * Handle mouse clicks in a browser window.
 *
 * \param  bw	  browser window
 * \param  mouse  state of mouse buttons and modifier keys
 * \param  x	  coordinate of mouse
 * \param  y	  coordinate of mouse
 */
void browser_window_mouse_click(struct browser_window *bw,
		browser_mouse_state mouse, int x, int y);

/**
 * Right-button press/release for the page's own context menu.
 *
 * \return true if the page cancelled contextmenu (skip the native menu)
 */
bool browser_window_contextmenu(struct browser_window *bw,
		bool press, int x, int y);


/**
 * Handle non-click mouse action in a browser window. (drag ends, movements)
 *
 * \param  bw	  browser window
 * \param  mouse  state of mouse buttons and modifier keys
 * \param  x	  coordinate of mouse
 * \param  y	  coordinate of mouse
 */
void browser_window_mouse_track(struct browser_window *bw,
		browser_mouse_state mouse, int x, int y);


/**
 * Locate a browser window in the specified stack according.
 *
 * \param bw  the browser_window to search all relatives of
 * \param target  the target to locate
 * \param mouse The current mouse state
 * \return The browser window the mouse is in
 */
struct browser_window *browser_window_find_target(
		struct browser_window *bw, const char *target,
		browser_mouse_state mouse);


/**
 * Reformat the browser window contents in a safe context.
 *
 * The browser_window_reformat() call cannot safely be called from some
 * contexts, This interface allows for the reformat to happen from a safe
 * top level context.
 *
 * The reformat uses the window table get_dimensions() callback as the
 * correct viewport dimensions are only available to the frontend.
 *
 * \param bw The browser window to reformat the content of.
 * \return NSERROR_OK on success else appropriate error code.
 */
nserror browser_window_schedule_reformat(struct browser_window *bw);


/**
 * Change the shape of the mouse pointer
 *
 * \param bw Browser window to set shape in
 * \param shape The pointer shape to use
 */
void browser_window_set_pointer(struct browser_window *bw,
		browser_pointer_shape shape);


/**
 * Start drag scrolling the contents of the browser window
 *
 * \param bw  browser window
 * \param x   x ordinate of initial mouse position
 * \param y   y ordinate
 */
void browser_window_page_drag_start(struct browser_window *bw, int x, int y);


/**
 * Check availability of Back action for a given browser window
 *
 * \param bw  browser window
 * \return true if Back action is available
 */
bool browser_window_back_available(struct browser_window *bw);


/**
 * Check availability of Forward action for a given browser window
 *
 * \param bw  browser window
 * \return true if Forward action is available
 */
bool browser_window_forward_available(struct browser_window *bw);


/**
 * Check availability of Reload action for a given browser window
 *
 * \param bw  browser window
 * \return true if Reload action is available
 */
bool browser_window_reload_available(struct browser_window *bw);


/**
 * Check availability of Stop action for a given browser window
 *
 * \param bw  browser window
 * \return true if Stop action is available
 */
bool browser_window_stop_available(struct browser_window *bw);


/**
 * Redraw an area of a window.
 *
 * Calls the redraw function for the content.
 *
 * \param  bw    The window to redraw
 * \param  x     coordinate for top-left of redraw
 * \param  y     coordinate for top-left of redraw
 * \param  clip  clip rectangle coordinates
 * \param  ctx   redraw context
 * \return true if successful, false otherwise
 *
 * The clip rectangle is guaranteed to be filled to its extents, so there is
 * no need to render a solid background first.
 *
 * x, y and clip are coordinates from the top left of the canvas area.
 *
 * The top left corner of the clip rectangle is (x0, y0) and
 * the bottom right corner of the clip rectangle is (x1, y1).
 * Units for x, y and clip are pixels.
 */
bool browser_window_redraw(struct browser_window *bw, int x, int y,
		const struct rect *clip, const struct redraw_context *ctx);


/**
 * Check whether browser window is ready for redraw
 *
 * \param  bw    The window to redraw
 * \return true if browser window is ready for redraw
 */
bool browser_window_redraw_ready(struct browser_window *bw);

/**
 * Get the position of the current browser window with respect to the root or
 * parent browser window
 *
 * \param  bw     browser window to get the position of
 * \param  root   true if we want position wrt root bw, false if wrt parent bw
 * \param  pos_x  updated to x position of bw
 * \param  pos_y  updated to y position of bw
 */
void browser_window_get_position(struct browser_window *bw, bool root,
		int *pos_x, int *pos_y);

/**
 * Set the position of the current browser window with respect to the parent
 * browser window
 *
 * \param  bw     browser window to set the position of
 * \param  x      x position of bw
 * \param  y      y position of bw
 */
void browser_window_set_position(struct browser_window *bw, int x, int y);


/**
 * Set drag type for a browser window, and inform front end
 *
 * \param  bw     browser window to set the type of the current drag for
 * \param  type   drag type
 * \param  rect   area pointer may be confined to, during drag, or NULL
 */
void browser_window_set_drag_type(struct browser_window *bw,
		browser_drag_type type, const struct rect *rect);

/**
 * Get type of any current drag for a browser window
 *
 * \param  bw     browser window to set the type of the current drag for
 * \return  drag type
 */
browser_drag_type browser_window_get_drag_type(struct browser_window *bw);

/**
 * Check whether browser window can accept a cut/copy/paste, or has a selection
 * that could be saved.
 *
 * \param  bw    The browser window
 * \return flags indicating editor flags
 */
browser_editor_flags browser_window_get_editor_flags(struct browser_window *bw);

/**
 * Find out if given browser window content is selectable
 *
 * \param bw	browser window to look at
 * \return true iff browser window is selectable
 */
bool browser_window_can_select(struct browser_window *bw);

/**
 * Get the current selection from a root browser window, ownership passed to
 * caller, who must free() it.
 *
 * \param  bw    The browser window
 * \return the selected text string, or NULL
 */
char * browser_window_get_selection(struct browser_window *bw);

/**
 * Find out if given browser window can be searched
 *
 * \param bw	browser window to look at
 * \return true iff browser window is searchable
 */
bool browser_window_can_search(struct browser_window *bw);

/**
 * Find out if a browser window contains a frameset
 *
 * \param bw	browser window to look at
 * \return true iff browser window contains a frameset
 */
bool browser_window_is_frameset(struct browser_window *bw);

/**
 * Get the browser window's scrollbar details.
 *
 * Vertical and horizontal scrollbars may be {YES|NO|AUTO}, although
 * it is entirely up to the front end whether this is implemented.
 * e.g. if the gui toolkit style-guide says all windows must have
 * scrollbars then this API can be ignored.
 *
 * \param bw  browser window to look at
 * \param h   Updated to indicate horizontal scrollbar type
 * \param v   Updated to indicate vertical scrollbar type
 * \return NSERROR_OK, or appropriate error otherwise
 */
nserror browser_window_get_scrollbar_type(struct browser_window *bw,
		browser_scrolling *h, browser_scrolling *v);


/**
 * Dump debug info concerning the browser window's contents to file
 *
 * \param bw The browser window.
 * \param f The file to dump to.
 * \param op The debug operation type to dump.
 * \return NSERROR_OK on success or error code on faliure.
 */
nserror browser_window_debug_dump(struct browser_window *bw, FILE *f, enum content_debug op);

/**
 * Set debug options on a window
 *
 * \param bw The browser window.
 * \param op The debug operation type.
 * \return NSERROR_OK on success or error code on faliure.
 */
nserror browser_window_debug(struct browser_window *bw, enum content_debug op);

/**
 * Obtain a browsing contexts name.
 *
 * The returned pointer is owned bu the browsing context and is only
 *  valid untill the next operation on that context.
 * The returned name may be NULL if no name has been set.
 * \todo This does not consider behaviour wrt frames
 *
 * \param bw The browser window.
 * \param name recives result string.
 * \return NSERROR_OK
 */
nserror browser_window_get_name(struct browser_window *bw, const char **name);

/**
 * Push the current content's title to the front end again.
 *
 * The window and tab label are set when a content becomes current; a title
 * that changes afterwards (`document.title = ...` from script) has to be
 * announced by hand. A frame or a window without a front end is a no-op.
 *
 * \param bw  browser window whose content's title changed
 */
void browser_window_refresh_title(struct browser_window *bw);

/**
 * Set a browsing contexts name.
 *
 * Changes a browsing contexts name to a copy of that passed and the
 *  value is not subsequently referenced.
 *
 * \param bw The browser window.
 * \param name The name string to set.
 * \return NSERROR_OK and the name is updated or NSERROR_NOMEM and the
 *         original name is untouched.
 */
nserror browser_window_set_name(struct browser_window *bw, const char *name);

/**
 * Execute some JavaScript code in a browsing context.
 *
 * Runs the passed in JavaScript code in the browsing context.
 *
 * \param bw The browser window
 * \param src The JavaScript source code
 * \param srclen The length of the source code
 * \return Whether the JS function was successfully injected into the content
 */
bool browser_window_exec(struct browser_window *bw, const char *src, size_t srclen);

/**
 * Log a console message into the browser window console.
 *
 * If the targetted browser window is a frame, the message will be bubbled
 * to the outermost window to be logged.
 *
 * \param bw The browser window
 * \param src The source of the message
 * \param msg The text of the message
 * \param msglen The length of the text of the message
 * \param flags Flags for the message
 * \return Whether or not the logged message succeeded in being stored
 */
nserror browser_window_console_log(struct browser_window *bw,
				   browser_window_console_source src,
				   const char *msg,
				   size_t msglen,
				   browser_window_console_flags flags);

/**
 * Request the current browser window page info state.
 *
 * The page information state is an indicator enumeration to be used by
 * frontends to indicate to the user if the page they are viewing is able
 * to be trusted.  This is often shown as a padlock of some kind.
 *
 * This is also used by the internal page information corewindow to render
 * to the user what the situation is.
 *
 * \param bw The browser window
 * \return The state of the browser window
 */
browser_window_page_info_state browser_window_get_page_info_state(
		const struct browser_window *bw);

/**
 * Request the current browser window SSL certificate chain.
 *
 * When the page has SSL information, this will retrieve the certificate chain.
 *
 * If there is no chain available, this will return NSERROR_NOT_FOUND
 *
 * \param bw The browser window
 * \param chain Pointer to be filled out with certificate chain
 * \return Whether or not the chain is available
 */
nserror browser_window_get_ssl_chain(struct browser_window *bw, struct cert_chain **chain);

/**
 * Get the number of cookies in use for the current page.
 *
 * \param bw  A browser window.
 * \return Number of cookies in use, or 0 on error.
 */
int browser_window_get_cookie_count(
		const struct browser_window *bw);

/**
 * Open cookie viewer for the current page.
 *
 * \param bw  A browser window.
 * \return NSERROR_OK, or appropriate error otherwise.
 */
nserror browser_window_show_cookies(
		const struct browser_window *bw);

/**
 * Show the certificate page for the current page.
 *
 * Does nothing for a page without certificates.
 *
 * \param bw  A browser window.
 * \return NSERROR_OK, or appropriate error otherwise.
 */
nserror browser_window_show_certificates(
		struct browser_window *bw);

#endif
