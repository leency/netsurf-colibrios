#!/bin/sh
# Build and run hosttools/nafmsg.c -- the "not a function" message harness.
#
# Runs the VENDORED quickjs-ng sources on the host, so the two local
# error-path patches (js_name_not_a_function / JS_ThrowTypeErrorNotAFunction)
# are tested without a device round trip. tcc miscompiles QuickJS, so this
# needs a real gcc: mingw32's (./fetch-mingw.sh), or NAFMSG_CC / HOSTCC.
set -eu
cd "$(dirname "$0")"
# A shell that sourced ../env.sh has the ColibriOS newlib headers on CPATH; on
# the host they collide with mingw's own (select(), _msize, __STRINGIFY) and
# the compile dies. This harness is a host build only.
unset CPATH

CC=${NAFMSG_CC:-${HOSTCC:-./mingw32/bin/gcc.exe}}
if ! $CC --version >/dev/null 2>&1; then
	echo "$CC missing -- run ./fetch-mingw.sh first." >&2
	exit 1
fi

Q=../quickjs-ng
# fdlibm behind the NSK_FD Math wrappers in quickjs.c (see build-qjstest.sh)
FD=$(ls "$Q"/fdlibm/*.c | grep -v e_rem_pio2)

echo "  CC  $CC"
$CC -O1 -g -fno-strict-aliasing -D_GNU_SOURCE -I"$Q" \
	-o nafmsg.exe nafmsg.c host_stubs.c \
	"$Q/quickjs.c" "$Q/libregexp.c" "$Q/libunicode.c" "$Q/dtoa.c" "$Q/nsk_pow.c" $FD \
	-lm -lpthread

./nafmsg.exe
