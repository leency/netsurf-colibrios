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
TCC=./tcc/tcc.exe

$TCC -o settest.exe -DNDEBUG -D_KOLIBRIOS -Dnskolibrios -Ishimh \
	-DNETSURF_BUILTIN_LOG_FILTER='"level:WARNING"' \
	-DNETSURF_BUILTIN_VERBOSE_FILTER='"level:VERBOSE"' \
	-I"$B" -I"$B/include" -I"$B/frontends" \
	-I"$B/build/windows-kolibrios" \
	-I../netsurf-all-3.11/libwapcaplet/include \
	settest.c \
	"$B/content/fetchers/about/settings.c" \
	"$B/utils/nsoption.c" 2>&1 |
	grep -v 'warning:' || true

echo "built settest.exe"
