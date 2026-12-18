#!/bin/sh
# Build libavif for the ColibriOS target into inst/, on top of the dav1d built
# by build-dav1d.sh. libavif is the container half of AVIF support: the ISOBMFF
# parsing, the item/property model (ispe, av1C, pixi, irot/imir), the alpha
# auxiliary item, and YUV->RGB. dav1d only decodes the AV1 frames it hands over.
#
# Upstream is used exactly as unpacked -- no edits, and no generated headers to
# stand in for: unlike dav1d, libavif carries its version in avif.h and has no
# configure step, so CMake's only real job is picking the source list and the
# codec macros, both of which are inlined below.
#
# Decoder only. src/write.c is still compiled (it is in AVIF_SRCS and costs
# nothing -- the linker drops it, since nothing in NetSurf encodes AVIF), but
# no encoder codec is wired in, so avifEncoderWrite would fail at run time
# rather than silently producing nothing. AVIF_CODEC_DAV1D is the only codec
# macro set, which is what makes avifCodecCreateDav1d() the decoder libavif
# picks for AVIF_CODEC_CHOICE_AUTO.
#
# libyuv and libsharpyuv are absent, which is a supported configuration:
# reformat_libyuv.c compiles to a set of "not available" stubs behind
# !AVIF_LIBYUV_ENABLED and libavif falls back to its own C conversion in
# reformat.c. That path is slower but correct, and it is the one every
# non-x86-SIMD platform uses.
#
# imglibs/ is .gitignore'd, so re-fetch with:
#   curl -L -o imglibs/libavif-1.1.1.tar.gz \
#     https://github.com/AOMediaCodec/libavif/archive/refs/tags/v1.1.1.tar.gz
#   tar -C imglibs -xzf imglibs/libavif-1.1.1.tar.gz
#
# Usage: ./build-libavif.sh   (after ./build-dav1d.sh)
set -eu
cd "$(dirname "$0")"
. ./env.sh

AVIF_VER=1.1.1
SRC="$PWD/imglibs/libavif-$AVIF_VER"
OBJ="$PWD/imglibs/avif-obj"

[ -d "$SRC" ] || { echo "no $SRC -- fetch and untar libavif-$AVIF_VER first"; exit 1; }
[ -f "$INST/lib/libdav1d.a" ] || { echo "no libdav1d.a -- run ./build-dav1d.sh first"; exit 1; }

rm -rf "$OBJ"
mkdir -p "$OBJ" "$INST/lib" "$INST/include/avif"

# -U_WIN32 &c: for the same reason as the dav1d build -- kos32-gcc is a MinGW
# build and predefines them, and libavif's io.c/utils.c would take Win32
# branches (_wfopen, GetSystemInfo for the thread count) that do not exist
# here. Undefining them selects the plain C ones.
CFLAGS_AVIF="-O2 -std=gnu99 -fomit-frame-pointer -DAVIF_CODEC_DAV1D=1 \
-U_Win32 -U_WIN32 -U__MINGW32__ -U__WIN32__ -UWIN32 \
-I$SRC/include -I$INST/include/nsk-compat -I$INST/include -I$NEWLIB"
# nsk-compat holds the no-op pthread.h that build-dav1d.sh installs.
# src/reformat.c declares a pthread_t in its per-job struct on the non-Win32
# branch whether or not it threads, so the header has to exist. It never
# spawns here: NetSurf sets rgb.maxThreads = 1, which makes jobs == 1 and
# returns from avifImageYUVToRGB before any thread is created.

# AVIF_SRCS from CMakeLists.txt, plus the one codec. gainmap.c and
# sampletransform.c are behind AVIF_ENABLE_EXPERIMENTAL_* and left out;
# compliance.cc is C++ and needs the ComplianceWarden submodule.
#
# scale.c is the one exception: unlike reformat_libyuv.c it has no
# !AVIF_LIBYUV_ENABLED branch and `#include <libyuv.h>` unconditionally, so it
# cannot be compiled here at all. src/read.c does call into it, so it is
# replaced by compat/avif_scale.c rather than dropped -- see that file.
SRCS="alpha avif colr colrconvert diag exif io mem obu rawdata read reformat
reformat_libsharpyuv reformat_libyuv stream utils write codec_dav1d"

echo "libavif $AVIF_VER -> $INST/lib/libavif.a"
n=0
for s in $SRCS; do
	kos32-gcc $CFLAGS_AVIF -c "$SRC/src/$s.c" -o "$OBJ/$s.o"
	n=$((n + 1))
done
kos32-gcc $CFLAGS_AVIF -c "$PWD/compat/avif_scale.c" -o "$OBJ/avif_scale.o"
n=$((n + 1))
echo "  compiled $n objects"

rm -f "$INST/lib/libavif.a"
kos32-ar rcs "$INST/lib/libavif.a" "$OBJ"/*.o
kos32-ranlib "$INST/lib/libavif.a" 2>/dev/null || true

cp "$SRC/include/avif/avif.h" "$INST/include/avif/"

# Requires dav1d, and dav1d's C code calls into libm (pow/log/sqrt in the film
# grain and quantiser tables), so -lm trails both.
cat > "$INST/lib/pkgconfig/libavif.pc" <<EOF
prefix=$INST
exec_prefix=\${prefix}
libdir=\${exec_prefix}/lib
includedir=\${prefix}/include

Name: libavif
Description: AVIF decoder (dav1d codec, decoder-only build for ColibriOS)
Version: $AVIF_VER
Libs: -L\${libdir} -lavif -ldav1d -lm
Cflags: -I\${includedir}
EOF

echo "  $(wc -c < "$INST/lib/libavif.a") bytes"
echo "Done. Rebuild NetSurf with ./build-ns.sh"
