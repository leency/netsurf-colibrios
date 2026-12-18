/*
 * Status bar activity markers for the ColibriOS frontend.
 *
 * The core only ever tells the front end "Fetching, Loading" and then
 * "Done (1.2s)". A page that sits there for ten seconds therefore gives no
 * hint whether it is waiting on the network, parsing, laying out, decoding
 * images or stuck in a script -- which is exactly what one wants to know on
 * hardware this slow.
 *
 * So the phases the zone profiler already instruments also drop a one-word
 * marker here, and the status bar shows the most recent one while a load is
 * running. The marker is recorded only: some of the call sites run inside a
 * paint, and touching a widget from there would recurse. gui.c rewrites the
 * bar from a timer a few times a second.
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

#ifndef NETSURF_KOLIBRIOS_STATUS_H
#define NETSURF_KOLIBRIOS_STATUS_H

/**
 * Note what the browser is busy with.
 *
 * \param what A short label ("Rendering", "Running scripts", ...). It is kept
 *             by pointer and never freed, so it must be a string literal or
 *             otherwise immortal. The marker goes stale on its own after
 *             about a second, so there is nothing to clear.
 */
void nsk_activity(const char *what);

#endif /* NETSURF_KOLIBRIOS_STATUS_H */
