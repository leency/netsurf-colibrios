/*
 * Content-Encoding dispatch for the ColibriOS fetchers: turn a response's
 * Content-Encoding header into a decoder, and run it.
 *
 * Kept apart from the two codecs (nsk_gzip.c, nsk_brotli.c) so that neither
 * fetcher has to know which of them handles what, and so hosttools/brtest.c
 * can exercise the parser without dragging zlib onto the host include path.
 */

#include <stdlib.h>
#include <string.h>

#include "nsk_cenc.h"

/* The header value is a comma-separated token list (RFC 9110 8.4), so it is
 * tokenised rather than substring-searched. "br" is only two characters and
 * would match inside "x-brand" or "zebra"; "gzip" got away with strcasestr
 * for years but there is no reason to keep two rules. Parameters after a ';'
 * (a q-value) are ignored.
 *
 * Stacked encodings ("gzip, br") are not decoded as a stack -- the first
 * token we recognise wins. No server has been observed doing this, and the
 * fetchers decompress exactly once. */
static int token_eq(const char *s, size_t len, const char *want)
{
	size_t i;

	for (i = 0; i < len; i++) {
		char c = s[i];

		if (c >= 'A' && c <= 'Z')
			c = (char)(c - 'A' + 'a');
		if (want[i] == '\0' || c != want[i])
			return 0;
	}
	return want[len] == '\0';
}

enum nsk_content_encoding nsk_content_encoding_parse(const char *value)
{
	const char *p = value;

	if (value == NULL)
		return NSK_CE_NONE;

	while (*p != '\0') {
		const char *start;
		size_t len;

		while (*p == ' ' || *p == '\t' || *p == ',')
			p++;

		start = p;
		while (*p != '\0' && *p != ',' && *p != ';' &&
		       *p != ' ' && *p != '\t' && *p != '\r')
			p++;
		len = (size_t)(p - start);

		if (len > 0) {
			/* x-gzip / x-deflate are the pre-RFC2616 spellings and
			 * still turn up on old origin servers. */
			if (token_eq(start, len, "gzip") ||
			    token_eq(start, len, "x-gzip") ||
			    token_eq(start, len, "deflate") ||
			    token_eq(start, len, "x-deflate"))
				return NSK_CE_GZIP;
			if (token_eq(start, len, "br"))
				return NSK_CE_BROTLI;
		}

		/* Skip this token's parameters and land on the next comma. */
		while (*p != '\0' && *p != ',')
			p++;
	}

	return NSK_CE_NONE;
}

bool nsk_content_decode(enum nsk_content_encoding enc,
		const unsigned char *src, size_t srclen,
		unsigned char **out, size_t *out_len)
{
	switch (enc) {
	case NSK_CE_GZIP:
		return nsk_gzip_inflate(src, srclen, out, out_len);
	case NSK_CE_BROTLI:
		return nsk_brotli_decompress(src, srclen, out, out_len);
	default:
		return false;
	}
}
