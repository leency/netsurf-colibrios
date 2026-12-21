#!/bin/sh
# Build the libsvgtiny functional-colour harness (svgcolortest.c) with tcc.
# Only svgtiny_colourfn.c is needed; the rest of the library wants a DOM.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11

${TCC:-./tcc/tcc.exe} -o svgcolortest.exe -I$B/libsvgtiny/src \
	svgcolortest.c $B/libsvgtiny/src/svgtiny_colourfn.c

echo "built svgcolortest.exe"
