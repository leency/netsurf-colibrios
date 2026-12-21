#!/bin/sh
# Build the TextDecoder UTF-8 harness for the HOST with tcc.
#
# nsk_utf8_sanitise() lives in the Window.bnd prologue (it backs
# __nsUtf8Decode), so slice that one function out into an includable .inc
# first -- the test then exercises the shipped source rather than a copy that
# can drift.
set -eu
cd "$(dirname "$0")"
BND=../netsurf-all-3.11/netsurf/content/handlers/javascript/quickjs/Window.bnd

awk '/^\/\* Walk \\a in as UTF-8/ {on=1}
     on
     on && /^}$/ {exit}' "$BND" > utf8_extract.inc

lines=$(wc -l < utf8_extract.inc)
if [ "$lines" -lt 60 ]; then
	echo "utf8_extract.inc looks wrong ($lines lines) -- markers moved?" >&2
	exit 1
fi

${TCC:-./tcc/tcc.exe} -Ishimh -o utf8test.exe utf8test.c

echo "built utf8test.exe (extract: $lines lines)"
