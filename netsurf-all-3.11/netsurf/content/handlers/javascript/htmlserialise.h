/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License.
 */

/**
 * \file
 * HTML serialisation of a libdom subtree -- the read half of innerHTML and
 * outerHTML.
 *
 * NetSurf could parse HTML into the DOM (innerHTML's setter has always worked)
 * but never turn any of it back into text: the innerHTML getter was a stub
 * that returned "" and outerHTML did not exist at all. Scripts that read
 * markup got an empty string with no error, so the usual
 * "read it, change it, write it back" idiom silently erased content instead of
 * editing it.
 *
 * This is the HTML fragment serialisation algorithm, cut down to what a
 * browser without a full XMLSerializer needs: elements with their attributes,
 * text, comments, and the void elements that must not be given a closing tag.
 * Escaping follows the spec's two contexts -- &<> in text, &" in attribute
 * values -- and the raw-text elements (script, style) are emitted verbatim,
 * because escaping their contents would change what they mean.
 */

#ifndef NETSURF_JAVASCRIPT_HTMLSERIALISE_H
#define NETSURF_JAVASCRIPT_HTMLSERIALISE_H

#include <stdbool.h>
#include <stddef.h>

struct dom_node;

/**
 * Serialise a DOM subtree to HTML.
 *
 * \param node      Node to serialise.
 * \param outer     true to include `node`'s own tags (outerHTML), false to
 *                  emit only its children (innerHTML).
 * \param len_out   Optional; receives the length excluding the terminator.
 * \return malloc()ed NUL-terminated HTML, or NULL on allocation failure.
 *         The caller owns it.
 */
char *html_serialise(struct dom_node *node, bool outer, size_t *len_out);

#endif
