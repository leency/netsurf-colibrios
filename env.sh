# Shared environment for the NetSurf 3.11 ColibriOS port.
# Source this before building:  . ./env.sh
NS_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)"
BUNDLE="$NS_ROOT/netsurf-all-3.11"
INST="$NS_ROOT/inst"                 # cross install prefix for the ColibriOS libs
TC="/c/MinGW/msys/1.0/home/autobuild/tools/win32"
FAKEBIN="$TC/bin"   # (was scummvm-port/fakebin, now gone); make.exe is on PATH
HOSTTOOLS="$NS_ROOT/hosttools"              # tcc host compiler + real pkg-config

# HOSTTOOLS first so our pkg-config wins over fakebin's hardcoded-old-path stub.
export PATH="$HOSTTOOLS:$FAKEBIN:$TC/bin:$PATH"
export SHELL=/usr/bin/sh

# Host (native Windows) C compiler for codegen tools (libcss gen_parser, etc.)
export NS_BUILD_CC="$HOSTTOOLS/tcc/tcc.exe"
# Second host compiler: real mingw-w64 gcc (i686, matching the 32-bit target).
# tcc is fine for the small codegen tools above but miscompiles QuickJS, so the
# JS host harness must use this one. Fetch with hosttools/fetch-mingw.sh; it is
# .gitignore'd, so this may not exist -- consumers should check before using.
export NS_HOST_CC="$HOSTTOOLS/mingw32/bin/gcc.exe"
# Real pkg-config that reads our inst/lib/pkgconfig .pc files
export PKG_CONFIG="$HOSTTOOLS/pkg-config"
export PKG_CONFIG_PATH="$INST/lib/pkgconfig"

# newlib C headers live in the ColibriOS tree, not in the toolchain.
# Inject them via CPATH so kos32-gcc finds <stdlib.h> etc. WITHOUT clobbering
# each lib's own -Iinclude/ (a CFLAGS= on the make cmdline would override those).
NEWLIB="/c/kolibrios/contrib/sdk/sources/newlib/libc/include"
# Also expose inst/include so every already-built lib's headers resolve for
# dependents (libcss->libwapcaplet, libdom->libhubbub, ...) even if a lib's
# pkg-config cflags don't propagate. CPATH dirs are searched AFTER -I, so each
# lib's own include/ still wins.
# expat headers for libdom's XML binding (libexpat.a already in toolchain lib).
EXPAT_INC="/c/kolibrios/contrib/sdk/sources/expat/lib"
export CPATH="$INST/include:$NEWLIB:$EXPAT_INC"
export NEWLIB EXPAT_INC

# Cross toolchain (kos32-gcc reports -dumpmachine = mingw32)
export NS_CC="kos32-gcc"
export NS_AR="kos32-ar"
export NS_HOST="mingw32"

export NS_ROOT BUNDLE INST TC FAKEBIN

# Tools that differ per host. Windows (MSYS) is the dev box; Linux is CI
# (.gitea/workflows/netsurf.yaml), which unpacks the prebuilt third-party
# libs, the toolchain lib dir and the SDK headers into $KOSDEPS.
NS_SDK="/c/kolibrios/contrib/sdk/sources"
NS_MAKE=make.exe
NS_EXE=.exe
NS_BISON="$HOSTTOOLS/bison"
NS_FLEX="$HOSTTOOLS/flex"
NS_BUILD_LDFLAGS="$HOSTTOOLS/shim/hostshim.o"
if [ "$(uname -s)" = Linux ]; then
	KOSDEPS="${KOSDEPS:-$NS_ROOT/kosdeps}"
	TC="${KOS_TC:-/root/autobuild/tools/win32}"
	NS_SDK="$KOSDEPS/sdk"
	NS_MAKE=make
	NS_EXE=
	NS_BISON=/usr/bin/bison
	NS_FLEX=/usr/bin/flex
	NS_BUILD_LDFLAGS=
	# host gcc reads CPATH (ColibriOS newlib headers); tcc does not
	NS_BUILD_CC="env -u CPATH gcc"
	NS_HOST_CC=gcc
	# Scripts call $MINGW/nm.exe etc.: map them onto binutils-mingw-w64-i686.
	NS_MINGW="$NS_ROOT/build/ci-bin"
	mkdir -p "$NS_MINGW"
	for t in nm dlltool as objdump; do
		ln -sf "$(command -v i686-w64-mingw32-$t)" "$NS_MINGW/$t.exe"
	done
	NEWLIB="$NS_SDK/newlib/libc/include"
	EXPAT_INC="$NS_SDK/expat/lib"
	export CPATH="$INST/include:$NEWLIB:$EXPAT_INC"
	export PATH="$HOSTTOOLS:$TC/bin:$PATH"
	export NS_BUILD_CC NS_HOST_CC NEWLIB EXPAT_INC NS_MINGW KOSDEPS
fi
export NS_SDK NS_MAKE NS_EXE NS_BISON NS_FLEX NS_BUILD_LDFLAGS TC
