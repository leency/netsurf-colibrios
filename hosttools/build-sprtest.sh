#!/bin/sh
# Build the sprite-symbol extraction harness (sprtest.c) for the HOST with tcc.
# svg_sprite.c has no NetSurf dependencies at all, so it compiles on its own.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
${TCC:-./tcc/tcc.exe} -o sprtest.exe -I"$B/netsurf/content/handlers" -Ishimh \
	sprtest.c "$B/netsurf/content/handlers/image/svg_sprite.c"
echo "built sprtest.exe"
