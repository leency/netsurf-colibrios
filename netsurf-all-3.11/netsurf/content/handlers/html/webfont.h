/*
 * Copyright 2026 NetSurf/KolibriOS port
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
 * Web fonts: the document's side of @font-face (see webfont.c).
 */

#ifndef NETSURF_HTML_WEBFONT_H
#define NETSURF_HTML_WEBFONT_H

#include <stdbool.h>

#include "utils/errors.h"

struct html_content;
struct css_select_ctx;
struct css_computed_style;

/**
 * Take stock of the @font-face rules a freshly built selection context holds.
 *
 * Called once per selection context, including the rebuilds a late stylesheet
 * forces. Any face already downloaded stays downloaded: the declarations are
 * re-read, the fonts are not re-fetched.
 *
 * \param c          the document
 * \param select_ctx its selection context, already populated with sheets
 */
void html_webfont_scan(struct html_content *c,
		struct css_select_ctx *select_ctx);

/**
 * Note the font a computed style asks for, and fetch it if it is a web font.
 *
 * Called for every style the document computes. Cheap when the document
 * declares no @font-face rules, which is the common case: one NULL test.
 *
 * \param c      the document
 * \param style  a computed style belonging to it
 */
void html_webfont_note_style(struct html_content *c,
		const struct css_computed_style *style);

/**
 * Ask for the font a (family, weight, italic) triple wants.
 *
 * The half of html_webfont_note_style() that does the work, exposed because
 * a rebuilt selection context has to put the questions it has already been
 * asked to the newly declared faces.
 */
void html_webfont_request(struct html_content *c, struct lwc_string_s *family,
		int weight, bool italic);

/**
 * Release the document's web fonts: fetches in flight, and the frontend's
 * reference to every face this document put there.
 */
void html_webfont_fini(struct html_content *c);

#endif
