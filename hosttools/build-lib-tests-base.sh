#!/bin/sh
# Build the upstream libparserutils and libhubbub testcases for the HOST with
# tcc, the same way build-libcss-tests.sh builds libcss's.
#
# tokeniser2/tokeniser3 are skipped: they read their cases with json-c, which
# is not in this tree.
set -eu
cd "$(dirname "$0")"
# The upstream sources as they came in, checked out on demand by
# base-tree.sh (override with NSBASE=<path>).
B=$(./base-tree.sh)
TCC=./tcc/tcc.exe
COMMON='-DWITHOUT_ICONV_FILTER -DNDEBUG -DSTMTEXPR=1 -D_ALIGNED= -Ishimh'

PU="-I$B/libparserutils/include -I$B/libparserutils/src"
WC="-I$B/libwapcaplet/include -I$B/libwapcaplet/src"
HB="-I$B/libhubbub/include -I$B/libhubbub/src"

OBJ=obj-libtests-base
rm -rf "$OBJ" lib-tests-base
mkdir -p "$OBJ" lib-tests-base

n=0
compile() {	# compile <incflags> <file>...
	inc="$1"; shift
	for f in "$@"; do
		n=$((n + 1))
		$TCC -c $COMMON $inc -o "$OBJ/o$n.o" "$f" 2>&1 |
			grep -v 'warning:' || true
	done
}

compile "$WC" $B/libwapcaplet/src/*.c
compile "$PU" $B/libparserutils/src/*/*.c $B/libparserutils/src/*/*/*.c
# entities.c and the tokeniser tests reach into src/, so the whole library
# goes in; hubbub's own entity table generator is not part of it.
compile "$HB $PU" $B/libhubbub/src/*.c $B/libhubbub/src/*/*.c

for t in aliases cscodec-8859 cscodec-ext8 cscodec-utf16 cscodec-utf8 \
	 filter inputstream; do
	$TCC -o "lib-tests-base/pu-$t.exe" $COMMON $PU -I$B/libparserutils/test \
		"$B/libparserutils/test/$t.c" "$OBJ"/*.o 2>&1 |
		grep -v 'warning:' || true
done

for t in csdetect entities parser tokeniser tree tree2 tree-buf; do
	$TCC -o "lib-tests-base/hb-$t.exe" $COMMON $HB $PU $WC \
		-I$B/libhubbub/test \
		"$B/libhubbub/test/$t.c" "$OBJ"/*.o 2>&1 |
		grep -v 'warning:' || true
done

echo "built $(ls lib-tests-base | wc -l) testcases ($n objects)"
