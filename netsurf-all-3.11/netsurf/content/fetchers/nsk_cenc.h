/*
 * Content-Encoding: gzip/deflate/br support for the ColibriOS fetchers.
 * See nsk_gzip.c and nsk_brotli.c.
 */

#ifndef NETSURF_CONTENT_FETCHERS_NSK_CENC_H
#define NETSURF_CONTENT_FETCHERS_NSK_CENC_H

#include <stddef.h>
#include <stdbool.h>

/* What a response's Content-Encoding header asked for. Both fetchers keep one
 * of these per fetch instead of the old bool, because "is the body
 * compressed?" and "which decoder decompresses it?" are now two questions. */
enum nsk_content_encoding {
	NSK_CE_NONE = 0,
	NSK_CE_GZIP,		/* gzip, zlib-wrapped or raw deflate */
	NSK_CE_BROTLI
};

/* Map a Content-Encoding header VALUE (the text after the colon, leading
 * whitespace already skipped) to a decoder. Unknown encodings return
 * NSK_CE_NONE, which leaves the body untouched -- the old behaviour. */
enum nsk_content_encoding nsk_content_encoding_parse(const char *value);

/* Decompress src according to enc. NSK_CE_NONE always returns false (nothing
 * to do). On success returns true and out / out_len describe a malloc()'d
 * buffer the caller must free(). On failure returns false and leaves
 * out / out_len untouched. */
bool nsk_content_decode(enum nsk_content_encoding enc,
		const unsigned char *src, size_t srclen,
		unsigned char **out, size_t *out_len);

/* Inflate a gzip- or zlib-wrapped (and, as a fallback, raw-deflate) buffer. */
bool nsk_gzip_inflate(const unsigned char *src, size_t srclen,
		unsigned char **out, size_t *out_len);

/* Decompress a brotli stream. */
bool nsk_brotli_decompress(const unsigned char *src, size_t srclen,
		unsigned char **out, size_t *out_len);

#endif
