#!/bin/sh
# Build the gzip/deflate decode harness (gztest.c) for the HOST.
#
# The mirror of build-brtest.sh, with one wrinkle: brotli is vendored in this
# tree (../brotli-src) but zlib is not -- the device build links the copy that
# comes with the ColibriOS SDK, and neither tcc's nor mingw32's sysroot here
# has zlib.h. So the inflate half of a zlib source tree is compiled in, and
# the path to it is configurable: set ZLIB_SRC, or drop a checkout at one of
# the places tried below.
#
# nsk_brotli.c is deliberately absent (gztest.c stubs nsk_brotli_decompress),
# exactly as brtest.c stubs the gzip side: the dispatcher lives in nsk_cenc.c
# so either codec can be tested without the other's dependencies.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11/netsurf
GCC=${HOSTCC:-./mingw32/bin/gcc.exe}

if ! $GCC --version >/dev/null 2>&1; then
	echo "mingw32 gcc missing -- run hosttools/fetch-mingw.sh" >&2
	exit 1
fi

if [ -z "${ZLIB_SRC:-}" ]; then
	for d in ../zlib-src /c/Kolibri/vcmi/deps/zlib-1.3.1 \
		 "C:/Kolibri/vcmi/deps/zlib-1.3.1" \
		 /c/Kolibri/fileopt-kos/src/im-deps/zlib-1.3.1 \
		 ../../games/quake3/code/thirdparty/zlib-1.3.1; do
		if [ -f "$d/inflate.c" ]; then
			ZLIB_SRC=$d
			break
		fi
	done
fi

if [ -z "${ZLIB_SRC:-}" ] || [ ! -f "$ZLIB_SRC/inflate.c" ]; then
	echo "zlib source not found -- set ZLIB_SRC=/path/to/zlib-1.x.y" >&2
	echo "(only inflate is needed: adler32 crc32 inflate inffast" \
	     "inftrees zutil)" >&2
	exit 1
fi

echo "using zlib source: $ZLIB_SRC"

# Only the inflate side; deflate.c/trees.c/gz*.c are not reachable from here.
$GCC -o gztest.exe -O2 -DNDEBUG \
	-I"$ZLIB_SRC" \
	gztest.c \
	"$B/content/fetchers/nsk_gzip.c" \
	"$B/content/fetchers/nsk_cenc.c" \
	"$ZLIB_SRC/adler32.c" "$ZLIB_SRC/crc32.c" "$ZLIB_SRC/inflate.c" \
	"$ZLIB_SRC/inffast.c" "$ZLIB_SRC/inftrees.c" "$ZLIB_SRC/zutil.c" \
	2>&1 | grep -v 'warning:' || true

echo "built gztest.exe"
