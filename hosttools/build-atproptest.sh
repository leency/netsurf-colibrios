#!/bin/sh
# Build the @property harness (atproptest.c) for the HOST with tcc.
#
# Only customprops.c is compiled: the rewrite passes are pure text in, text
# out. libcss is NOT linked -- atproptest.c defines the two
# css_custom_property_*_inheriting entry points itself so it can see what the
# descriptor parser hands over -- but its headers are on the path, because
# customprops.c includes <libcss/select.h> for those prototypes.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11

${TCC:-./tcc/tcc.exe} -DWITHOUT_ICONV_FILTER -DNDEBUG -Ishimh -I"$B/netsurf" \
	-I"$B/libcss/include" -I"$B/libwapcaplet/include" \
	-o atproptest.exe atproptest.c \
	"$B/netsurf/content/handlers/css/customprops.c" scopestub.c 2>&1 |
	grep -v 'warning:' || true

echo "built atproptest.exe"
