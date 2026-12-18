#!/bin/sh
# Build the malloc_usable_size probe (usztest.c). See build-qjstest.sh for why
# mingw-w64 gcc and not tcc.
set -eu
cd "$(dirname "$0")"

Q=../quickjs-ng
# fdlibm behind the NSK_FD Math wrappers in quickjs.c (e_rem_pio2.c is
# #included by s_sin/s_cos/s_tan)
FD=$(ls "$Q"/fdlibm/*.c | grep -v e_rem_pio2)
CC=./mingw32/bin/gcc.exe

if [ ! -x "$CC" ]; then
	echo "$CC missing -- run ./fetch-mingw.sh first." >&2
	exit 1
fi

$CC -O2 -g -fno-strict-aliasing -I"$Q" -o usztest.exe \
	usztest.c host_stubs.c "$Q/quickjs.c" "$Q/libregexp.c" "$Q/libunicode.c" \
	"$Q/dtoa.c" "$Q/nsk_pow.c" $FD

echo "built usztest.exe"
