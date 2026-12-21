#!/bin/sh
# Build the max()/calc() over var() margin harness (maxvartest.c) for the HOST
# with tcc. Reuses the libcss/libparserutils/libwapcaplet objects that
# build-csstest.sh produces -- run that first (and again after touching libcss).
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=${TCC:-./tcc/tcc.exe}
COMMON='-DWITHOUT_ICONV_FILTER -DNDEBUG -DSTMTEXPR=1 -D_ALIGNED= -Ishimh'

[ -d obj-csstest ] || { echo "run ./build-csstest.sh first" >&2; exit 1; }

$TCC -o maxvartest.exe $COMMON \
	-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include \
	maxvartest.c nsk_stub.c obj-csstest/*.o

echo built maxvartest.exe
