#!/bin/sh
# Build the light-dark() harness (ldtest.c) for the HOST with tcc.
# Links libcss's substitution against the front end's color-scheme rewrite, so
# both halves of the feature are exercised together. Reuses the objects from
# build-csstest.sh -- run that first (and again after touching libcss).
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=${TCC:-./tcc/tcc.exe}
COMMON='-DWITHOUT_ICONV_FILTER -DNDEBUG -DSTMTEXPR=1 -D_ALIGNED= -Ishimh'

[ -d obj-csstest ] || { echo "run ./build-csstest.sh first" >&2; exit 1; }

$TCC -o ldtest.exe $COMMON \
	-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include -I$B/netsurf -I$B/netsurf/include \
	-I$B/netsurf/content/handlers \
	ldtest.c nsk_stub.c $B/netsurf/content/handlers/css/customprops.c \
	$B/netsurf/content/handlers/html/gradient.c \
	$B/netsurf/utils/talloc.c \
	obj-csstest/*.o

echo built ldtest.exe
