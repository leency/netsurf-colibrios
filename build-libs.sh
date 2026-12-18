#!/bin/sh
# Build all NetSurf 3.11 core component libs with kos32-gcc into $INST.
# Usage: . ./env.sh first is NOT needed - this sources it itself.
set -u
cd "$(dirname "$0")"
. ./env.sh

# Dependency order. libnsfb is built last (ColibriOS surface backend added later).
LIBS="libnslog libwapcaplet libparserutils libutf8proc libhubbub libcss libdom \
      libnsbmp libnsgif librosprite libnsutils libnspsl libsvgtiny libnsfb"

# Ensure buildsystem is installed into the prefix (idempotent).
"$NS_MAKE" -C "$BUNDLE/buildsystem" install PREFIX="$INST" Q= >/dev/null 2>&1

mk() {
  "$NS_MAKE" -C "$BUNDLE/$1" "$2" \
    PREFIX="$INST" NSSHARED="$INST/share/netsurf-buildsystem" \
    CC="$NS_CC" AR="$NS_AR" BUILD_CC="$NS_BUILD_CC" BUILD="$NS_HOST" HOST="$NS_HOST" \
    PKG_CONFIG="$PKG_CONFIG" BISON="$NS_BISON" FLEX="$NS_FLEX" \
    NSFB_KOLIBRI_AVAILABLE=yes \
    COMPONENT_TYPE=lib-static WARNFLAGS='-Wall -W -Wno-error' \
    Q= 2>&1
}

FAILED=""
for L in $LIBS; do
  echo "==================== $L ===================="
  if [ "${1:-}" = "clean" ]; then mk "$L" distclean >/dev/null 2>&1; continue; fi
  OUT="$(mk "$L" install)"
  if echo "$OUT" | grep -qE "Error [0-9]+|fatal error|\*\*\*"; then
    echo "$OUT" | grep -iE "error|undefined|No such|\*\*\*" | head -15
    echo ">>> FAILED: $L"
    FAILED="$FAILED $L"
  else
    echo "$OUT" | tail -2
    echo ">>> OK: $L"
  fi
done
echo
echo "==================== SUMMARY ===================="
ls -la "$INST/lib/"*.a 2>/dev/null
echo "FAILED:${FAILED:- none}"
