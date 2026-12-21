#!/bin/sh
# Build and run the block-run merger test (bsmergetest.c).
#
# The function under test is EXTRACTED from content/fs_backing_store.c at
# build time rather than copied into the test: a merger that has drifted
# from the shipped one is exactly the thing this is meant to catch.
set -eu
cd "$(dirname "$0")"
NB=../netsurf-all-3.11/netsurf
SRC="$NB/content/fs_backing_store.c"
CC=${HOSTCC:-./mingw32/bin/gcc.exe}
OUT=bsmergetest.c

if ! $CC --version >/dev/null 2>&1; then
	echo "$CC missing -- run ./fetch-mingw.sh first." >&2
	exit 1
fi

{
	cat bsmergetest.head
	cat <<'PRE'
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* the surroundings the extracted code needs */
#define BLOCK_DATA_SIZE 13
#define BLOCK_META_SIZE 13
#define BS_JOB_CHUNK (64u * 1024u)
#define ENTRY_ELEM_COUNT 2
typedef uint16_t block_index_t;
typedef void nsurl;
static const unsigned int log2_block_size[ENTRY_ELEM_COUNT] = {
	BLOCK_DATA_SIZE, BLOCK_META_SIZE };
PRE
	sed -n '/^struct bs_job {/,/^};/p' "$SRC"
	sed -n '/^static int bs_job_cmp/,/^}$/p' "$SRC"
	sed -n '/^static struct bs_job \*bs_merge_runs/,/^}$/p' "$SRC"
	cat bsmergetest.body
} > "$OUT"

for want in bs_job_cmp bs_merge_runs 'struct bs_job {'; do
	grep -q "$want" "$OUT" || {
		echo "extraction failed: no $want in $OUT" >&2
		exit 1
	}
done

$CC -O1 -g -Wall -Wextra -Wno-unused-parameter -o bsmergetest.exe "$OUT"
exec ./bsmergetest.exe
