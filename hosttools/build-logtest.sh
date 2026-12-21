#!/bin/sh
# Build the CSS Logical Properties select harness (logtest.c) for the HOST.
# Links against the libcss objects build-bstest.sh leaves in obj-bstest/, so
# the two-minute library compile is paid once; run ./build-bstest.sh first
# (and again after any libcss edit -- these objects are what is tested).
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=${TCC:-./tcc/tcc.exe}
OBJ=obj-bstest
COMMON='-DWITHOUT_ICONV_FILTER -DNDEBUG -DSTMTEXPR=1 -D_ALIGNED= -Ishimh'

[ -d "$OBJ" ] || { echo "run ./build-bstest.sh first"; exit 1; }

$TCC -o logtest.exe $COMMON \
	-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include \
	logtest.c nsk_stub.c "$OBJ"/*.o

echo "built logtest.exe"
