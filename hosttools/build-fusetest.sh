#!/bin/sh
# Build the fused-vs-sequential rewrite check (fusetest.c) for the HOST.
# Same objects as cptest: customprops + gradient + talloc, no libcss needed.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=./tcc/tcc.exe
rm -f fusetest.exe
$TCC -o fusetest.exe -DNDEBUG -D_ALIGNED= -Ishimh \
	-I$B/netsurf -I$B/netsurf/include -I$B/netsurf/content/handlers \
	-I$B/libcss/include -I$B/libwapcaplet/include \
	fusetest.c $B/netsurf/content/handlers/css/customprops.c cssregstub.c \
	$B/netsurf/content/handlers/html/gradient.c \
	$B/netsurf/utils/talloc.c 2>&1 | grep -v 'warning:' || true
test -f fusetest.exe || { echo "fusetest.exe FAILED to build" >&2; exit 1; }
echo "built fusetest.exe"
