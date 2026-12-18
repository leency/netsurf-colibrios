#!/bin/sh
# Run the libparserutils and libhubbub testcases built by build-lib-tests.sh.
#
# Same convention as the libcss suite: a testcase prints "FAIL - ..." and
# exits non-zero, so the exit status is the verdict. aliases and filter take
# no data file; everything else is driven by the .dat/.html files in the
# library's own test/data directory.
#
# This is the reference run, so it has no KNOWN list and exits non-zero on
# the six that stock libhubbub 3.11 fails by itself -- parser and tree on
# phonecalls.html, d11MXs.2WQ9.d.htm and firmaer.phtml. That is the point:
# those same six are excused in run-lib-tests.sh, and this is the evidence.
# 100/106 here is the expected result.
set -u
cd "$(dirname "$0")"
# The upstream sources as they came in, checked out on demand by
# base-tree.sh (override with NSBASE=<path>).
B=$(./base-tree.sh)
BIN=lib-tests-base

fails=0
runs=0

check() {	# check <name> <exe> [args...]
	name="$1"; shift
	runs=$((runs + 1))
	# A hung fixture must not take the sweep with it.
	out=$(timeout 60 "$@" 2>&1)
	if [ $? -ne 0 ] || echo "$out" | grep -q '^FAIL'; then
		fails=$((fails + 1))
		echo "FAIL $name"
		echo "$out" | grep -E '^(FAIL|Failed)' | head -3 | sed 's/^/     /'
	else
		echo "PASS $name"
	fi
}

check "pu aliases" ./$BIN/pu-aliases.exe
check "pu filter"  ./$BIN/pu-filter.exe
for d in cscodec-8859 cscodec-ext8 cscodec-utf16 cscodec-utf8; do
	for f in $B/libparserutils/test/data/$d/*.dat; do
		check "pu $d $(basename "$f")" ./$BIN/pu-$d.exe "$f"
	done
done
for f in $B/libparserutils/test/data/input/*; do
	check "pu inputstream $(basename "$f")" ./$BIN/pu-inputstream.exe "$f"
done

check "hb entities" ./$BIN/hb-entities.exe
for f in $B/libhubbub/test/data/csdetect/*.dat; do
	check "hb csdetect $(basename "$f")" ./$BIN/hb-csdetect.exe "$f"
done
for f in $B/libhubbub/test/data/html/*.html $B/libhubbub/test/data/html/*.htm $B/libhubbub/test/data/html/*.jsp $B/libhubbub/test/data/html/*.phtml; do
	for t in parser tokeniser tree; do
		check "hb $t $(basename "$f")" ./$BIN/hb-$t.exe "$f"
	done
done
for f in $B/libhubbub/test/data/tree-chunks/*.html; do
	check "hb tree-buf $(basename "$f")" ./$BIN/hb-tree-buf.exe "$f"
done
for f in $B/libhubbub/test/data/tree-construction/*.dat; do
	check "hb tree2 $(basename "$f")" ./$BIN/hb-tree2.exe "$f"
done

echo "---- $((runs - fails))/$runs lib testcases passed"
[ $fails -eq 0 ]
