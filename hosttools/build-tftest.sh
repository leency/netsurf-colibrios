#!/bin/sh
# Build the transform-carrier harness (tftest.c) for the HOST with tcc.
# customprops.c has no dependencies beyond libc and its own header, so it
# compiles on its own -- no libcss, no cross toolchain.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11/netsurf
TCC=./tcc/tcc.exe

$TCC -o tftest.exe -DNDEBUG -Ishimh -I"$B" \
	tftest.c "$B"/content/handlers/css/customprops.c 2>&1 |
	grep -v 'warning:' || true

echo "built tftest.exe"
