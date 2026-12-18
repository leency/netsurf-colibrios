#!/bin/sh
# Build wasm3 (interpreter core only) for ColibriOS into inst/lib/libwasm3.a.
#
# Same story as build-quickjs.sh: kos32-gcc pretends to be mingw32, so the
# Windows detection in wasm3_defs.h must be suppressed or it reaches for
# Windows headers newlib does not have. d_m3HasWASI stays off -- imports come
# from JS through the WebAssembly API (js_wasm.c), never from a WASI shim.
#
# Only the m3_* core is compiled; the m3_api_* files are WASI/libc host
# bindings we do not want.
set -eu
cd "$(dirname "$0")"
. ./env.sh

W="$NS_ROOT/wasm3/source"
OBJ="$W/obj-kos32"

if [ ! -f "$W/m3_core.c" ]; then
	echo "wasm3 sources missing at $W" >&2
	exit 1
fi

NOWIN='-U_WIN32 -U__WIN32 -U__WIN32__ -UWIN32 -U__MINGW32__'
# -O2 like QuickJS: this is an interpreter dispatch loop; size-optimising it
# costs runtime. -fno-strict-aliasing because wasm3 type-puns its value slots.
# -DM3_NO_WEAK: PE-COFF ld does not resolve weak archive members (m3_Yield).
CFLAGS="-O2 -fno-strict-aliasing -fno-asynchronous-unwind-tables \
	-fno-unwind-tables -DNDEBUG -Dd_m3HasWASI=0 -DM3_NO_WEAK $NOWIN -I$W"

rm -rf "$OBJ"
mkdir -p "$OBJ"

for f in m3_bind m3_code m3_compile m3_core m3_emit m3_env m3_exec \
	 m3_function m3_info m3_module m3_parse; do
	echo "  CC  $f.c"
	$NS_CC -c $CFLAGS -o "$OBJ/$f.o" "$W/$f.c"
done

mkdir -p "$INST/lib" "$INST/include/wasm3"
rm -f "$INST/lib/libwasm3.a"
$NS_AR rcs "$INST/lib/libwasm3.a" "$OBJ"/*.o
cp "$W"/*.h "$INST/include/wasm3/"

echo "built $INST/lib/libwasm3.a"
