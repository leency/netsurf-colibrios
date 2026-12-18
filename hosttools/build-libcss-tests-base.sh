#!/bin/sh
# Build the upstream libcss test suite (test/*.c) for the HOST with tcc.
#
# Same recipe as build-csstest.sh -- libwapcaplet + libparserutils + libcss
# straight from source, each with only its own src/ on the include path --
# but it links the stock testcases instead of our own harness, so the data
# files under libcss/test/data drive them. Run them with run-libcss-tests.sh.
set -eu
cd "$(dirname "$0")"
# The upstream sources as they came in, checked out on demand by
# base-tree.sh (override with NSBASE=<path>).
B=$(./base-tree.sh)
T=$B/libcss/test
TCC=./tcc/tcc.exe
OBJ=obj-libcsstests-base
COMMON='-DWITHOUT_ICONV_FILTER -DNDEBUG -DSTMTEXPR=1 -D_ALIGNED= -Ishimh'
OUTDIR=libcss-tests-base

rm -rf "$OBJ" "$OUTDIR"
mkdir -p "$OBJ" "$OUTDIR"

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
compile "-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include" \
	$(ls $B/libcss/src/*.c $B/libcss/src/*/*.c $B/libcss/src/*/*/*.c |
		grep -v css_property_parser_gen)

for t in csdetect lex-auto number parse-auto parse2-auto select; do
	$TCC -o "$OUTDIR/$t.exe" $COMMON \
		-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
		-I$B/libparserutils/include -I$T \
		"$T/$t.c" nsk_stub.c "$OBJ"/*.o 2>&1 | grep -v 'warning:' || true
done

echo "built $(ls "$OUTDIR" | wc -l) libcss testcases ($n objects)"
