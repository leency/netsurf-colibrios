/*
 * HTTP/1.1 response framing for the ColibriOS fetchers.
 *
 * Finding where a response ends without waiting for the connection to close
 * is what makes keep-alive possible: with `Connection: close` the socket EOF
 * marked the end, but a pooled connection stays open, so the end of the body
 * has to be read out of Content-Length or the chunked encoding instead.
 *
 * Kept free of mbedTLS/nghttp2/NetSurf dependencies so it can be exercised on
 * the host (hosttools/frametest.c).
 */

#ifndef NSK_FRAMING_H
#define NSK_FRAMING_H

#include <stdbool.h>
#include <stddef.h>

struct nsk_framing {
	/** Offset just past the body, or 0 while the end is still unknown. */
	size_t body_end;
	/** True once body_end is known and every byte of it has arrived. */
	bool complete;
	/** True if another response cannot follow this one on the same
	 *  connection: HTTP/1.0, an explicit `Connection: close`, or a body
	 *  delimited only by the close itself. */
	bool no_reuse;
};

/**
 * Examine the bytes received so far and work out where the response ends.
 *
 * Safe to call repeatedly as more data arrives; it re-scans from the start.
 *
 * \param buf  Response bytes as received (headers included)
 * \param len  Number of bytes in \a buf
 * \param out  Filled in with the framing verdict
 */
void nsk_framing_scan(const unsigned char *buf, size_t len,
		struct nsk_framing *out);

#endif
