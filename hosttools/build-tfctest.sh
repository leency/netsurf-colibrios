#!/bin/sh
# Build the -webkit-text-fill-color rewrite harness (tfctest.c) for the HOST.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=${TCC:-./tcc/tcc.exe}
# gradient.c includes "html/gradient.h" and pulls in talloc: without the
# handlers dir on the include path the build failed, and because the failure
# was swallowed the harness silently kept running a STALE tfctest.exe.
rm -f tfctest.exe
$TCC -o tfctest.exe -DNDEBUG -D_ALIGNED= -Ishimh \
	-I$B/netsurf -I$B/netsurf/include -I$B/netsurf/content/handlers \
	-I$B/libcss/include -I$B/libwapcaplet/include \
	tfctest.c $B/netsurf/content/handlers/css/customprops.c cssregstub.c \
	$B/netsurf/content/handlers/html/gradient.c \
	$B/netsurf/utils/talloc.c 2>&1 | grep -v 'warning:' || true
test -f tfctest.exe || { echo "tfctest.exe FAILED to build" >&2; exit 1; }
echo "built tfctest.exe"
