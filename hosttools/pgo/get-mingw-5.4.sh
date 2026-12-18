#!/bin/sh
# Fetch mingw-builds' gcc 5.4.0 for i686 Windows into hosttools/mingw32-5.4/.
#
# This is the PGO trainer for build-quickjs.sh (see train.sh): kos32-gcc is
# gcc 5.4.0, and gcc only accepts a profile written by its own version. The
# gcc 16 in hosttools/mingw32/ builds the debugging harnesses; it cannot
# produce a profile kos32-gcc will read.
#
# ~43 MB download, ~300 MB unpacked, .gitignore'd. Needs 7-Zip.
set -eu
cd "$(dirname "$0")"

PKG="i686-5.4.0-release-posix-dwarf-rt_v5-rev0.7z"
URL="https://sourceforge.net/projects/mingw-w64/files/Toolchains%20targetting%20Win32/Personal%20Builds/mingw-builds/5.4.0/threads-posix/dwarf/$PKG/download"
SEVENZIP="/c/Program Files/7-Zip/7z.exe"

if [ -x mingw32-5.4/bin/gcc.exe ]; then
	echo "mingw32-5.4/ already present; nothing to do."
	exit 0
fi

echo "Fetching $PKG (~43 MB)..."
curl -sL -o "$PKG" "$URL"

echo "Unpacking..."
rm -rf mingw32-5.4-tmp
"$SEVENZIP" x -y -omingw32-5.4-tmp "$PKG" >/dev/null
mv mingw32-5.4-tmp/mingw32 mingw32-5.4
rmdir mingw32-5.4-tmp
rm -f "$PKG"

./mingw32-5.4/bin/gcc.exe --version | head -1
