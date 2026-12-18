#
# Makefile for the NetSurf ColibriOS frontend (fork of the framebuffer frontend)
#
# Built with the kos32-gcc cross toolchain into a raw MENUET02 image. No
# pkg-config for the frontend libs; no libcurl (custom http.obj fetcher); font
# via external freetype (sans.ttf). See project_netsurf311_port memory.
#
# libc is linked STATICALLY (libapp.a), so the binary imports nothing and runs
# without /sys/lib/libc.obj. -DSTATIC_LIBC is what makes that work: newlib.h
# turns it into BUILD_LIBC, which empties the __IMPORT attribute. Without it,
# ctype.h's `extern __IMPORT char *__ctype_ptr__` is dllimport, so any file
# using isalpha()/isdigit() emits __imp____ctype_ptr__ -- a symbol only
# libc.dll.a defines. Pulling that import library in also dragged printf,
# puts, putchar, pow, modf, atof and __srget_r out of libc.dll, even though
# libapp.a defines every one of them statically.
# The only remaining runtime deps are loaded by hand via fn68.19:
# /sys/lib/http.obj (loadhttp.obj) and /sys/lib/network.obj (loadnet.obj).
#

# ----------------------------------------------------------------------------
# Paths
# ----------------------------------------------------------------------------
# TC and NS_SDK come from env.sh (Linux CI paths differ).
TC          ?= /c/MinGW/msys/1.0/home/autobuild/tools/win32
NS_SDK      ?= /c/kolibrios/contrib/sdk/sources
NSK_TCLIB   := $(TC)/lib

# The port root, derived from where this file sits rather than written out:
# .../<port>/netsurf-all-3.11/netsurf/frontends/kolibrios/Makefile. It used to
# be the absolute path of the checkout, which meant a build in a git worktree
# silently linked the MAIN checkout's component libraries -- so a fix to
# libdom or libcss made there was compiled, installed, and then thrown away at
# the link, and the change appeared to have no effect at all.
NSK_PORT    := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../../../..)
NSK_INST    := $(NSK_PORT)/inst
NSK_NEWLIB  := $(NS_SDK)/newlib/libc/include
NSK_SDK     := $(NS_SDK)
NSK_MBEDTLS := $(NSK_INST)/include

# libpng and libjpeg come from our own builds (../../build-libpng.sh and
# ../../build-libjpeg.sh), for the same reason as FreeType below: the toolchain
# ships libpng 1.6.5 (2013) and IJG libjpeg 6b (1998) as prebuilt archives that
# every other ColibriOS program links, so they are replaced privately under
# inst/ rather than system-wide. Headers come from inst/include too -- they must
# match the archives, and jconfig.h in particular is generated per-build. Only
# zlib.h is still taken from the SDK; libz.a is unchanged.

# FreeType comes from our own build (../../build-freetype.sh), not from the
# ColibriOS SDK. The SDK ships 2.5.0 from June 2013 as a prebuilt
# libfreetype.a in the toolchain lib dir, which every other ColibriOS program
# links -- so rather than replace it system-wide, build 2.14.x privately into
# inst/ and point only this frontend at it.
NSK_FT      := $(NSK_PORT)/fonts/freetype-src/freetype-2.14.3
NSK_FT_LIB  := $(NSK_INST)/lib/libfreetype.a

# ----------------------------------------------------------------------------
# Compiler flags
# ----------------------------------------------------------------------------
# This newlib's <inttypes.h> is MS-flavoured (PRIx32 -> "I32x") while its
# printf is not; see kolibri_inttypes.h.  Force-include the repair into
# every translation unit rather than hand-edit ~150 call sites.
CFLAGS += -include frontends/kolibrios/kolibri_inttypes.h
CFLAGS += -I$(NSK_NEWLIB) -I$(NSK_INST)/include \
	  -I$(NSK_SDK)/zlib -I$(NSK_SDK)/sound/include \
	  -I$(NSK_FT)/include -I$(NSK_MBEDTLS) \
	  -std=c99 -g -D_KOLIBRIOS -Dnskolibrios -Dnsframebuffer \
	  -DSTATIC_LIBC -DNGHTTP2_STATICLIB \
	  -Wundef \
	  -U_Win32 -U_WIN32 -U__BSD_VISIBLE \
	  -D_BSD_SOURCE -D_DEFAULT_SOURCE -D_XOPEN_SOURCE=700 \
	  -D_POSIX_C_SOURCE=200809L -D_NETBSD_SOURCE \
	  -DFB_USE_FREETYPE

