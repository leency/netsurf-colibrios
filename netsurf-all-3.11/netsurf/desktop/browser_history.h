/*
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
 * Interface to browser history operations
 *
 * The are operations on a browsing contexts history. These interfaces
 * allow navigation forward and backwards in the history as well as
 * enumerating the entries.
 *
 * The local history viewing is distinct via corewindow defined in
 * desktop/local_history.h
 */

#ifndef NETSURF_DESKTOP_BROWSER_HISTORY_H
#define NETSURF_DESKTOP_BROWSER_HISTORY_H

#include <stdbool.h>

#include "utils/errors.h"

struct browser_window;
struct history_entry;
struct bitmap;
struct nsurl;
struct hlcache_handle;


/**
 * Open a history entry for a document that is loading.
 *
 * Called once the loading document has a script environment, which is the
 * first moment it can call pushState or read location. Until it has an entry
 * of its own the current entry is still the one belonging to the page it is
 * replacing, and those calls would land on -- and overwrite -- that.
 *
 * The entry becomes current immediately, so from here the window's history and
 * address describe the loading document rather than the displayed one. It is
 * provisional until the load commits: browser_window_history_commit() fills in
 * the title and thumbnail that only exist once the page has rendered, and
 * browser_window_history_abandon() removes it if the load never gets there.
 *
 * \param bw        Browser window to open the entry in.
 * \param url       Final address of the loading document.
 * \param frag_id   Fragment identifier, or NULL.
 * \param new_entry true if this navigation adds an entry. False for a reload,
 *                  and for a traversal that has already moved the current
 *                  entry to its target: those adopt the entry that is already
 *                  there, keeping its address, state and scroll offsets and
 *                  taking only a fresh document serial.
 * \return NSERROR_OK, or error code on failure.
 */
nserror browser_window_history_begin(struct browser_window *bw,
		struct nsurl *url, lwc_string *frag_id, bool new_entry);


/**
 * Complete the provisional history entry from the content that loaded.
 *
 * \param bw      Browser window holding the provisional entry.
 * \param content The content that has become current.
 * \return NSERROR_OK, NSERROR_INVALID if there is no provisional entry.
 */
nserror browser_window_history_commit(struct browser_window *bw,
		struct hlcache_handle *content);


/**
 * Discard the provisional history entry, and anything pushState hung off it.
 *
 * For loads that end without committing -- an error, a stop, a download, a
 * navigation that replaces them. The history is left exactly as it was before
 * browser_window_history_begin(), including which entry is current.
 *
 * \param bw Browser window that may hold a provisional entry.
 * \return NSERROR_OK, including when there is nothing to abandon.
 */
nserror browser_window_history_abandon(struct browser_window *bw);


/**
 * Whether a loading document has taken over the current history entry.
 *
 * \param bw A browser window.
 * \return true if there is a provisional entry.
 */
bool browser_window_history_has_provisional(const struct browser_window *bw);

/**
 * Whether traversing to `entry` would stay within the loaded document.
 *
 * True only for entries that pushState created from the document that is
 * loaded now (and for that document's own entry). Callers use it to decide
 * whether a traversal warrants a popstate event instead of a page load.
 *
 * \param bw    A browser window.
 * \param entry Entry that is about to be traversed to.
 * \return true if no fetch will occur.
 */
bool browser_window_history_is_same_document(struct browser_window *bw,
		struct history_entry *entry);


/**
 * An entry's address as the document should be told it -- fragment included.
 *
 * The entry stores the URL and the fragment apart, because the fetcher wants
 * one and the scroll wants the other. A document asked where it is must be
 * given both: location.href and location.hash are read straight off this, and
 * with the plain URL a page that keys off location.hash saw an empty string
 * after every anchor click -- and so did every hashchange listener.
 *
 * The result is owned by the entry and cached on it; do not unref it, and do
 * not hold it across a change to the entry's fragment.
 *
 * \param entry Entry to ask about, or NULL.
 * \return the entry's URL with its fragment, or NULL if \a entry is NULL.
 */
struct nsurl *browser_window_history_entry_url_full(struct history_entry *entry);


/**
 * Add or replace a session history entry without navigating.
 *
 * This is history.pushState()/replaceState(). The entry belongs to the
 * document that is loaded now, so traversing to or from it later stays in
 * that document: no fetch, just a popstate. The address bar is updated,
 * because the whole point of the call is that the URL should reflect the
 * state the page has moved to.
 *
 * The URL is not fetched and not validated beyond being a URL; the same-origin
 * restriction the spec places on it is the caller's to apply.
 *
 * \param bw      Browser window to add the entry to.
 * \param url     New URL for the entry, or NULL to keep the current one.
 * \param state   JSON-encoded state to attach, or NULL for none. Copied.
 * \param replace true to overwrite the current entry, false to add one after
 *                it (which, as with any new entry, drops its forward tree).
 * \return NSERROR_OK, or error code on failure.
 */
nserror browser_window_history_push(struct browser_window *bw,
		struct nsurl *url, const char *state, bool replace);


