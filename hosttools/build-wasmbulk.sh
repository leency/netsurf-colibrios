#!/bin/sh
# Build and run the wasm3 bulk-memory harness (wasmbulk.c) for the HOST with
# tcc. No cross toolchain, no VM: it parses, compiles and RUNS google maps'
# feature-probe module plus a second module that proves memory.init actually
# copies and data.drop actually drops.
set -eu
cd "$(dirname "$0")"

TCC=${TCC:-./tcc/tcc.exe}
W=../wasm3/source
WORK=obj-wasmbulk

rm -rf "$WORK"
mkdir -p "$WORK"

# wasm3 leans on computed goto by default; tcc has it, but the tail-call
# interpreter needs the plain switch loop, so ask for the portable build.
$TCC -o "$WORK/wasmbulk.exe" \
	-I"$W" -Iwasmbulk-shim \
	-DM3_COMPILER_HAS_COMPUTED_GOTO=0 \
	-DM3_LITTLE_ENDIAN \
	-D__BYTE_ORDER__=1234 -D__ORDER_LITTLE_ENDIAN__=1234 \
	-D__SIZEOF_POINTER__=8 \
	-Dd_m3HasFloat=0 \
	wasmbulk.c wasmbulk-shim/wasmbulk_shim.c \
	"$W"/m3_bind.c "$W"/m3_code.c "$W"/m3_compile.c "$W"/m3_core.c \
	"$W"/m3_emit.c "$W"/m3_env.c "$W"/m3_exec.c "$W"/m3_function.c \
	"$W"/m3_info.c "$W"/m3_module.c "$W"/m3_optimize.c "$W"/m3_parse.c

"$WORK/wasmbulk.exe"
