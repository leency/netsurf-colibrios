#!/bin/sh
# Build the style-sharing harness (sharetest.c) for the HOST with tcc.
#
# libcss is compiled with -DDEBUG_STYLE_SHARING here and nowhere else: that is
# what makes each select announce SHARED! or SELECTED, which is the whole point
# of this harness. Everything else follows build-xesel.sh -- one library at a
# time, each with only its own src/ on the include path, since libparserutils
# and libcss both ship a "utils/utils.h".
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=${TCC:-./tcc/tcc.exe}
OBJ=obj-sharetest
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
compile "-DDEBUG_STYLE_SHARING \
	-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include" \
	$(ls $B/libcss/src/*.c $B/libcss/src/*/*.c $B/libcss/src/*/*/*.c |
		grep -v css_property_parser_gen)

$TCC -o sharetest.exe $COMMON \
	-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include \
	sharetest.c nsk_stub.c "$OBJ"/*.o

echo "built sharetest.exe ($n objects)"
