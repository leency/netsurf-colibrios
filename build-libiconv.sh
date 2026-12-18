#!/bin/sh
# Build GNU libiconv 1.14 for ColibriOS into inst/lib/libiconv.a, without the
# encodings no browser decodes.
#
# Why: the toolchain's prebuilt libiconv.a carries every encoding libiconv
# has, all in one 900 KB iconv.o the linker cannot thin -- the table of all
# encodings references every converter. Some of it is text no browser will
# ever ask for (VISCII, Mac-Greek, HP-Roman8, EUC-TW, JOHAB, ISO-2022-JP-2,
# UTF-7, ...), sitting in an executable the kernel refuses past 16 MiB.
#
# Why so carefully: this is not a fallback decoder. libparserutils is built
# WITH its iconv filter, so every document NetSurf loads is decoded here. Only
# what the WHATWG Encoding Standard does not know at all is removed -- see
# tools/iconv-webonly.py for the list and for what is deliberately kept.
#
# Same version as the prebuilt (its _libiconv_version reads 0x010e), built
# the way the prebuilt was: no mbrtowc/wcrtomb, not relocatable, no DOS code
# pages, errno through newlib's ___errno -- the same errno libparserutils
# reads, which matters: parserutils tells an unknown encoding (EINVAL, so
# hubbub falls back to Windows-1252) from an out-of-memory by errno alone.
#
# Why a private copy rather than replacing the SDK's: that libiconv.a is in
# the toolchain lib/ every ColibriOS program on this machine links from. Same
# reasoning as build-libpng.sh -- build into inst/ and point only this
# frontend at it.
#
# The generated iconv.h is NOT installed. It #defines iconv_open to
# libiconv_open; NetSurf and libparserutils compile against newlib's plain
# <iconv.h>, and frontends/kolibrios/kolibri_stubs.c forwards the plain names
# to the prefixed ones. Putting this header in inst/include (which is on
# CPATH ahead of newlib) would change how both of them compile.
#
# The upstream tree is used exactly as unpacked -- no edits.
# libiconv-1.14/ is .gitignore'd, so re-fetch with:
#   curl -L -o libiconv-1.14.tar.gz \
#     https://ftp.gnu.org/pub/gnu/libiconv/libiconv-1.14.tar.gz
#   tar xzf libiconv-1.14.tar.gz
#
# Usage: ./build-libiconv.sh   (then rebuild NetSurf with ./build-ns.sh)
set -eu
cd "$(dirname "$0")"
. ./env.sh

VER=1.14
SRC="$NS_ROOT/libiconv-$VER"
OBJ="$SRC/obj-kos32"
GEN="$OBJ/gen"

[ -f "$SRC/lib/iconv.c" ] || { echo "no $SRC -- fetch and untar libiconv-$VER first"; exit 1; }

rm -rf "$OBJ"
mkdir -p "$GEN" "$INST/lib"

# encodings.def, aliases.h, canonical.h trimmed; iconv.c copied beside them
# so its quoted #includes resolve to these before the pristine lib/ ones.
python tools/iconv-webonly.py "$SRC/lib" "$GEN"

# config.h: configure cannot run against this toolchain, so take the template
# and define the handful of things that are true here. Everything left as
# #undef is genuinely absent (mbrtowc, wcrtomb, setlocale, nl_langinfo,
# relocation, the extra encodings).
sed -e 's/^#undef HAVE_STDDEF_H$/#define HAVE_STDDEF_H 1/' \
    -e 's/^#undef HAVE_STDLIB_H$/#define HAVE_STDLIB_H 1/' \
    -e 's/^#undef HAVE_STRING_H$/#define HAVE_STRING_H 1/' \
    -e 's/^#undef HAVE_VISIBILITY$/#define HAVE_VISIBILITY 0/' \
    -e 's/^#undef WORDS_LITTLEENDIAN$/#define WORDS_LITTLEENDIAN 1/' \
    "$SRC/lib/config.h.in" > "$GEN/config.h"
for d in HAVE_STDDEF_H HAVE_STDLIB_H HAVE_STRING_H HAVE_VISIBILITY WORDS_LITTLEENDIAN; do
	grep -q "^#define $d " "$GEN/config.h" || { echo "config.h: $d not set"; exit 1; }
done

# iconv.h: newlib has mbstate_t, wchar_t and EILSEQ (138).
sed -e 's/@DLL_VARIABLE@//' \
    -e 's/@EILSEQ@/138/' \
    -e 's/@ICONV_CONST@//' \
    -e 's/@USE_MBSTATE_T@/1/' \
    -e 's/@BROKEN_WCHAR_H@/0/' \
    -e 's/@HAVE_WCHAR_T@/1/' \
    "$SRC/include/iconv.h.in" > "$GEN/iconv.h"
if grep -n '@[A-Z_]*@' "$GEN/iconv.h"; then
	echo "iconv.h: unsubstituted placeholders above"; exit 1
fi

# libcharset is not built. iconv_open("") is the only caller of
# locale_charset(), NetSurf never makes that call, and the SDK's prebuilt
# answered "UTF-8" from a stub just like this one.
cat > "$GEN/localcharset.h" <<'EOF'
#ifndef _LOCALCHARSET_H
#define _LOCALCHARSET_H
extern const char *locale_charset (void);
#endif
EOF
cat > "$GEN/localcharset_stub.c" <<'EOF'
#include "localcharset.h"
const char *locale_charset (void) { return "UTF-8"; }
EOF

# -U_WIN32 &c: kos32-gcc is a MinGW build and predefines them, which would
# switch on libiconv's DOS code pages (USE_DOS in iconv.c) -- not web
# encodings, and not in the prebuilt either. Same flags build-libpng.sh uses.
# The DEFS are upstream lib/Makefile.in's, less the relocation ones.
CFLAGS_ICONV="-O2 -fno-asynchronous-unwind-tables -fno-unwind-tables \
-U_Win32 -U_WIN32 -U__MINGW32__ -U__WIN32__ -UWIN32 \
-DBUILDING_LIBICONV -DIN_LIBRARY -DNO_XMALLOC \
-I$GEN -I$SRC/lib"

echo "libiconv $VER (web encodings only) -> $INST/lib/libiconv.a"
# One at a time: a failed compile must stop here, not leave a stale .o to link.
kos32-gcc $CFLAGS_ICONV -c "$GEN/iconv.c" -o "$OBJ/iconv.o"
kos32-gcc $CFLAGS_ICONV -c "$GEN/localcharset_stub.c" -o "$OBJ/localcharset_stub.o"

rm -f "$INST/lib/libiconv.a"
kos32-ar rcs "$INST/lib/libiconv.a" "$OBJ/iconv.o" "$OBJ/localcharset_stub.o"

echo "  $(wc -c < "$INST/lib/libiconv.a") bytes"
echo "Done. Rebuild NetSurf with ./build-ns.sh"
