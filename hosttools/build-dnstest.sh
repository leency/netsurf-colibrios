#!/bin/sh
# Build and run hosttools/dnstest.c against the fetcher's real nsk_dns.c.
# "./build-dnstest.sh live <host> [server]" additionally resolves a live
# name over UDP with the same builder/parser (winsock).
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
# gcc finds cc1 through PATH, not through its own location.
PATH="/c/msys64/mingw64/bin:$PATH"

gcc -O1 -g -Wall -Wextra -I"$B/netsurf/content/fetchers" \
	-o dnstest.exe dnstest.c "$B/netsurf/content/fetchers/nsk_dns.c" \
	-lws2_32

./dnstest.exe "$@"
