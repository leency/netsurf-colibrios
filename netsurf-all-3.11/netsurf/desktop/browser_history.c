/*
 * Copyright 2006 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2005 Richard Wilson <info@tinct.net>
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
 * Browser history tree implementation.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "utils/log.h"
#include "utils/utils.h"
#include "netsurf/layout.h"
#include "netsurf/content.h"
#include "netsurf/window.h"
#include "netsurf/browser_window.h"
#include "content/content.h"
#include "content/hlcache.h"
#include "content/urldb.h"
#include "netsurf/bitmap.h"
#include "utils/corestrings.h"

#include "desktop/gui_internal.h"
#include "desktop/browser_private.h"
#include "desktop/local_history_private.h"
#include "desktop/browser_history.h"
#include "kolibrios/kolibri_debug.h"

/**
 * Clone a history entry
 *
 * \param history opaque history structure, as returned by history_create()
 * \param entry entry to clone
 * \return A cloned history entry or NULL on error
 */
static struct history_entry *
browser_window_history__clone_entry(struct history *history,
				    struct history_entry *entry)
{
	struct history_entry *child;
	struct history_entry *new_child;
	struct history_entry *prev = NULL;
	struct history_entry *new_entry;

	assert(entry);
	assert(entry->page.url);
	assert(entry->page.title);

	/* clone the entry */
	new_entry = calloc(1, sizeof *entry);
	if (!new_entry) {
		return NULL;
	}

	/* copy page information */
	new_entry->page.title = strdup(entry->page.title);
	if (new_entry->page.title == NULL) {
		free(new_entry);
		return NULL;
	}

	new_entry->page.url = nsurl_ref(entry->page.url);
	if (new_entry->page.url == NULL) {
		free(new_entry->page.title);
		free(new_entry);
		return NULL;
	}

	new_entry->page.doc_serial = entry->page.doc_serial;
	/* Not copied: the clone builds its own on first ask. */
	new_entry->page.url_frag = NULL;
	new_entry->page.url_frag_key = NULL;

	if (entry->page.state == NULL) {
		new_entry->page.state = NULL;
	} else {
		new_entry->page.state = strdup(entry->page.state);
		if (new_entry->page.state == NULL) {
			nsurl_unref(new_entry->page.url);
			free(new_entry->page.title);
			free(new_entry);
			return NULL;
		}
	}

	if (entry->page.frag_id == NULL) {
		new_entry->page.frag_id = NULL;
	} else {
		new_entry->page.frag_id = lwc_string_ref(entry->page.frag_id);
		if (new_entry->page.frag_id == NULL) {
			nsurl_unref(new_entry->page.url);
			free(new_entry->page.state);
			free(new_entry);
			return NULL;
		}
	}

	if (entry->page.bitmap == NULL) {
		new_entry->page.bitmap = NULL;
	} else {
		/* create a new bitmap and copy original into it */
		unsigned char *bmsrc_data;
		unsigned char *bmdst_data;
		size_t bmsize;

		new_entry->page.bitmap = guit->bitmap->create(
				LOCAL_HISTORY_WIDTH,
				LOCAL_HISTORY_HEIGHT,
				BITMAP_OPAQUE);

		if (new_entry->page.bitmap != NULL) {
			bmsrc_data = guit->bitmap->get_buffer(entry->page.bitmap);
			bmdst_data = guit->bitmap->get_buffer(new_entry->page.bitmap);
			bmsize = guit->bitmap->get_rowstride(new_entry->page.bitmap) *
				guit->bitmap->get_height(new_entry->page.bitmap);
			memcpy(bmdst_data, bmsrc_data, bmsize);
		}
	}

	/* copy tree values */
	new_entry->back = entry->back;
	new_entry->next = entry->next;
	new_entry->forward = entry->forward;
	new_entry->forward_pref = entry->forward_pref;
	new_entry->forward_last = entry->forward_last;

	/* recurse for all children */
	for (child = new_entry->forward; child != NULL; child = child->next) {
		new_child = browser_window_history__clone_entry(history, child);
		if (new_child == NULL) {
			nsurl_unref(new_entry->page.url);
			if (new_entry->page.frag_id) {
				lwc_string_unref(new_entry->page.frag_id);
			}
			free(new_entry->page.title);
			free(new_entry->page.state);
			if (entry->page.bitmap != NULL) {
				guit->bitmap->destroy(entry->page.bitmap);
			}
			free(new_entry);
			return NULL;
		}

		new_child->back = new_entry;
		if (prev)
			prev->next = new_child;
		if (new_entry->forward == child)
			new_entry->forward = new_child;
		if (new_entry->forward_pref == child)
			new_entry->forward_pref = new_child;
		if (new_entry->forward_last == child)
			new_entry->forward_last = new_child;
		prev = new_child;
	}

	/* update references */
	if (history->current == entry) {
		history->current = new_entry;
	}

	return new_entry;
}


/**
 * Free an entry in the tree recursively.
 */

