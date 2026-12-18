#!/bin/sh
# Build and run the check on the generated IDNA2008 tables.
#
# Walks every code point through the same lookup utils/idna.c performs and
# diffs the result against the generator's own view of the data, so a bad
# regeneration of utils/idna_props.h cannot pass quietly.
#
# The UCD inputs are downloaded next to this script on first run; pass
# UNICODE_VERSION to check against a different release.
set -eu
cd "$(dirname "$0")"

UNICODE_VERSION="${UNICODE_VERSION:-17.0.0}"
UCD="https://www.unicode.org/Public/$UNICODE_VERSION/ucd/extracted"
WORK="ucd-$UNICODE_VERSION"
CC=./mingw32/bin/gcc.exe

if [ ! -x "$CC" ]; then
	echo "$CC missing -- run ./fetch-mingw.sh first." >&2
	exit 1
fi

mkdir -p "$WORK"
for f in DerivedGeneralCategory DerivedJoiningType; do
	[ -f "$WORK/$f.txt" ] || curl -sSf -o "$WORK/$f.txt" "$UCD/$f.txt"
done

$CC -O2 -Wall -Wextra \
	-I../netsurf-all-3.11/netsurf/utils \
	-o idnatest.exe idnatest.c

./idnatest.exe > "$WORK/got.txt"
python idna-tables-gen.py --dump \
	"$WORK/DerivedGeneralCategory.txt" "$WORK/DerivedJoiningType.txt" \
	> "$WORK/want.txt"

if diff -q "$WORK/got.txt" "$WORK/want.txt" >/dev/null; then
	echo "idna_props.h matches Unicode $UNICODE_VERSION on all 1114112 code points"
else
	echo "MISMATCH -- first differences:" >&2
	diff "$WORK/got.txt" "$WORK/want.txt" | head -20 >&2
	exit 1
fi