# compile time font locations (kept for source compatibility; fb_new_face
# actually loads <respaths>/sans.ttf for every face)
CFLAGS += '-DNETSURF_FB_FONTPATH="$(NETSURF_FB_FONTPATH)"'
CFLAGS += '-DNETSURF_FB_FONT_SANS_SERIF="$(NETSURF_FB_FONT_SANS_SERIF)"'
CFLAGS += '-DNETSURF_FB_FONT_SANS_SERIF_BOLD="$(NETSURF_FB_FONT_SANS_SERIF_BOLD)"'
CFLAGS += '-DNETSURF_FB_FONT_SANS_SERIF_ITALIC="$(NETSURF_FB_FONT_SANS_SERIF_ITALIC)"'
CFLAGS += '-DNETSURF_FB_FONT_SANS_SERIF_ITALIC_BOLD="$(NETSURF_FB_FONT_SANS_SERIF_ITALIC_BOLD)"'
CFLAGS += '-DNETSURF_FB_FONT_SERIF="$(NETSURF_FB_FONT_SERIF)"'
CFLAGS += '-DNETSURF_FB_FONT_SERIF_BOLD="$(NETSURF_FB_FONT_SERIF_BOLD)"'
CFLAGS += '-DNETSURF_FB_FONT_MONOSPACE="$(NETSURF_FB_FONT_MONOSPACE)"'
CFLAGS += '-DNETSURF_FB_FONT_MONOSPACE_BOLD="$(NETSURF_FB_FONT_MONOSPACE_BOLD)"'
CFLAGS += '-DNETSURF_FB_FONT_CURSIVE="$(NETSURF_FB_FONT_CURSIVE)"'
CFLAGS += '-DNETSURF_FB_FONT_FANTASY="$(NETSURF_FB_FONT_FANTASY)"'

# ----------------------------------------------------------------------------
# Heap guard (kolibri_alloc.c): red zones, a poisoned quarantine and periodic
# sweeps on top of the allocator wrap, so a heap smash is reported with the
# allocation site of the block that was smashed instead of surfacing as a page
# fault inside free() a million allocations later. It costs 40 bytes per
# allocation plus the sweeps, so set NSK_HEAP_GUARD=0 (here or on the make
# command line) once whatever is being chased has been found.
#
# It is SOUND again as of 2026-08-13 -- this note used to say the opposite, so
# read it before deciding not to use it.
#
# The old hazard: the guard answered "is this block mine?" by reading the
# header at ptr - NSKG_HDR, which is only safe for a pointer it handed out.
# newlib's own allocations go through the reentrant forms (_malloc_r &c) that
# link-time --wrap does not cover, so every strdup()/strndup() block reaches
# free() unguarded; a large one sits at page+8, its would-be header is in the
# preceding unmapped page, and the read was a page fault INSIDE free().
# redhat.com did it every load via svgtiny_parse_svg()'s free() of a big
# strndup, and the smaller variant produced seven bogus "double-free" reports
# blaming libcss. A range test over the headers handed out was not enough
# either -- the heap is sparse, so "inside the span" says nothing about mapped.
#
# That is fixed: kolibri_alloc.c now keeps the exact set of headers it issued
# in an open-addressed table (nskg_tab, nskg_ours()), covering quarantined
# blocks too so a double-free is still recognised. nskg_ours() never
# dereferences, and it gates every header read in nskg_release() and
# __wrap_realloc(). If the table cannot grow, new blocks go out UNGUARDED
# rather than untracked, so coverage degrades but nothing is ever misread.
#
# Still off by default only because of the cost -- this is a hunting build.
# Turn it on for a run with:  ./build-ns.sh -j8 NSK_HEAP_GUARD=1
NSK_HEAP_GUARD ?= 0
CFLAGS += -DNSK_HEAP_GUARD=$(NSK_HEAP_GUARD)

# Big-allocation trace (kolibri_alloc.c), always on and nearly free: every
# allocation this size or larger is logged as HEAPBIG with its return address,
# and so is its free, plus a HEAPBIG grow line each time this process's
# reserved memory passes a fresh 16 MiB mark. That is the only thing that
# names a caller when the browser is killed by an out-of-memory page fault --
# the docs.google.com death of 2026-08-31 had a +299 MB step in it and no way
# to ask who. Lower it to see medium blocks (a page bitmap is ~1.5 MB), raise
# it if some page makes it chatty.
NSK_BIG_ALLOC_KB ?= 4096
CFLAGS += -DNSK_BIG_ALLOC_KB=$(NSK_BIG_ALLOC_KB)

