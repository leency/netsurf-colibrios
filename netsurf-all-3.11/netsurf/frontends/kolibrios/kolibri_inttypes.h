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
 * \file
 * Repair of the ColibriOS newlib <inttypes.h> format macros.
 *
 * That header follows the Microsoft convention for the fixed-width
 * families: PRIx32 expands to "I32x", PRIu64 to "I64u", PRIxPTR to
 * "I32x".  The runtime printf is the plain newlib one, which knows
 * nothing of the "I32"/"I64" length modifiers -- it prints them
 * literally *and* stops consuming the argument, so every later
 * conversion in the same call takes the wrong argument.
 *
 * That is not a cosmetic problem: the directory listing rendered its own
 * stylesheet as the page's <h1> because the "#%06"PRIx32 colour ahead of
 * it desynchronised the argument stream, and inline stylesheet keys came
 * out as the literal URL "x-ns-css:I32u" (see content/handlers/html/css.c).
 *
 * NetSurf uses these macros in ~150 places, so rather than rewrite each
 * one, this header is force-included (-include, see the frontend
 * Makefile) into every translation unit and restores the GNU spellings.
 * On this ILP32 target int32_t and intptr_t are int-sized and intmax_t is
 * long long, so an empty modifier and "ll" respectively are correct.
 */

#ifndef NETSURF_KOLIBRIOS_INTTYPES_H
#define NETSURF_KOLIBRIOS_INTTYPES_H

#include <inttypes.h>

#undef PRId32
#undef PRIi32
#undef PRIo32
#undef PRIu32
#undef PRIx32
#undef PRIX32
#define PRId32 "d"
#define PRIi32 "i"
#define PRIo32 "o"
#define PRIu32 "u"
#define PRIx32 "x"
#define PRIX32 "X"

#undef SCNd32
#undef SCNi32
#undef SCNo32
#undef SCNu32
#undef SCNx32
#define SCNd32 "d"
#define SCNi32 "i"
#define SCNo32 "o"
#define SCNu32 "u"
#define SCNx32 "x"

#undef PRIdLEAST32
#undef PRIiLEAST32
#undef PRIoLEAST32
#undef PRIuLEAST32
#undef PRIxLEAST32
#undef PRIXLEAST32
#define PRIdLEAST32 "d"
#define PRIiLEAST32 "i"
#define PRIoLEAST32 "o"
#define PRIuLEAST32 "u"
#define PRIxLEAST32 "x"
#define PRIXLEAST32 "X"

#undef PRIdFAST32
#undef PRIiFAST32
#undef PRIoFAST32
#undef PRIuFAST32
#undef PRIxFAST32
#undef PRIXFAST32
#define PRIdFAST32 "d"
#define PRIiFAST32 "i"
#define PRIoFAST32 "o"
#define PRIuFAST32 "u"
#define PRIxFAST32 "x"
#define PRIXFAST32 "X"

#undef PRId64
#undef PRIi64
#undef PRIo64
#undef PRIu64
#undef PRIx64
#undef PRIX64
#define PRId64 "lld"
#define PRIi64 "lli"
#define PRIo64 "llo"
#define PRIu64 "llu"
#define PRIx64 "llx"
#define PRIX64 "llX"

#undef SCNd64
#undef SCNi64
#undef SCNo64
#undef SCNu64
#undef SCNx64
#define SCNd64 "lld"
#define SCNi64 "lli"
#define SCNo64 "llo"
#define SCNu64 "llu"
#define SCNx64 "llx"

#undef PRIdLEAST64
#undef PRIiLEAST64
#undef PRIoLEAST64
#undef PRIuLEAST64
#undef PRIxLEAST64
#undef PRIXLEAST64
#define PRIdLEAST64 "lld"
#define PRIiLEAST64 "lli"
#define PRIoLEAST64 "llo"
#define PRIuLEAST64 "llu"
#define PRIxLEAST64 "llx"
#define PRIXLEAST64 "llX"

#undef PRIdFAST64
#undef PRIiFAST64
#undef PRIoFAST64
#undef PRIuFAST64
#undef PRIxFAST64
#undef PRIXFAST64
#define PRIdFAST64 "lld"
#define PRIiFAST64 "lli"
#define PRIoFAST64 "llo"
#define PRIuFAST64 "llu"
#define PRIxFAST64 "llx"
#define PRIXFAST64 "llX"

#undef PRIdMAX
#undef PRIiMAX
#undef PRIoMAX
#undef PRIuMAX
#undef PRIxMAX
#undef PRIXMAX
#define PRIdMAX "lld"
#define PRIiMAX "lli"
#define PRIoMAX "llo"
#define PRIuMAX "llu"
#define PRIxMAX "llx"
#define PRIXMAX "llX"

#undef SCNdMAX
#undef SCNiMAX
#undef SCNoMAX
#undef SCNuMAX
#undef SCNxMAX
#define SCNdMAX "lld"
#define SCNiMAX "lli"
#define SCNoMAX "llo"
#define SCNuMAX "llu"
#define SCNxMAX "llx"

#undef PRIdPTR
#undef PRIiPTR
#undef PRIoPTR
#undef PRIuPTR
#undef PRIxPTR
#undef PRIXPTR
#define PRIdPTR "d"
#define PRIiPTR "i"
#define PRIoPTR "o"
#define PRIuPTR "u"
#define PRIxPTR "x"
#define PRIXPTR "X"

#undef SCNdPTR
#undef SCNiPTR
#undef SCNoPTR
#undef SCNuPTR
#undef SCNxPTR
#define SCNdPTR "d"
#define SCNiPTR "i"
#define SCNoPTR "o"
#define SCNuPTR "u"
#define SCNxPTR "x"

#endif
