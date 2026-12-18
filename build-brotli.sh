#!/bin/sh
# Build the brotli DECODER (google/brotli 1.1.0) for ColibriOS into
# inst/lib/libbrotlidec.a.
#
# Why we need it at all: rozetka.ua's static CDN (xl-static.rozetka.com.ua)
# answers "Content-Encoding: br" unconditionally -- with Accept-Encoding set
# to "gzip, deflate", to "identity", or absent entirely. Its nginx cache
# simply ignores the request header, so there is no header-side workaround:
# either we decode brotli or we hand the parser a compressed stream. That is
# exactly what happened -- main-*.js reached QuickJS as 110731 bytes of raw
# brotli and died with "SyntaxError: unexpected character" at 1:7, and since
# rozetka SSRs only the shell (3.3 KB of visible text; every product tile is
# client-rendered) the page came up empty.
#
# Only c/common + c/dec are built. The encoder (c/enc) is ~10x the size and a
# browser never compresses a response.
#
# Two toolchain notes, the same family as build-wasm3.sh/build-quickjs.sh:
#  * kos32-gcc reports -dumpmachine = mingw32, so brotli's platform.h would
#    infer endianness from _WIN32. It happens to infer *correctly* here, but
#    state it outright with -DBROTLI_BUILD_LITTLE_ENDIAN rather than leave it
#    resting on a lie about the target.
#  * BROTLI_SHARED_COMPILATION stays undefined, so BROTLI_{COMMON,DEC}_API
#    expand to nothing and no __declspec(dllimport) leaks into a static link.
set -eu
cd "$(dirname "$0")"
. ./env.sh

B="$NS_ROOT/brotli-src/c"
OBJ="$B/obj-kos32"

if [ ! -f "$B/dec/decode.c" ]; then
	echo "brotli sources missing at $B" >&2
	exit 1
fi

# -DBROTLI_BUILD_PORTABLE is deliberately NOT set: the x86 target does
# unaligned loads fine and the portable path costs ~15% on decode.
CFLAGS="-O2 -march=i486 -fno-asynchronous-unwind-tables -fno-unwind-tables -DNDEBUG \
	-DBROTLI_BUILD_LITTLE_ENDIAN \
	-I$B/include -I$B"

rm -rf "$OBJ"
mkdir -p "$OBJ"

for f in common/constants common/context common/dictionary common/platform \
	 common/shared_dictionary common/transform \
	 dec/bit_reader dec/decode dec/huffman dec/state; do
	echo "  CC  $f.c"
	$NS_CC -c $CFLAGS -o "$OBJ/$(basename $f).o" "$B/$f.c"
done

mkdir -p "$INST/lib" "$INST/include/brotli"
rm -f "$INST/lib/libbrotlidec.a"
$NS_AR rcs "$INST/lib/libbrotlidec.a" "$OBJ"/*.o
cp "$B"/include/brotli/*.h "$INST/include/brotli/"

echo "built $INST/lib/libbrotlidec.a"
