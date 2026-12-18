#!/bin/sh
# Build and run hosttools/nafmsg.c -- the "not a function" message harness.
#
# Runs the VENDORED quickjs-ng sources on the host, so the two local
# error-path patches (js_name_not_a_function / JS_ThrowTypeErrorNotAFunction)
# are tested without a device round trip. tcc miscompiles QuickJS, so this
# needs a real gcc; NS_HOST_CC if it is present, msys64's otherwise.
set -eu
cd "$(dirname "$0")/.."
. ./env.sh
# env.sh puts the ColibriOS newlib headers on CPATH for the cross build; on the
# host they collide with mingw's own (select(), _msize, __STRINGIFY) and the
# compile dies. This harness is a host build only.
unset CPATH

CC="${NAFMSG_CC:-}"
if [ -z "$CC" ]; then
	for c in "$NS_HOST_CC" /c/msys64/mingw64/bin/gcc.exe \
	         /c/msys64/ucrt64/bin/gcc.exe; do
		if [ -x "$c" ]; then CC="$c"; break; fi
	done
fi
if [ -z "$CC" ]; then
	echo "no host gcc found; set NAFMSG_CC" >&2
	exit 1
fi

Q="$NS_ROOT/quickjs-ng"
OUT="$NS_ROOT/hosttools/nafmsg.exe"

echo "  CC  $CC"
"$CC" -O1 -g -fno-strict-aliasing -D_GNU_SOURCE -I"$Q" \
	-o "$OUT" "$NS_ROOT/hosttools/nafmsg.c" \
	"$NS_ROOT/hosttools/host_stubs.c" \
	"$Q/quickjs.c" "$Q/libregexp.c" "$Q/libunicode.c" "$Q/dtoa.c" \
	-lm -lpthread

"$OUT"
