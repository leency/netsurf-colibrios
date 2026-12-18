#!/bin/sh
# Build the prescan-gating harness (rwdump.c) for the HOST with tcc.
# Same set as cptest: the rewrite pipeline only, no libcss needed.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=./tcc/tcc.exe
rm -f rwdump.exe
$TCC -o rwdump.exe -DNDEBUG -D_ALIGNED= -Ishimh \
	-I$B/netsurf -I$B/netsurf/include -I$B/netsurf/content/handlers \
	-I$B/libcss/include -I$B/libwapcaplet/include \
	rwdump.c $B/netsurf/content/handlers/css/customprops.c cssregstub.c \
	$B/netsurf/content/handlers/html/gradient.c \
	$B/netsurf/utils/talloc.c 2>&1 | grep -v 'warning:' || true
test -f rwdump.exe || { echo "rwdump.exe FAILED to build" >&2; exit 1; }
echo "built rwdump.exe"