# ----------------------------------------------------------------------------
# QuickJS core, built separately by ../../build-quickjs.sh because it needs
# target flags of its own (the _WIN32 undefines and the single-threaded
# profile).
ifeq ($(NETSURF_USE_QUICKJS),YES)
NSK_QJS_LIB := $(NSK_INST)/lib/libquickjs.a $(NSK_INST)/lib/libwasm3.a
else
NSK_QJS_LIB :=
endif

# ----------------------------------------------------------------------------
# <video> is decoded by ffmpeg (../../build-ffmpeg.sh, a trimmed 2.8: H.264,
# AAC, VP8/VP9, Opus, Vorbis, and the mp4/webm/ogg/mp3/wav demuxers), which is
# NOT linked in here. It is lib/ffmod.dll, built by ../../build-ffmod.sh --
# build-ns.sh runs that ahead of this make -- and mapped on the first <video>.
# What stays in the browser is kolibri_media.c (canPlayType and the calls
# through), kolibri_pedll.c (the loader) and kolibri_ffmod_host.c (the C
# library the DLL imports from us).
ifeq ($(NETSURF_USE_VIDEO),YES)
CFLAGS += -DWITH_VIDEO
endif

# The same for AVIF: libavif + dav1d are lib/avmod.dll (../../build-avmod.sh),
# mapped on the first AVIF by kolibri_avmod.c. Neither archive is linked here.

# And for Telegram .tgs stickers: rlottie is lib/lottiemod.dll
# (../../build-lottiemod.sh), mapped by kolibri_lottiemod.c (image/tgs.c).
CFLAGS += -DWITH_TGS

# Link flags: raw kos32-ld line (app.lds -> MENUET02). The top-level Makefile's
# kolibrios link branch invokes $(LD)=kos32-ld with these directly (no -Wl,).
# LDFLAGS is fully overwritten here so nothing pkg-config added earlier leaks.
# ----------------------------------------------------------------------------
# --wrap on the allocator: the profiler counts mallocs as well as cycles,
# because ColibriOS serves every allocation as whole 4 KiB pages. Wrapping at
# link time catches the C library's own callers too (kolibri_alloc.c).
#
# --wrap=malloc catches everyone who calls malloc() by name, but NOT newlib
# itself: strdup()/strndup() and the rest of the C library allocate through
# _malloc_r, so those blocks were invisible to the guard and an overrun of one
# smashed its neighbour's chunk header with no red zone touched. The guard
# build therefore adds the reentrant set.
#
# ADDS, not replaces. Wrapping only the reentrant forms was tried on
# 2026-08-13 and is WRONG here: the call from free() to _free_r() is resolved
# locally and never wrapped (disassemble free() -- it calls the real _free_r
# directly), so that build left malloc()/free() unguarded while strdup() blocks
# were guarded going in and freed unguarded coming out, which corrupts the heap
# by itself. For the same reason -- the plain->reentrant call being local --
# wrapping both sets cannot double guard.
#
# Counting-only builds keep just the plain set, so an ordinary build is
# unchanged.
NSK_WRAP := --wrap=malloc --wrap=calloc --wrap=realloc --wrap=free
ifeq ($(NSK_HEAP_GUARD),1)
NSK_WRAP += --wrap=_malloc_r --wrap=_calloc_r --wrap=_realloc_r --wrap=_free_r
endif

LDFLAGS := $(NSK_WRAP) \
	-T$(NSK_PORT)/app-stack.lds -nostdlib -static --image-base 0 \
	-Map=$(NSK_PORT)/ns.map \
	-L$(NSK_TCLIB) \
	--start-group \
	-lgcc \
	$(NSK_FT_LIB) $(NSK_TCLIB)/libz.a \
	$(NSK_TCLIB)/libdll.a $(NSK_TCLIB)/libapp.a \
	$(NSK_TCLIB)/libsound.a \
	$(NSK_INST)/lib/libcss.a $(NSK_INST)/lib/libdom.a \
	$(NSK_INST)/lib/libhubbub.a $(NSK_INST)/lib/libparserutils.a \
	$(NSK_INST)/lib/libwapcaplet.a $(NSK_INST)/lib/libutf8proc.a \
	$(NSK_INST)/lib/libnsbmp.a $(NSK_INST)/lib/libnsgif.a \
	$(NSK_INST)/lib/libsvgtiny.a $(NSK_TCLIB)/libexpat.a \
	$(NSK_INST)/lib/libwebpdemux.a $(NSK_INST)/lib/libwebp.a \
	$(NSK_INST)/lib/libnsfb.a $(NSK_INST)/lib/libnsutils.a \
	$(NSK_INST)/lib/libnslog.a $(NSK_INST)/lib/libnspsl.a \
	$(NSK_INST)/lib/libmbedtls.a \
	$(NSK_INST)/lib/libnghttp2.a \
	$(NSK_INST)/lib/libbrotlidec.a \
	$(NSK_QJS_LIB) \
	$(NSK_INST)/lib/libiconv.a $(NSK_INST)/lib/libpng16.a \
	$(NSK_INST)/lib/libjpeg.a \
	--end-group

