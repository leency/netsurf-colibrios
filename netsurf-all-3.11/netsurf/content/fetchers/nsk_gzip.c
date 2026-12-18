/*
 * Content-Encoding: gzip/deflate support for the ColibriOS fetchers.
 * The header-value -> decoder dispatch both fetchers call lives in nsk_cenc.c.
 *
 * Some CDNs (observed: 163.com's Ali/Tengine front) gzip HTML responses
 * even when the client sends no Accept-Encoding header at all, so being
 * able to decompress was never optional for either fetcher. Without this,
 * the raw compressed bytes were handed straight to the HTML parser and
 * rendered as garbage. rozetka.ua's CDN does the same with brotli, which is
 * why NSK_CE_BROTLI exists -- see build-brotli.sh.
 *
 * Both fetchers now also ask for it: https_kolibri.c and http_kolibri.c
 * send "Accept-Encoding: gzip, deflate, br", so this is the common path
 * rather than a fallback for servers that compress unasked.
 *
 * zlib is already linked into the kolibrios build (libpng needs it), so
 * this just reuses it.
 */

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "nsk_cenc.h"

/* Hard cap on decompressed size: a malicious/broken server could claim a
 * small gzip stream that expands to gigabytes (zip bomb). No real page
 * comes anywhere near this. */
#define NSK_GZIP_MAX_OUT (64u * 1024u * 1024u)

static bool inflate_with_windowbits(const unsigned char *src, size_t srclen,
		int windowBits, unsigned char **out, size_t *out_len)
{
	z_stream strm;
	unsigned char *buf;
	size_t cap, len = 0;
	int ret;
	bool complete = false;

	memset(&strm, 0, sizeof(strm));
	if (inflateInit2(&strm, windowBits) != Z_OK)
		return false;

	cap = (srclen * 4 > 8192) ? srclen * 4 : 8192;
	if (cap > NSK_GZIP_MAX_OUT)
		cap = NSK_GZIP_MAX_OUT;

	buf = malloc(cap);
	if (buf == NULL) {
		inflateEnd(&strm);
		return false;
	}

	strm.next_in = (unsigned char *)src;
	strm.avail_in = (uInt)srclen;

	for (;;) {
		if (len == cap) {
			size_t ncap;
			unsigned char *nb;

			if (cap >= NSK_GZIP_MAX_OUT)
				break; /* zip-bomb guard: stop, keep what we have */

			ncap = cap * 2;
			if (ncap > NSK_GZIP_MAX_OUT)
				ncap = NSK_GZIP_MAX_OUT;

			nb = realloc(buf, ncap);
			if (nb == NULL)
				break;

			buf = nb;
			cap = ncap;
		}

		strm.next_out = buf + len;
		strm.avail_out = (uInt)(cap - len);

		ret = inflate(&strm, Z_NO_FLUSH);
		len = cap - strm.avail_out;

		if (ret == Z_STREAM_END) {
			complete = true;
			break;
		}
		if (ret != Z_OK)
			break; /* Z_DATA_ERROR / Z_BUF_ERROR / Z_MEM_ERROR / Z_NEED_DICT */
	}

	inflateEnd(&strm);

	/* Surface whatever was decoded even on a truncated/erroring stream --
	 * a partially rendered page beats no page. Only a hard 0-byte result
	 * (bad header, immediate failure) is reported as failure -- a stream
	 * that reached Z_STREAM_END with nothing in it is a zero-length asset,
	 * which is an answer, not a failure. Reporting one made the fetchers
	 * hand the RAW COMPRESSED bytes on as the body; see nsk_brotli.c, where
	 * the two-byte br spelling of an empty file did exactly that. */
	if (len == 0 && complete == false) {
		free(buf);
		return false;
	}

	*out = buf;
	*out_len = len;
	return true;
}

bool nsk_gzip_inflate(const unsigned char *src, size_t srclen,
		unsigned char **out, size_t *out_len)
{
	if (src == NULL || srclen == 0)
		return false;

	/* 15 + 32: auto-detect a zlib or gzip header. Covers correctly
	 * labelled "gzip" and zlib-wrapped "deflate" responses. */
	if (inflate_with_windowbits(src, srclen, 15 + 32, out, out_len))
		return true;

	/* Some servers label a raw (headerless) deflate stream as
	 * "Content-Encoding: deflate" (RFC 2616 was ambiguous about this).
	 * Retry as raw inflate. */
	return inflate_with_windowbits(src, srclen, -15, out, out_len);
}
