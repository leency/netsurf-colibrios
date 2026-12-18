#!/bin/sh
# Build the bytecode dumper (bcdump.c) for the HOST with tcc.
# Compiles libwapcaplet + libparserutils + libcss straight from source. It used
# to link against obj-olxtest/*.o instead, and those objects go stale: on
# 2026-08-11 the dumper called every property added since that dir was built --
# transform-origin, accent-color, background-position-x/y -- a parse failure,
# which is exactly the answer it exists to give truthfully.
#
# Each library is compiled with ONLY its own src/ on the include path:
# libparserutils and libcss both ship a "utils/utils.h", and a shared -I list
# makes the wrong one win.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=./tcc/tcc.exe
OBJ=obj-bcdump
COMMON='-DWITHOUT_ICONV_FILTER -DNDEBUG -DSTMTEXPR=1 -D_ALIGNED= -Ishimh'

rm -rf "$OBJ"
mkdir -p "$OBJ"

n=0
compile() {	# compile <incflags> <file>...
	inc="$1"; shift
	for f in "$@"; do
		n=$((n + 1))
		$TCC -c $COMMON $inc -o "$OBJ/o$n.o" "$f" 2>&1 |
			grep -v 'warning:' || true
	done
}

compile "-I$B/libwapcaplet/include -I$B/libwapcaplet/src" \
	$B/libwapcaplet/src/*.c
compile "-I$B/libparserutils/include -I$B/libparserutils/src" \
	$B/libparserutils/src/*/*.c $B/libparserutils/src/*/*/*.c
# css_property_parser_gen.c is a build-time generator with its own main().
compile "-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include" \
	$(ls $B/libcss/src/*.c $B/libcss/src/*/*.c $B/libcss/src/*/*/*.c |
		grep -v css_property_parser_gen)

$TCC -o bcdump.exe $COMMON \
	-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include \
	bcdump.c nsk_stub.c "$OBJ"/*.o

echo "built bcdump.exe ($n objects)"
