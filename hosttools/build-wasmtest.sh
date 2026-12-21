#!/bin/sh
# Build the WebAssembly-binding host harness: QuickJS + wasm3 + js_wasm.c +
# wasmtest.c, all with mingw-w64 gcc (tcc miscompiles QuickJS -- see
# build-qjstest.sh). Run ./fetch-mingw.sh first if mingw32/ is missing.
set -eu
cd "$(dirname "$0")"

Q=../quickjs-ng
# fdlibm behind the NSK_FD Math wrappers in quickjs.c (e_rem_pio2.c is
# #included by s_sin/s_cos/s_tan)
FD=$(ls "$Q"/fdlibm/*.c | grep -v e_rem_pio2)
W=../wasm3/source
J=../netsurf-all-3.11/netsurf/content/handlers/javascript/quickjs
CC=${HOSTCC:-./mingw32/bin/gcc.exe}

if ! $CC --version >/dev/null 2>&1; then
	echo "$CC missing -- run ./fetch-mingw.sh first." >&2
	exit 1
fi

$CC -O1 -g -fno-strict-aliasing -I"$Q" -I"$W" -I"$J" \
	-I../netsurf-all-3.11/netsurf/frontends -Dd_m3HasWASI=0 \
	-o wasmtest.exe \
	wasmtest.c nsk_stub.c "$J/js_wasm.c" \
	"$Q/quickjs.c" "$Q/libregexp.c" "$Q/libunicode.c" "$Q/dtoa.c" "$Q/nsk_pow.c" $FD \
	"$W/m3_bind.c" "$W/m3_code.c" "$W/m3_compile.c" "$W/m3_core.c" \
	"$W/m3_emit.c" "$W/m3_env.c" "$W/m3_exec.c" "$W/m3_function.c" \
	"$W/m3_info.c" "$W/m3_module.c" "$W/m3_parse.c" -lm

echo "built wasmtest.exe"
