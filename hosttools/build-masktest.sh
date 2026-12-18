#!/bin/sh
# Build the libcss media-query harness (masktest.c) for the HOST with tcc.
# Compiles libwapcaplet + libparserutils + libcss straight from source -- no
# cross toolchain, no install prefix -- so media-query behaviour can be checked
# without booting ColibriOS.
#
# Each library is compiled with ONLY its own src/ on the include path:
# libparserutils and libcss both ship a "utils/utils.h", and a shared -I list
# makes the wrong one win.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=./tcc/tcc.exe
OBJ=obj-icontest
COMMON='-DWITHOUT_ICONV_FILTER -DNDEBUG -DSTMTEXPR=1 -D_ALIGNED= -Ishimh'

#rm -rf "$OBJ"
#mkdir -p "$OBJ"

n=0
compile() {	# compile <incflags> <file>...
	inc="$1"; shift
	for f in "$@"; do
		n=$((n + 1))
		$TCC -c $COMMON $inc -o "$OBJ/o$n.o" "$f" 2>&1 |
			grep -v 'warning:' || true
	done
}

$TCC -o masktest.exe $COMMON \
	-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include \
	masktest.c nsk_stub.c "$OBJ"/*.o

echo "built masktest.exe ($n objects)"
