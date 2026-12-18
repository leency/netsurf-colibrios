#!/bin/sh
# gcc -O2 -g build of libcss + parseprof.c, for gprof'ing the parser.
# Same per-library include isolation as build-rulecount.sh.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
GCC=./mingw32/bin/gcc.exe
OBJ=obj-ppnog
COMMON="-O2 -g -DWITHOUT_ICONV_FILTER -DNDEBUG -DSTMTEXPR=1 -D_ALIGNED= -Ishimh -Wno-implicit-function-declaration"

rm -rf "$OBJ"
mkdir -p "$OBJ"

n=0
compile() {
	inc="$1"; shift
	for f in "$@"; do
		n=$((n + 1))
		$GCC -c $COMMON $inc -o "$OBJ/o$n.o" "$f" 2>&1 |
			grep -v 'warning' || true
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

$GCC $COMMON -o sampparse.exe \
	-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include \
	parseprof_body.c sampprof.c "$OBJ"/*.o
echo "built parseprof.exe ($n objects)"