static void browser_window_history__free_entry(struct history_entry *entry)
{
	if (entry != NULL) {
		browser_window_history__free_entry(entry->forward);
		browser_window_history__free_entry(entry->next);

		nsurl_unref(entry->page.url);
		if (entry->page.frag_id) {
			lwc_string_unref(entry->page.frag_id);
		}
		if (entry->page.url_frag) {
			nsurl_unref(entry->page.url_frag);
		}
		if (entry->page.url_frag_key) {
			lwc_string_unref(entry->page.url_frag_key);
		}
		free(entry->page.title);
		free(entry->page.state);
		if (entry->page.bitmap != NULL) {
			guit->bitmap->destroy(entry->page.bitmap);
		}
		free(entry);
	}
}


/**
 * Recursively position a subtree.
 *
 * \param  history  history being laid out
 * \param  entry    subtree to position
 * \param  x        x position for entry
 * \param  y        smallest available y
 * \return  greatest y used by subtree
 */

static int browser_window_history__layout_subtree(struct history *history,
		struct history_entry *entry, int x, int y)
{
	struct history_entry *child;
	int y1 = y;

	if (history->width < x + LOCAL_HISTORY_WIDTH)
		history->width = x + LOCAL_HISTORY_WIDTH;

	if (!entry->forward) {
		entry->x = x;
		entry->y = y;
		return y + LOCAL_HISTORY_HEIGHT;
	}

	/* layout child subtrees below each other */
	for (child = entry->forward; child; child = child->next) {
		y1 = browser_window_history__layout_subtree(history, child,
				x + LOCAL_HISTORY_WIDTH + LOCAL_HISTORY_RIGHT_MARGIN, y1);
		if (child->next)
			y1 += LOCAL_HISTORY_BOTTOM_MARGIN;
	}

	/* place ourselves in the middle */
	entry->x = x;
	entry->y = (y + y1) / 2 - LOCAL_HISTORY_HEIGHT / 2;

	return y1;
}


/**
 * Compute node positions.
 *
 * \param  history  history to layout
 *
 * Each node's x and y are filled in.
 */

static void browser_window_history__layout(struct history *history)
{
	if (!history)
		return;

	history->width = 0;
	if (history->start)
		history->height = browser_window_history__layout_subtree(
				history, history->start,
				LOCAL_HISTORY_RIGHT_MARGIN / 2,
				LOCAL_HISTORY_BOTTOM_MARGIN / 2);
	else
		history->height = 0;

	history->width += LOCAL_HISTORY_RIGHT_MARGIN / 2;
	history->height += LOCAL_HISTORY_BOTTOM_MARGIN / 2;
}





/**
 * Enumerate subentries in history
 * See also history_enumerate()
 *
 * \param	bw		The browser window to enumerate history of
 * \param	entry		entry to start enumeration at
 * \param	cb			callback function
 * \param	ud			context pointer passed to cb
 * \return	true to continue enumeration, false to cancel
 */
static bool browser_window_history__enumerate_entry(
		const struct browser_window *bw,
		const struct history_entry *entry,
		browser_window_history_enumerate_cb cb,
		void *ud)
{
	const struct history_entry *child;

	if (!cb(bw, entry->x, entry->y,
			entry->x + LOCAL_HISTORY_WIDTH,
			entry->y + LOCAL_HISTORY_HEIGHT,
			entry, ud))
		return false;

	for (child = entry->forward; child; child = child->next) {
		if (!browser_window_history__enumerate_entry(bw, child,
				cb, ud))
			return false;
	}

	return true;
}


/* -------------------------------------------------------------------------- */


/* exported interface documented in desktop/browser_history.h */
nserror browser_window_history_create(struct browser_window *bw)
{
	struct history *history;

	bw->history = NULL;

	history = calloc(1, sizeof *history);
	if (history == NULL) {
		return NSERROR_NOMEM;
	}

	history->width = LOCAL_HISTORY_RIGHT_MARGIN / 2;
	history->height = LOCAL_HISTORY_BOTTOM_MARGIN / 2;

	bw->history = history;

	return NSERROR_OK;
}


/* exported interface documented in desktop/browser_history.h */
nserror browser_window_history_clone(const struct browser_window *existing,
		struct browser_window *clone)
{
	struct history *new_history;

	clone->history = NULL;

	if (existing == NULL || existing->history == NULL ||
			existing->history->start == NULL)
		/* Nothing to clone, create new history for clone window */
		return browser_window_history_create(clone);

	/* Make cloned history */
	new_history = malloc(sizeof *new_history);
	if (!new_history)
		return NSERROR_NOMEM;

	clone->history = new_history;
	memcpy(new_history, existing->history, sizeof *new_history);

	new_history->start = browser_window_history__clone_entry(new_history,
			new_history->start);
	if (!new_history->start) {
		NSLOG(netsurf, INFO, "Insufficient memory to clone history");
		browser_window_history_destroy(clone);
		clone->history = NULL;
		return NSERROR_NOMEM;
	}

