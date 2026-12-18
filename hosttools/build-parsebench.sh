#!/bin/sh
# Build the libdom harness (domtest.c) for the HOST with tcc.
#
# libdom is the most heavily modified library in this port -- live
# collections, the event path, the form-control dirty flags, the namespace
# helpers -- and it had no test of any kind. The upstream DOM TS is not
# reachable here: transform.pl needs XML::Parser::PerlSAX, XML::XPath and
# Switch from CPAN, and half of it loads documents through the libxml2
# binding. This builds the HTML side only -- libdom plus its hubbub binding,
# which needs no libxml2 -- so a document can be parsed from a string in
# memory and the DOM walked from C.
#
# Each library is compiled with ONLY its own src/ on the include path:
# several of them ship a "utils/utils.h" and a shared -I list makes the
# wrong one win.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC="./mingw32/bin/gcc.exe -O2"
OBJ=obj-parsebench
COMMON='-include string.h -Wno-implicit-function-declaration -Wno-int-conversion -Wno-incompatible-pointer-types -DWITHOUT_ICONV_FILTER -DNDEBUG -DSTMTEXPR=1 -D_ALIGNED= -Ishimh'

WC="-I$B/libwapcaplet/include -I$B/libwapcaplet/src"
PU="-I$B/libparserutils/include -I$B/libparserutils/src"
HB="-I$B/libhubbub/include -I$B/libhubbub/src"
DOM="-I$B/libdom/include -I$B/libdom/src -I$B/libdom/binding"

[ -n "${KEEP:-}" ] || rm -rf "$OBJ"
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

compile "$WC" $B/libwapcaplet/src/*.c
compile "$PU" $B/libparserutils/src/*/*.c $B/libparserutils/src/*/*/*.c
compile "$HB $PU" $B/libhubbub/src/*.c $B/libhubbub/src/*/*.c
compile "$DOM $WC $HB $PU" \
	$B/libdom/src/*/*.c $B/libdom/bindings/hubbub/*.c

$TCC -o parsebench.exe $COMMON \
	$DOM $WC $HB $PU -I$B/libdom/bindings/hubbub \
	parsebench.c "$OBJ"/*.o -lwinmm 2>&1 | grep -v 'warning:' || true

test -f parsebench.exe || { echo "parsebench.exe FAILED to build" >&2; exit 1; }
echo "built parsebench.exe ($n objects)"
