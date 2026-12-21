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
 * Browser window private structure.
 */

#ifndef NETSURF_DESKTOP_BROWSER_PRIVATE_H_
#define NETSURF_DESKTOP_BROWSER_PRIVATE_H_

#include "content/fetch.h"
#include "desktop/frame_types.h"

struct box;
struct hlcache_handle;
struct gui_window;
struct selection;
struct nsurl;

/**
 * history entry page information
 */
struct history_page {
	struct nsurl *url;    /**< Page URL, never NULL. */
	lwc_string *frag_id; /** Fragment identifier, or NULL. */
	/**
	 * \a url with \a frag_id spliced back on, built on demand, or NULL.
	 *
	 * The two are stored apart because the fragment is the browser's
	 * business (where to scroll) and the URL is the fetcher's. A document
	 * asked where it is must be told BOTH -- location.href and .hash come
	 * from here -- and used to be told only the URL, so a page that keys
	 * off location.hash saw an empty string after every anchor click. It
	 * was invisible for as long as nothing raised hashchange.
	 *
	 * Cached rather than built per call because the accessor hands out a
	 * borrowed pointer; \a url_frag_key is the fragment it was built from,
	 * so a changed fragment rebuilds it.
	 */
	struct nsurl *url_frag;
	lwc_string *url_frag_key;
	char *title;  /**< Page title, never NULL. */
	struct bitmap *bitmap;  /**< Thumbnail bitmap, or NULL. */
	float scroll_x; /**< Scroll X offset when visited */
	float scroll_y; /**< Scroll Y offset when visited */
	/**
	 * history.state for this entry, JSON encoded, or NULL.
	 *
	 * Serialised rather than held as a live JS value so that this layer
	 * does not depend on the script engine. JSON is not the structured
	 * clone the spec asks for -- it drops Dates, Maps and cycles -- but
	 * routing state is objects of strings and numbers.
	 */
	char *state;
	/**
	 * Identifies the document this entry belongs to.
	 *
	 * Entries added by pushState share the serial of the document that
	 * pushed them, which is how a traversal knows not to refetch: moving
	 * between two entries with the same serial stays in one document and
	 * only fires popstate. A real navigation always takes a fresh serial.
	 */
	unsigned int doc_serial;
};

/**
 * A node in the history tree.
 */
struct history_entry {
	struct history_page page;
	struct history_entry *back;  /**< Parent. */
	struct history_entry *next;  /**< Next sibling. */
	struct history_entry *forward;  /**< First child. */
	struct history_entry *forward_pref;  /**< Child in direction of
						  current entry. */
	struct history_entry *forward_last;  /**< Last child. */
	unsigned int children;  /**< Number of children. */
	int x;  /**< Position of node. */
	int y;  /**< Position of node. */
};

/**
 * History tree for a window.
 */
struct history {
	/** First page in tree (page that window opened with). */
	struct history_entry *start;
	/** Current position in tree. */
	struct history_entry *current;
	/**
	 * Entry for a document that is loading but has not committed, or NULL.
	 *
	 * Created as soon as the loading document has a script environment,
	 * because from that moment its scripts can call pushState and read
	 * location, and until it has an entry of its own those calls land on
	 * the entry of the page it is replacing. See
	 * browser_window_history_begin().
	 */
	struct history_entry *provisional;
	/** Parent's forward_pref before `provisional` was linked in. */
	struct history_entry *provisional_pref;
	/** Parent's forward_last before `provisional` was linked in. */
	struct history_entry *provisional_last;
	/**
	 * Whether `provisional` is an entry that already existed.
	 *
	 * A reload, and a traversal that crosses documents, land a new document
	 * on an entry the history already holds rather than adding one. Such an
	 * entry is adopted in place, so abandoning it must not unlink it.
	 */
	bool provisional_adopted;
	/** doc_serial of an adopted entry before it was re-stamped. */
	unsigned int provisional_old_serial;
	/**
	 * The page identity of an adopted entry before it was re-stamped,
	 * or url NULL when adoption changed nothing but the serial.
	 *
	 * A replace-style navigation -- location.replace(), a script setting
	 * location from a redirect interstitial -- adds no entry, so it
	 * adopts the current one and the entry must take the NEW document's
	 * address there and then: scripts read location.href while their page
	 * is still loading, and a router that sees the replaced page's URL
	 * resolves the wrong route (vuejs.org via duckduckgo's interstitial
	 * rendered its own 404 over the right content). The old identity is
	 * parked here so an abandoned load can put it back, since the entry
	 * then still describes the page that stayed on display.
	 */
	struct nsurl *provisional_old_url;
	lwc_string *provisional_old_frag;	/**< With provisional_old_url. */
	char *provisional_old_state;		/**< With provisional_old_url. */
	/** Serial to give the next document committed in this window. */
	unsigned int next_doc_serial;
	/** Width of layout. */
	int width;
	/** Height of layout. */
	int height;
};

