#!/bin/sh
# Stage the built nskolibrios + resources and build the FAT16 test image.
# Run AFTER ./build-ns.sh. QEMU must not be holding netsurf311.img open.
set -eu
cd "$(dirname "$0")"
NB=netsurf-all-3.11/netsurf
RES="$NB/frontends/kolibrios/res"

rm -rf deploy
mkdir -p deploy/res deploy/res/cursors deploy/res/fonts
cp "$NB/nskolibrios" deploy/netsurf

# The kernel's load_file() refuses any executable over 16 MiB (kernel
# core/dll.inc: `cmp eax, 1024*1024*16 / ja .fail`) and the Run dialog shows
# it as "File not found". The binary crossed that line on 2026-08-26.
python tools/checksize.py deploy/netsurf || exit 1

# Modules the browser maps on demand (kolibri_pedll.c) live in lib/, next to
# res/. lib/ffmod.dll is <video>: without it the browser runs and every video
# stays on its poster, with "MEDIA ffmod.dll not loaded" in the log.
mkdir -p deploy/lib
if [ -f "$NB/lib/ffmod.dll" ]; then
	cp "$NB/lib/ffmod.dll" deploy/lib/
else
	echo "WARNING: $NB/lib/ffmod.dll missing, <video> will not play" \
	     "(./build-ffmod.sh)"
fi
# lib/avmod.dll is AVIF: without it every AVIF image is a broken image, with
# "AVIF avmod.dll not loaded" in the log.
if [ -f "$NB/lib/avmod.dll" ]; then
	cp "$NB/lib/avmod.dll" deploy/lib/
else
	echo "WARNING: $NB/lib/avmod.dll missing, AVIF images will not show" \
	     "(./build-avmod.sh)"
fi
# lib/lottiemod.dll is Telegram's .tgs stickers ("TGS ... not loaded").
if [ -f "$NB/lib/lottiemod.dll" ]; then
	cp "$NB/lib/lottiemod.dll" deploy/lib/
else
	echo "WARNING: $NB/lib/lottiemod.dll missing, .tgs stickers will not" \
	     "show (./build-lottiemod.sh)"
fi
cp "$RES"/*.css "$RES"/*.html "$RES"/*.png "$RES"/Messages deploy/res/
# The big logo is a source asset kept next to the resources, not used by the
# browser: it stays in res/ but never goes into the image.
rm -f deploy/res/netsurf_logo_big.png
# Faces live in their own directory; fb_new_face() looks in res/fonts first.
# Only the .ttf go -- res/fonts/glyph_data belongs to the internal bitmap font,
# which is compiled in and never reads it from disk.
cp "$RES"/fonts/*.ttf deploy/res/fonts/
# Ad/tracker blocklist (tools/build-adblock.py). Optional: without it the
# blocker stays inactive and every request goes through.
if [ -f "$RES"/adblock.dat ]; then cp "$RES"/adblock.dat deploy/res/; fi
cp "$RES"/cursors/*.png deploy/res/cursors/
# Optional settings.cfg (start page / options) if present in the resource dir.
[ -f "$RES"/settings.cfg ] && cp "$RES"/settings.cfg deploy/res/

# F4 runs this against the loaded page; the browser reads it from res/.
[ -f "$RES"/probe.js ] && cp "$RES"/probe.js deploy/res/
# And this one runs in every realm before the page's own scripts, when it
# exists at all -- an ordering probe, see nsk_prescript_get().
[ -f "$RES"/prescript.js ] && cp "$RES"/prescript.js deploy/res/

# Bundle the web-stability autotest driver if it has been built, so the whole
# harness (netsurf + autotest) is present in the test image at /hd0/1/. Its URL
# list is compiled in, so the binary is the only thing to copy.
if [ -f autotest/autotest.kex ]; then
	cp autotest/autotest.kex deploy/autotest
elif [ -f /c/Kolibri/Work/webtest/autotest.kex ]; then
	cp /c/Kolibri/Work/webtest/autotest.kex deploy/autotest
fi

# Local test fixtures, so manual checks need no network. They live in their
# own directory rather than the image root: there are eighty of them against a
# handful of real files, and /hd0/1/ was becoming impossible to read.
# Relative links inside a fixture still resolve, since they all move together.
mkdir -p deploy/test
# `.sh` are ColibriOS Shell scripts (a `#SHS` signature, one command per
# line), not host scripts: they run in the guest as `/hd0/1/test/foo.sh`.
#
# Raster fixtures go too. Without them tests/gradalpha.html (an alpha gradient
# over a SCALED bitmap) and tests/idiom.html (four aspect-ratio idioms around
# an <img>) both rendered alt text and measured nothing -- the pages were
# fine, the image simply never reached the image.
for f in tests/*.html tests/*.htm tests/*.css tests/*.js tests/*.mjs \
	 tests/*.json tests/*.svg tests/*.sh tests/*.png tests/*.gif \
	 tests/*.jpg; do
	[ -f "$f" ] && cp "$f" deploy/test/
done
# Fixtures that are a directory of their own (a saved page plus its assets).
# `_`-prefixed ones are host-side working directories (tools/testsrv.py drops
# collected results in tests/_results) and have no business in the image.
for d in tests/*/; do
	case "${d#tests/}" in _*) continue;; esac
	[ -d "$d" ] && cp -r "$d" deploy/test/
