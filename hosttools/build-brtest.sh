#!/bin/sh
# Build the brotli decode harness (brtest.c) for the HOST.
#
# Compiles the SAME vendored brotli-src the device build uses, so a decoder
# problem shows up here rather than after a deploy. mingw32 gcc, not tcc:
# brotli leans on __builtin_expect and unaligned loads that tcc handles
# differently enough not to be a fair proxy for kos32-gcc.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11/netsurf
BR=../brotli-src/c
GCC=${HOSTCC:-./mingw32/bin/gcc.exe}

if ! $GCC --version >/dev/null 2>&1; then
	echo "mingw32 gcc missing -- run hosttools/fetch-mingw.sh" >&2
	exit 1
fi

# nsk_gzip.c is deliberately absent: zlib headers are not on the host include
# path, and the dispatcher lives in nsk_cenc.c precisely so it can be tested
# without them. nsk_gzip_inflate() is never reached from this harness, so a
# stub in brtest.c satisfies the link.
$GCC -o brtest.exe -O2 -DNDEBUG \
	-I"$BR/include" \
	brtest.c \
	"$B/content/fetchers/nsk_brotli.c" \
	"$B/content/fetchers/nsk_cenc.c" \
	"$BR"/common/*.c "$BR"/dec/*.c \
	2>&1 | grep -v 'warning:' || true

echo "built brtest.exe"