	return NSERROR_OK;
}


/* exported interface documented in desktop/browser_history.h */
nserror
browser_window_history_add(struct browser_window *bw,
			   struct hlcache_handle *content,
			   lwc_string *frag_id)
{
	struct history *history;
	struct history_entry *entry;
	char *title;
	nserror ret;

	assert(bw);
	assert(bw->history);
	assert(content);

	history = bw->history;

	entry = malloc(sizeof *entry);
	if (entry == NULL) {
		return NSERROR_NOMEM;
	}

	/* page information */
	title = strdup(content_get_title(content));
	if (title == NULL) {
		free(entry);
		return NSERROR_NOMEM;
	}

	entry->page.url = nsurl_ref(hlcache_handle_get_url(content));
	entry->page.frag_id = frag_id ? lwc_string_ref(frag_id) : NULL;
	entry->page.url_frag = NULL;
	entry->page.url_frag_key = NULL;
	entry->page.title = title;
	entry->page.scroll_x = 0.0f;
	entry->page.scroll_y = 0.0f;
	entry->page.state = NULL;
	/* A real navigation: a new document, so a serial no pushState entry
	 * of the previous one can match. Pre-incremented, so 0 stays free as
	 * "no document". */
	entry->page.doc_serial = ++history->next_doc_serial;

	/* create thumbnail for localhistory view */
	NSLOG(netsurf, DEBUG,
	      "Creating thumbnail for %s", nsurl_access(entry->page.url));

	entry->page.bitmap = guit->bitmap->create(
			LOCAL_HISTORY_WIDTH, LOCAL_HISTORY_HEIGHT,
			BITMAP_CLEAR | BITMAP_OPAQUE);
	if (entry->page.bitmap != NULL) {
		ret = guit->bitmap->render(entry->page.bitmap, content);
		if (ret != NSERROR_OK) {
			/* Thumbnail render failed */
			NSLOG(netsurf, WARNING, "Thumbnail render failed");
		}
	}

	/* insert into tree */
	entry->back = history->current;
	entry->next = NULL;
	entry->forward = entry->forward_pref = entry->forward_last = NULL;
	entry->children = 0;

	if (history->current) {
		if (history->current->forward_last) {
			history->current->forward_last->next = entry;
		} else {
			history->current->forward = entry;
		}
		history->current->forward_pref = entry;
		history->current->forward_last = entry;
		history->current->children++;
	} else {
		history->start = entry;
	}
	history->current = entry;

	browser_window_history__layout(history);

	return NSERROR_OK;
}


/* exported interface documented in desktop/browser_history.h */
nserror browser_window_history_begin(struct browser_window *bw,
		struct nsurl *url, lwc_string *frag_id, bool new_entry)
{
	struct history *history;
	struct history_entry *entry;

	assert(bw != NULL);
	assert(url != NULL);

	if (bw->history == NULL) {
		return NSERROR_INVALID;
	}
	history = bw->history;

	/* Only one document can be loading into a window at a time, so a
	 * provisional entry still standing here belongs to a load that was
	 * replaced without reaching either of its ends. */
	if (history->provisional != NULL) {
		browser_window_history_abandon(bw);
	}

	/* A reload, or a traversal that has already pre-moved the current
	 * entry to its target, brings a new document to an entry that exists
	 * rather than adding one. Adopt it: the address, state and scroll
	 * offsets are the entry's own and the page is about to be given them
	 * back, so only the serial changes. It has to, because the document
	 * they belonged to is gone: any pushState entry that instance left
	 * behind must now read as a different document, or a traversal to it
	 * would skip the fetch it needs. */
	if (new_entry == false && history->current != NULL) {
		entry = history->current;

		history->provisional = entry;
		history->provisional_pref = NULL;
		history->provisional_last = NULL;
		history->provisional_adopted = true;
		history->provisional_old_serial = entry->page.doc_serial;

		entry->page.doc_serial = ++history->next_doc_serial;

		/* A reload or a traversal adopts an entry that already names
		 * this address. When it does not, this is a replace-style
		 * navigation -- location.replace() or equivalent -- and the
		 * entry must take the new document's identity now, not at
		 * commit: the document's scripts run while it loads, and they
		 * read location.href off this entry. The old identity is
		 * parked for abandon(), which restores it because the page it
		 * names is then still the one on display. */
		if (!nsurl_compare(entry->page.url, url, NSURL_COMPLETE)) {
			history->provisional_old_url = entry->page.url;
			history->provisional_old_frag = entry->page.frag_id;
			history->provisional_old_state = entry->page.state;

			entry->page.url = nsurl_ref(url);
			entry->page.frag_id =
				frag_id ? lwc_string_ref(frag_id) : NULL;
			entry->page.state = NULL;
		}

		return NSERROR_OK;
	}

	entry = calloc(1, sizeof *entry);
	if (entry == NULL) {
		return NSERROR_NOMEM;
	}

