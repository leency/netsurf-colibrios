#!/bin/sh
# Run the libparserutils and libhubbub testcases built by build-lib-tests.sh.
#
# Same convention as the libcss suite: a testcase prints "FAIL - ..." and
# exits non-zero, so the exit status is the verdict. aliases and filter take
# no data file; everything else is driven by the .dat/.html files in the
# library's own test/data directory.
#
# KNOWN below is the set that does not pass and should not:
#
#   hb tree on phonecalls.html, and hb parser/tree on d11MXs.2WQ9.d.htm
#       and firmaer.phtml, fail on stock libhubbub 3.11 too -- they came in
#       broken, they are not ours. Build the same testcases against the
#       import commit to see it.
#
#   hb tree2 tests1/5/6/9/10 are this port diverging from a vintage html5lib
#       dataset ON PURPOSE, in both cases towards what browsers do now:
#         * <select> keeps children that are not option/optgroup/script
#           (in_select.c -- YouTube stamps its language list out of a
#           <template> inside the select, and the strict rule threw it away);
#         * the escape flag (a comment open suspending end-tag recognition) is
#           script-data only, not RAWTEXT/RCDATA (tokeniser.c -- otherwise
#           <textarea><!--</textarea>--> swallows its own end tag).
#       The .dat files predate both spec changes.
#
# Anything outside KNOWN failing is a regression.
set -u
cd "$(dirname "$0")"
B=../netsurf-all-3.11
BIN=lib-tests

KNOWN="hb tree phonecalls.html|hb parser d11MXs.2WQ9.d.htm|hb tree d11MXs.2WQ9.d.htm|hb parser firmaer.phtml|hb tree firmaer.phtml|hb tree2 tests1.dat|hb tree2 tests5.dat|hb tree2 tests6.dat|hb tree2 tests9.dat|hb tree2 tests10.dat"

fails=0
runs=0
known=0

check() {	# check <name> <exe> [args...]
	name="$1"; shift
	runs=$((runs + 1))
	# A hung fixture must not take the sweep with it. Generous, because the
	# slowest case here (hb parser phonecalls.html, 942 KB) takes 11 s on a
	# quiet machine and had been failing intermittently at 60 s whenever a
	# VM was running alongside -- a timeout reported as a test failure is
	# worse than no test.
	out=$(timeout 180 "$@" 2>&1)
	if [ $? -eq 0 ] && ! echo "$out" | grep -q '^FAIL'; then
		echo "PASS $name"
	elif echo "$KNOWN" | tr '|' '
' | grep -qxF "$name"; then
		known=$((known + 1))
		echo "known $name"
	else
		fails=$((fails + 1))
		echo "FAIL $name"
		echo "$out" | grep -E '^(FAIL|Failed)' | head -3 | sed 's/^/     /'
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

echo "---- $((runs - fails - known))/$((runs - known)) lib testcases passed" \
	"($known known divergences)"
[ $fails -eq 0 ]
