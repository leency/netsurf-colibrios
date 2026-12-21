#!/bin/sh
# Build the visually-hidden rewrite harness (srtest.c) for the HOST with tcc.
# The rewrite pipeline only -- libcss is not linked, so the @property pass's
# registry calls go to cssregstub.c.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
rm -f srtest.exe
${TCC:-./tcc/tcc.exe} -DNDEBUG -D_ALIGNED= -Ishimh \
	-I"$B/netsurf" -I"$B/netsurf/include" -I"$B/netsurf/content/handlers" \
	-I"$B/libcss/include" -I"$B/libwapcaplet/include" \
	-o srtest.exe srtest.c \
	"$B/netsurf/content/handlers/css/customprops.c" \
	scopestub.c cssregstub.c 2>&1 | grep -v 'warning:' || true
test -f srtest.exe || { echo "srtest.exe FAILED to build" >&2; exit 1; }
echo "built srtest.exe"
