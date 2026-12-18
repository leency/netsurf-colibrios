#!/bin/sh
# Build wasmscan.exe: parse + compile a .wasm with wasm3 on the host and
# print the DETAILED error, which the browser log never carries.
# Run ./fetch-mingw.sh first if mingw32/ is missing.
set -eu
cd "$(dirname "$0")"

W=../wasm3/source
CC=./mingw32/bin/gcc.exe

if [ ! -x "$CC" ]; then
	echo "$CC missing -- run ./fetch-mingw.sh first." >&2
	exit 1
fi

$CC -O1 -g -fno-strict-aliasing -I"$W" -Dd_m3HasWASI=0 \
	-o wasmscan.exe \
	wasmscan.c \
	"$W/m3_bind.c" "$W/m3_code.c" "$W/m3_compile.c" "$W/m3_core.c" \
	"$W/m3_emit.c" "$W/m3_env.c" "$W/m3_exec.c" "$W/m3_function.c" \
	"$W/m3_info.c" "$W/m3_module.c" "$W/m3_parse.c"

echo "built wasmscan.exe"
