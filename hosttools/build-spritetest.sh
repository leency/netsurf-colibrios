#!/bin/sh
# Build the SVG sprite extraction harness (spritetest.c) for the HOST with tcc.
# svg_sprite.c deliberately depends on nothing but libc, so this needs no
# NetSurf headers beyond the one it exports.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11/netsurf

${TCC:-./tcc/tcc.exe} -o spritetest.exe -Ishimh -I"$B/content/handlers" \
	spritetest.c "$B/content/handlers/image/svg_sprite.c"

echo "built spritetest.exe"
