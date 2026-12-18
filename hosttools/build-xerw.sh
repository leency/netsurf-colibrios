#!/bin/sh
# Build the prescan-gating harness (xerw.c) for the HOST with tcc.
# Same set as cptest: the rewrite pipeline only, no libcss needed.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=./tcc/tcc.exe
rm -f xerw.exe
$TCC -o xerw.exe -DNDEBUG -D_ALIGNED= -Ishimh \
	-I$B/netsurf -I$B/netsurf/include -I$B/netsurf/content/handlers \
	-I$B/libcss/include -I$B/libwapcaplet/include \
	xerw.c $B/netsurf/content/handlers/css/customprops.c \
	$B/netsurf/content/handlers/html/gradient.c \
	$B/netsurf/utils/talloc.c cssregstub.c 2>&1 | grep -v 'warning:' || true
test -f xerw.exe || { echo "xerw.exe FAILED to build" >&2; exit 1; }
echo "built xerw.exe"