/**
 * The JSON-encoded state attached to the current history entry.
 *
 * \param bw A browser window.
 * \return the state, owned by the history, or NULL if the entry has none.
 */
const char *browser_window_history_get_state(struct browser_window *bw);


/**
 * The number of entries reachable from the current one.
 *
 * That is history.length: the entries behind, the current one, and the ones
 * ahead along the preferred path. The tree may hold more than this -- other
 * branches are not reachable by go(), so they do not count.
 *
 * \param bw A browser window.
 * \return the entry count, at least 1 once anything has been loaded.
 */
int browser_window_history_length(struct browser_window *bw);


/**
 * Move `delta` entries along the history, as history.go() does.
 *
 * Out-of-range deltas do nothing at all, per the spec. A delta of 0 is a
 * reload. A move that stays inside the loaded document fires popstate at the
 * page, as any traversal does -- see browser_window_history_go().
 *
 * \param bw    A browser window.
 * \param delta Entries to move; negative is backwards.
 * \return NSERROR_OK if the move happened or was a no-op, error code on
 *         failure.
 */
nserror browser_window_history_go_relative(struct browser_window *bw,
		int delta);


/**
 * Go back in the history.
 *
 * \param bw A browser window to navigate the history in.
 * \param new_window whether to open in new window.
 * \return NSERROR_OK or error code on faliure.
 */
nserror browser_window_history_back(struct browser_window *bw, bool new_window);


/**
 * Go forward in the history.
 *
 * \param bw A browser window to navigate the history in.
 * \param new_window whether to open in new window.
 * \return NSERROR_OK or error code on faliure.
 */
nserror browser_window_history_forward(struct browser_window *bw, bool new_window);


/**
 * Check whether it is pssible to go back in the history.
 *
 * \param bw A browser window to check the history navigation in.
 * \return true if the history can go back, false otherwise
 */
bool browser_window_history_back_available(struct browser_window *bw);


/**
 * Check whether it is pssible to go forwards in the history.
 *
 * \param bw A browser window to check the history navigation in.
 * \return true if the history can go forwards, false otherwise
 */
bool browser_window_history_forward_available(struct browser_window *bw);

/**
 * Get the thumbnail bitmap for the current history entry
 *
 * \param bw The browser window
 * \param bitmap The bitmat for the current history entry.
 * \return NSERROR_OK or error code on faliure.
 */
nserror browser_window_history_get_thumbnail(struct browser_window *bw, struct bitmap **bitmap_out);

/**
 * Callback function type for history enumeration
 *
 * \param	bw		The browser window with history being enumerated
 * \param	x0, y0, x1, y1	Coordinates of entry in history tree view
 * \param	entry		Current history entry
 * \return	true to continue enumeration, false to cancel enumeration
 */
typedef bool (*browser_window_history_enumerate_cb)(
		const struct browser_window *bw,
		int x0, int y0, int x1, int y1, 
		const struct history_entry *entry, void *user_data);


/**
 * Enumerate all entries in the history.
 * Do not change the history while it is being enumerated.
 *
 * \param	bw		The browser window to enumerate history of
 * \param	cb		callback function
 * \param	user_data	context pointer passed to cb
 */
void browser_window_history_enumerate(const struct browser_window *bw,
		browser_window_history_enumerate_cb cb, void *user_data);


/**
 * Enumerate all entries that will be reached by the 'forward' button
 *
 * \param	bw		The browser window to enumerate history of
 * \param	cb		The callback function
 * \param	user_data	Data passed to the callback
 */
void browser_window_history_enumerate_forward(const struct browser_window *bw, 
		browser_window_history_enumerate_cb cb, void *user_data);


/**
 * Enumerate all entries that will be reached by the 'back' button
 *
 * \param	bw		The browser window to enumerate history of
 * \param	cb		The callback function
 * \param	user_data	Data passed to the callback
 */
void browser_window_history_enumerate_back(const struct browser_window *bw, 
		browser_window_history_enumerate_cb cb, void *user_data);


/**
 * Returns the URL to a history entry
 *
 * \param entry the history entry to retrieve the URL from
 * \return A referenced nsurl URL
 */
struct nsurl *browser_window_history_entry_get_url(const struct history_entry *entry);


/**
 * Returns the URL to a history entry
 *
 * \param entry the history entry to retrieve the fragment id from
 * \return the fragment id
 */
const char *browser_window_history_entry_get_fragment_id(const struct history_entry *entry);


/**
 * Returns the title of a history entry
 *
 * \param entry The history entry to retrieve the title from
 * \return the title
 */
const char *browser_window_history_entry_get_title(const struct history_entry *entry);


/**
 * Navigate to specified history entry, optionally in new window
 *
 * \param  bw          browser window
 * \param  entry       entry to open
 * \param  new_window  open entry in new window
 * \return NSERROR_OK or error code on faliure.
 */
nserror browser_window_history_go(struct browser_window *bw, struct history_entry *entry, bool new_window);

#endif
