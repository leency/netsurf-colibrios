#!/bin/sh
# Build the hubbub entity-table harness for the HOST with tcc.
set -eu
cd "$(dirname "$0")"
${TCC:-./tcc/tcc.exe} -Ishimh -I../netsurf-all-3.11/libhubbub/src -I../netsurf-all-3.11/libhubbub/include -o enttest.exe enttest.c
echo "built enttest.exe"