done

# Minimum image size in MB. The autotest writes a full-page PNG, a .sts and a
# whole nsdbg.txt copy per URL under /hd0/1/test_results -- with ~150 URLs and
# logs running to megabytes on the heavy pages, 300 MB ran out mid-run, so the
# image is built at 700 MB (build_fat16.py switches to 16 KiB clusters above
# 480 MB; FAT16's 65524-cluster ceiling puts the wall at ~1 GB). Set to 0 for a
# content-sized (small) image once testing is done.
IMG_MIN_MB=800

# Keep what the guest wrote about ITSELF across the rebuild.
#
# build_fat16.py makes a brand-new image out of deploy/, so every file the
# guest created in the old one goes -- and profile/ is where localStorage
# lives. So each deploy quietly logged the browser out of every site it had
# a session with. web.telegram.org made that visible: its launcher keeps the
# client it picked in a `kz_version` key next to the session, so losing the
# profile did not merely log Telegram out, it moved the browser from the /a
# client (logged in, chats open) to /k, and then wrote "K" back so it stayed
# there. That reads as the browser breaking, and it was a deploy doing it.
#
# Only profile/. logs/ is diagnostic output and cache/ is a cache; both are
# meant to be thrown away with the image.
#
# `./deploy.sh --fresh` skips it, which is the A/B for "is the page confused
# by what a previous run left in localStorage": with the profile gone every
# site starts as it would in a browser that has never been there.
if [ "${1:-}" = "--fresh" ]; then
	echo "carry: --fresh, starting with an empty profile/"
else
	python tools/fat16_carry.py netsurf311.img deploy profile
fi

python /c/Kolibri/tools/build_fat16.py deploy netsurf311.img "$IMG_MIN_MB"

# Keep the symbol-bearing binary for exactly the build that went into the
# image, NEXT to the image rather than in it. The deployed NETSURF is a flat
# KOS32 executable with no symbol table, so a page fault can only be turned
# into a function name via nskolibrios.elf -- and the next build overwrites
# that. One rebuild between a crash and reading its log is enough to make
# tools/sym.py answer confidently and wrongly (the code moves, the addresses
# do not), which is worse than not answering: symbolize against this copy.
if [ -f "$NB/nskolibrios.elf" ]; then
	cp "$NB/nskolibrios.elf" netsurf311.elf
fi
# The same for the video DLL: the symbol-bearing copy of exactly the build in
# the image. The log's "MEDIA ffmod.dll base=" line is what to subtract.
if [ -f "$NB/build/ffmod/ffmod.sym.dll" ]; then
	cp "$NB/build/ffmod/ffmod.sym.dll" netsurf311-ffmod.dll
fi
# And for AVIF, against the log's "AVIF .../avmod.dll base=" line.
if [ -f "$NB/build/avmod/avmod.sym.dll" ]; then
	cp "$NB/build/avmod/avmod.sym.dll" netsurf311-avmod.dll
fi
# And for .tgs stickers, against "TGS .../lottiemod.dll base=".
if [ -f "$NB/build/lottiemod/lottiemod.sym.dll" ]; then
	cp "$NB/build/lottiemod/lottiemod.sym.dll" netsurf311-lottiemod.dll
fi

echo "Image ready: netsurf311.img  (run run-netsurf311.bat to boot QEMU)"
