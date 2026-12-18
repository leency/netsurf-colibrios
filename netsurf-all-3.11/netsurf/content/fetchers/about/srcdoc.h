/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf.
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
 * The bodies of `<iframe srcdoc>` documents, served as `about:srcdoc?<id>`.
 *
 * A srcdoc frame has no URL to fetch: the attribute IS the document. The rest
 * of the core only knows how to open a browsing context at a URL, so each
 * distinct attribute value is parked here under a number and the frame is
 * pointed at `about:srcdoc?<number>`. The path stays `srcdoc`, which is the
 * spelling browser_window__frame_same_origin() and html_kos_inherit_base_url()
 * already recognise, so such a frame inherits its parent's origin, base URL
 * and JS heap -- exactly what HTML says a srcdoc document gets.
 */

#ifndef NETSURF_CONTENT_FETCHERS_ABOUT_SRCDOC_H
#define NETSURF_CONTENT_FETCHERS_ABOUT_SRCDOC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct fetch_about_context;

/**
 * Handler to serve a registered srcdoc body.
 */
bool fetch_about_srcdoc_handler(struct fetch_about_context *ctx);

/**
 * Park a copy of a srcdoc body and return the id naming it.
 *
 * \param html  the attribute's value, not required to be NUL terminated
 * \param len   its length in bytes
 * \return the id, or 0 if it could not be stored
 */
uint32_t fetch_about_srcdoc_register(const char *html, size_t len);

/**
 * Is \a id the body \a html? Lets a caller keep a URL rather than mint a new
 * one every time an unchanged attribute is re-read.
 */
bool fetch_about_srcdoc_matches(uint32_t id, const char *html, size_t len);

/**
 * Drop a registration. Id 0 is accepted and ignored.
 */
void fetch_about_srcdoc_release(uint32_t id);

#endif