	/* The address is already final: this is called once the document is
	 * parsing, so every redirect has resolved. The title is not -- it is
	 * whatever <title> the parser has reached, so the URL stands in until
	 * the commit, the same placeholder the URL bar would show. */
	entry->page.url = nsurl_ref(url);
	entry->page.title = strdup(nsurl_access(url));
	if (entry->page.title == NULL) {
		nsurl_unref(entry->page.url);
		free(entry);
		return NSERROR_NOMEM;
	}
	entry->page.frag_id = frag_id ? lwc_string_ref(frag_id) : NULL;
	entry->page.scroll_x = 0.0f;
	entry->page.scroll_y = 0.0f;
	entry->page.state = NULL;
	/* A new document, so a serial that no pushState entry of the page
	 * being replaced can match. Pre-incremented, so 0 stays free as
	 * "no document". */
	entry->page.doc_serial = ++history->next_doc_serial;

	/* There is no box tree to render yet. The bitmap is created now so
	 * that the commit, and every later history_update, has something to
	 * render into; until then it is blank rather than absent, which the
	 * local history view draws as an empty page. */
	entry->page.bitmap = guit->bitmap->create(
			LOCAL_HISTORY_WIDTH, LOCAL_HISTORY_HEIGHT,
			BITMAP_CLEAR | BITMAP_OPAQUE);

	/* insert into tree */
	entry->back = history->current;
	entry->next = NULL;
	entry->forward = entry->forward_pref = entry->forward_last = NULL;
	entry->children = 0;

	if (history->current) {
		/* Remembered so that an abandoned load can put the parent back
		 * exactly as it was; the entry is always the last child, so
		 * the sibling before it is the parent's forward_last here. */
		history->provisional_pref = history->current->forward_pref;
		history->provisional_last = history->current->forward_last;

		if (history->current->forward_last) {
			history->current->forward_last->next = entry;
		} else {
			history->current->forward = entry;
		}
		history->current->forward_pref = entry;
		history->current->forward_last = entry;
		history->current->children++;
	} else {
		history->provisional_pref = NULL;
		history->provisional_last = NULL;
		history->start = entry;
	}
	history->current = entry;
	history->provisional = entry;
	history->provisional_adopted = false;

	browser_window_history__layout(history);

	return NSERROR_OK;
}


/* exported interface documented in desktop/browser_history.h */
nserror browser_window_history_commit(struct browser_window *bw,
		struct hlcache_handle *content)
{
	struct history *history;
	struct history_entry *entry;
	char *title;

	assert(bw != NULL);
	assert(content != NULL);

	if (bw->history == NULL || bw->history->provisional == NULL) {
		return NSERROR_INVALID;
	}
	history = bw->history;
	entry = history->provisional;

	title = strdup(content_get_title(content));
	if (title == NULL) {
		return NSERROR_NOMEM;
	}
	free(entry->page.title);
	entry->page.title = title;

	/* An adopted entry may predate this mechanism, or have been cloned from
	 * a window whose thumbnail render failed, so it can arrive without a
	 * bitmap to draw into. */
	if (entry->page.bitmap == NULL) {
		entry->page.bitmap = guit->bitmap->create(
				LOCAL_HISTORY_WIDTH, LOCAL_HISTORY_HEIGHT,
				BITMAP_CLEAR | BITMAP_OPAQUE);
	}
	if (entry->page.bitmap != NULL) {
		nserror ret = guit->bitmap->render(entry->page.bitmap, content);
		if (ret != NSERROR_OK) {
			NSLOG(netsurf, WARNING, "Thumbnail render failed");
		}
	}

	/* The load stands: the replaced page's identity is gone for good. */
	if (history->provisional_old_url != NULL) {
		nsurl_unref(history->provisional_old_url);
		history->provisional_old_url = NULL;
	}
	if (history->provisional_old_frag != NULL) {
		lwc_string_unref(history->provisional_old_frag);
		history->provisional_old_frag = NULL;
	}
	free(history->provisional_old_state);
	history->provisional_old_state = NULL;

	history->provisional = NULL;
	history->provisional_pref = NULL;
	history->provisional_last = NULL;
	history->provisional_adopted = false;

	return NSERROR_OK;
}


