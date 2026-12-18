#!/bin/sh
# Build the prescan-gating harness (scantest.c) for the HOST with tcc.
# Same set as cptest: the rewrite pipeline only, no libcss needed.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=./tcc/tcc.exe
rm -f scantest.exe
$TCC -o scantest.exe -DNDEBUG -D_ALIGNED= -Ishimh \
	-I$B/netsurf -I$B/netsurf/include -I$B/netsurf/content/handlers \
	-I$B/libcss/include -I$B/libwapcaplet/include \
	scantest.c $B/netsurf/content/handlers/css/customprops.c cssregstub.c \
	$B/netsurf/content/handlers/html/gradient.c \
	$B/netsurf/utils/talloc.c 2>&1 | grep -v 'warning:' || true
test -f scantest.exe || { echo "scantest.exe FAILED to build" >&2; exit 1; }
echo "built scantest.exe"
