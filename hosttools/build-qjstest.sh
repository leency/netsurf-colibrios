#!/bin/sh
# Build the QuickJS host harness (qjstest.c) with mingw-w64 gcc.
#
# tcc is deliberately NOT used here: it miscompiles QuickJS's JSValue union tag
# (String(42) -> "[unsupported type]", JSON.stringify({a:42}) -> "{}"), which
# makes it useless for the very layer we are about to write. Run
# ./fetch-mingw.sh first if mingw32/ is missing.
#
# QuickJS core is just four files; on the host we take its native Windows path,
# so none of the ColibriOS workarounds in build-ns.sh apply here.
set -eu
cd "$(dirname "$0")"

Q=../quickjs-ng
# fdlibm behind the NSK_FD Math wrappers in quickjs.c (e_rem_pio2.c is
# #included by s_sin/s_cos/s_tan)
FD=$(ls "$Q"/fdlibm/*.c | grep -v e_rem_pio2)
CC=${HOSTCC:-./mingw32/bin/gcc.exe}

if ! $CC --version >/dev/null 2>&1; then
	echo "$CC missing -- run ./fetch-mingw.sh first." >&2
	exit 1
fi

# -O1 not -O2: the harness exists to be stepped through in gdb, and QuickJS's
# interpreter loop is unreadable at -O2. -g keeps that usable.
$CC -O1 -g -fno-strict-aliasing -I"$Q" -o qjstest.exe \
	qjstest.c "$Q/quickjs.c" "$Q/libregexp.c" "$Q/libunicode.c" "$Q/dtoa.c" "$Q/nsk_pow.c" $FD -lm

echo "built qjstest.exe"
./qjstest.exe -c /dev/null >/dev/null 2>&1 || true
