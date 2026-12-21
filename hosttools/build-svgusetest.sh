#!/bin/sh
# Build the innerHTML fragment-parsing harness for the HOST with tcc.
#
# Compiles libwapcaplet + libparserutils + libhubbub + libdom (core, events,
# html, utils and the hubbub binding) straight from source, so the HTML
# fragment parser NetSurf actually ships can be driven without booting
# ColibriOS. html5test's parsing probes are twenty innerHTML assertions; this
# runs each of them and names the ones that fail.
#
# Each library is compiled with ONLY its own src/ on the include path:
# libparserutils, libhubbub and libdom all ship a "utils/utils.h", and a shared
# -I list makes the wrong one win.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=${TCC:-./tcc/tcc.exe}
OBJ=obj-svgusetest
COMMON='-DWITHOUT_ICONV_FILTER -DNDEBUG -DSTMTEXPR=1 -D_ALIGNED= -Ishimh'

rm -rf "$OBJ"
mkdir -p "$OBJ"

# The hubbub binding's header is reached as <dom/bindings/hubbub/parser.h>;
# stage the SOURCE copies under that shape so the harness sees the tree's
# current API rather than whatever was last installed into inst/.
mkdir -p "$OBJ/inc/dom/bindings/hubbub"
cp $B/libdom/bindings/hubbub/parser.h "$OBJ/inc/dom/bindings/hubbub/"
cp $B/libdom/bindings/hubbub/errors.h "$OBJ/inc/dom/bindings/hubbub/"

# The innerHTML implementation lives in Element.bnd's prologue, which is not
# includable C. Slice it out so the harness exercises the shipped source rather
# than a copy that can drift.
BND=$B/netsurf/content/handlers/javascript/quickjs/Element.bnd
awk '/^static bool element_migrate_children/ {on=1}
     /^%};/ {on=0}
     on' "$BND" > frag_extract.inc

lines=$(wc -l < frag_extract.inc)
if [ "$lines" -lt 120 ]; then
	echo "frag_extract.inc looks wrong ($lines lines) -- markers moved?" >&2
	exit 1
fi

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
compile "-I$B/libhubbub/include -I$B/libhubbub/src \
	-I$B/libparserutils/include" \
	$B/libhubbub/src/*.c $B/libhubbub/src/*/*.c
compile "-I$B/libdom/include -I$B/libdom/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include -I$B/libhubbub/include" \
	$B/libdom/src/*/*.c
compile "-I$B/libdom/include -I$B/libdom/src -I$B/libdom/bindings/hubbub \
	-I$B/libwapcaplet/include -I$B/libparserutils/include \
	-I$B/libhubbub/include" \
	$B/libdom/bindings/hubbub/parser.c

$TCC -o svgusetest.exe $COMMON \
	-I$OBJ/inc -I$B/libdom/include -I$B/libdom/bindings/hubbub \
	-I$B/libwapcaplet/include -I$B/libhubbub/include \
	svgusetest.c "$OBJ"/*.o

echo "built svgusetest.exe ($n objects)"
