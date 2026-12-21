#!/bin/sh
# Build the incremental-vs-full custom-property scan harness (cpincr.c).
# Same set as cptest: the rewrite pipeline only, no libcss needed.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=${TCC:-./tcc/tcc.exe}
rm -f cpincr.exe
$TCC -o cpincr.exe -DNDEBUG -D_ALIGNED= -Ishimh \
	-I$B/netsurf -I$B/netsurf/include -I$B/netsurf/content/handlers \
	-I$B/libcss/include -I$B/libwapcaplet/include \
	cpincr.c $B/netsurf/content/handlers/css/customprops.c cssregstub.c \
	$B/netsurf/content/handlers/html/gradient.c \
	$B/netsurf/utils/talloc.c 2>&1 | grep -v 'warning:' || true
test -f cpincr.exe || { echo "cpincr.exe FAILED to build" >&2; exit 1; }
echo "built cpincr.exe"
