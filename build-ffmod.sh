#!/bin/sh
# Build lib/ffmod.dll: the <video> decoder -- frontends/kolibrios/ffmod/ffmod.c
# and the static ffmpeg from build-ffmpeg.sh -- as a PE DLL the browser maps on
# the first <video> (kolibri_media.c, with its own loader in kolibri_pedll.c).
#
# build-ns.sh runs this ahead of make. It only rebuilds when an input is newer
# than the DLL; `./build-ffmod.sh -f` forces it.
#
# The DLL imports its C library from the BROWSER, not from libc.dll (which
# this statically linked browser does not have, and whose loader it could not
# use anyway):
#   1. ffmod.c and the archives are linked relocatably (ld -r), which pulls in
#      exactly the archive members a static link would;
#   2. whatever is still undefined after that is the C library the module
#      needs. That list becomes an import library (a .def through the host
#      mingw dlltool) the DLL links against, and ffmod_imports.h, the table
#      the browser answers those imports from (kolibri_ffmod_host.c);
#   3. the DLL is linked with the SDK's own dll.lds.
# When the list changes -- a rebuilt ffmpeg needing one more libc function --
# ffmod_imports.h changes with it and make recompiles the browser's table. A
# browser built before that refuses the new DLL at load and names the symbol.
set -eu
cd "$(dirname "$0")"
. ./env.sh
# As in build-ns.sh: the include paths are given explicitly below.
unset CPATH

NB="$BUNDLE/netsurf"
FE="$NB/frontends/kolibrios"
SRC="$FE/ffmod/ffmod.c"
# The MSE byte stream parser and frame store (no ffmpeg in it).
SRC_MSE="$FE/ffmod/ffmse.c"
OBJ="$NB/build/ffmod"
OUT="$NB/lib"
DLL="$OUT/ffmod.dll"
HDR="$FE/ffmod_imports.h"
MINGW="${NS_MINGW:-$HOSTTOOLS/mingw32/bin}"
SDK="$NS_SDK"
LDS="$SDK/newlib/dll.lds"

# Same order as the browser's link group used: avformat calls avcodec, and
# both swscale and swresample call avutil. libgcc for the 64-bit division
# helpers, which the module carries itself rather than importing.
ARCHIVES="$INST/lib/libavformat.a $INST/lib/libavcodec.a \
	$INST/lib/libswscale.a $INST/lib/libswresample.a \
	$INST/lib/libavutil.a $TC/lib/libsound.a $TC/lib/libgcc.a"

if [ -f "$DLL" ] && [ "${1:-}" != "-f" ]; then
	stale=
	for f in "$SRC" "$SRC_MSE" "$FE/ffmod/ffmse.h" \
		 "$FE/kolibri_ffmod.h" "$FE/kolibri_media.h" \
		 "$FE/kolibri_inttypes.h" $ARCHIVES build-ffmod.sh; do
		if [ "$f" -nt "$DLL" ]; then
			stale="$f"
			break
		fi
	done
	if [ -z "$stale" ]; then
		echo "  FFMOD up to date: lib/ffmod.dll"
		exit 0
	fi
	echo "  FFMOD rebuild: $stale is newer"
fi

mkdir -p "$OBJ" "$OUT"
rm -f "$OBJ/ffmod.o" "$OBJ/ffmse.o" "$OBJ/ffmod_r.o" "$OBJ/ffmod.sym.dll" \
	"$DLL"

# The flags the frontend Makefile compiled the same code with, less what only
# the browser needs.
for src in "$SRC" "$SRC_MSE"; do
	obj="$OBJ/$(basename "$src" .c).o"
	echo "  CC    ffmod/$(basename "$src")"
	kos32-gcc -c -O2 -g -std=c99 -fno-ident \
		-include "$FE/kolibri_inttypes.h" \
		-I"$NB/frontends" -I"$NEWLIB" -I"$INST/include" \
		-I"$SDK/sound/include" \
		-D_KOLIBRIOS -DSTATIC_LIBC \
		-U_Win32 -U_WIN32 -U__BSD_VISIBLE \
		-D_BSD_SOURCE -D_DEFAULT_SOURCE -D_XOPEN_SOURCE=700 \
		-D_POSIX_C_SOURCE=200809L \
		-Wall \
		-o "$obj" "$src"
done

echo "  LD -r ffmod_r.o"
kos32-ld -r -o "$OBJ/ffmod_r.o" "$OBJ/ffmod.o" "$OBJ/ffmse.o" \
	--start-group $ARCHIVES --end-group

