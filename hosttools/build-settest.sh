#!/bin/sh
# Build the about:settings harness (settest.c) for the HOST with tcc.
#
# about/settings.c only needs a FILE*, the option table and the about
# fetcher's send helpers, so it compiles here unchanged next to the real
# utils/nsoption.c -- which means the harness reads the shipped settings.cfg
# through the shipped reader and renders it with the shipped generator.
#
# -Dnskolibrios picks frontends/kolibrios/options.h in nsoption.h, so the
# option table is the one the device build has, not the framebuffer default.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11/netsurf
TCC=${TCC:-./tcc/tcc.exe}
G=obj-settest

# settings_defaults.h the way content/fetchers/about/Makefile makes it, from
# today's settings.cfg: the NetSurf build dir may be stale or absent.
mkdir -p $G
sed -n -e 's/\r$//' \
	-e '/^[A-Za-z_][A-Za-z0-9_]*:/{s/\\/\\\\/g;s/"/\\"/g;s/^\([^:]*\):[ 	]*\(.*\)$/{ "\1", "\2" },/;p;}' \
	"$B/frontends/kolibrios/res/settings.cfg" > $G/settings_defaults.h

$TCC -o settest.exe -DNDEBUG -D_KOLIBRIOS -Dnskolibrios -Ishimh \
	-DNETSURF_BUILTIN_LOG_FILTER='"level:WARNING"' \
	-DNETSURF_BUILTIN_VERBOSE_FILTER='"level:VERBOSE"' \
	-I"$B" -I"$B/include" -I"$B/frontends" \
	-I$G \
	-I../netsurf-all-3.11/libwapcaplet/include \
	settest.c \
	"$B/content/fetchers/about/settings.c" \
	"$B/utils/nsoption.c" 2>&1 |
	grep -v 'warning:' || true

echo "built settest.exe"