/* exported interface documented in desktop/browser_history.h */
nserror browser_window_history_abandon(struct browser_window *bw)
{
	struct history *history;
	struct history_entry *entry;
	struct history_entry *parent;

	assert(bw != NULL);

	if (bw->history == NULL || bw->history->provisional == NULL) {
		return NSERROR_OK;
	}
	history = bw->history;
	entry = history->provisional;
	parent = entry->back;

	/* An adopted entry was here before the load and outlives it: the page
	 * it describes is still the one on display. Only the serial was ours to
	 * change, so only the serial is put back. */
	if (history->provisional_adopted) {
		entry->page.doc_serial = history->provisional_old_serial;

		/* A replace-style load restamped the entry's identity when it
		 * began; the document it named never arrived, so the entry
		 * goes back to describing the page still on display. */
		if (history->provisional_old_url != NULL) {
			nsurl_unref(entry->page.url);
			entry->page.url = history->provisional_old_url;
			history->provisional_old_url = NULL;

			if (entry->page.frag_id != NULL) {
				lwc_string_unref(entry->page.frag_id);
			}
			entry->page.frag_id = history->provisional_old_frag;
			history->provisional_old_frag = NULL;

			free(entry->page.state);
			entry->page.state = history->provisional_old_state;
			history->provisional_old_state = NULL;
		}
		/* Scripts in the abandoned document may have pushed entries
		 * before it was given up on. They are left in the tree -- they
		 * have a URL and are reachable -- but the restored serial makes
		 * them read as another document, so traversing to one fetches
		 * rather than firing a popstate at a page that never loaded.
		 * What must not be left is the current position among them. */
		history->current = entry;
		history->provisional = NULL;
		history->provisional_adopted = false;
		return NSERROR_OK;
	}

	/* The entry goes, and with it anything pushState hung off it: those
	 * entries belong to a document that never became anything. */
	if (parent != NULL) {
		if (history->provisional_last != NULL) {
			history->provisional_last->next = NULL;
			parent->forward_last = history->provisional_last;
		} else {
			parent->forward = NULL;
			parent->forward_last = NULL;
		}
		parent->forward_pref = history->provisional_pref;
		if (parent->children > 0) {
			parent->children--;
		}
	} else {
		history->start = NULL;
	}
	history->current = parent;

	/* __free_entry walks siblings as well as children, and this entry is
	 * no longer anyone's sibling. */
	entry->next = NULL;
	browser_window_history__free_entry(entry);

	history->provisional = NULL;
	history->provisional_pref = NULL;
	history->provisional_last = NULL;

	browser_window_history__layout(history);

	return NSERROR_OK;
}


/* exported interface documented in desktop/browser_history.h */
bool browser_window_history_has_provisional(const struct browser_window *bw)
{
	return bw != NULL && bw->history != NULL &&
	       bw->history->provisional != NULL;
}


/* exported interface documented in desktop/browser_history.h */
nserror browser_window_history_update(struct browser_window *bw,
		struct hlcache_handle *content)
{
	struct history *history;
	char *title;
	int sx, sy;

	assert(bw != NULL);

	history = bw->history;

	if ((history == NULL) || (history->current == NULL)) {
		return NSERROR_INVALID;
	}

	/* While a document is loading it already owns the current entry, but
	 * the window is still displaying the page it will replace. Updating
	 * from that page would stamp its title, thumbnail and scroll offsets
	 * onto the new document's entry, and updating from the loading page
	 * would render a thumbnail of a box tree that is still being built.
	 * The commit fills the entry in once there is something to fill it
	 * from. */
	if (history->provisional != NULL) {
		return NSERROR_INVALID;
	}

	assert(history->current->page.url);
	assert(history->current->page.title);

	title = strdup(content_get_title(content));
	if (title == NULL) {
		return NSERROR_NOMEM;
	}
	NSLOG(netsurf, INFO, "Updating history entry for %s", title);
	free(history->current->page.title);
	history->current->page.title = title;

	if (history->current->page.bitmap != NULL) {
		guit->bitmap->render(history->current->page.bitmap, content);
	}

	if ((bw->window != NULL) &&
	    guit->window->get_scroll(bw->window, &sx, &sy)) {
		int content_height = content_get_height(content);
		int content_width = content_get_width(content);
		/* clamp width and height values */
		if (content_height < 1) {
			content_height = 1;
		}
		if (content_width < 1) {
			content_width = 1;
		}
		/* Successfully got scroll offsets, update the entry */
		history->current->page.scroll_x = \
			(float)sx / (float)content_width;
		history->current->page.scroll_y = \
			(float)sy / (float)content_height;
		NSLOG(netsurf, INFO, "Updated scroll offsets to %g by %g",
		      history->current->page.scroll_x,
		      history->current->page.scroll_y);
	}
	return NSERROR_OK;
}

/* exported interface documented in desktop/browser_private.h */
nserror
browser_window_history_get_scroll(struct browser_window *bw,
				  float *sx, float *sy)
{
	struct history *history;

	assert(bw != NULL);

	history = bw->history;

	if ((history== NULL) || (history->current == NULL)) {
		return NSERROR_INVALID;
	}

	*sx = history->current->page.scroll_x;
	*sy = history->current->page.scroll_y;

	return NSERROR_OK;
}

/* exported interface documented in desktop/browser_history.h */
void browser_window_history_destroy(struct browser_window *bw)
{
	assert(bw != NULL);

	if (bw->history == NULL)
		return;

	if (bw->history->provisional_old_url != NULL) {
		nsurl_unref(bw->history->provisional_old_url);
	}
	if (bw->history->provisional_old_frag != NULL) {
		lwc_string_unref(bw->history->provisional_old_frag);
	}
	free(bw->history->provisional_old_state);

	browser_window_history__free_entry(bw->history->start);
	free(bw->history);

	bw->history = NULL;
}



