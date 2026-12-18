#!/bin/sh
# Regenerate quickjs-ng/pgo/*.gcda, the execution profiles build-quickjs.sh
# feeds to kos32-gcc as -fprofile-use.
#
# The profile has to come from the SAME compiler version: gcc stamps every
# .gcda with its version and silently drops a foreign one. kos32-gcc is gcc
# 5.4.0 (mingw32), so the trainer is mingw-builds' i686-5.4.0 for Windows,
# unpacked into hosttools/mingw32-5.4/ (get-mingw-5.4.sh fetches it; the
# hosttools/mingw32/ toolchain is gcc 16 and is no use here).
#
# Two differences from the target compile are unavoidable and accepted:
# the host cannot take -U_WIN32 (mingw-w64's headers refuse), so QuickJS
# takes its Windows path here and the POSIX path on ColibriOS, and the libc
# headers differ. gcc matches profiles per function by control-flow
# checksum, so only the handful of functions that touch either difference
# lose their profile (build-quickjs.sh lists them); the interpreter, GC,
# property machinery and builtins are identical on both sides.
#
# Workload: pgo-work.js (the shapes from the 2026-09-10 sweep profiles),
# quickjs-ng's microbench (every opcode and builtin, so nothing is left as
# "never executed" and compiled for size) and test_language.js. Counts add
# up across runs; pgo-work runs twice to weigh the page-like mix.
set -eu
cd "$(dirname "$0")"

ROOT=../..
Q="$(cd "$ROOT/quickjs-ng" && pwd)"
TC="$(pwd)/mingw32-5.4"
OBJ="$Q/obj-pgo"

if [ ! -x "$TC/bin/gcc.exe" ]; then
	echo "$TC/bin/gcc.exe missing -- run ./get-mingw-5.4.sh first." >&2
	exit 1
fi

# gcc's helpers need the toolchain's own DLLs (libwinpthread) on PATH, and
# env.sh's CPATH would drag ColibriOS newlib headers into a host build.
export PATH="$TC/bin:$PATH"
unset CPATH

# Same flags as build-quickjs.sh minus the -U_WIN32 family (see above).
CFLAGS="-O2 -fno-strict-aliasing -fno-asynchronous-unwind-tables \
	-fno-unwind-tables -DNDEBUG -D_GNU_SOURCE -D__DJGPP -DNSK_MONOTONIC_NS -I$Q"

rm -rf "$OBJ"
mkdir -p "$OBJ"
for f in quickjs libregexp libunicode dtoa; do
	echo "  CC  $f.c (instrumented)"
	# The object path matters: gcc names the .gcda after it, and the same
	# basename is what build-quickjs.sh copies into its own object dir.
	gcc -c $CFLAGS -fprofile-generate -o "$OBJ/$f.o" "$Q/$f.c" 2>/dev/null
done
gcc -c $CFLAGS -fexcess-precision=standard -fprofile-generate \
	-o "$OBJ/nsk_pow.o" "$Q/nsk_pow.c" 2>/dev/null

echo "  LD  qjspgo.exe"
gcc -O2 -I"$Q" -fprofile-generate -o qjspgo.exe \
	../qjstest.c pgo-shims.c "$OBJ"/*.o

# microbench.js imports qjs:std/qjs:os; the harness has neither. The copy
# drops the imports and gives it a millisecond clock and console.log.
sed -e '/^import \* as \(std\|os\) from/d' \
    -e 's/^var get_clock = os.cputime ?? os.now;/var std; var os = { now: function () { return Date.now() * 1000; } }; var console = { log: print }; var scriptArgs = []; var get_clock = os.now;/' \
	"$Q/tests/microbench.js" > microbench-host.js

echo "  RUN pgo-work.js x2"
./qjspgo.exe pgo-work.js >/dev/null
./qjspgo.exe pgo-work.js >/dev/null
echo "  RUN test_language.js"
./qjspgo.exe "$Q/tests/test_language.js" >/dev/null 2>&1 || true
echo "  RUN microbench.js (a couple of minutes)"
./qjspgo.exe microbench-host.js >/dev/null

mkdir -p "$Q/pgo"
rm -f "$Q"/pgo/*.gcda
cp "$OBJ"/*.gcda "$Q/pgo/"
ls -l "$Q/pgo"
echo "profiles written to $Q/pgo; rebuild with ../../build-quickjs.sh"
