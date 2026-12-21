#!/bin/sh
# Build the Selectors 4 -> 3 selector-rewrite check (seltest.c) for the HOST.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=${TCC:-./tcc/tcc.exe}
rm -f seltest.exe
$TCC -o seltest.exe -DNDEBUG -D_ALIGNED= -Ishimh \
	-I$B/netsurf -I$B/netsurf/include -I$B/netsurf/content/handlers \
	-I$B/libcss/include -I$B/libwapcaplet/include \
	seltest.c $B/netsurf/content/handlers/css/customprops.c cssregstub.c \
	$B/netsurf/content/handlers/html/gradient.c \
	$B/netsurf/utils/talloc.c 2>&1 | grep -v 'warning:' || true
test -f seltest.exe || { echo "seltest.exe FAILED to build" >&2; exit 1; }
echo "built seltest.exe"