/* exported interface documented in desktop/browser_history.h */
nserror browser_window_history_back(struct browser_window *bw, bool new_window)
{
	if (bw != NULL && bw->internal_nav) {
		/* All internal nav back operations ignore new_window */
		if (bw->current_parameters.url != NULL) {
			/* There are some internal parameters, restart from there */
			return browser_window__reload_current_parameters(bw);
		} else {
			/* No internal parameters, just navigate to about:blank */
			return browser_window_navigate(
				bw,
				corestring_nsurl_about_blank,
				NULL, /* Referer */
				BW_NAVIGATE_HISTORY,
				NULL, /* Post */
				NULL, /* Post */
				NULL  /* parent fetch */);
		}
	}

	if (!bw || !bw->history || !bw->history->current ||
	    !bw->history->current->back) {
		return NSERROR_BAD_PARAMETER;
	}
	return browser_window_history_go(bw, bw->history->current->back,
					 new_window);
}



/* exported interface documented in desktop/browser_history.h */
nserror browser_window_history_forward(struct browser_window *bw,
				       bool new_window)
{
	if (!bw || !bw->history || !bw->history->current ||
	    !bw->history->current->forward_pref) {
		return NSERROR_BAD_PARAMETER;
	}
	return browser_window_history_go(bw, bw->history->current->forward_pref,
					 new_window);
}


/* exported interface documented in desktop/browser_history.h */
bool browser_window_history_back_available(struct browser_window *bw)
{
	return (bw && bw->history && bw->history->current &&
			bw->history->current->back);
}


/* exported interface documented in desktop/browser_history.h */
bool browser_window_history_forward_available(struct browser_window *bw)
{
	return (bw && bw->history && bw->history->current &&
			bw->history->current->forward_pref);
}

/* exported interface documented in desktop/browser_history.h */
nserror
browser_window_history_get_thumbnail(struct browser_window *bw,
				 struct bitmap **bitmap_out)
{
	struct bitmap *bitmap;

	if (!bw || !bw->history || !bw->history->current) {
		return NSERROR_INVALID;
	}

	if (bw->history->current->page.bitmap == NULL) {
		bitmap = content_get_bitmap(bw->current_content);
	} else {
		bitmap = bw->history->current->page.bitmap;
	}

	*bitmap_out = bitmap;

	return NSERROR_OK;
}

/* exported interface documented in desktop/browser_history.h */
struct nsurl *browser_window_history_entry_url_full(struct history_entry *entry)
{
	struct history_page *page;
	nsurl *full = NULL;
	bool same = false;

	if (entry == NULL) {
		return NULL;
	}

	page = &entry->page;

	if (page->frag_id == NULL) {
		return page->url;
	}

	if (page->url_frag != NULL && page->url_frag_key != NULL &&
	    lwc_string_isequal(page->url_frag_key, page->frag_id,
			       &same) == lwc_error_ok && same) {
		return page->url_frag;
	}

	if (page->url_frag != NULL) {
		nsurl_unref(page->url_frag);
		page->url_frag = NULL;
	}
	if (page->url_frag_key != NULL) {
		lwc_string_unref(page->url_frag_key);
		page->url_frag_key = NULL;
	}

	if (nsurl_refragment(page->url, page->frag_id, &full) != NSERROR_OK) {
		/* No worse than before: the fragment is simply not reported. */
		return page->url;
	}

	page->url_frag = full;
	page->url_frag_key = lwc_string_ref(page->frag_id);

	return full;
}

/**
 * Do two history entries differ in their fragment?
 *
 * Either entry may be NULL or carry no fragment; appearing or disappearing
 * counts as a change. Used to decide whether a same-document traversal owes the
 * page a hashchange.
 */
static bool browser_window_history_frag_changed(struct history_entry *from,
						struct history_entry *to)
{
	lwc_string *a = (from != NULL) ? from->page.frag_id : NULL;
	lwc_string *b = (to != NULL) ? to->page.frag_id : NULL;
	bool same = false;

	if (a == b) {
		return false;
	}
	if (a == NULL || b == NULL) {
		return true;
	}
	if (lwc_string_isequal(a, b, &same) != lwc_error_ok) {
		return true;
	}

	return !same;
}

/* exported interface documented in desktop/browser_history.h */
nserror browser_window_history_go(struct browser_window *bw,
		struct history_entry *entry, bool new_window)
{
	struct history *history;
	nsurl *url;
	struct history_entry *current;
	nserror error;

	assert(bw != NULL);
	history = bw->history;

