#!/bin/sh
# Print the path to the BASE tree -- the upstream sources as they came in,
# before this port touched them -- checking it out on first use.
#
# The *-base scripts build and run the stock testcases against this tree, so
# that a failure in the ported suite can be told apart from one that libcss
# or libhubbub shipped with. It used to be a directory someone had unpacked
# by hand in a temp dir, which did not survive; the tree is in this repo's
# history instead, so take it from there.
#
# NSBASE=<path>  use that tree and check out nothing.
# NSBASE_REV=<rev>  take the tree from a different commit (default: the
#                import commit, the last point where these sources are stock).
set -eu
cd "$(dirname "$0")"

if [ -n "${NSBASE:-}" ]; then
	printf '%s\n' "$NSBASE"
	exit 0
fi

REV=${NSBASE_REV:-9fbc8b578}
DIR=$(pwd -W)/base-tree/$REV
PREFIX=leency/netsurf-3.11X/netsurf-all-3.11
LIBS='libcss libhubbub libparserutils libwapcaplet'

# libcss/test/data is the last thing the archive writes for libcss, so its
# presence means a previous run finished rather than died halfway.
if [ ! -d "$DIR/libcss/test/data" ]; then
	top=$(git rev-parse --show-toplevel)
	paths=''
	for l in $LIBS; do paths="$paths $PREFIX/$l"; done
	rm -rf "$DIR"
	mkdir -p "$DIR"
	# shellcheck disable=SC2086
	git -C "$top" archive "$REV" $paths | tar -x -C "$DIR" --strip-components=3
fi

printf '%s\n' "$DIR"
