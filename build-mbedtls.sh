#!/bin/sh
# mbedTLS 4.1.0 for the NetSurf ColibriOS port: the shared sources and config
# from leency/libs (the ones mbedtls.obj is built from), compiled with the
# same kos32-gcc as NetSurf, installed into inst/.
#
# Platform hooks (entropy: jitterentropy + RDRAND/RDSEED, ms_time, gmtime)
# come with the library now, so the old nsk_mbedtls_shim.c is gone.
# Old 3.6 headers are removed first: a stale mbedtls/*.h left in inst/include
# would compile NetSurf against a different layout than the archive.
set -eu
cd "$(dirname "$0")"
. ./env.sh

LIBS="$NS_ROOT/../libs"
OUT="$LIBS/inst/mbedtls-static/gcc"
rm -rf "$INST/include/mbedtls" "$INST/include/psa" "$INST/include/tf-psa-crypto" "$INST/obj/mbedtls"
bash "$LIBS/build-mbedtls-static.sh" gcc

cp -r "$OUT/include/." "$INST/include/"
mkdir -p "$INST/lib"
for l in libmbedtls libmbedx509 libmbedcrypto; do
	cp "$OUT/lib/$l.a" "$INST/lib/$l.a"
done
ls -la "$INST"/lib/libmbedtls.a
