#!/bin/sh
# Build the text-shadow-over-transparent-text check (tshadowtest.c) for the
# HOST. Same objects as cptest: customprops + gradient + talloc, no libcss.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=${TCC:-./tcc/tcc.exe}
rm -f tshadowtest.exe
$TCC -o tshadowtest.exe -DNDEBUG -D_ALIGNED= -Ishimh \
	-I$B/netsurf -I$B/netsurf/include -I$B/netsurf/content/handlers \
	-I$B/libcss/include -I$B/libwapcaplet/include \
	tshadowtest.c $B/netsurf/content/handlers/css/customprops.c \
	cssregstub.c \
	$B/netsurf/content/handlers/html/gradient.c \
	$B/netsurf/utils/talloc.c 2>&1 | grep -v 'warning:' || true
test -f tshadowtest.exe || { echo "tshadowtest.exe FAILED to build" >&2; exit 1; }
echo "built tshadowtest.exe"
