#!/bin/sh
# Build and run the unit tests for the ES module import scanner.
#
# The scanner is the one piece of the module path that is guesswork by nature:
# it reads JS with a lexer rather than a parser, and every case it gets wrong
# is either a module that silently fails to link or a fetch for a URL that was
# never imported.  It is also pure -- source in, specifiers out, no browser
# state -- so it is worth testing on the host where a failure is a diff rather
# than a screenshot from an emulator.
#
# module.c is not compiled here: it pulls in hlcache, nsurl and the content
# machinery.  Instead the scanner half is extracted from it verbatim, cut at
# the divider that separates it from the fetching half, so the test can never
# drift from the code that ships.
set -eu
cd "$(dirname "$0")"

SRC=../netsurf-all-3.11/netsurf/content/handlers/html/module.c
CC=${HOSTCC:-./mingw32/bin/gcc.exe}

if ! $CC --version >/dev/null 2>&1; then
	echo "$CC missing -- run ./fetch-mingw.sh first." >&2
	exit 1
fi

mkdir -p obj-modscantest

# Everything above the divider, minus the NetSurf includes it does not need.
awk '/^\/\* ----+ \*\/$/{exit} {print}' "$SRC" |
	grep -v '^#include "[a-z0-9_]*/' \
	> obj-modscantest/scan.inc

if ! grep -q module_scan_imports obj-modscantest/scan.inc; then
	echo "extraction produced no scanner -- has module.c been restructured?" >&2
	exit 1
fi

# Opt-in rather than default: the mingw build in hosttools/ ships no libasan,
# so asking for it unconditionally fails the link on the toolchain we have.
SAN=""
if [ "${ASAN:-0}" = "1" ]; then
	SAN="-fsanitize=address -fno-omit-frame-pointer"
fi

$CC -O1 -g $SAN -Wall -Wextra -Wno-unused-parameter \
	-I obj-modscantest -o modscantest.exe modscantest.c

echo "built modscantest.exe"
./modscantest.exe
