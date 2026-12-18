/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 */

/**
 * \file
 * zlib for script: the native half of CompressionStream/DecompressionStream.
 * See nsk_zlib.h for why it is shaped as two pure functions.
 */

#include <stdlib.h>
#include <string.h>

#include <zlib.h>

#ifndef NSK_ZLIB_PURE_ONLY
#include "utils/log.h"

#include "javascript/quickjs/qjs.h"
#include "javascript/quickjs/nsk_zlib.h"
#else
#include <stdbool.h>
bool nsk_zlib_inflate_into(const unsigned char *src, size_t srclen,
		unsigned char *dst, size_t cap, size_t *written);
#endif

/* Hard cap on either direction's output. A hostile .tgs could claim a few
 * KB that inflate to gigabytes; the fetcher's gzip decoder guards the same
 * way and for the same reason. No real sticker or asset comes near this. */
#define NSK_ZLIB_MAX_OUT (64u * 1024u * 1024u)

/**
 * windowBits for one of the three formats the Compression Streams API names.
 *
 * The three differ only in the wrapper around the same DEFLATE payload, and
 * zlib selects the wrapper by the sign and magnitude of windowBits: 15 is a
 * zlib header, -15 is no header at all, +16 asks for gzip.
 *
 * \param format  "deflate", "deflate-raw" or "gzip"
 * \return the windowBits to use, or 0 for an unrecognised format
 */
/* exported function documented in nsk_zlib.h
 *
 * Raw DEFLATE (no zlib or gzip wrapper) straight into a buffer the caller
 * already sized -- fflate's gunzipSync() allocates exactly the length the
 * gzip trailer declares and inflates into that, and this is the same job
 * with zlib doing the decoding. Only a stream that ends inside the input and
 * fits the buffer counts: a short buffer, a truncated or corrupt stream and
 * an empty input all answer false, and the JS original then runs and
 * produces whatever result or exception it would have. */
bool nsk_zlib_inflate_into(const unsigned char *src, size_t srclen,
		unsigned char *dst, size_t cap, size_t *written)
{
	static unsigned char none;
	z_stream strm;
	int ret;

	if (src == NULL || srclen == 0 || srclen > 0xffffffffu ||
	    cap > 0xffffffffu) {
		return false;
	}

	memset(&strm, 0, sizeof(strm));
	if (inflateInit2(&strm, -15) != Z_OK) {
		return false;
	}
	strm.next_in = (unsigned char *) src;
	strm.avail_in = (uInt) srclen;
	strm.next_out = (dst != NULL) ? dst : &none;
	strm.avail_out = (uInt) cap;

	ret = inflate(&strm, Z_FINISH);
	if (ret == Z_STREAM_END) {
		*written = cap - strm.avail_out;
	}
	inflateEnd(&strm);
	return ret == Z_STREAM_END;
}

#ifndef NSK_ZLIB_PURE_ONLY
/**
 * __nsInflateInto(raw, out) -- nsk_zlib_inflate_into() for script: the
 * number of bytes written into `out`, or undefined. nsk_jsfix.c's
 * fflate-gunzip rewrite is the caller.
 */
static JSValue nsk_zlib_inflate_into_cb(JSContext *ctx, JSValueConst this_val,
					int argc, JSValueConst *argv)
{
	size_t srclen = 0, cap = 0;
	uint8_t *src, *dst;
	size_t written = 0;

	(void)this_val;
	if (argc < 2) {
		return JS_UNDEFINED;
	}
	src = nsq_bytes(ctx, argv[0], &srclen);
	dst = nsq_bytes(ctx, argv[1], &cap);
	if (src == NULL || dst == NULL ||
	    !nsk_zlib_inflate_into(src, srclen, dst, cap, &written)) {
		return JS_UNDEFINED;
	}
	return JS_NewFloat64(ctx, (double)written);
}
#endif

#ifndef NSK_ZLIB_PURE_ONLY
static int nsk_zlib_window_bits(const char *format)
{
	if (format == NULL) {
		return 0;
	}
	if (strcmp(format, "deflate") == 0) {
		return 15;
	}
	if (strcmp(format, "deflate-raw") == 0) {
		return -15;
	}
	if (strcmp(format, "gzip") == 0) {
		return 15 + 16;
	}
	return 0;
}

/**
 * A Uint8Array over a copy of \a len bytes of \a data.
 *
 * The buffer object is built over a fresh ArrayBuffer rather than handed the
 * caller's memory, so the copy here is the price of not tying a JS value's
 * lifetime to a malloc() this function still owns.
 */
static JSValue nsk_zlib_push_bytes(JSContext *ctx,
		const unsigned char *data, size_t len)
{
	return JS_NewUint8ArrayCopy(ctx, data != NULL ? data : (const uint8_t *)"",
				    len);
}

/**
 * Run one whole buffer through inflate() or deflate().
 *
 * Growing the output by doubling is what the fetcher's decoder does; the
 * alternative -- two passes, one to size and one to fill -- is not available
 * for a stream whose expansion ratio is unknown until it has been read.
 *
 * \param decompress  true to inflate, false to deflate
 * \return true on a complete, well-formed stream; false otherwise, with
 *         nothing left allocated
 */
