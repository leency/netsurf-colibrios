#!/bin/sh
# Build the declaration-split harness (declsplit.c) for the HOST with tcc.
#
# Only customprops.c is compiled: the functions under test are pure text in,
# offsets out. libcss is NOT linked, but its headers are on the path because
# customprops.c includes <libcss/select.h>; scopestub.c stands in for the two
# css_custom_property_*_inheriting entry points it calls.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11

${TCC:-./tcc/tcc.exe} -DWITHOUT_ICONV_FILTER -DNDEBUG -Ishimh -I"$B/netsurf" \
	-I"$B/libcss/include" -I"$B/libwapcaplet/include" \
	-o declsplit.exe declsplit.c \
	"$B/netsurf/content/handlers/css/customprops.c" scopestub.c 2>&1 |
	grep -v 'warning:' || true

echo "built declsplit.exe"
