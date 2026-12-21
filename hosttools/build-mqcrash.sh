#!/bin/sh
# Build hosttools/mqcrash.c with mingw gcc (no tcc: we need a real
# optimiser to compile libcss as the device does, and gcc's -fsanitize is
# unavailable on this mingw, so the harness brings its own free() poisoner).
#
# libcss, libparserutils and libwapcaplet are compiled from source with
# malloc/free redirected to the harness's poisoning versions, so a freed
# css_rule stays readable and recognisable instead of being recycled.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
# gcc finds cc1 through PATH, not through its own location: without this
# every compile exits 1 with no message at all.
PATH="/c/msys64/mingw64/bin:$PATH"
CC=gcc
OBJ=obj-mqcrash
COMMON="@mqcrash.flags"

rm -rf "$OBJ"
mkdir -p "$OBJ"

n=0
compile() {	# compile <incflags> <file>...
	inc="$1"; shift
	for f in "$@"; do
		n=$((n + 1))
		$CC -c $COMMON $inc -o "$OBJ/o$n.o" "$f"
	done
}

compile "-I$B/libwapcaplet/include -I$B/libwapcaplet/src" \
	$B/libwapcaplet/src/*.c
compile "-I$B/libparserutils/include -I$B/libparserutils/src" \
	$B/libparserutils/src/*/*.c $B/libparserutils/src/*/*/*.c
compile "-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include" \
	$(ls $B/libcss/src/*.c $B/libcss/src/*/*.c $B/libcss/src/*/*/*.c |
		grep -v css_property_parser_gen)

# The harness itself must see the REAL allocator.
$CC -O1 -g -w -DWITHOUT_ICONV_FILTER -DSTMTEXPR=1 -D_ALIGNED= -Ishimh \
	-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include \
	-o mqcrash.exe mqcrash.c nsk_stub.c "$OBJ"/*.o -lm

echo "built mqcrash.exe ($n objects)"
