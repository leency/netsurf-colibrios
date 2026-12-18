/*
 * Copyright 2026 NetSurf KolibriOS port developers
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
 * Minimal XML to libdom document parser.
 *
 * Backs iframe/object contentDocument and getSVGDocument() for XML
 * resources (image/svg+xml, text/xml, application/xml) that no content
 * handler turns into a DOM: the scripts only want a document tree to
 * walk, never a rendering.
 */

#ifndef NETSURF_HTML_XML_DOC_H
#define NETSURF_HTML_XML_DOC_H

#include <stddef.h>
#include <stdint.h>

#include "utils/errors.h"

struct dom_document;
struct dom_node;
struct hlcache_handle;

/**
 * Parse a well-formed XML source into a libdom document.
 *
 * The document is created HTML-class so every element carries the html
 * element vtable the JS binding layer requires; element case and foreign
 * namespaces are preserved by going through create_element_ns.
 *
 * \param data     XML source bytes (UTF-8; a leading BOM is skipped)
 * \param len      Number of bytes in \a data
 * \param doc_out  Receives the document (caller owns a ref) on success
 * \return NSERROR_OK, NSERROR_INVALID on a well-formedness violation,
 *         NSERROR_NOMEM or NSERROR_DOM on resource failure.
 */
nserror nsk_xml_parse_doc(const uint8_t *data, size_t len,
		struct dom_document **doc_out);

/**
 * Document for a frame/object element's child content.
 *
 * HTML content yields its live document. Anything else with source data
 * that looks like XML is parsed once via nsk_xml_parse_doc() and cached
 * on \a element as node user data (dropped with the node); a parse
 * failure is cached too so unparsable content is not re-scanned per
 * access. The returned document is borrowed: callers wanting to keep it
 * must take their own ref.
 *
 * \param h        Child content handle (may be NULL)
 * \param element  The iframe/object element the content belongs to
 * \return document, or NULL if none is available (yet)
 */
struct dom_document *nsk_xml_doc_for_handle(struct hlcache_handle *h,
		struct dom_node *element);

/**
 * Parse HTML source into a standalone libdom document (no scripting, no
 * fetching), for document.open()/write()/close() re-parses.
 */
nserror nsk_html_parse_doc(const uint8_t *data, size_t len,
		struct dom_document **doc_out);

#endif
