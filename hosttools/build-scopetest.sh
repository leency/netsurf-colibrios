#!/bin/sh
# Build the shadow-tree stylesheet scoping harness (scopetest.c) for the HOST.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=${TCC:-./tcc/tcc.exe}
# Remove first: a swallowed build failure would otherwise leave a STALE
# scopetest.exe running and reporting "ok".
rm -f scopetest.exe
$TCC -o scopetest.exe -DNDEBUG -D_ALIGNED= -Ishimh \
	-I$B/netsurf -I$B/netsurf/include -I$B/netsurf/content/handlers \
	-I$B/libcss/include -I$B/libwapcaplet/include \
	scopetest.c $B/netsurf/content/handlers/css/customprops.c cssregstub.c \
	$B/netsurf/content/handlers/html/gradient.c \
	$B/netsurf/utils/talloc.c 2>&1 | grep -v 'warning:' || true
test -f scopetest.exe || { echo "scopetest.exe FAILED to build" >&2; exit 1; }
echo "built scopetest.exe"
