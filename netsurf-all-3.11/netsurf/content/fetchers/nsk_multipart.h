/*
 * Copyright 2026 NetSurf KolibriOS port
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
 * multipart/form-data request body encoding.
 */

#ifndef NETSURF_CONTENT_FETCHERS_NSK_MULTIPART_H
#define NETSURF_CONTENT_FETCHERS_NSK_MULTIPART_H

#include <stddef.h>

struct fetch_multipart_data;

/**
 * Part name that means "this file IS the body".
 *
 * Not every upload is a form.  An endpoint may take the picked file raw,
 * under its own Content-Type -- compressor.io POSTs the image that way -- and
 * that body cannot travel as a string: `post_urlenc` is a NUL-terminated
 * char*, so a PNG ends at its first zero byte.  A single part named this
 * carries the path through the same channel the multipart encoder already
 * uses, and nsk_mp_build() writes the file with no boundaries around it and
 * leaves `boundary` empty to say the caller's own Content-Type stands.
 */
#define NSK_MP_RAW_BODY "\xFF" "nsrawbody"

/**
 * Part name that means "these bytes ARE the body".
 *
 * The in-memory twin of NSK_MP_RAW_BODY, for a body that never was a file:
 * `xhr.send(arrayBuffer)` and `fetch(url, {body: uint8array})`, which is how
 * every protobuf API is called -- youtube's /youtubei/v1/player among them.
 * Such a body cannot travel as `post_urlenc` either (NUL-terminated, and the
 * trip through a JS string conversion would double every byte above 0x7f), so
 * it comes through this channel instead: one part whose `value` holds
 * `value_len` raw bytes, written out with no framing and with `boundary`
 * left empty so the caller's own Content-Type stands.
 */
#define NSK_MP_RAW_MEM "\xFF" "nsrawmem"

/**
 * Encode a multipart/form-data request body.
 *
 * File entries are read from the `rawfile` path as the body is assembled, so
 * an upload never exists twice in memory, and are labelled with the leafname
 * of `value` and a type guessed from it.
 *
 * \param parts    entry list, as the core builds it for a form submit
 * \param boundary buffer of at least 64 bytes; receives the boundary used,
 *                 which the caller must put in the Content-Type
 * \param out_len  receives the body length
 * \return malloc()ed body (NOT NUL terminated -- it is binary), or NULL
 */
char *nsk_mp_build(const struct fetch_multipart_data *parts,
		   char *boundary, size_t *out_len);


/**
 * Size the body nsk_mp_build() would produce.
 *
 * The buffer nsk_mp_build() fills is the one this measures, so the two are
 * one bug away from a heap overflow and are checked against each other on the
 * host; that is the only reason this is not static.
 *
 * \param parts entry list
 * \param blen  length of the boundary that will be used
 * \return an upper bound on the encoded length
 */
size_t nsk_mp_size(const struct fetch_multipart_data *parts, size_t blen);

#endif
