#!/bin/sh
# Build the bytecode-cache benchmark (jsbcbench.c) with mingw-w64 gcc.
# -O2 here, unlike qjstest: this one is a measurement, not a debugging aid,
# and must match how QuickJS is built for the target (build-quickjs.sh).
set -eu
cd "$(dirname "$0")"

Q=../quickjs-ng
CC=./mingw32/bin/gcc.exe

if [ ! -x "$CC" ]; then
	echo "$CC missing -- run ./fetch-mingw.sh first." >&2
	exit 1
fi

$CC -O2 -fno-strict-aliasing -I"$Q" -o jsbcbench.exe \
	jsbcbench.c "$Q/quickjs.c" "$Q/libregexp.c" "$Q/libunicode.c" \
	"$Q/dtoa.c"

echo "built jsbcbench.exe"
