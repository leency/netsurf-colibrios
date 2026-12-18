/*
 * Content-Encoding: br support for the ColibriOS fetchers.
 *
 * Companion to nsk_gzip.c; see nsk_cenc.h for the shared entry point both
 * fetchers actually call.
 *
 * Streaming one-shot: brotli has no length field in the stream, so the output
 * buffer is grown the same way inflate_with_windowbits() grows its own.
 * BrotliDecoderDecompressStream() is used rather than the simpler
 * BrotliDecoderDecompress() precisely because the latter demands a correct
 * output size up front.
 */

#include <stdlib.h>
#include <string.h>

#include <brotli/decode.h>

#include "nsk_cenc.h"

/* Same zip-bomb ceiling as the gzip path: brotli routinely hits 10:1 on JS
 * and a hostile stream can do far better than that. */
#define NSK_BROTLI_MAX_OUT (64u * 1024u * 1024u)

bool nsk_brotli_decompress(const unsigned char *src, size_t srclen,
		unsigned char **out, size_t *out_len)
{
	BrotliDecoderState *st;
	unsigned char *buf;
	size_t cap, len = 0;
	size_t avail_in = srclen;
	const uint8_t *next_in = (const uint8_t *)src;
	bool complete = false;

	if (src == NULL || srclen == 0)
		return false;

	st = BrotliDecoderCreateInstance(NULL, NULL, NULL);
	if (st == NULL)
		return false;

	/* Brotli's whole point is that it compresses harder than gzip, so
	 * start from a bigger multiple than the gzip path's 4x. */
	cap = (srclen * 6 > 16384) ? srclen * 6 : 16384;
	if (cap > NSK_BROTLI_MAX_OUT)
		cap = NSK_BROTLI_MAX_OUT;

	buf = malloc(cap);
	if (buf == NULL) {
		BrotliDecoderDestroyInstance(st);
		return false;
	}

	for (;;) {
		size_t avail_out;
		uint8_t *next_out;
		BrotliDecoderResult r;

		if (len == cap) {
			size_t ncap;
			unsigned char *nb;

			if (cap >= NSK_BROTLI_MAX_OUT)
				break; /* zip-bomb guard: keep what we have */

			ncap = cap * 2;
			if (ncap > NSK_BROTLI_MAX_OUT)
				ncap = NSK_BROTLI_MAX_OUT;

			nb = realloc(buf, ncap);
			if (nb == NULL)
				break;

			buf = nb;
			cap = ncap;
		}

		next_out = (uint8_t *)(buf + len);
		avail_out = cap - len;

		r = BrotliDecoderDecompressStream(st, &avail_in, &next_in,
				&avail_out, &next_out, NULL);
		len = cap - avail_out;

		if (r == BROTLI_DECODER_RESULT_SUCCESS) {
			complete = true;
			break;
		}
		if (r == BROTLI_DECODER_RESULT_ERROR)
			break;
		if (r == BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT)
			break; /* truncated body; emit the prefix we decoded */
		/* NEEDS_MORE_OUTPUT: loop round and grow. */
	}

	BrotliDecoderDestroyInstance(st);

	/* Same policy as the gzip path: a partial decode still beats a blank
	 * page, so only a hard 0-byte result counts as failure -- and "the
	 * stream ended cleanly with nothing in it" is not that. A zero-length
	 * asset is served as the two bytes a1 01, and calling that a failure
	 * made the fetcher hand those two bytes on AS the body: QuickJS then
	 * reported `SyntaxError: invalid UTF-8 sequence` for Discourse's
	 * (genuinely empty) vendor.js. An empty body is an answer. */
	if (len == 0 && complete == false) {
		free(buf);
		return false;
	}

	*out = buf;
	*out_len = len;
	return true;
}
