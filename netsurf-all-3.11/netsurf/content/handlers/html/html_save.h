/*
 * Copyright 2018 Vincent Sanders <vince@netsurf-browser.org>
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
 * Interface to HTML content handler to save documents.
 *
 * \todo Investigate altering this API as it is only used for
 *         exporting the html content to disc.
 */

#ifndef NETSURF_HTML_HTML_SAVE_H
#define NETSURF_HTML_HTML_SAVE_H

#include <dom/dom.h>

#include <stddef.h>

/**
 * get the dom document of a html content from a handle
 */
dom_document *html_get_document(struct hlcache_handle *h);


/**
 * get the render box tree of a html content from a handle
 */
struct box *html_get_box_tree(struct hlcache_handle *h);

/**
 * get the base url of an html content from a handle
 */
struct nsurl *html_get_base_url(struct hlcache_handle *h);

/**
 * ColibriOS debug aid: log the width story of every laid-out box that has a
 * definite CSS width, plus every flex container/item, to nsdbg.
 *
 * Written for diagnosing boxes whose used width disagrees with their declared
 * one (e.g. bbc.com's carousel cards: `width:180px` rendering ~245px). Only
 * interesting boxes are listed, so the log stays readable.
 *
 * \param h  Handle of the HTML content to dump
 */
void nsk_dump_box_widths(struct hlcache_handle *h);

/**
 * Move the text-entry caret to another of the page's input fields.
 *
 * The Tab focus cycle spans the address bar and the page, which the core's own
 * Tab handling (box_textarea.c) knows nothing about: it walks one form's
 * control list and stops dead at the ends. This walks the laid-out box tree
 * instead, so it covers every visible field on the page regardless of form, and
 * reports running off the end rather than silently doing nothing -- that is the
 * frontend's cue to hand focus back to the address bar.
 *
 * \param h             Handle of the HTML content
 * \param dir           +1 to move forwards, -1 backwards
 * \param from_outside  true when focus is arriving from the address bar, so
 *                      start at the first (or, going backwards, last) field
 *                      rather than stepping on from the focused one
 * \return true if a field took the caret; false if the page has no fields left
 *         in that direction (in which case any page caret has been hidden)
 */
bool nsk_focus_text_input(struct hlcache_handle *h, int dir, bool from_outside);

/**
 * Run a snippet of JavaScript in a loaded page's own thread.
 *
 * The frontend's F4 reads probe.js and hands it here; console output from the
 * snippet reaches the log the same way the page's own console.* calls do.
 *
 * \param h    Handle of the HTML content to run against
 * \param src  Script source (need not be NUL terminated)
 * \param len  Length of \a src in bytes
 */
void nsk_js_probe(struct hlcache_handle *h, const char *src, size_t len);

#endif