/**
 * The parameters for a fetch.
 */
struct browser_fetch_parameters {
	struct nsurl *url;                           /**< The URL to fetch */
	struct nsurl *referrer;			     /**< Optional refererer */
	enum browser_window_nav_flags flags;	     /**< Navigation flags */
	char *post_urlenc;			     /**< URL encoded post data */
	struct fetch_multipart_data *post_multipart; /**< Multipart post data */
	char *parent_charset;			     /**< Optional parent character set */
	bool parent_quirks;			     /**< Optional parent quirks */
};


/**
 * Browser window data.
 */
struct browser_window {
	/**
	 * Content handle of page currently displayed which must have
	 *  READY or DONE status or NULL for no content.
	 */
	struct hlcache_handle *current_content;

	/**
	 * The fetch parameters for the current content
	 */
	struct browser_fetch_parameters current_parameters;

	/**
	 * The certificate chain for the current content
	 */
	struct cert_chain *current_cert_chain;

	/**
	 * Content handle of page in process of being loaded or NULL
	 * if no page is being loaded.
	 */
	struct hlcache_handle *loading_content;

	/**
	 * ColibriOS: the content the last root-window redraw actually
	 * painted. Compared by pointer only (never dereferenced) and
	 * cleared whenever current_content changes, so a recycled
	 * allocation cannot pass for "already on screen". Read by
	 * browser_window_kos_longrun_wanted().
	 */
	struct hlcache_handle *kos_painted_content;

	/**
	 * The fetch parameters for the loading content
	 */
	struct browser_fetch_parameters loading_parameters;

	/**
	 * The certificate chain for the loading content
	 */
	struct cert_chain *loading_cert_chain;

	/**
	 * Favicon
	 */
	struct {
		/**
		 * content handle of current page favicon
		 */
		struct hlcache_handle *current;

		/**
		 * content handle for favicon which we started loading
		 * early
		 */
		struct hlcache_handle *loading;

		/**
		 * flag to indicate favicon fetch already failed which
		 * prevents infinite error looping.
		 */
		bool failed;
	} favicon;

	/** local history handle. */
	struct history *history;

	/**
	 * Platform specific window data only valid at top level.
	 */
	struct gui_window *window;

	/** Busy indicator is active. */
	bool throbbing;
	/** Add loading_content to the window history when it loads. */
	bool history_add;
	/** Internal navigation, do not update URL etc */
	bool internal_nav;

	/** Fragment identifier for current_content. */
	lwc_string *frag_id;

	/**
	 * Current drag status.
	 *
	 * These values are only vald whle type is not DRAGGING_NONE
	 */
	struct {
		/** the type of drag in progress */
		browser_drag_type type;

		/** Current drag's browser window, when not in root bw. */
		struct browser_window *window;

		/** Mouse position at start of current scroll drag. */
		int start_x;
		int start_y;

		/** Scroll offsets at start of current scroll draw. */
		int start_scroll_x;
		int start_scroll_y;

		/** Frame resize directions for current frame resize drag. */
		unsigned int resize_left : 1;
		unsigned int resize_right : 1;
		unsigned int resize_up : 1;
		unsigned int resize_down : 1;
	} drag;

	/** Current fetch is download */
	bool download;

	/** Refresh interval (-1 if undefined) */
	int refresh_interval;

	/** Window dimensions */
	int x;
	int y;
	int width;
	int height;

	struct scrollbar *scroll_x;  /**< Horizontal scroll. */
	struct scrollbar *scroll_y;  /**< Vertical scroll. */

