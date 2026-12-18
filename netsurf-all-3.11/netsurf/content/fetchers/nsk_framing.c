/*
 * HTTP/1.1 response framing. See nsk_framing.h.
 */

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "nsk_framing.h"

/* Case-insensitive substring search WITHIN ONE HEADER LINE: the scan stops
 * at the line end, not at the buffer's NUL. The buffer is the whole response
 * received so far, so a scan to the NUL runs through every later header and
 * the body -- and "close" appears in the body of nearly every page
 * (`onclose`, `.close()`), which marked the connection single-use, while
 * "chunked" in a body picked chunked framing for a response that was not.
 *
 * strcasestr() is not declared by the newlib headers this target builds
 * against, and an implicit declaration would mean an int-typed pointer; it
 * is a few lines, so just have our own. */
static bool ci_find(const char *h, const char *n)
{
	size_t nl = strlen(n);

	if (h == NULL)
		return false;
	for (; *h != '\0' && *h != '\r' && *h != '\n'; h++)
		if (strncasecmp(h, n, nl) == 0)
			return true;
	return false;
}

/* A chunk size that would not fit the accumulator, or a Content-Length that
 * cannot be added to an offset without wrapping, is a framing we refuse to
 * reason about: the arithmetic below is 32-bit, and a wrapped body_end lands
 * INSIDE data already received -- "complete" at once with no body, or the
 * pooled connection starting its next response in the middle of this one. */
#define NSK_FRAMING_MAX_LEN ((size_t) 0x7FFFFFFF)

/* Offset of the header/body split, or 0 if the headers are not complete yet.
 * Tolerates bare LF line endings, as the rest of these fetchers do. */
static size_t hdr_split(const unsigned char *buf, size_t total)
{
	size_t i;

	for (i = 0; i + 1 < total; i++) {
		if (buf[i] == '\n' && buf[i + 1] == '\n')
			return i + 2;
		if (i + 3 < total && buf[i] == '\r' && buf[i + 1] == '\n' &&
		    buf[i + 2] == '\r' && buf[i + 3] == '\n')
			return i + 4;
	}
	return 0;
}

/* Walk a chunked body and return the offset just past its terminating
 * zero-length chunk (and any trailer), or 0 while it is still incomplete.
 * Lenient about chunk extensions and line endings in the same places
 * dechunk() is. */
static size_t chunked_end(const unsigned char *b, size_t len, bool *bad)
{
	size_t in = 0;

	while (in < len) {
		size_t sz = 0;
		int any = 0;

		while (in < len && isxdigit(b[in])) {
			int c = b[in++];
			if (sz > (NSK_FRAMING_MAX_LEN >> 4)) {
				*bad = true;	/* size would wrap */
				return 0;
			}
			sz = sz * 16 + ((c <= '9') ? c - '0' : (c | 0x20) - 'a' + 10);
			any = 1;
		}
		while (in < len && b[in] != '\n') in++;
		if (in >= len)
			return 0;		/* size line not fully arrived */
		in++;				/* eat '\n' */
		if (!any) {
			*bad = true;		/* garbage; wait for the close */
			return 0;
		}

		if (sz == 0) {
			/* Trailer section: header lines until a blank one. Must
			 * be consumed exactly -- reporting the end too early
			 * would leave the leftovers in the socket, and a pooled
			 * connection would then start its next response with
			 * them. Usually there are no trailers and this is just
			 * the final CRLF. */
			for (;;) {
				size_t ls = in;
				while (in < len && b[in] != '\n') in++;
				if (in >= len)
					return 0;	/* line still arriving */
				in++;			/* eat '\n' */
				if (in - ls <= 2)	/* CRLF or bare LF */
					return in;
			}
		}

		if (sz > len - in)		/* in <= len here; no wrap */
			return 0;		/* chunk data still arriving */
		in += sz;
		/* trailing CRLF after the chunk data */
		while (in < len && (b[in] == '\r' || b[in] == '\n')) in++;
	}
	return 0;
}

/* Case-insensitive lookup of a header line in [buf, buf+hdr_end). \a name must
 * include the colon. Returns the value with leading whitespace skipped, or
 * NULL. The status line cannot match because it has no "name:" prefix. */
static const char *hdr_find(const unsigned char *buf, size_t hdr_end,
		const char *name)
{
	size_t nlen = strlen(name);
	size_t ls = 0, i;

	for (i = 0; i < hdr_end; i++) {
		if (buf[i] != '\n')
			continue;
		if (i > ls && ls + nlen < i &&
		    strncasecmp((const char *) buf + ls, name, nlen) == 0) {
			const char *v = (const char *) buf + ls + nlen;
			while (*v == ' ' || *v == '\t') v++;
			return v;
		}
		ls = i + 1;
	}
	return NULL;
}

/* Exported function documented in nsk_framing.h */
void nsk_framing_scan(const unsigned char *buf, size_t len,
		struct nsk_framing *out)
{
	size_t he, base = 0;
	unsigned int code = 0;
	const char *v;

	out->body_end = 0;
	out->complete = false;
	out->no_reuse = false;

	if (buf == NULL || len == 0)
		return;

	/* 100 Continue / 103 Early Hints are bodiless and are NOT the
	 * response: the real status line follows the blank line. Frame what
	 * comes after, or the caller emits the informational block as the
	 * reply -- no Content-Type, no Content-Encoding, so the page arrives
	 * as an unnamed download of its still-compressed body. */
	for (;;) {
		he = hdr_split(buf, len);
		if (he == 0)
			return;		/* headers still arriving */
		{
			const char *sp = memchr(buf, ' ', he);
			code = (sp != NULL) ? (unsigned int) atoi(sp + 1) : 0;
		}
		if (code < 100 || code >= 200)
			break;
		base += he;
		buf += he;
		len -= he;
	}

	/* HTTP/1.0 replies are close-delimited unless they opt in, which
	 * almost none do; not worth honouring "Connection: keep-alive" there. */
	if (len >= 8 && memcmp(buf, "HTTP/1.0", 8) == 0)
		out->no_reuse = true;
	v = hdr_find(buf, he, "connection:");
	if (ci_find(v, "close"))
		out->no_reuse = true;

	/* Bodiless by definition. */
	if (code == 204 || code == 304) {
		out->body_end = base + he;
		out->complete = len >= he;
		return;
	}

	v = hdr_find(buf, he, "transfer-encoding:");
	if (ci_find(v, "chunked")) {
		bool bad = false;
		size_t ce = chunked_end(buf + he, len - he, &bad);
		if (bad) {
			/* Unframeable: single-use, delimited by the close. */
			out->no_reuse = true;
			return;
		}
		if (ce == 0)
			return;		/* body still arriving */
		out->body_end = base + he + ce;
		out->complete = true;
		return;
	}

	v = hdr_find(buf, he, "content-length:");
	if (v != NULL) {
		char *ep = NULL;
		unsigned long n = strtoul(v, &ep, 10);
		if (ep != v && *v != '-' &&
		    n <= NSK_FRAMING_MAX_LEN - base - he) {
			out->body_end = base + he + (size_t) n;
			out->complete = len >= out->body_end - base;
			return;
		}
		if (ep != v) {
			/* A length this target cannot hold (or a negative
			 * one): read to the close, never reuse. */
			out->no_reuse = true;
			return;
		}
	}

	/* Neither Content-Length nor chunked: the body runs to the close, so
	 * the connection is single-use and the caller must wait for EOF. */
	out->no_reuse = true;
}
