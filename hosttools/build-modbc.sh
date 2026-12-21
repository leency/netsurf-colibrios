#!/bin/sh
# ES-module bytecode round-trip harness (modbc.c) against quickjs-ng.
# mingw gcc, not tcc, for the same reason as build-qjstest.sh.
set -eu
cd "$(dirname "$0")"
Q=../quickjs-ng
# fdlibm behind the NSK_FD Math wrappers in quickjs.c (see build-qjstest.sh)
FD=$(ls "$Q"/fdlibm/*.c | grep -v e_rem_pio2)
CC=${HOSTCC:-./mingw32/bin/gcc.exe}
$CC -O1 -g -fno-strict-aliasing -I"$Q" -o modbc.exe \
	modbc.c "$Q/quickjs.c" "$Q/libregexp.c" "$Q/libunicode.c" "$Q/dtoa.c" "$Q/nsk_pow.c" $FD -lm
echo "built modbc.exe"