	/** scale of window contents */
	float scale;

	/** Window characteristics */
	enum {
		BROWSER_WINDOW_NORMAL,
		BROWSER_WINDOW_IFRAME,
		BROWSER_WINDOW_FRAME,
		BROWSER_WINDOW_FRAMESET,
	} browser_window_type;

	/** frameset characteristics */
	int rows;
	int cols;

	/** frame dimensions */
	struct frame_dimension frame_width;
	struct frame_dimension frame_height;
	int margin_width;
	int margin_height;

	/** frame name for targetting */
	char *name;

	/** frame characteristics */
	bool no_resize;
	browser_scrolling scrolling;
	bool border;
	colour border_colour;

	/** iframe parent box */
	struct box *box;

	/** [cols * rows] children */
	struct browser_window *children;
	struct browser_window *parent;

	/** [iframe_count] iframes, in document order.
	 *
	 * Individually allocated, not one contiguous array: a window's address
	 * is held by its content callbacks, its scrollbars and its children,
	 * so an iframe that survives a change to the SET of iframes must stay
	 * exactly where it is (see browser_window_sync_iframes()). Slots may
	 * be NULL only transiently, while the set is being rebuilt.
	 *
	 * This array is the iteration order; the OWNERSHIP link runs the other
	 * way, from the content's iframe descriptor to the window it made. */
	int iframe_count;
	struct browser_window **iframes;

	/** browser window child of root browser window which has input focus */
	struct browser_window *focus;

	/** Last time a link was followed in this window */
	uint64_t last_action;

	/** Current selection */
	struct {
		struct browser_window *bw;
		bool read_only;
	} selection;
	bool can_edit;

	/** current javascript context */
	struct jsheap *jsheap;

	/** \a jsheap belongs to an ancestor window, so this one must not
	 * destroy it.
	 *
	 * A same-origin child frame runs its document as another context on
	 * the PARENT's heap rather than on a heap of its own. Contexts of one
	 * heap share an object graph, which is the whole point: it is what
	 * lets iframe.contentWindow be the frame's real Window -- with its own
	 * globals, its own XMLHttpRequest, its own document -- instead of a
	 * stand-in object that cannot hold anything from the other side. A
	 * cross-origin frame keeps its own heap, so nothing of its can be
	 * reached from here at all.
	 */
	bool jsheap_borrowed;

	/** Stable handle for this window, never reused.
	 *
	 * A JS heap cannot hold a browser_window pointer: the object it puts
	 * it in (the `source` of a MessageEvent, a WindowProxy standing in for
	 * a frame) outlives the window whenever the frame navigates or is
	 * removed, and a stale pointer there is a use-after-free reachable
	 * from page script. Scripts get this number instead and
	 * browser_window_from_id() resolves it, answering NULL once the window
	 * is gone. Zero until browser_window_get_id() is first asked. */
	uint32_t id;

	/** cache of the currently displayed status text. */
	struct {
		char *text; /**< Current status bar text. */
		int text_len; /**< Length of the status::text buffer. */
		int match; /**< Number of times an idempotent status-set operation was performed. */
		int miss; /**< Number of times status was really updated. */
	} status;

	/** Sticky user activation: a real button press or key went to this
	 * window or one of its frames (HTML "has been activated"). */
	bool nsk_activated;

	/** One of this window's frames is a Turnstile challenge held back
	 * until nsk_activated (see browser_window_iframe_navigate()). */
	bool nsk_ts_parked;
};


/**
 * Initialise common parts of a browser window
 *
 * \param flags     Flags to control operation
 * \param bw        The window to initialise
 * \param existing  The existing window if cloning, else NULL
 */
nserror browser_window_initialise_common(enum browser_window_create_flags flags,
		struct browser_window *bw,
		const struct browser_window *existing);


/**
 * Release all memory associated with a browser window.
 *
 * \param bw browser window
 */
nserror browser_window_destroy_internal(struct browser_window *bw);

