#!/bin/sh
# Build the linear-gradient() rewrite harness (gradtest.c) for the HOST with
# tcc. Only customprops.c + gradient.c are needed -- both are plain text
# passes -- so this needs neither libcss nor the cross toolchain.
#
#   ./build-gradtest.sh && ./gradtest.exe nfbanner.css
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11

./tcc/tcc.exe -o gradtest.exe \
	-DWITHOUT_ICONV_FILTER -DNDEBUG -DSTMTEXPR=1 -D_ALIGNED= -Ishimh \
	-I$B/libcss/include -I$B/libwapcaplet/include \
	-I$B/libparserutils/include \
	-I$B/netsurf -I$B/netsurf/include -I$B/netsurf/content/handlers \
	gradtest.c \
	$B/netsurf/content/handlers/css/customprops.c cssregstub.c \
	$B/netsurf/content/handlers/html/gradient.c

echo "built gradtest.exe"