	/* Same document: the target entry was created by pushState from the
	 * document that is loaded right now, or is the navigation that loaded
	 * it. Refetching would throw away the very state the page asked us to
	 * remember, so only the current position and the address bar move.
	 *
	 * The accompanying popstate is raised here, at the traversal itself,
	 * so every road in -- history.back(), the toolbar's Back button, a
	 * local history window -- notifies the page. The content is only
	 * asked once the entry is current, so a listener that reads
	 * history.state sees the state it was told about. */
	if (new_window == false &&
	    browser_window_history_is_same_document(bw, entry)) {
		/* The document these entries belong to is the one still
		 * loading, if there is one -- it took the current entry over
		 * when its scripts came up. Otherwise it is the one on
		 * display. Either way the event must reach the document that
		 * owns the entries, not whatever the window happens to be
		 * showing. */
		struct hlcache_handle *doc = history->provisional != NULL ?
				bw->loading_content : bw->current_content;
		bool frag_changed = browser_window_history_frag_changed(
				history->current, entry);

		/* A no-op while a document is loading: there is no rendered
		 * page whose scroll offsets and thumbnail are worth saving. */
		if (bw->current_content != NULL) {
			browser_window_history_update(bw, bw->current_content);
		}
		history->current = entry;
		browser_window_refresh_url_bar(bw);
		{ static int budget = 40;
		  if (budget > 0) { budget--; char b[96];
			snprintf(b, sizeof(b),
				 "POPSTATE doc=%d prov=%d state=%d\n",
				 (int) (doc != NULL),
				 (int) (history->provisional != NULL),
				 (int) (entry->page.state != NULL));
			nsk_log(b); } }
		if (doc != NULL) {
			content_fire_window_event(doc, "popstate",
						  entry->page.state);

			/* HTML 7.11.5 again: a traversal between two entries of
			 * the same document that differ in their fragment also
			 * raises hashchange, after popstate. history.back() out
			 * of a menu selection is the usual way in.
			 *
			 * Without oldURL/newURL here: the pair is built in
			 * browser_window_navigate(), and a traversal does not
			 * pass through it. A listener that reads
			 * location.hash -- what the common ones do -- sees the
			 * right thing either way. */
			if (frag_changed) {
				content_fire_window_event(doc, "hashchange",
							  NULL);
			}
		}
		return NSERROR_OK;
	}

	if (entry->page.frag_id) {
		error = nsurl_refragment(entry->page.url,
				entry->page.frag_id, &url);

		if (error != NSERROR_OK) {
			return error;
		}
	} else {
		url = nsurl_ref(entry->page.url);
	}

	if (new_window) {
		current = history->current;
		history->current = entry;

		error = browser_window_create(BW_CREATE_CLONE,
				url, NULL, bw, NULL);
		history->current = current;
	} else {
		if (bw->current_content != NULL) {
			browser_window_history_update(bw, bw->current_content);
		}
		history->current = entry;
		error = browser_window_navigate(bw, url, NULL,
				BW_NAVIGATE_NO_TERMINAL_HISTORY_UPDATE,
				NULL, NULL, NULL);
	}

	nsurl_unref(url);

	return error;
}


/* exported interface documented in desktop/browser_history.h */
void browser_window_history_enumerate_forward(const struct browser_window *bw,
		browser_window_history_enumerate_cb cb, void *user_data)
{
	struct history_entry *e;

	if (bw == NULL || bw->history == NULL || bw->history->current == NULL)
		return;

	e = bw->history->current->forward_pref;
	for (; e != NULL; e = e->forward_pref) {
		if (!cb(bw, e->x, e->y, e->x + LOCAL_HISTORY_WIDTH,
				e->y + LOCAL_HISTORY_HEIGHT,
				e, user_data))
			break;
	}
}


/* exported interface documented in desktop/browser_history.h */
void browser_window_history_enumerate_back(const struct browser_window *bw,
		browser_window_history_enumerate_cb cb, void *user_data)
{
	struct history_entry *e;

	if (bw == NULL || bw->history == NULL || bw->history->current == NULL)
		return;

	for (e = bw->history->current->back; e != NULL; e = e->back) {
		if (!cb(bw, e->x, e->y, e->x + LOCAL_HISTORY_WIDTH,
				e->y + LOCAL_HISTORY_HEIGHT,
				e, user_data))
			break;
	}
}


/* exported interface documented in desktop/browser_history.h */
void browser_window_history_enumerate(const struct browser_window *bw,
		browser_window_history_enumerate_cb cb, void *user_data)
{
	if (bw == NULL || bw->history == NULL)
		return;
	browser_window_history__enumerate_entry(bw,
			bw->history->start, cb, user_data);
}


/* exported interface documented in desktop/browser_history.h */
nsurl *browser_window_history_entry_get_url(const struct history_entry *entry)
{
	return nsurl_ref(entry->page.url);
}


/* exported interface documented in desktop/browser_history.h */
const char *browser_window_history_entry_get_fragment_id(
		const struct history_entry *entry)
{
	return (entry->page.frag_id) ? lwc_string_data(entry->page.frag_id) : 0;
}


