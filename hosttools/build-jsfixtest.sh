#!/bin/sh
# Build and run the tests for the known-idiom script rewrites (nsk_jsfix.c).
#
# The matcher is pure text in, text out, so it is tested on the host; the
# rewritten JavaScript it produces is then run under qjstest.exe (the host
# build of the port's QuickJS), because the only proof that a rewrite is
# equivalent is the engine producing the same buffers from it.
#
# Usage: ./build-jsfixtest.sh [bundle.js [expected-count [rewritten-out.js]]]
#   With a bundle path, also reports how many rewrites apply to it.
set -eu
cd "$(dirname "$0")"

CC=${HOSTCC:-./mingw32/bin/gcc.exe}
H=../netsurf-all-3.11/netsurf/content/handlers

if ! $CC --version >/dev/null 2>&1; then
	echo "$CC missing -- run ./fetch-mingw.sh first." >&2
	exit 1
fi

$CC -O1 -g -Wall -Wextra -Wno-unused-parameter -I"$H" \
	-o jsfixtest.exe jsfixtest.c "$H/javascript/quickjs/nsk_jsfix.c"

echo "built jsfixtest.exe"
./jsfixtest.exe

if [ ! -x ./qjstest.exe ]; then
	echo "qjstest.exe missing -- run ./build-qjstest.sh to check the JS half." >&2
	exit 1
fi
./qjstest.exe jsfix-check.js | grep -q "JSFIX-CHECK OK" || {
	echo "jsfix-check.js FAILED under qjstest:" >&2
	./qjstest.exe jsfix-check.js >&2 || true
	exit 1
}
./qjstest.exe jsfix-check.js

if [ $# -ge 1 ]; then
	./jsfixtest.exe "$@"
fi
