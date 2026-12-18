#!/bin/sh
# Build the stylesheet-cost harness (csstime.c) for the HOST with tcc.
# Needs both halves: the customprops rewrite pipeline (as cptest does) and a
# full libcss (as csstest does), so reuse csstest's object dir when it is
# there and build it otherwise.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
TCC=./tcc/tcc.exe
OBJ=obj-csstest
COMMON='-DWITHOUT_ICONV_FILTER -DNDEBUG -DSTMTEXPR=1 -D_ALIGNED= -Ishimh'

test -d "$OBJ" || ./build-csstest.sh >/dev/null

rm -f csstime.exe
$TCC -o csstime.exe $COMMON \
	-I$B/netsurf -I$B/netsurf/include -I$B/netsurf/content/handlers \
	-I$B/libcss/include -I$B/libcss/src -I$B/libwapcaplet/include \
	-I$B/libparserutils/include \
	csstime.c nsk_stub.c \
	$B/netsurf/content/handlers/css/customprops.c \
	$B/netsurf/content/handlers/html/gradient.c \
	$B/netsurf/utils/talloc.c \
	"$OBJ"/*.o 2>&1 | grep -v 'warning:' || true
test -f csstime.exe || { echo "csstime.exe FAILED to build" >&2; exit 1; }
echo "built csstime.exe"
