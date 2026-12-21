#!/bin/sh
# Build the libsvgtiny preserveAspectRatio harness (svgpartest.c) with tcc.
# Only svgtiny_par.c is needed; the rest of the library wants a DOM.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11

${TCC:-./tcc/tcc.exe} -o svgpartest.exe \
	-I$B/libsvgtiny/src -I$B/libsvgtiny/include \
	svgpartest.c $B/libsvgtiny/src/svgtiny_par.c

echo "built svgpartest.exe"
