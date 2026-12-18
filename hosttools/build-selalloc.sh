#!/bin/sh
# Build the libcss selection ALLOCATION profiler (selalloc.c) for the HOST.
#
# Same shape as build-hasperf.sh, with one difference that is the whole point:
# every library object and the harness itself are compiled with
# `-include salloc.h`, which rewrites malloc/calloc/realloc/free into the
# callsite-attributing shim. salloc.c is the one file built WITHOUT it -- it
# needs the real functions -- and the harness must be built WITH it, because
# node_classes() hands libcss a buffer libcss then frees.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=./tcc/tcc.exe
OBJ=obj-selalloc
COMMON='-DWITHOUT_ICONV_FILTER -DNDEBUG -DSTMTEXPR=1 -D_ALIGNED= -Ishimh'
SHIM="-include salloc.h -I."

rm -rf "$OBJ"
mkdir -p "$OBJ"

n=0
compile() {	# compile <incflags> <file>...
	inc="$1"; shift
	for f in "$@"; do
		n=$((n + 1))
		$TCC -c $COMMON $SHIM $inc -o "$OBJ/o$n.o" "$f" 2>&1 |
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

# The shim itself: real malloc, so no -include.
$TCC -c $COMMON -I. -o "$OBJ/salloc.o" salloc.c 2>&1 |
	grep -v 'warning:' || true

$TCC -o selalloc.exe $COMMON $SHIM \
	-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include \
	selalloc.c nsk_stub.c "$OBJ"/*.o

echo "built selalloc.exe ($n objects)"
