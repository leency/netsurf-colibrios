/*
 * Custom-drawn chrome widgets for the ColibriOS frontend.
 *
 * Two things that used to be one: the spinning throbber bitmap. It said
 * "something is happening" and nothing else, it cost nine 24x24 RGBA images in
 * the binary, and it was drawn in colours that belonged to no skin.
 *
 * In its place:
 *
 *  - a hamburger, drawn from the system palette, sitting in the throbber's old
 *    toolbar slot; and
 *
 *  - a load progress bar at the left-hand end of the status bar, also from the
 *    system palette apart from the blue of the fill, which is fixed so the bar
 *    reads as "loading" under every skin. A wave travels along the blue while
 *    the load runs.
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

#ifndef NETSURF_KOLIBRI_CHROME_H
#define NETSURF_KOLIBRI_CHROME_H

#include <stdbool.h>

#include "kolibrios/fbtk.h"

/* Same footprint as the bitmap buttons beside it -- every toolbar icon is 30
 * wide -- so the hover plate is the same size as theirs and the toolbar walk
 * in create_toolbar()/resize_toolbar() spaces it like any other button. */
#define NSK_HAMBURGER_W 30
#define NSK_HAMBURGER_H 30

/**
 * Create the hamburger button in a toolbar.
 *
 * Behaves like the bitmap buttons beside it: a plate of the skin's light tone
 * under the pointer, the glyph a pixel lower while held, \a click called on
 * the release with \a pw as cbi->context.
 */
fbtk_widget_t *nsk_hamburger_create(fbtk_widget_t *parent,
				    int x, int y, int width, int height,
				    fbtk_callback click, void *pw);

/* The drawn bar. Its widget is bigger: it owns the whole left-hand end of the
 * status strip, because the window it sits in has no background of its own and
 * anything the widgets do not paint keeps whatever the page last left there. */
#define NSK_PROGRESS_W    92	/**< including the 1px border */
#define NSK_PROGRESS_H    13
#define NSK_PROGRESS_LEFT 4	/**< inset from the widget's left edge */
/** Width of that widget: the bar, its inset, and some air before the text. */
#define NSK_PROGRESS_RESERVE (NSK_PROGRESS_LEFT + NSK_PROGRESS_W + 6)

/**
 * Create a load progress bar. One per tab, in that tab's status bar.
 *
 * The widget spans the full height of the status strip and is filled with the
 * strip's own face; the bar is drawn inside it, left-aligned and centred.
 *
 * The bar's state (percentage, wave phase) is one browser-wide thing, so only
 * the attached widget -- the foreground tab's -- is ever redrawn.
 */
fbtk_widget_t *nsk_progress_create(fbtk_widget_t *parent,
				   int x, int y, int width, int height);

/** Make \a w the bar the load state paints into. Called on every tab switch. */
void nsk_progress_attach(fbtk_widget_t *w);

/** Forget \a w if it is the attached one, because it is about to be freed. */
void nsk_progress_detach(fbtk_widget_t *w);

/**
 * Is the bar drawing anything at all?
 *
 * False between loads, when the widget paints nothing but the status strip's
 * own face -- the caller gives the space back to the status text.
 */
bool nsk_progress_visible(void);

/** A load began. Idempotent: sub-resources restart the throbber mid-load. */
void nsk_progress_start(void);

/** The load finished. The bar snaps to full, then fades out after a moment. */
void nsk_progress_stop(void);

/**
 * Advance the bar one animation frame.
 *
 * Re-reads the fetch counts, moves the percentage, steps the wave and asks for
 * a redraw.
 *
 * \return true while the bar is still on screen, i.e. while it wants another
 *         frame. False once it has gone, so the caller can stop the timer.
 */
bool nsk_progress_tick(void);

#endif /* NETSURF_KOLIBRI_CHROME_H */
