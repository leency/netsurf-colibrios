#!/bin/sh
# Build the CSS counter harness (cntrtest.c) for the HOST with tcc.
#
# Compiles libwapcaplet + libparserutils + libcss from source, plus NetSurf's
# box_counters.c -- which is deliberately free of DOM and talloc so it can be
# linked into a host harness like this.
#
# Each library is compiled with ONLY its own src/ on the include path:
# libparserutils and libcss both ship a "utils/utils.h", and a shared -I list
# makes the wrong one win.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=${TCC:-./tcc/tcc.exe}
OBJ=obj-cntrtest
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

compile "-I$B/libcss/include -I$B/libwapcaplet/include \
	-I$B/netsurf/content/handlers" \
	$B/netsurf/content/handlers/html/box_counters.c

$TCC -o cntrtest.exe $COMMON \
	-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include -I$B/netsurf/content/handlers \
	cntrtest.c nsk_stub.c "$OBJ"/*.o

echo "built cntrtest.exe ($n objects)"
