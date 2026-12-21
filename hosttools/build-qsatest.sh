#!/bin/sh
# Build the querySelector(All) harness for the HOST with tcc.
#
# The matcher lives in qjs_dom.c, so slice that region out into
# an includable .inc first -- the test then exercises the shipped source
# rather than a copy that can drift.
set -eu
cd "$(dirname "$0")"
BND=../netsurf-all-3.11/netsurf/content/handlers/javascript/quickjs/qjs_dom.c

awk '/---- ColibriOS minimal querySelector/ {on=1}
     /---- blank documents ----/ {on=0}
     /---- live element collections/ {on=0}
     on' "$BND" > qsa_extract.inc

lines=$(wc -l < qsa_extract.inc)
if [ "$lines" -lt 100 ]; then
	echo "qsa_extract.inc looks wrong ($lines lines) -- markers moved?" >&2
	exit 1
fi

${TCC:-./tcc/tcc.exe} -Ishimh -o qsatest.exe qsatest.c

echo "built qsatest.exe (extract: $lines lines)"
