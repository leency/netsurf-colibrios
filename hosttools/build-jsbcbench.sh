#!/bin/sh
# Build the bytecode-cache benchmark (jsbcbench.c) with mingw-w64 gcc.
# -O2 here, unlike qjstest: this one is a measurement, not a debugging aid,
# and must match how QuickJS is built for the target (build-quickjs.sh).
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

$CC -O2 -fno-strict-aliasing -I"$Q" -o jsbcbench.exe \
	jsbcbench.c host_stubs.c "$Q/quickjs.c" "$Q/libregexp.c" "$Q/libunicode.c" \
	"$Q/dtoa.c" "$Q/nsk_pow.c" $FD

echo "built jsbcbench.exe"
