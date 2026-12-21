#!/bin/sh
# Build the inline-style custom-property harness (spinline.c) for the HOST.
# Reuses the libcss/libparserutils/libwapcaplet objects build-csstest.sh
# produces; run that first if obj-csstest is missing.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=${TCC:-./tcc/tcc.exe}
OBJ=obj-csstest
COMMON='-DWITHOUT_ICONV_FILTER -DNDEBUG -DSTMTEXPR=1 -D_ALIGNED= -Ishimh'

[ -d "$OBJ" ] || { echo "run ./build-csstest.sh first ($OBJ missing)" >&2; exit 1; }

rm -f spinline.exe
$TCC -o spinline.exe $COMMON \
	-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include \
	spinline.c nsk_stub.c "$OBJ"/*.o 2>&1 | grep -v 'warning:' || true
test -f spinline.exe || { echo "spinline.exe FAILED to build" >&2; exit 1; }
echo "built spinline.exe"
