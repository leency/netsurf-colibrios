#!/bin/sh
# Fetch the host mingw-w64 toolchain used to build and test the QuickJS host
# harness (see quickjs-ng/, build-qjstest.sh).
#
# Why a third compiler in the tree:
#   - kos32-gcc builds for ColibriOS, so its output cannot be run here.
#   - tcc (hosttools/tcc) miscompiles QuickJS: arithmetic and typeof are fine,
#     but String(42) yields "[unsupported type]" and JSON.stringify({a:42})
#     yields "{}" -- a codegen bug on the JSValue union tag. Anything touching
#     JSValue packing (i.e. all of the duk->QuickJS compat layer) is untestable
#     under it.
#
# i686, not x86_64, on purpose: ColibriOS is 32-bit, so a 32-bit host keeps
# pointer size and struct layout the same as the target and lets the harness
# catch layout bugs that an x86_64 host would hide.
#
# The unpacked toolchain is ~943 MB and is .gitignore'd; run this after a fresh
# clone if you need the harness.
set -eu
cd "$(dirname "$0")"

VER="16.1.0posix-14.0.0-ucrt-r3"
PKG="winlibs-i686-posix-dwarf-gcc-16.1.0-mingw-w64ucrt-14.0.0-r3.7z"
BASE="https://github.com/brechtsanders/winlibs_mingw/releases/download/$VER"

if [ -x mingw32/bin/gcc.exe ]; then
	echo "mingw32/ already present; nothing to do."
	exit 0
fi

echo "Fetching $PKG (~105 MB)..."
curl -sSL -o "$PKG" "$BASE/$PKG"
curl -sSL -o "$PKG.sha256" "$BASE/$PKG.sha256"

# The published .sha256 names the file, so check it rather than trusting the
# download: a truncated or MITM'd archive would otherwise unpack as a subtly
# broken compiler, which is far worse to debug than a failed download.
echo "Verifying checksum..."
if command -v sha256sum >/dev/null 2>&1; then
	expected=$(cut -d' ' -f1 < "$PKG.sha256")
	actual=$(sha256sum "$PKG" | cut -d' ' -f1)
	if [ "$expected" != "$actual" ]; then
		echo "CHECKSUM MISMATCH: expected $expected, got $actual" >&2
		exit 1
	fi
	echo "OK: $actual"
else
	echo "warning: sha256sum unavailable, skipping verification" >&2
fi

SEVENZIP="/c/Program Files/7-Zip/7z.exe"
if [ ! -x "$SEVENZIP" ]; then
	echo "7-Zip not found at $SEVENZIP; install it or unpack $PKG by hand." >&2
	exit 1
fi

echo "Unpacking (~943 MB)..."
"$SEVENZIP" x -y -bso0 -bsp0 "$PKG"

./mingw32/bin/gcc.exe --version | head -1
echo "Done. env.sh exports this as NS_HOST_CC."