/* exported interface documented in desktop/browser_history.h */
const char *browser_window_history_entry_get_title(
		const struct history_entry *entry)
{
	return entry->page.title;
}


/* exported interface documented in desktop/browser_history.h */
bool browser_window_history_is_same_document(struct browser_window *bw,
		struct history_entry *entry)
{
	if (bw == NULL || bw->history == NULL || entry == NULL ||
	    bw->history->current == NULL) {
		return false;
	}

	/* Serial 0 means the entry predates any document, which nothing
	 * reachable here should, but treating it as "unknown, so refetch" is
	 * the safe reading. */
	return entry->page.doc_serial != 0 &&
	       entry->page.doc_serial == bw->history->current->page.doc_serial;
}


/* exported interface documented in desktop/browser_history.h */
nserror browser_window_history_push(struct browser_window *bw,
		struct nsurl *url, const char *state, bool replace)
{
	struct history *history;
	struct history_entry *entry;
	char *state_copy = NULL;

	if (bw == NULL || bw->history == NULL ||
	    bw->history->current == NULL) {
		/* Nothing loaded: there is no document for the entry to
		 * belong to, so there is nothing meaningful to push. */
		return NSERROR_INVALID;
	}

	history = bw->history;

	if (state != NULL) {
		state_copy = strdup(state);
		if (state_copy == NULL) {
			return NSERROR_NOMEM;
		}
	}

	if (replace) {
		entry = history->current;
		free(entry->page.state);
		entry->page.state = state_copy;

		if (url != NULL) {
			nsurl_unref(entry->page.url);
			entry->page.url = nsurl_ref(url);
			/* The pushed URL carries its own fragment, if any. */
			if (entry->page.frag_id != NULL) {
				lwc_string_unref(entry->page.frag_id);
				entry->page.frag_id = NULL;
			}
		}
	} else {
		entry = calloc(1, sizeof *entry);
		if (entry == NULL) {
			free(state_copy);
			return NSERROR_NOMEM;
		}

		entry->page.url = nsurl_ref(url != NULL ?
					    url : history->current->page.url);
		entry->page.title = strdup(history->current->page.title);
		if (entry->page.title == NULL) {
			nsurl_unref(entry->page.url);
			free(entry);
			free(state_copy);
			return NSERROR_NOMEM;
		}
		entry->page.state = state_copy;
		/* Inherit the serial: this entry is part of the document that
		 * pushed it, which is what makes traversal to it fetch-free.
		 * No thumbnail -- the local history view will fall back to
		 * the live content for the current entry, and a pushState
		 * entry is not worth rendering a second copy for. */
		entry->page.doc_serial = history->current->page.doc_serial;

		/* Adding an entry discards whatever the current one led to,
		 * exactly as a fresh navigation does. */
		browser_window_history__free_entry(history->current->forward);
		history->current->forward = NULL;
		history->current->forward_pref = NULL;
		history->current->forward_last = NULL;
		history->current->children = 0;

		entry->back = history->current;
		history->current->forward = entry;
		history->current->forward_pref = entry;
		history->current->forward_last = entry;
		history->current->children = 1;
		history->current = entry;

		browser_window_history__layout(history);
	}

	browser_window_refresh_url_bar(bw);

	return NSERROR_OK;
}


/* exported interface documented in desktop/browser_history.h */
const char *browser_window_history_get_state(struct browser_window *bw)
{
	if (bw == NULL || bw->history == NULL ||
	    bw->history->current == NULL) {
		return NULL;
	}
	return bw->history->current->page.state;
}


/* exported interface documented in desktop/browser_history.h */
int browser_window_history_length(struct browser_window *bw)
{
	struct history_entry *e;
	int n = 0;

	if (bw == NULL || bw->history == NULL ||
	    bw->history->current == NULL) {
		return 0;
	}

	for (e = bw->history->current->back; e != NULL; e = e->back) {
		n++;
	}
	n++;	/* the current entry */
	for (e = bw->history->current->forward_pref; e != NULL;
	     e = e->forward_pref) {
		n++;
	}

	return n;
}


/* exported interface documented in desktop/browser_history.h */
nserror browser_window_history_go_relative(struct browser_window *bw,
		int delta)
{
	struct history_entry *entry;
	int i;

	if (bw == NULL || bw->history == NULL ||
	    bw->history->current == NULL) {
		return NSERROR_INVALID;
	}

	if (delta == 0) {
		return browser_window_reload(bw, false);
	}

	/* Walk the whole distance before moving: a delta that runs off either
	 * end of the history does nothing at all, rather than going as far as
	 * it can. */
	entry = bw->history->current;
	for (i = delta; i < 0; i++) {
		entry = entry->back;
		if (entry == NULL) {
			return NSERROR_OK;
		}
	}
	for (i = delta; i > 0; i--) {
		entry = entry->forward_pref;
		if (entry == NULL) {
			return NSERROR_OK;
		}
	}

	return browser_window_history_go(bw, entry, false);
}
