#!/bin/sh
# Build libpng for the ColibriOS target into inst/, replacing the 1.6.5 that
# ships prebuilt in the toolchain.
#
# Why a private copy rather than bumping the SDK: /c/MinGW/.../lib/libpng16.a
# is linked by every ColibriOS program built on this machine, and
# contrib/sdk/sources/libpng is a checkout of the ColibriOS repo. The same
# reasoning as build-freetype.sh applies -- build into inst/ and point only
# this frontend at it.
#
# The jump is 1.6.5 (September 2013) -> 1.6.57. Both are in the same
# API/ABI-stable 1.6 branch, so this is a drop-in replacement; what it buys is
# a decade of decoder CVE fixes, which matter because a browser decodes PNGs
# from arbitrary sites.
#
# The upstream tree is used exactly as unpacked -- no edits. The one generated
# piece is pnglibconf.h, copied from the upstream-provided prebuilt into the
# obj dir: it is build output, not a source file to keep around.
#
# imglibs/ is .gitignore'd, so re-fetch with:
#   curl -L -o imglibs/libpng-1.6.57.tar.gz \
#     https://github.com/pnggroup/libpng/archive/refs/tags/v1.6.57.tar.gz
#   tar -C imglibs -xzf imglibs/libpng-1.6.57.tar.gz
#
# Usage: ./build-libpng.sh   (after imglibs/ has been populated)
set -eu
cd "$(dirname "$0")"
. ./env.sh

PNG_VER=1.6.57
SRC="$PWD/imglibs/libpng-$PNG_VER"
OBJ="$PWD/imglibs/png-obj"
ZLIB_INC="/c/kolibrios/contrib/sdk/sources/zlib"

[ -d "$SRC" ] || { echo "no $SRC -- fetch and untar libpng-$PNG_VER first"; exit 1; }

rm -rf "$OBJ"
mkdir -p "$OBJ" "$INST/lib" "$INST/include"

# Upstream ships a ready-made pnglibconf.h for build systems that cannot run
# the awk/dfa config generator. It is the standard full-feature configuration.
cp "$SRC/scripts/pnglibconf.h.prebuilt" "$OBJ/pnglibconf.h"

# The whole library; libpng has no optional core sources. The x86 SSE2 filter
# path (intel/) is deliberately left out: it is opt-in via PNG_INTEL_SSE and
# ColibriOS still targets pre-SSE2 hardware.
SOURCES="png.c pngerror.c pngget.c pngmem.c pngpread.c pngread.c pngrio.c
pngrtran.c pngrutil.c pngset.c pngtrans.c pngwio.c pngwrite.c pngwtran.c
pngwutil.c"

# -U_WIN32 &c: the toolchain's gcc is a MinGW build and predefines those, which
# would send libpng down its Windows paths (and must match how NetSurf's own
# translation units see png.h). Same reason build-freetype.sh does it.
CFLAGS_PNG="-O2 -fno-strict-aliasing \
-U_Win32 -U_WIN32 -U__MINGW32__ -U__WIN32__ -UWIN32 \
-I$OBJ -I$SRC -I$ZLIB_INC -I$NEWLIB"

echo "libpng $PNG_VER -> $INST/lib/libpng16.a"
n=0
for s in $SOURCES; do
	o="$OBJ/$(echo "$s" | sed 's/\.c$/.o/')"
	kos32-gcc $CFLAGS_PNG -c "$SRC/$s" -o "$o"
	n=$((n + 1))
done
echo "  compiled $n objects"

rm -f "$INST/lib/libpng16.a"
kos32-ar rcs "$INST/lib/libpng16.a" "$OBJ"/*.o
kos32-ranlib "$INST/lib/libpng16.a" 2>/dev/null || true

# Headers the consumers include. pnglibconf.h must be the generated one.
cp "$SRC/png.h" "$SRC/pngconf.h" "$OBJ/pnglibconf.h" "$INST/include/"

echo "  $(wc -c < "$INST/lib/libpng16.a") bytes"
echo "Done. Rebuild NetSurf with ./build-ns.sh"
