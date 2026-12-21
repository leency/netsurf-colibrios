#!/bin/sh
# Build the SVG paint-attribute parser harness (svgpaintparse.c) with tcc.
# Only content/handlers/css/svg_paint.c is needed -- it was split out of
# hints.c precisely so it can be checked without a DOM.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11

${TCC:-./tcc/tcc.exe} -o svgpaintparse.exe -DWITHOUT_ICONV_FILTER -Ishimh \
	-I$B/netsurf -I$B/netsurf/content/handlers \
	-I$B/libcss/include -I$B/libwapcaplet/include \
	svgpaintparse.c $B/netsurf/content/handlers/css/svg_paint.c

echo "built svgpaintparse.exe"