# What is left undefined is what the browser has to provide. Every entry has
# to be a plain cdecl C function: a `__imp_` reference is a dllimport the
# browser has no table for, an `@` is stdcall (a name mangling dlltool would
# need telling about), and data cannot be bound through the IAT at all -- the
# one datum ffmpeg reads, newlib's __ctype_ptr__, is defined in ffmod.c for
# that reason. The browser's loader would refuse such a DLL anyway; this says
# so at build time, by name.
"$MINGW/nm.exe" -u "$OBJ/ffmod_r.o" | awk '{print $NF}' | sort -u \
	> "$OBJ/undef.txt"
bad=$(grep -E '^__imp_|@' "$OBJ/undef.txt" || true)
bad="$bad$(grep -vE '^_[A-Za-z_][A-Za-z0-9_]*$' "$OBJ/undef.txt" || true)"
if [ -n "$bad" ]; then
	echo "FFMOD: imports the browser cannot bind:" >&2
	echo "$bad" >&2
	exit 1
fi
sed 's/^_//' "$OBJ/undef.txt" > "$OBJ/imports.txt"

# The import library. The DLL name is only a label -- the browser's resolver
# answers every import itself -- but it is what the loader's messages print.
{
	echo "LIBRARY netsurf"
	echo "EXPORTS"
	cat "$OBJ/imports.txt"
} > "$OBJ/nskhost.def"
"$MINGW/dlltool.exe" -m i386 --as="$MINGW/as.exe" \
	-d "$OBJ/nskhost.def" -l "$OBJ/libnskhost.a"

# The one export, by .def file. __declspec(dllexport) in ffmod.c is not
# enough on its own: it travels as a directive in .drectve, which dll.lds
# discards, and with no export left ld falls back to exporting every symbol
# (97 KB of table naming all of ffmpeg).
{
	echo "EXPORTS"
	echo "	nskm_get_api"
} > "$OBJ/ffmod.def"

# The DLL is linked from the archives themselves, NOT from ffmod_r.o. `ld -r`
# drops every .drectve section, and ffmpeg's aligned tables are common
# symbols whose alignment travels only there (-aligncomm): linked from the
# relocatable object, ff_cos_32 and the other DECLARE_ALIGNED(32) FFT tables
# landed 4-byte aligned in .bss, and the first AAC frame died on a vmovaps
# (the SSE path does the same with movaps). ffmod_r.o is only for the import
# list above -- the member set is the same either way.
#
# --disable-auto-import makes any data import a link error instead of an
# auto-import pseudo-relocation, which nothing here would ever apply. -S keeps
# the symbol table (a fault inside the module is symbolised against this
# copy, less the base the log prints) but not the DWARF, which dll.lds only
# partly discards.
echo "  LD    lib/ffmod.dll"
kos32-ld -shared -T "$LDS" --image-base 0 --entry _nskm_entry \
	--disable-auto-import --disable-runtime-pseudo-reloc \
	-S -Map "$OBJ/ffmod.map" \
	-o "$OBJ/ffmod.sym.dll" "$OBJ/ffmod.def" "$OBJ/ffmod.o" "$OBJ/ffmse.o" \
	--start-group $ARCHIVES --end-group "$OBJ/libnskhost.a"
kos32-strip -s -o "$DLL" "$OBJ/ffmod.sym.dll"

"$MINGW/objdump.exe" -p "$DLL" > "$OBJ/ffmod.pe.txt"
if ! grep -q 'nskm_get_api' "$OBJ/ffmod.pe.txt"; then
	echo "FFMOD: $DLL does not export nskm_get_api" >&2
	rm -f "$DLL"
	exit 1
fi

{
	echo "/* Generated by build-ffmod.sh from what lib/ffmod.dll leaves"
	echo " * undefined -- do not edit. See kolibri_ffmod_host.c. */"
	sed 's/.*/NSKM_IMPORT(&)/' "$OBJ/imports.txt"
} > "$OBJ/ffmod_imports.h"
if ! cmp -s "$OBJ/ffmod_imports.h" "$HDR"; then
	cp "$OBJ/ffmod_imports.h" "$HDR"
	echo "  FFMOD import list changed: the browser must be rebuilt with it"
fi

echo "  FFMOD lib/ffmod.dll: $(wc -c < "$DLL") bytes," \
	"$(wc -l < "$OBJ/imports.txt") imports"
