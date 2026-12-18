/*
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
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

#ifndef netsurf_css_css_h_
#define netsurf_css_css_h_

#include <stdbool.h>
#include <stdint.h>

#include <libcss/libcss.h>

#include "utils/errors.h"

struct hlcache_handle;

/**
 * Imported stylesheet record
 */
struct nscss_import {
	struct hlcache_handle *c;	/**< Content containing sheet */
	/**
	 * The importing sheet is standing a blank in for this one.
	 *
	 * A sheet's own rules must not wait for its imports, so an import
	 * whose fetch has not finished gets an empty sheet in its rule and
	 * the importing sheet completes without it. The real sheet takes the
	 * rule over when it arrives (nscss_import_complete), and the users
	 * of the importing sheet are told so with CONTENT_MSG_CSSIMPORT.
	 *
	 * While this is set the import contributes nothing, so anyone
	 * rebuilding the sheet has to stand a blank in for it too rather
	 * than reach into a half-fetched content.
	 */
	bool pending;
};

/**
 * Initialise the CSS content handler
 *
 * \return NSERROR_OK on success or error code on faliure
 */
nserror nscss_init(void);

/**
 * Retrieve the stylesheet object associated with a CSS content
 *
 * \param h Stylesheet content
 * \return Pointer to stylesheet object
 */
css_stylesheet *nscss_get_stylesheet(struct hlcache_handle *h);

/**
 * Whether a CSS content was parsed with quirks allowed
 *
 * Equivalent to css_stylesheet_quirks_allowed() on the content's sheet, but
 * does not force a deferred sheet to be parsed just to answer.
 *
 * \param h Stylesheet content
 * \return true if quirky parsing is permitted for this sheet
 */
bool nscss_get_quirks(struct hlcache_handle *h);

/**
 * Retrieve imported stylesheets
 *
 * \param h  Stylesheet containing imports
 * \param n  Pointer to location to receive number of imports
 * \return Pointer to array of imported stylesheets
 */
struct nscss_import *nscss_get_imports(struct hlcache_handle *h, uint32_t *n);

/**
 * Whether the content's own sheet was cut down to its @import prelude
 *
 * nscss_process_data() feeds libcss only the leading @import rules of a
 * sheet it expects the document to rebuild from source, so the sheet the
 * content holds has the imports and NOTHING ELSE. Selecting against it
 * silently loses every rule in the body, so whoever decides whether to
 * rebuild has to be able to ask.
 *
 * Note this is NOT the same question as "does it have imports": the cut is
 * made by a lexical scan of the source, while the import count reflects
 * what libcss actually registered, and the two disagree whenever libcss
 * rejects an @import our scanner accepted.
 *
 * \param h Stylesheet content
 * \return true if the content's sheet holds only the @import prelude
 */
bool nscss_is_truncated(struct hlcache_handle *h);

#endif