static bool nsk_zlib_run(const unsigned char *src, size_t srclen,
		int window_bits, bool decompress,
		unsigned char **out, size_t *out_len)
{
	z_stream strm;
	unsigned char *buf;
	size_t cap, len = 0;
	int ret;

	memset(&strm, 0, sizeof(strm));

	if (decompress) {
		ret = inflateInit2(&strm, window_bits);
	} else {
		ret = deflateInit2(&strm, Z_DEFAULT_COMPRESSION, Z_DEFLATED,
				   window_bits, 8, Z_DEFAULT_STRATEGY);
	}
	if (ret != Z_OK) {
		return false;
	}

	/* Inflating grows, deflating shrinks: start the buffer on the side of
	 * the guess that avoids a realloc for the common size. */
	if (decompress) {
		cap = (srclen * 4 > 8192) ? srclen * 4 : 8192;
	} else {
		cap = (srclen / 2 > 1024) ? srclen / 2 : 1024;
	}
	if (cap > NSK_ZLIB_MAX_OUT) {
		cap = NSK_ZLIB_MAX_OUT;
	}

	buf = malloc(cap);
	if (buf == NULL) {
		if (decompress) {
			inflateEnd(&strm);
		} else {
			deflateEnd(&strm);
		}
		return false;
	}

	strm.next_in = (unsigned char *)src;
	strm.avail_in = (uInt)srclen;

	for (;;) {
		if (len == cap) {
			size_t ncap;
			unsigned char *nb;

			if (cap >= NSK_ZLIB_MAX_OUT) {
				ret = Z_MEM_ERROR;	/* bomb guard */
				break;
			}

			ncap = cap * 2;
			if (ncap > NSK_ZLIB_MAX_OUT) {
				ncap = NSK_ZLIB_MAX_OUT;
			}

			nb = realloc(buf, ncap);
			if (nb == NULL) {
				ret = Z_MEM_ERROR;
				break;
			}

			buf = nb;
			cap = ncap;
		}

		strm.next_out = buf + len;
		strm.avail_out = (uInt)(cap - len);

		if (decompress) {
			ret = inflate(&strm, Z_FINISH);
		} else {
			ret = deflate(&strm, Z_FINISH);
		}
		len = cap - strm.avail_out;

		if (ret == Z_STREAM_END) {
			break;
		}
		/* Z_OK/Z_BUF_ERROR under Z_FINISH mean "the output buffer is
		 * full", which is the loop's cue to grow. Anything else is a
		 * broken stream. */
		if ((ret != Z_OK) && (ret != Z_BUF_ERROR)) {
			break;
		}
		if ((ret == Z_BUF_ERROR) && (strm.avail_out != 0)) {
			break;	/* not out of room: genuinely stuck */
		}
	}

	if (decompress) {
		inflateEnd(&strm);
	} else {
		deflateEnd(&strm);
	}

	/* Unlike the fetcher, a partial result is not surfaced here. A page
	 * decompressing its own payload gets a rejected stream and can react;
	 * silently handing it a truncated animation could not be told apart
	 * from a good one. */
	if (ret != Z_STREAM_END) {
		free(buf);
		return false;
	}

	*out = buf;
	*out_len = len;
	return true;
}

/**
 * __nsk_zlib.inflate(bytes, format) / .deflate(bytes, format)
 *
 * Both entry points below are this, with the direction fixed.
 */
static JSValue nsk_zlib_codec(JSContext *ctx, int argc, JSValueConst *argv,
			      bool decompress)
{
	unsigned char *out = NULL;
	size_t out_len = 0;
	size_t srclen = 0;
	const char *format;
	const void *src;
	int window_bits;
	JSValue r;

	if (argc < 2) {
		return JS_ThrowTypeError(ctx, "Unsupported compression format");
	}
	src = nsq_bytes(ctx, argv[0], &srclen);
	format = JS_ToCString(ctx, argv[1]);
	if (format == NULL) {
		return JS_EXCEPTION;
	}
	window_bits = nsk_zlib_window_bits(format);
	JS_FreeCString(ctx, format);

	if (window_bits == 0) {
		return JS_ThrowTypeError(ctx, "Unsupported compression format");
	}

	/* An empty input is not an error for either direction: deflating
	 * nothing yields a valid empty stream, and a stream that carried no
	 * chunks at all inflates to nothing. zlib will not accept a zero
	 * -length input to inflate, so answer it here. */
	if ((src == NULL) || (srclen == 0)) {
		if (decompress) {
			return nsk_zlib_push_bytes(ctx, NULL, 0);
		}
		src = "";
		srclen = 0;
	}

	if (!nsk_zlib_run(src, srclen, window_bits, decompress,
			  &out, &out_len)) {
		return JS_ThrowTypeError(ctx, decompress ? "Corrupted input data"
							 : "Compression failed");
	}

	r = nsk_zlib_push_bytes(ctx, out, out_len);
	free(out);
	return r;
}

static JSValue nsk_zlib_inflate_cb(JSContext *ctx, JSValueConst this_val,
				   int argc, JSValueConst *argv)
{
	(void)this_val;
	return nsk_zlib_codec(ctx, argc, argv, true);
}

static JSValue nsk_zlib_deflate_cb(JSContext *ctx, JSValueConst this_val,
				   int argc, JSValueConst *argv)
{
	(void)this_val;
	return nsk_zlib_codec(ctx, argc, argv, false);
}

/* exported function documented in nsk_zlib.h */
void nsk_zlib_install(JSContext *ctx)
{
	JSValue global = JS_GetGlobalObject(ctx);
	JSValue z = JS_NewObject(ctx);

	JS_SetPropertyStr(ctx, z, "inflate",
			  JS_NewCFunction(ctx, nsk_zlib_inflate_cb, "inflate", 2));
	JS_SetPropertyStr(ctx, z, "deflate",
			  JS_NewCFunction(ctx, nsk_zlib_deflate_cb, "deflate", 2));
	JS_SetPropertyStr(ctx, global, "__nsk_zlib", z);
	JS_SetPropertyStr(ctx, global, "__nsInflateInto",
			  JS_NewCFunction(ctx, nsk_zlib_inflate_into_cb,
					  "__nsInflateInto", 2));
	JS_FreeValue(ctx, global);
}
#endif
