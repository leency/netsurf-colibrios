#!/bin/sh
# Build the NetSurf 3.11 ColibriOS frontend (TARGET=kolibrios).
# Usage: ./build-ns.sh [extra make args]   (e.g. clean, -j4, V=1)
set -u
cd "$(dirname "$0")"
. ./env.sh
# CPATH is needed to build the component libs (build-libs.sh) but here it would
# leak the ColibriOS newlib headers into the HOST tools (tcc-built
# split-messages etc.), breaking them. Target .c files get the newlib/inst
# includes from the frontend Makefile's CFLAGS instead, so drop CPATH.
unset CPATH
cd "$BUNDLE/netsurf"

# Regenerate res/Messages from resources/FatMessages.
#
# Makefile.config sets MESSAGES_LANGUAGES := (empty) because the host
# split-messages C tool needs unistd.h, which the tcc host compiler lacks --
# so make never builds it and the frontend ships a pre-built file instead.
# That file silently went stale: it was generated from an older NetSurf and
# lacked 36 keys added since (FetchErrorTitle, Backtoprevious, TryAgain, the
# whole SSLCertErr* set, KiBytes/MiBytes...), which rendered on the error,
# SSL-warning, timeout and login pages as raw key names. The perl version of
# the same tool has no such dependency, so run it here and keep the shipped
# file in step with the tree. Same options make uses (-p any -f messages -z).
if command -v perl >/dev/null 2>&1; then
	if [ resources/FatMessages -nt frontends/kolibrios/res/Messages ]; then
		echo "MSGSPLIT: Language: en Filter: any"
		# The tool refuses to write an existing file ("File exists"),
		# which is why the Makefile rule does $(RM) $@ first. Build a
		# temporary and move it into place only on success, so a
		# failure leaves the shipped file intact rather than truncated.
		rm -f frontends/kolibrios/res/Messages.tmp
		if perl tools/split-messages.pl -l en -p any -f messages -z \
			-o frontends/kolibrios/res/Messages.tmp \
			resources/FatMessages
		then
			mv -f frontends/kolibrios/res/Messages.tmp \
			      frontends/kolibrios/res/Messages
		else
			rm -f frontends/kolibrios/res/Messages.tmp
			echo "WARNING: split-messages failed; keeping existing Messages"
		fi
	fi
else
	echo "WARNING: perl not found; res/Messages not regenerated"
fi

# <video> is lib/ffmod.dll and AVIF is lib/avmod.dll, built outside make
# (build-ffmod.sh says why). They also regenerate frontends/kolibrios/
# ffmod_imports.h and avmod_imports.h, which the browser is compiled against,
# so they have to go first. Not for `clean`.
case " $* " in
*" clean "*) ;;
*) "$NS_ROOT/build-ffmod.sh" || exit 1
   "$NS_ROOT/build-avmod.sh" || exit 1
   "$NS_ROOT/build-lottiemod.sh" || exit 1 ;;
esac

exec "$NS_MAKE" TARGET=kolibrios \
  NETSURF_FS_BACKING_STORE=YES \
  CC=kos32-gcc \
  LD="$TC/bin/kos32-ld$NS_EXE" \
  BUILD_CC="$NS_BUILD_CC" \
  BUILD_LDFLAGS="$NS_BUILD_LDFLAGS" \
  PKG_CONFIG=pkg-config \
  PKGCONFIG=pkg-config \
  HOST_CC="$NS_BUILD_CC" \
  "$@"
