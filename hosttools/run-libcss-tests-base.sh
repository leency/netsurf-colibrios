#!/bin/sh
# Run the upstream libcss testcases built by build-libcss-tests.sh.
#
# Each testcase is data-driven: the INDEX in its data directory names the .dat
# files, one run per file. A testcase prints "FAIL - <expr> at line N" and
# exits non-zero on the first failure, so the exit status is the verdict.
set -u
cd "$(dirname "$0")"
# The upstream sources as they came in, checked out on demand by
# base-tree.sh (override with NSBASE=<path>).
D=$(./base-tree.sh)/libcss/test/data
BIN=libcss-tests-base

fails=0
runs=0
for pair in csdetect:csdetect lex-auto:lex number:number \
	    parse-auto:parse parse2-auto:parse2 select:select; do
	t=${pair%%:*}; dir=${pair##*:}
	for dat in $(sed 's/#.*//' "$D/$dir/INDEX" | awk '{print $1}'); do
		[ -f "$D/$dir/$dat" ] || continue
		runs=$((runs + 1))
		out=$(./$BIN/$t.exe "$D/$dir/$dat" 2>&1)
		if [ $? -ne 0 ] || echo "$out" | grep -q '^FAIL'; then
			fails=$((fails + 1))
			echo "FAIL $t $dat"
			echo "$out" | grep -E '^(FAIL|Failed)' | head -3 | sed 's/^/     /'
		else
			echo "PASS $t $dat  $(echo "$out" | tail -1)"
		fi
	done
done
echo "---- $((runs - fails))/$runs libcss testcase files passed"
[ $fails -eq 0 ]
