#!/bin/sh
# Build and run hosttools/sftest.c against the fetcher's real nsk_secfetch.c.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
# gcc finds cc1 through PATH, not through its own location.
PATH="/c/msys64/mingw64/bin:$PATH"

gcc -O1 -g -Wall -Wextra -I"$B/netsurf/content/fetchers" \
	-o sftest.exe sftest.c "$B/netsurf/content/fetchers/nsk_secfetch.c"

./sftest.exe "$@"
