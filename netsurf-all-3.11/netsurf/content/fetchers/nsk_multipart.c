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
 * ile
 * multipart/form-data request body encoding.
 *
 * Its own file rather than a corner of the fetcher because the sizing is
 * the whole risk here -- pass one measures the body and pass two fills the
 * buffer it sized, so the two must agree exactly or the fill runs off the
 * end of the heap block.  Kept apart, it builds on the host without mbedtls
 * or nghttp2, and hosttools/mptest.c holds the two passes to each other.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "utils/utils.h"
#include "content/fetch.h"

#include "nsk_multipart.h"

/* The fetcher used to print "multipart POST unsupported" and send the request
 * as a bodyless GET, which is every file upload there is: the form half
 * (<form enctype="multipart/form-data">) and the scripted half (an XHR with a
 * FormData carrying a file) both arrive here.  The core hands over the entry
 * list already built -- name/value pairs, plus file entries whose `rawfile`
 * is a path on disk -- so all that was missing is the encoding.
 *
 * File bytes are read straight into the request buffer rather than through an
 * intermediate copy: an attachment is the largest thing this browser ever
 * sends, and on ColibriOS a second copy of a few MB is a real risk of failing
 * the allocation.
 */

/* Size of a file, or 0 if it cannot be read. */
static size_t nsk_mp_file_size(const char *path)
{
	FILE *fp;
	long n;

	if (path == NULL || path[0] == '\0') {
		return 0;
	}
	fp = fopen(path, "rb");
	if (fp == NULL) {
		return 0;
	}
	if (fseek(fp, 0, SEEK_END) != 0) {
		fclose(fp);
		return 0;
	}
	n = ftell(fp);
	fclose(fp);

	return (n > 0) ? (size_t)n : 0;
}

/* A quoted header parameter, with the two characters that would break the
 * framing removed rather than escaped -- RFC 2388's escaping is not
 * interoperable and this is what browsers do. */
static size_t nsk_mp_put_quoted(char *out, const char *s)
{
	size_t n = 0;

	for (; s != NULL && *s != '\0'; s++) {
		if (*s == '"' || *s == '\r' || *s == '\n') {
			continue;
		}
		out[n++] = *s;
	}
	return n;
}

/* A single part named NSK_MP_RAW_BODY: the file is the body, unwrapped. */
static bool nsk_mp_is_raw(const struct fetch_multipart_data *parts)
{
	return parts != NULL && parts->next == NULL && parts->file &&
	       parts->name != NULL &&
	       strcmp(parts->name, NSK_MP_RAW_BODY) == 0;
}

/* A single part named NSK_MP_RAW_MEM: value[0..value_len) is the body. */
static bool nsk_mp_is_rawmem(const struct fetch_multipart_data *parts)
{
	return parts != NULL && parts->next == NULL && !parts->file &&
	       parts->name != NULL && parts->value != NULL &&
	       strcmp(parts->name, NSK_MP_RAW_MEM) == 0;
}

/* The sizing pass. \a fsz, when given, holds one entry per FILE part, in
 * list order, and is used in place of measuring the file again: the fill
 * pass must write exactly the bytes this pass counted, and a file that
 * another process is still appending to (a log being uploaded) measured
 * bigger the second time and ran the fill off the end of the block. */
static size_t nsk_mp_size_inner(const struct fetch_multipart_data *parts,
		size_t blen, const size_t *fsz)
{
	const struct fetch_multipart_data *p;
	size_t total = 0;

	if (nsk_mp_is_raw(parts)) {
		return nsk_mp_file_size(parts->rawfile);
	}

	if (nsk_mp_is_rawmem(parts)) {
		return parts->value_len;
	}

	/* File sizes come from the filesystem, so a file that cannot be
	 * opened contributes an empty part rather than throwing the length
	 * out of step with the bytes the fill pass writes. */
	for (p = parts; p != NULL; p = p->next) {
		/* "--" boundary CRLF ... CRLF */
		total += 2 + blen + 2;
		total += SLEN("Content-Disposition: form-data; name=\"\"\r\n");
		total += (p->name != NULL) ? strlen(p->name) : 0;

		if (p->file) {
			const char *leaf = filename_leafname(
				(p->value != NULL && p->value[0] != '\0') ?
					p->value : p->rawfile);

			total += SLEN("; filename=\"\"") + strlen(leaf);
			total += SLEN("Content-Type: \r\n") +
				 strlen(mime_type_from_filename(leaf));
			total += 2;			/* blank line */
			total += (fsz != NULL) ? *fsz++
					       : nsk_mp_file_size(p->rawfile);
			total += 2;			/* trailing CRLF */
		} else {
			total += 2;			/* blank line */
			total += (p->value != NULL) ? strlen(p->value) : 0;
			total += 2;			/* trailing CRLF */
		}
	}
	total += 2 + blen + 2 + 2;			/* --boundary--CRLF */

	return total;
}

