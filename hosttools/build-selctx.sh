#!/bin/sh
# Build the libcss `:has()` harness (hasperf.c) for the HOST with tcc.
# Compiles libwapcaplet + libparserutils + libcss straight from source -- no
# cross toolchain, no install prefix -- so `:has()` matching can be checked
# without booting ColibriOS.
#
# Each library is compiled with ONLY its own src/ on the include path:
# libparserutils and libcss both ship a "utils/utils.h", and a shared -I list
# makes the wrong one win.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC="./mingw32/bin/gcc.exe -O2 -include string.h -Wno-implicit-function-declaration -Wno-int-conversion -Wno-incompatible-pointer-types"
OBJ=obj-selctx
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

$TCC -o selctxbench.exe $COMMON \
	-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include \
	selctxbench.c nsk_stub.c "$OBJ"/*.o

echo "built selctxbench.exe ($n objects)"
