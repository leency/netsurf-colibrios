#!/bin/sh
# Build the nscss_prune_media harness (prunetest.c) for the
# HOST with tcc. Same shape as build-cptest.sh: the rewrites under test live
# in customprops.c, which drags in gradient.c and talloc.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=./tcc/tcc.exe

rm -f prunetest.exe
$TCC -o prunetest.exe -DNDEBUG -D_ALIGNED= -Ishimh \
	-I$B/netsurf -I$B/netsurf/include -I$B/netsurf/content/handlers \
	-I$B/libcss/include -I$B/libwapcaplet/include \
	prunetest.c $B/netsurf/content/handlers/css/customprops.c cssregstub.c \
	$B/netsurf/content/handlers/html/gradient.c \
	$B/netsurf/utils/talloc.c 2>&1 | grep -v 'warning:' || true
test -f prunetest.exe || { echo "prunetest.exe FAILED to build" >&2; exit 1; }
echo "built prunetest.exe"