/**
 * Re-evaluate the root window's busy indicator.
 *
 * The throbber is reference-counted only implicitly: it turns off when a
 * load finishes and no window under the root is still loading. A window
 * that is DESTROYED while loading never reports finishing, so its bit
 * simply disappears and nothing re-asks the question -- the spinner runs
 * for ever. That is reachable from an ordinary page: an <iframe> whose
 * descriptor stops claiming its window (a re-box, a src= change) has that
 * window destroyed by browser_window_sync_iframes() mid-fetch.
 *
 * Call after such a destruction, once the parent's iframes array no longer
 * refers to the freed window.
 *
 * \param bw any window in the tree; the root is found from it
 */
void browser_window_settle_throbber(struct browser_window *bw);

/**
 * Get the dimensions of the area a browser window occupies
 *
 * \param  bw      The browser window to get dimensions of
 * \param  width   Updated to the browser window viewport width
 * \param  height  Updated to the browser window viewport height
 * \return NSERROR_OK and width and height updated otherwise error code
 */
nserror browser_window_get_dimensions(struct browser_window *bw,
		int *width, int *height);


/**
 * Update the extent of the inside of a browser window to that of the current
 * content
 *
 * \param bw browser_window to update the extent of
 */
void browser_window_update_extent(struct browser_window *bw);


/**
 * Cause an area of a browser window to be marked invalid and hence redrawn.
 *
 * \param bw The browser window to update.
 * \param rect The area to redraw
 */
nserror browser_window_invalidate_rect(struct browser_window *bw, struct rect *rect);


/**
 * Change the status bar of a browser window.
 *
 * \param  bw	 browser window
 * \param  text  new status text (copied)
 */
void browser_window_set_status(struct browser_window *bw, const char *text);


/**
 * Record a real button press or key in a window: it and its ancestors
 * become activated, and frames held back until then are released.
 */
void browser_window_note_activation(struct browser_window *bw);


/**
 * Get the root level browser window
 *
 * \param  bw     browser window to set the type of the current drag for
 * \return  root browser window
 */
struct browser_window * browser_window_get_root(
		struct browser_window *bw);


/**
 * Create a new history tree for a browser window window.
 *
 * \param bw browser window to create history for.
 *
 * \return NSERROR_OK or appropriate error otherwise
 */
nserror browser_window_history_create(struct browser_window *bw);

/**
 * Clone a bw's history tree for new bw
 *
 * \param  existing	browser window with history to clone.
 * \param  clone	browser window to make cloned history for.
 *
 * \return  NSERROR_OK or appropriate error otherwise
 */
nserror browser_window_history_clone(const struct browser_window *existing,
		struct browser_window *clone);


/**
 * Insert a url into the history tree.
 *
 * \param  bw       browser window with history object
 * \param  content  content to add to history
 * \param  frag_id  fragment identifier, or NULL.
 * \return NSERROR_OK or error code on faliure.
 *
 * The page is added after the current entry and becomes current.
 */
nserror browser_window_history_add(struct browser_window *bw,
		struct hlcache_handle *content, lwc_string *frag_id);

/**
 * Update the thumbnail and scroll offsets for the current entry.
 *
 * \param bw The browser window to update the history within.
 * \param content content for current entry
 * \return NSERROR_OK or error code on faliure.
 */
nserror browser_window_history_update(struct browser_window *bw,
		struct hlcache_handle *content);

/**
 * Retrieve the stored scroll offsets for the current history entry
 *
 * \param bw The browser window to retrieve scroll offsets for.
 * \param sx Pointer to a float for the X scroll offset
 * \param sy Pointer to a float for the Y scroll offset
 * \return NSERROR_OK or error code on failure.
 */
nserror browser_window_history_get_scroll(struct browser_window *bw,
					  float *sx, float *sy);

/**
 * Free a history structure.
 *
 * \param bw The browser window to destroy the history within.
 */
void browser_window_history_destroy(struct browser_window *bw);

/**
 * Type for handling query responses short-term
 */
typedef nserror (*browser_window_query_callback)(bool proceed, void *pw);

/**
 * Navigate a browser window to the current parameters
 *
 * \param bw The browser window to cause to navigate
 */
nserror browser_window__reload_current_parameters(struct browser_window *bw);

bool browser_window_give_up_throbber(struct browser_window *);
void browser_window_log_throbbers(struct browser_window *);

#endif
