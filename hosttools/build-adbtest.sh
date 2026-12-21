#!/bin/sh
# Build and run the adblock matcher harness (adbtest.c) for the HOST with tcc.
#
# Generates a small blocklist from a literal source list, so the Python
# writer in tools/build-adblock.py and the C reader in kolibri_adblock.c are
# exercised against each other. Needs no network and no cross toolchain.
set -eu
cd "$(dirname "$0")"

B=../netsurf-all-3.11/netsurf
TCC=${TCC:-./tcc/tcc.exe}
WORK=obj-adbtest

rm -rf "$WORK"
mkdir -p "$WORK/kolibrios"

# The frontend header, reached the way the port reaches it.
cp "$B/frontends/kolibrios/kolibri_adblock.h" "$WORK/kolibrios/"
# Two one-line shims for what the source pulls out of the frontend.
printf '#ifndef ADBTEST_FINDFILE_H\n#define ADBTEST_FINDFILE_H\nextern char **respaths;\n#endif\n' \
	> "$WORK/kolibrios/findfile.h"
printf '#ifndef ADBTEST_DEBUG_H\n#define ADBTEST_DEBUG_H\nvoid nsk_log(const char *s);\n#endif\n' \
	> "$WORK/kolibrios/kolibri_debug.h"

cat > "$WORK/list.txt" <<'LIST'
! adbtest fixture -- one line of every syntax the generator accepts
||doubleclick.net^
||google-analytics.com^$third-party
||ads.example.com^
@@||ads.example.com^
||tracker.co.uk^
||cdn.tracker.co.uk^
||evil.com/path/beacon^
||conditional.example^$domain=foo.test
example.org##.banner
0.0.0.0 scorecardresearch.com
0.0.0.0 sub.doubleclick.net
127.0.0.1 localhost
LIST

$(command -v python || echo python3) ../tools/build-adblock.py "$WORK/list.txt" -o "$WORK/adblock.dat"

$TCC -o "$WORK/adbtest.exe" adbtest.c \
	"$B/frontends/kolibrios/kolibri_adblock.c" -I"$WORK"

cd "$WORK" && ./adbtest.exe
