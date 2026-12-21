#!/bin/sh
# Build and run the host test harnesses listed in tests.list.
#
#   ./run-all.sh               every test in tests.list (~10 min at -j 8)
#   ./run-all.sh -a            and tests-slow.list too (+20 min)
#   ./run-all.sh cptest 'svg*' only these (shell patterns, both lists)
#   ./run-all.sh -l            list the names
#   ./run-all.sh -j 8          parallel jobs (default 4)
#
# Exit status is 0 only if every selected test passed. A test passes when its
# build script and its run command both exit 0 within the time limit
# (RUN_TIMEOUT, SLOW_TIMEOUT for tests-slow.list). Output of each test goes
# to obj-runall/<name>.log.
#
# Build scripts that name the same obj-* directory (or *_extract.inc, or
# ./X.exe) share it, so those tests run one after another, the one the
# directory is named after first (it compiles what the others link), the rest
# in list order; it is added to the run if needed.
set -u
cd "$(dirname "$0")"

LIST=tests.list
SLOW=tests-slow.list
OUT=obj-runall
JOBS=4
ALL=
BUILD_TIMEOUT=${BUILD_TIMEOUT:-600}
RUN_TIMEOUT=${RUN_TIMEOUT:-600}
SLOW_TIMEOUT=${SLOW_TIMEOUT:-3600}

# Compilers for the build scripts and tests.list: on Windows tcc/ and the
# mingw32/ of fetch-mingw.sh; elsewhere the system tcc and a 32-bit gcc
# (gcc-multilib), i686 like mingw32.
case $(uname -s) in
MINGW* | MSYS* | CYGWIN*)
	TCC=${TCC:-./tcc/tcc.exe}
	HOSTCC=${HOSTCC:-./mingw32/bin/gcc.exe} ;;
*)
	TCC=${TCC:-sh $PWD/tcc-libm.sh}
	HOSTCC=${HOSTCC:-gcc -m32} ;;
esac
export TCC HOSTCC

# "name build run..." for every test, comments and blank lines dropped.
entries() {
	sed -e 's/[[:space:]]*#.*$//' -e '/^[[:space:]]*$/d' "${@:-$LIST}"
}

# run_one <name>: build, run, write the verdict to $OUT/<name>.res.
run_one() {
	name=$1
	limit=$RUN_TIMEOUT
	entries "$SLOW" | awk '{ print $1 }' | grep -qxF "$name" &&
		limit=$SLOW_TIMEOUT
	set -- $(entries "$LIST" "$SLOW" | awk -v n="$name" '$1 == n { print; exit }')
	shift
	build=${1:-build-$name.sh}
	[ $# -gt 0 ] && shift
	run=${*:-./$name.exe}
	log=$OUT/$name.log
	: > "$log"
	verdict=ok
	why=
	t0=$(date +%s)
	if [ "$build" != - ]; then
		# A build script that swallows its own failure must not leave
		# the previous binary to be run as if it were fresh.
		[ "$run" = "./$name.exe" ] && rm -f "$name.exe"
		timeout "$BUILD_TIMEOUT" sh "./$build" >> "$log" 2>&1 < /dev/null
		rc=$?
		case $rc in
		0) ;;
		124) verdict=FAIL; why="build timed out" ;;
		*) verdict=FAIL; why="build failed ($rc)" ;;
		esac
	fi
	if [ "$verdict" = ok ] && [ "$run" != - ]; then
		echo "--- $run" >> "$log"
		timeout "$limit" sh -c "$run" >> "$log" 2>&1 < /dev/null
		rc=$?
		case $rc in
		0) ;;
		124) verdict=FAIL; why="timed out" ;;
		*) verdict=FAIL; why="exit code $rc" ;;
		esac
	fi
	t1=$(date +%s)
	printf '%s\t%s\t%s\t%s\n' "$verdict" "$name" "$((t1 - t0))" "$why" \
		> "$OUT/$name.res"
}

if [ "${1:-}" = --lane ]; then
	for n in $2; do run_one "$n"; done
	exit 0
fi

while getopts alj: opt; do
	case $opt in
	a) ALL=1 ;;
	l) entries "$LIST" "$SLOW" | awk '{ print $1 }'; exit 0 ;;
	j) JOBS=$OPTARG ;;
	*) sed -n '2,13p' "$0"; exit 2 ;;
	esac
done
shift $((OPTIND - 1))

mkdir -p "$OUT"

# Selected names, one per line.
if [ $# -gt 0 ] || [ -n "$ALL" ]; then
	pool="$SLOW $LIST"
else
	pool=$LIST
fi
# shellcheck disable=SC2086
entries $pool | awk '{ print $1 }' | while read -r n; do
	[ $# -eq 0 ] && { echo "$n"; continue; }
	for pat in "$@"; do
		# shellcheck disable=SC2254
		case $n in $pat) echo "$n"; break ;; esac
	done
done > "$OUT/.selected"
if [ ! -s "$OUT/.selected" ]; then
	echo "no test matches: $*" >&2
	exit 2
fi

# "name obj-dir" for every obj-* directory (or generated *_extract.inc, or
# ./X.exe it runs) a test's build script names.
entries "$SLOW" "$LIST" | while read -r n build _; do
	[ "${build:-}" = - ] && continue
	grep -o -E 'obj-[A-Za-z0-9_]+|[A-Za-z0-9_]+_extract\.inc|\./[A-Za-z0-9_]+\.exe' \
		"${build:-build-$n.sh}" 2>/dev/null | sort -u | sed "s/^/$n /"
done > "$OUT/.objdirs"

# One line per lane: the tests that must not run at the same time. The
# slow ones come first so that they start first.
entries "$SLOW" "$LIST" | awk '{ print $1 }' > "$OUT/.order"
awk '
	FILENAME == ARGV[1] { users[$2]++; dirs[$1] = dirs[$1] " " $2; next }
	FILENAME == ARGV[2] { order[++N] = $1; next }
	{ sel[$1] = 1 }
	END {
		for (i = 1; i <= N; i++) {
			n = order[i]
			lane[n] = n
			m = split(dirs[n], d, " ")
			for (j = 1; j <= m; j++)
				if (users[d[j]] > 1) { lane[n] = d[j]; break }
			if (sel[n]) used[lane[n]] = 1
		}
		for (i = 1; i <= N; i++) {
			n = order[i]
			if (used[lane[n]] && lane[n] == "obj-" n) sel[n] = 1
		}
		for (i = 1; i <= N; i++) {
			n = order[i]
			if (!sel[n]) continue
			l = lane[n]
			if (!(l in line)) lanes[++L] = l
			line[l] = (l == "obj-" n) ? n " " line[l] : line[l] n " "
		}
		for (i = 1; i <= L; i++) print line[lanes[i]]
	}
' "$OUT/.objdirs" "$OUT/.order" "$OUT/.selected" > "$OUT/.lanes"

names=$(tr ' ' '\n' < "$OUT/.lanes" | grep .)
for n in $names; do rm -f "$OUT/$n.res"; done
xargs -P "$JOBS" -d '\n' -n 1 sh "./$(basename "$0")" --lane < "$OUT/.lanes"

pass=0
fail=0
for n in $(cat "$OUT/.order"); do
	case " $(echo $names) " in *" $n "*) ;; *) continue ;; esac
	IFS='	' read -r verdict _ secs why < "$OUT/$n.res" 2>/dev/null ||
		{ verdict=FAIL; secs=0; why="no result"; }
	if [ "$verdict" = ok ]; then
		pass=$((pass + 1))
		printf 'ok    %-16s %3ss\n' "$n" "$secs"
	else
		fail=$((fail + 1))
		printf 'FAIL  %-16s %3ss  %s  (%s/%s.log)\n' \
			"$n" "$secs" "$why" "$OUT" "$n"
	fi
done
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