/* exported interface documented in nsk_multipart.h */
size_t nsk_mp_size(const struct fetch_multipart_data *parts, size_t blen)
{
	return nsk_mp_size_inner(parts, blen, NULL);
}


/* exported interface documented in nsk_multipart.h */
char *nsk_mp_build(const struct fetch_multipart_data *parts,
		   char *boundary, size_t *out_len)
{
	const struct fetch_multipart_data *p;
	size_t total;
	size_t *fsz;		/* file sizes, measured once; see below */
	size_t fk;
	char *body;
	char *w;

	/* The boundary must not occur inside any part.  A clock plus a counter
	 * makes that as unlikely as every other browser makes it, and keeps
	 * two uploads in the same second apart. */
	{
		static unsigned seq;

		sprintf(boundary, "----NetSurfKolibriBoundary%08lx%08x",
			(unsigned long)time(NULL), seq++);
	}

	/* Raw body already in memory: a straight copy, framed by nothing and
	 * leaving the boundary empty exactly as the file case below does. */
	if (nsk_mp_is_rawmem(parts)) {
		boundary[0] = '\0';
		body = malloc(parts->value_len + 1);
		if (body == NULL) {
			return NULL;
		}
		memcpy(body, parts->value, parts->value_len);
		body[parts->value_len] = '\0';
		*out_len = parts->value_len;

		return body;
	}

	/* Raw body: no framing, so no boundary either -- and an empty one is
	 * how the caller is told to leave the request's Content-Type alone. */
	if (nsk_mp_is_raw(parts)) {
		size_t want = nsk_mp_file_size(parts->rawfile);
		size_t got = 0;
		FILE *fp;

		boundary[0] = '\0';
		body = malloc(want + 1);
		if (body == NULL) {
			return NULL;
		}
		fp = (want > 0) ? fopen(parts->rawfile, "rb") : NULL;
		if (fp != NULL) {
			got = fread(body, 1, want, fp);
			fclose(fp);
		}
		/* Short read: send what was read rather than padding to a
		 * length the file no longer has. Nothing frames this body but
		 * Content-Length, so the two must agree. */
		*out_len = got;

		return body;
	}

	/* Measure every file ONCE, and hand both passes the same figures. */
	{
		size_t nf = 0, k = 0;

		for (p = parts; p != NULL; p = p->next)
			if (p->file)
				nf++;
		fsz = malloc((nf + 1) * sizeof(*fsz));
		if (fsz == NULL) {
			return NULL;
		}
		for (p = parts; p != NULL; p = p->next)
			if (p->file)
				fsz[k++] = nsk_mp_file_size(p->rawfile);
	}

	total = nsk_mp_size_inner(parts, strlen(boundary), fsz);

	body = malloc(total + 1);
	if (body == NULL) {
		free(fsz);
		return NULL;
	}
	w = body;
	fk = 0;

	/* The fill pass. Same order, same sizes as nsk_mp_size() -- if the two
	 * ever disagree this runs off the end of the block, which is why they
	 * are checked against each other on the host (hosttools/mptest.c). */
	for (p = parts; p != NULL; p = p->next) {
		w += sprintf(w, "--%s\r\n", boundary);
		w += sprintf(w, "Content-Disposition: form-data; name=\"");
		w += nsk_mp_put_quoted(w, p->name);
		*w++ = '"';

		if (p->file) {
			const char *leaf = filename_leafname(
				(p->value != NULL && p->value[0] != '\0') ?
					p->value : p->rawfile);
			size_t want = fsz[fk++];	/* as sized, not re-read */

			w += sprintf(w, "; filename=\"");
			w += nsk_mp_put_quoted(w, leaf);
			w += sprintf(w, "\"\r\nContent-Type: %s\r\n\r\n",
				     mime_type_from_filename(leaf));

			if (want > 0) {
				FILE *fp = fopen(p->rawfile, "rb");
				size_t got = 0;

				if (fp != NULL) {
					got = fread(w, 1, want, fp);
					fclose(fp);
				}
				/* A short read leaves the reserved space
				 * unwritten; pad it so the body length still
				 * matches what pass one measured (a truncated
				 * upload beats a request whose Content-Length
				 * lies and hangs the connection). */
				if (got < want) {
					memset(w + got, 0, want - got);
				}
				w += want;
			}
			*w++ = '\r'; *w++ = '\n';
		} else {
			w += sprintf(w, "\r\n\r\n");
			if (p->value != NULL) {
				size_t vl = strlen(p->value);

				memcpy(w, p->value, vl);
				w += vl;
			}
			*w++ = '\r'; *w++ = '\n';
		}
	}
	w += sprintf(w, "--%s--\r\n", boundary);

	*out_len = (size_t)(w - body);
	free(fsz);

	return body;
}

