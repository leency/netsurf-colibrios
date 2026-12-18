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

/**
 * \file
 * Frame and frameset creation and manipulation (interface).
 */

#ifndef NETSURF_DESKTOP_FRAMES_H_
#define NETSURF_DESKTOP_FRAMES_H_

/* Declared here rather than left to each includer: without it every
 * prototype below declares its OWN incomplete `struct browser_window`,
 * scoped to that prototype, so a caller that has the real one passes an
 * "incompatible pointer type" (box_manipulate.c, 2026-09-09). Every
 * existing includer happens to have it already; that is luck, not a
 * contract. */
struct browser_window;
struct scrollbar_msg_data;
struct content_html_iframe;
struct content_html_frames;
struct box;

/**
 * Create and open iframes for a browser window.
 *
 * A synonym for browser_window_sync_iframes(): nothing distinguishes the
 * first build from any later one.
 *
 * \param bw The browser window to create iframes for.
 * \return NSERROR_OK or error code on faliure.
 */
nserror browser_window_create_iframes(struct browser_window *bw);

/**
 * Bring a browser window's iframes back into agreement with its content.
 *
 * Creates a window for every <iframe> element that has entered the document,
 * destroys the ones whose elements have left, navigates any whose src has
 * moved, and re-links the survivors to the current box tree. Windows are
 * matched to elements through the content's iframe descriptors, so an
 * <iframe> that is still in the document keeps exactly the window it had --
 * its document, its JS heap and any contentWindow the page is holding --
 * whatever the box tree did in between.
 *
 * Idempotent, so it is safe to call on every reformat.
 *
 * \param bw The browser window to synchronise iframes for.
 * \return NSERROR_OK or appropriate error code.
 */
nserror browser_window_sync_iframes(struct browser_window *bw);

/**
 * Tear down the iframe windows a document of \a bw still points at.
 *
 * For a document that is being abandoned before it was ever displayed --
 * the navigation stopped, replaced, errored, or turned into a download.
 * browser_window_sync_iframes() builds browsing contexts for a document
 * loading behind the displayed one, and once that document is no longer
 * bw->loading_content nothing claims those windows; the next sync would
 * destroy them, but the descriptors -- which outlive the window in the
 * cache -- would keep pointing at freed memory until then.
 *
 * \param bw   The browser window the document was loading into
 * \param page The document being abandoned; NULL or non-HTML is a no-op
 */
void browser_window_iframes_drop_page(struct browser_window *bw,
				      struct hlcache_handle *page);

/**
 * Recalculate iframe positions following a resize.
 *
 * \param bw The browser window to reposition iframes for
 */
void browser_window_recalculate_iframes(struct browser_window *bw);

/**
 * Invalidate an iframe causing a redraw.
 *
 * \param bw The browser window to invalidate
 */
nserror browser_window_invalidate_iframe(struct browser_window *bw);

/**
 * Drop a window's cached box, because that box is about to be freed.
 *
 * The window keeps a pointer to the box it is plotted into, and nothing in
 * the box tree owns the window, so freeing a box generation leaves it
 * dangling. It is not a dead pointer nobody reads, either: the next
 * browser_window_sync_iframes() clears the old box's back-pointer through it
 * (`window->box->iframe == window`), and browser_window_invalidate_iframe()
 * hands it to html_redraw_a_box(). Both write into freed memory.
 *
 * Called from box_retire_iframes() on the outgoing tree at the moment the
 * new one is installed -- where the window is certain to still exist, unlike
 * in a box destructor, which also runs during html_destroy() after the
 * windows have gone.
 *
 * \param bw   The iframe's browser window, or NULL
 * \param box  The box being freed
 */
void browser_window_iframe_forget_box(struct browser_window *bw,
				      struct box *box);

/**
 * Destroy iframes opened in browser_window_create_iframes()
 *
 * \param bw The browser window to destroy iframes for.
 * \return NSERROR_OK
 */
nserror browser_window_destroy_iframes(struct browser_window *bw);

/**
 * Create and open a frameset for a browser window.
 *
 * \param[in,out] bw The browser window to create the frameset for
 * \return NSERROR_OK or error code on faliure
 */
nserror browser_window_create_frameset(struct browser_window *bw);

void browser_window_recalculate_frameset(struct browser_window *bw);
bool browser_window_frame_resize_start(struct browser_window *bw,
		browser_mouse_state mouse, int x, int y,
		browser_pointer_shape *pointer);
void browser_window_resize_frame(struct browser_window *bw, int x, int y);

void browser_window_scroll_callback(void *client_data,
		struct scrollbar_msg_data *scrollbar_data);


/**
 * Create, remove, and update browser window scrollbars
 *
 * \param  bw    The browser window
 */
void browser_window_handle_scrollbars(struct browser_window *bw);

#endif