# ----------------------------------------------------------------------------
# Split-messages target
# ----------------------------------------------------------------------------
MESSAGES_FILTER=fb
MESSAGES_TARGET=$(FRONTEND_RESOURCES_DIR)

# ----------------------------------------------------------------------------
# Built-in bitmaps: use the committed pre-generated image-*.c (the host
# convert_image tool, which needs host gcc+libpng, is bypassed).
# ----------------------------------------------------------------------------
S_IMAGES := $(wildcard $(FRONTEND_SOURCE_DIR)/generated_images/image-*.c)

# ----------------------------------------------------------------------------
# Source file setup
# ----------------------------------------------------------------------------
# framebuffer frontend sources (compiled from frontends/kolibrios/, our fork)
S_FRONTEND := gui.c framebuffer.c schedule.c bitmap.c fetch.c \
	findfile.c corewindow.c local_history.c clipboard.c screenshot.c \
	offscreen.c

S_FRAMEBUFFER_FBTK := fbtk.c event.c fill.c bitmap.c user.c window.c \
	text.c scroll.c osk.c

S_FRONTEND += font_$(NETSURF_FB_FONTLIB).c
S_FRONTEND += $(addprefix fbtk/,$(S_FRAMEBUFFER_FBTK))

# ColibriOS glue (only the files the current newlib does NOT already provide).
# inet_aton/inet_pton come from utils/utils.c (HAVE_INETATON/PTON undef'd), so
# no kolibri_stubs.c is needed.
# kolibri_dlmalloc.c is the SDK's dlmalloc with the heap-ratchet fixes, linked
# ahead of libapp.a so mallocr.o is never pulled from the archive: it defines
# the whole symbol set that member exports (_malloc_r, _free_r, _calloc_r,
# _realloc_r, memalign), and the linker only searches an archive for symbols
# still undefined. A PARTIAL override would pull mallocr.o in anyway and fail
# with duplicate symbols, so keep the set complete. Read its header comment
# before touching it -- without it the process heap only ever grows, and the
# browser dies of OOM after about sixty page loads with no fault box.
S_KOLIBRIOS := kolibri_dlmalloc.c kolibri_gthr.c kolibri_thread.c kolibri_debug.c kolibri_link_stubs.c kolibri_stubs.c kolibri_cursors.c kolibri_opendialog.c kolibri_time.c kolibri_cpu.c kolibri_prof.c kolibri_alloc.c kolibri_screen.c kolibri_random.c kolibri_syscolors.c kolibri_kostext.c kolibri_adblock.c kolibri_ctxmenu.c kolibri_fastmath.c kolibri_chrome.c kolibri_media.c kolibri_pedll.c kolibri_ffmod_host.c kolibri_avmod.c kolibri_lottiemod.c kolibri_split.c
S_FRONTEND += $(S_KOLIBRIOS)

# plutovg: the vector rasteriser behind framebuffer_plot_path(). Vendored
# rather than made another netsurf-all component library -- it ships CMake
# only, and this is eleven dependency-free .c files. See plutovg/README.kolibrios,
# especially for why -U_WIN32 (already in CFLAGS above) and -std=c99 are load
# bearing here.
S_PLUTOVG := plutovg-blend.c plutovg-canvas.c plutovg-font.c \
	plutovg-ft-math.c plutovg-ft-raster.c plutovg-ft-stroker.c \
	plutovg-matrix.c plutovg-paint.c plutovg-path.c plutovg-rasterize.c \
	plutovg-surface.c
S_FRONTEND += $(addprefix plutovg/,$(S_PLUTOVG))
CFLAGS += -Ifrontends/kolibrios/plutovg \
	  -DPLUTOVG_BUILD_STATIC -DPLUTOVG_DISABLE_FONT_FACE_CACHE_LOAD \
	  -DPLUTOVG_DISABLE_IMAGE_WRITE

# Final build list (image sources carry full paths, added directly)
SOURCES = $(S_COMMON) $(S_IMAGE) $(S_BROWSER) $(S_FRONTEND) $(S_IMAGES)
EXETARGET := nskolibrios

# ----------------------------------------------------------------------------
# Install (minimal: resources are shipped next to the exe by hand)
# ----------------------------------------------------------------------------
install-kolibrios:

package-kolibrios:
