#!/bin/sh
# Build QuickJS-ng for ColibriOS (kos32-gcc) into inst/lib/libquickjs.a.
#
# Three things make this different from a stock QuickJS build:
#
# 1. kos32-gcc predefines _WIN32/WIN32/__MINGW32__ (it reports -dumpmachine =
#    mingw32), so QuickJS takes its Windows path and reaches for winsock2.h and
#    timezoneapi.h, which the ColibriOS newlib does not have. Undefining them
#    sends it down the POSIX path instead, which newlib does satisfy --
#    pthread.h, unistd.h, sys/time.h and fenv.h are all present.
#
# 2. -D__DJGPP selects QuickJS's existing single-threaded profile
#    (JS_HAVE_THREADS 0, no CONFIG_ATOMICS). NetSurf runs JS on one thread, so
#    we want that anyway, and it has a second payoff: it avoids newlib's
#    stdatomic.h, which does not compile here ("request for member '__val' in
#    something not a structure or union" at stdatomic.h:270).
#    TODO: replace with a QJS_SINGLE_THREADED macro upstream -- claiming to be
#    DJGPP is a lie that will confuse the next person to read this.
#
# 3. -fno-asynchronous-unwind-tables drops 61 KB of .eh_frame we cannot use.
#
# Footprint at -Os, measured from the link map, .text + .rdata, debug excluded:
#     Duktape 2.7   264.6 + 150.3 = 414.9 KB
#     QuickJS-ng    440.5 +  86.8 = 527.3 KB   (+112 KB)
set -eu
cd "$(dirname "$0")"
. ./env.sh

Q="$NS_ROOT/quickjs-ng"
OBJ="$Q/obj-kos32"

if [ ! -f "$Q/quickjs.c" ]; then
	echo "quickjs-ng sources missing at $Q" >&2
	exit 1
fi

# Drop the toolchain's false Windows identity (see note 1 above).
NOWIN='-U_WIN32 -U__WIN32 -U__WIN32__ -UWIN32 -U__MINGW32__'
# -O2, not -Os: QuickJS has no JIT, so everything a page does at runtime goes
# through the bytecode interpreter's dispatch loop, and optimising that loop
# for size costs real time. The engine is ~500 KB of a 7 MB binary, so the
# extra code is cheap here. (See QJS_OPT below to compare against -Os.)
QJS_OPT="${QJS_OPT:--O2}"
CFLAGS="$QJS_OPT -fno-strict-aliasing -fno-asynchronous-unwind-tables \
	-fno-unwind-tables -DNDEBUG -D_GNU_SOURCE -D__DJGPP -DNSK_MONOTONIC_NS $NOWIN -I$Q"

rm -rf "$OBJ"
mkdir -p "$OBJ"

# Profile-guided build. quickjs-ng/pgo/*.gcda are execution profiles taken on
# the host from an instrumented build of the SAME gcc 5.4.0 (mingw-builds
# i686-5.4.0; kos32-gcc reports the same version, and gcc refuses a profile
# from any other). hosttools/pgo/train.sh regenerates them; the workload is
# hosttools/pgo/pgo-work.js (React-shaped object graphs, CSS-in-JS string
# hashing, the generic bundle tail) plus quickjs-ng's microbench and
# test_language. gcc looks the .gcda up next to the object it is compiling,
# so they are copied into $OBJ first.
#
# The sweep of 2026-09-10 spent 20-40 s per site inside one React render,
# nojs=0, GC <4%: pure bytecode interpretation, 5-10 us per JS call under
# TCG. PGO is the one lever that reaches every opcode path at once.
#
# Six functions warn "does not match its profile data": the ones whose
# control flow differs between the host's Windows path and the target's
# POSIX path (js_free_rt, JS_NewAtomLen, the nsk sampling hooks). They are
# compiled without a profile; everything else takes it.
#
# Measured result (2026-09-11): nothing. Host A/B on the training set, same
# gcc 5.4 with and without the profile: 846 vs 872 ms. In the guest, bbc.com's
# hydration cost 11.2 us per JS call against 5.3 in the 09-10 sweep -- but
# the C-side yardsticks in the same log (TIMECSS get-sheet default.css:
# 60 ms vs 28 ms) put that VM at 2.1x slower across the board, so per call
# the interpreter ran at the same speed. The profile does apply (quickjs.o
# splits into .text.hot/.text/.text.unlikely and shrinks 878 -> 775 KB); it
# just buys nothing here, on a modern host or under TCG. Off by default so a
# build does not depend on 400 KB of binary profiles for no return; QJS_PGO=yes
# turns it on for another try with a new workload.
PGO=
if [ "${QJS_PGO:-no}" = yes ] && ls "$Q"/pgo/*.gcda >/dev/null 2>&1; then
	cp "$Q"/pgo/*.gcda "$OBJ/"
	PGO="-fprofile-use -Wno-error=coverage-mismatch"
	echo "  PGO profiles from $Q/pgo"
fi

# A profiled compile is noisy: one warning per function without a matching
# profile, plus "Missing counts" notes from indirect-call promotion. Those
# are expected (see above) and hidden; anything else, and any failure, is
# shown in full.
qjs_cc() {
	if ! $NS_CC "$@" 2>"$OBJ/cc.log"; then
		cat "$OBJ/cc.log"
		exit 1
	fi
	grep -v "does not match its profile data\|Missing counts for called\|^ *\^\|^ *}\? *$\|In function\|At top level" \
		"$OBJ/cc.log" || true
}

for f in quickjs libregexp libunicode dtoa; do
	echo "  CC  $f.c"
	qjs_cc -c $CFLAGS $PGO -o "$OBJ/$f.o" "$Q/$f.c"
done
# musl's pow for Math.pow / **: the SDK's x87 pow is off by an ulp on exact
# cases (see nsk_pow.c). The algorithm rounds where it matters through
# assignments, which is only sound under C's standard excess-precision rule.
echo "  CC  nsk_pow.c"
qjs_cc -c $CFLAGS $PGO -fexcess-precision=standard -o "$OBJ/nsk_pow.o" "$Q/nsk_pow.c"

# SpiderMonkey's fdlibm for the rest of Math (see the NSK_FD wrappers in
# quickjs.c). e_rem_pio2.c is #included by s_sin/s_cos/s_tan.
FDOBJ=
for f in "$Q"/fdlibm/*.c; do
	b=$(basename "$f" .c)
	[ "$b" = e_rem_pio2 ] && continue
	qjs_cc -c $CFLAGS -D__KOLIBRIOS__ -fexcess-precision=standard -w -o "$OBJ/fd_$b.o" "$f"
	FDOBJ="$FDOBJ $OBJ/fd_$b.o"
done
echo "  CC  fdlibm/*.c"

mkdir -p "$INST/lib" "$INST/include"
rm -f "$INST/lib/libquickjs.a"
$NS_AR rcs "$INST/lib/libquickjs.a" "$OBJ"/quickjs.o "$OBJ"/libregexp.o \
	"$OBJ"/libunicode.o "$OBJ"/dtoa.o "$OBJ"/nsk_pow.o $FDOBJ
cp "$Q/quickjs.h" "$Q/quickjs-atom.h" "$Q/quickjs-opcode.h" \
	"$Q/libregexp.h" "$Q/libregexp-opcode.h" "$Q/libunicode.h" \
	"$Q/cutils.h" "$Q/list.h" "$Q/dtoa.h" "$INST/include/" 2>/dev/null || true

echo "built $INST/lib/libquickjs.a"
