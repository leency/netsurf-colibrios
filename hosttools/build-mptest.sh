#!/bin/sh
# Build the multipart/form-data encoder harness (mptest.c) for the HOST.
#
# nsk_multipart.c is deliberately free of the fetcher's dependencies (no
# mbedtls, no nghttp2, no ColibriOS headers) so it compiles here unchanged,
# next to the real utils/utils.c the leafname and MIME helpers live in.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11/netsurf
TCC=${TCC:-./tcc/tcc.exe}

# _KOLIBRIOS selects the same branch of utils/inet.h the device build takes,
# so the host does not go looking for winsock2.h for a harness that does no
# networking at all.
$TCC -o mptest.exe -DNDEBUG -D_KOLIBRIOS \
	-I"$B" -I"$B/include" -I../netsurf-all-3.11/libwapcaplet/include -Ishimh \
	mptest.c mputils.c \
	"$B/content/fetchers/nsk_multipart.c" \
	"$B/utils/utils.c" 2>&1 |
	grep -v 'warning:' || true

echo "built mptest.exe"
