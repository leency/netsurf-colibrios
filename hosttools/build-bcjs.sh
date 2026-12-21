#!/bin/sh
# Build the JS bytecode dumper (bcjs.c) with mingw-w64 gcc, like qjstest.
#
# Answers "what did the compiler actually emit for this construct", which is
# the only way to tell a slow CONSTRUCT from a slow operation: `let {a} = o`
# costs twelve times `var a = o.a` in this engine, and the dump is what says
# why (a lazy-source prologue of ten opcodes around one get_field2).
#
# Usage: ./bcjs.exe snippet.js   -- prints the final bytecode of every
# function in the file. Pair it with jsops.js, which prices the constructs.
set -eu
cd "$(dirname "$0")"

Q=../quickjs-ng
# fdlibm behind the NSK_FD Math wrappers in quickjs.c (see build-qjstest.sh)
FD=$(ls "$Q"/fdlibm/*.c | grep -v e_rem_pio2)
CC=./mingw32/bin/gcc.exe

if [ ! -x "$CC" ]; then
	echo "$CC missing -- run ./fetch-mingw.sh first." >&2
	exit 1
fi

# ENABLE_DUMPS is on in quickjs.c, so JS_SetDumpFlags() is all bcjs.c needs.
$CC -O1 -g -fno-strict-aliasing -I"$Q" -o bcjs.exe \
	bcjs.c "$Q/quickjs.c" "$Q/libregexp.c" "$Q/libunicode.c" "$Q/dtoa.c" "$Q/nsk_pow.c" $FD

echo "built bcjs.exe"
