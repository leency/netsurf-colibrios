#!/bin/bash
# CI build (Linux, image colibrios/kolibri-toolchain): .gitea/workflows/netsurf.yaml.
# Third-party libs (ffmpeg, freetype, ...), the toolchain lib dir and
# the SDK headers come prebuilt in kosdeps.tgz; built here is what lives in git:
# mbedTLS (leency/libs), NetSurf libs, quickjs-ng, the mods and the browser.
# Output: out/netsurf.zip (release layout, enable_log:0), out/netsurf-sym.zip.
set -eu
cd "$(dirname "$0")"
ROOT="$PWD"
chmod +x ./*.sh   # committed from Windows without the x bit
: "${KOSDEPS_URL:=http://builds.colibrios.org/ci/netsurf-kosdeps.tgz}"

if [ ! -d kosdeps ]; then
	curl -fsSL "$KOSDEPS_URL" | tar xz
fi
rm -rf inst
cp -r kosdeps/inst .
mkdir -p fonts/freetype-src
cp -r kosdeps/fonts/freetype-src/. fonts/freetype-src/
sed -i "s#^prefix=.*#prefix=$ROOT/inst#" inst/lib/pkgconfig/*.pc
# The toolchain image has no libapp.a & co.: use the dev box's lib dir.
. ./env.sh
rm -rf "$TC/lib.ci"; [ -d "$TC/lib" ] && mv "$TC/lib" "$TC/lib.ci"
cp -r kosdeps/tclib "$TC/lib"
[ -d "$TC/lib.ci/gcc" ] && cp -rn "$TC/lib.ci/gcc" "$TC/lib/"

./build-mbedtls.sh   # replaces the 3.6 one in kosdeps inst/

# nsgenbind host tool (hosttools/nsgenbind.exe on Windows)
NG=$BUNDLE/nsgenbind; G=build/nsgenbind; mkdir -p $G
bison -d -p nsgenbind_ -o $G/nsgenbind-parser.c $NG/src/nsgenbind-parser.y
bison -d -p webidl_ -o $G/webidl-parser.c $NG/src/webidl-parser.y
flex --header-file=$G/nsgenbind-lexer.h -o $G/nsgenbind-lexer.c $NG/src/nsgenbind-lexer.l
flex --header-file=$G/webidl-lexer.h -o $G/webidl-lexer.c $NG/src/webidl-lexer.l
env -u CPATH gcc -O1 -DYYDEBUG=1 -o hosttools/nsgenbind -I$NG/src -I$G -I$NG/include \
	$(ls $NG/src/*.c | grep -v '/main\.c$') $G/*.c

./build-libs.sh | tee build-libs.log
grep -q "^FAILED: none" build-libs.log
./build-quickjs.sh
./build-ns.sh -j"$(nproc)"

NB=netsurf-all-3.11/netsurf
RES=$NB/frontends/kolibrios/res
O=out/netsurf
rm -rf out; mkdir -p $O/lib $O/res/cursors $O/res/fonts
cp $NB/nskolibrios $O/netsurf
cp $NB/lib/ffmod.dll $NB/lib/avmod.dll $NB/lib/lottiemod.dll $O/lib/
cp $RES/*.css $RES/*.html $RES/*.png $RES/Messages $O/res/
rm -f $O/res/netsurf_logo_big.png
cp $RES/fonts/*.ttf $O/res/fonts/
cp $RES/cursors/*.png $O/res/cursors/
for f in adblock.dat probe.js prescript.js; do
	[ -f $RES/$f ] && cp $RES/$f $O/res/
done
sed 's/^enable_log:.*/enable_log:0/' $RES/settings.cfg > $O/res/SETTINGS.CFG
(cd out/netsurf && zip -qr9 ../netsurf.zip .)   # no top folder: unpacked into /tmp0/1/netsurf/
mkdir -p out/sym
cp $NB/nskolibrios.elf ns.map out/sym/ 2>/dev/null || true
for m in ffmod avmod lottiemod; do
	cp $NB/build/$m/$m.sym.dll out/sym/ 2>/dev/null || true
done
(cd out && zip -qr9 netsurf-sym.zip sym)
ls -l out/*.zip
