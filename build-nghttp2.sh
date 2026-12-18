#!/bin/sh
# Build libnghttp2.a (HTTP/2 core) with the kos32-gcc cross toolchain and
# install it into $INST for the NetSurf ColibriOS fetcher (https_kolibri.c).
#
# Source is vendored under nghttp2-src/ (lib/ only: the framing + HPACK core,
# no apps, no deps). Compiled with -DWIN32 so nghttp2_net.h supplies its own
# htonl/htons (host-endian-agnostic), and -DNGHTTP2_STATICLIB so the public
# header uses empty linkage (no dllimport/export). See reference_olx_nojs_limits.
set -u
cd "$(dirname "$0")"
. ./env.sh

SRC="$NS_ROOT/nghttp2-src/lib"
[ -d "$SRC" ] || { echo "missing $SRC"; exit 1; }

CF="-c -std=c99 -O2 -march=i486 -DSTATIC_LIBC -DNGHTTP2_STATICLIB -DWIN32 -DBUILDING_NGHTTP2 \
    -I$NEWLIB -I$SRC/includes -I$SRC -U_WIN32 -Wno-error"

TMP="$NS_ROOT/nghttp2-src/obj"
rm -rf "$TMP"; mkdir -p "$TMP"
FAIL=""
for c in "$SRC"/*.c; do
  o="$TMP/$(basename ${c%.c}).o"
  if ! kos32-gcc $CF "$c" -o "$o" 2>"$TMP/err.txt"; then
    echo ">>> FAIL $c"; head -8 "$TMP/err.txt"; FAIL="$FAIL $c"
  fi
done
[ -z "$FAIL" ] || { echo "FAILED:$FAIL"; exit 1; }

rm -f "$INST/lib/libnghttp2.a"
kos32-ar rcs "$INST/lib/libnghttp2.a" "$TMP"/*.o
mkdir -p "$INST/include/nghttp2"
cp "$SRC"/includes/nghttp2/nghttp2.h "$SRC"/includes/nghttp2/nghttp2ver.h \
   "$INST/include/nghttp2/"
echo "OK: $INST/lib/libnghttp2.a"
ls -la "$INST/lib/libnghttp2.a"
