/*
 * Copyright 2026 NetSurf/KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 */

/**
 * \file
 * Known JIT-only idioms in page scripts, rewritten before they are compiled.
 *
 * See nsk_jsfix.c for what qualifies and why.
 */

#ifndef NETSURF_JAVASCRIPT_QUICKJS_NSK_JSFIX_H_
#define NETSURF_JAVASCRIPT_QUICKJS_NSK_JSFIX_H_

#include <stddef.h>
#include <stdint.h>

/**
 * Rewrite the known idioms in a script or module source.
 *
 * \param src     the source text (need not be NUL terminated)
 * \param len     its length in bytes
 * \param outlen  receives the length of the rewritten copy
 * \param name    URL or label of the source, for the log line only
 * \return a malloc'd, NUL terminated copy with every idiom rewritten, or
 *         NULL when the source contains none -- and also on allocation
 *         failure, where the caller compiles the original and merely runs
 *         slow. The caller owns the copy and must keep it alive for as
 *         long as it uses the text in place of the original.
 */
char *nsk_jsfix_source(const uint8_t *src, size_t len, size_t *outlen,
		       const char *name);

#endif
