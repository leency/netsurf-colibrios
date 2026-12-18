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
 * The native half of CompressionStream / DecompressionStream.
 *
 * The Compression Streams API is a hard gate, not a nicety: Telegram Web A's
 * compatTest.js ANDs fourteen feature checks together and paints "Your
 * browser is not supported" if any one is false -- and DecompressionStream
 * was the only one this port failed.
 *
 * Doing it in JS would mean a DEFLATE decoder in polyfill.js, on an engine
 * with no typed-array fast paths, for streams that are hundreds of KB (a
 * .tgs sticker is a gzipped Lottie animation). zlib is already linked in --
 * libpng needs it, and content/fetchers/nsk_gzip.c already leans on it for
 * Content-Encoding -- so the decoder exists; it only lacked a way through to
 * script.
 *
 * What script gets is deliberately small: two pure functions over a byte
 * buffer, no handles and no per-stream state to leak across a realm. The
 * streaming shape the API promises is built on top in polyfill.js, which
 * accumulates chunks and calls these once at flush. Chunk boundaries are not
 * observable to a caller -- the spec lets an implementation emit its output
 * whenever it likes -- and nothing on the platform feeds these gigabytes.
 */

#ifndef NETSURF_JAVASCRIPT_QUICKJS_NSK_ZLIB_H_
#define NETSURF_JAVASCRIPT_QUICKJS_NSK_ZLIB_H_

#include "javascript/quickjs/qjs.h"

/**
 * Install the `__nsk_zlib` helper object on the global.
 *
 * Must run before polyfill.js, which picks the object up and deletes the
 * global property so pages never see it. Failure is not fatal: the polyfill
 * checks for the helper and simply does not define the streams without it.
 *
 * \param ctx  context whose global is the Window
 */
void nsk_zlib_install(JSContext *ctx);

/**
 * Inflate a raw DEFLATE stream into a buffer of known size.
 *
 * \param src      the stream, no zlib or gzip wrapper
 * \param srclen   its length; zero is refused
 * \param dst      the output buffer
 * \param cap      its size
 * \param written  receives the bytes written, on success only
 * \return true when the stream ended inside \a src and fitted \a dst
 */
bool nsk_zlib_inflate_into(const unsigned char *src, size_t srclen,
		unsigned char *dst, size_t cap, size_t *written);

#endif
