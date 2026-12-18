#!/bin/sh
# Build the wasm3 cost bench (host, mingw-w64). No QuickJS: this measures
# the interpreter alone. -O2 to match how wasm3 is built for the target,
# since the point is the numbers.
set -eu
cd "$(dirname "$0")"

W=../wasm3/source
CC=./mingw32/bin/gcc.exe

if [ ! -x "$CC" ]; then
	echo "$CC missing -- run ./fetch-mingw.sh first." >&2
	exit 1
fi

$CC -O2 -fno-strict-aliasing -I"$W" -Dd_m3HasWASI=0 -o wasmbench.exe \
	wasmbench.c \
	"$W/m3_bind.c" "$W/m3_code.c" "$W/m3_compile.c" "$W/m3_core.c" \
	"$W/m3_emit.c" "$W/m3_env.c" "$W/m3_exec.c" "$W/m3_function.c" \
	"$W/m3_info.c" "$W/m3_module.c" "$W/m3_parse.c"

echo "built wasmbench.exe"
