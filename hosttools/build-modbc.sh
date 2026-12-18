#!/bin/sh
# ES-module bytecode round-trip harness (modbc.c) against quickjs-ng.
# mingw gcc, not tcc, for the same reason as build-qjstest.sh.
set -eu
cd "$(dirname "$0")"
Q=../quickjs-ng
CC=./mingw32/bin/gcc.exe
$CC -O1 -g -fno-strict-aliasing -I"$Q" -o modbc.exe \
	modbc.c "$Q/quickjs.c" "$Q/libregexp.c" "$Q/libunicode.c" "$Q/dtoa.c"
echo "built modbc.exe"
