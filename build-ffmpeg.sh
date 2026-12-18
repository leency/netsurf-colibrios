#!/bin/sh
# Build a trimmed, STATIC ffmpeg 2.8 for ColibriOS into inst/lib/libav*.a,
# for the <video> element (frontends/kolibrios/ffmod/ffmod.c, which
# build-ffmod.sh links with these archives into lib/ffmod.dll).
#
# Why 2.8 and not something current: this is the version the ColibriOS SDK
# carries with its port patches (contrib/sdk/sources/ffmpeg/ffmpeg-2.8), and
# the OS's own fplay is built from it. Newer ffmpeg wants pthreads, atomics
# and a POSIX-ish environment this newlib does not have.
#
# Why static archives and not the avcodec-56.dll the OS already ships: that
# DLL is bound to libc.dll, and only libc.dll's loader can map it -- which
# this statically linked browser does not have. The archives go into a DLL
# of our own instead, lib/ffmod.dll (build-ffmod.sh), whose C library is the
# browser's and which the browser maps itself (kolibri_pedll.c).
#
# The component set is deliberately small -- what the web actually serves:
#   mp4  : H.264 + AAC          (every <video> on the open web, YouTube itag 18)
#   webm : VP8/VP9 + Opus/Vorbis
#   bare : mp3, wav
# Everything else in ffmpeg (encoders, muxers, filters, devices, network,
# 300-odd other codecs) is off, which is what keeps this to ~2 MB instead of
# the 7.9 MB avcodec-56.dll.
#
# nasm is the assembler (YASM=nasm), exactly as the SDK's own build used --
# there is no yasm in the toolchain and nasm 2.13 assembles 2.8's x86 asm.
set -eu
cd "$(dirname "$0")"
. ./env.sh

SRC_UPSTREAM="/c/kolibrios/contrib/sdk/sources/ffmpeg/ffmpeg-2.8"
SRC="$NS_ROOT/ffmpeg-src"
NASM="/c/Kolibri/Infrastructure/C--/nasm"

if [ ! -d "$SRC" ]; then
	if [ ! -f "$SRC_UPSTREAM/configure" ]; then
		echo "ffmpeg sources missing at $SRC_UPSTREAM" >&2
		exit 1
	fi
	echo "  COPY $SRC_UPSTREAM -> $SRC"
	mkdir -p "$SRC"
	# The SDK tree is configured and built in place; take the sources
	# only, or its config.h shadows ours and the objects link into our
	# archives.
	(cd "$SRC_UPSTREAM" && tar cf - \
		--exclude='*.o' --exclude='*.a' --exclude='*.d' \
		--exclude='config.h' --exclude='config.mak' \
		--exclude='config.asm' --exclude='config.log' \
		--exclude='*.ver' --exclude='doc' --exclude='tests' \
		.) | (cd "$SRC" && tar xf -)
fi

cd "$SRC"

# ffmpeg 2.8's mov demuxer knows the avc1 sample entry and not avc3, and
# every DASH rendition the BBC serves is avc3 -- the variant that keeps the
# H.264 parameter sets in the elementary stream rather than in avcC. The
# demuxer therefore built a stream with AV_CODEC_ID_NONE, av_find_best_stream
# found no decoder for it, and the browser reported "no video stream" for a
# file ffprobe reads without a murmur. avc2 and avc4 are the same family and
# cost nothing to add. Idempotent: skipped once the tag is in.
if ! grep -q "'a', 'v', 'c', '3'" libavformat/isom.c; then
	echo "  PATCH isom.c: avc2/avc3/avc4 sample entries"
	python - <<'PYISOM'
import io
p = 'libavformat/isom.c'
s = io.open(p, encoding='utf-8', newline='').read()
anchor = "    { AV_CODEC_ID_H264, MKTAG('a', 'v', 'c', '1') }, /* AVC-1/H.264 */"
assert anchor in s, 'avc1 row not found'
add = (anchor + chr(10) +
       "    { AV_CODEC_ID_H264, MKTAG('a', 'v', 'c', '2') }," + chr(10) +
       "    { AV_CODEC_ID_H264, MKTAG('a', 'v', 'c', '3') }, "
       "/* AVC-3: parameter sets in the ES */" + chr(10) +
       "    { AV_CODEC_ID_H264, MKTAG('a', 'v', 'c', '4') },")
s = s.replace(anchor, add, 1)
io.open(p, 'w', encoding='utf-8', newline='').write(s)
print('    isom.c patched')
PYISOM
fi

# configure builds and runs probe programs in $TMPDIR; the Windows-style
# %TEMP% this shell inherits ("C:\Users\...") comes out of the POSIX path
# mangling as one unusable word, and every probe fails as "cannot create".
TMPDIR="$SRC/tmp"
export TMPDIR
mkdir -p "$TMPDIR"

# configure decides what newlib has by LINKING each probe, so the probe link
# has to behave like a real one: resolve what the C library provides and fail
# on what it does not. Two things are in the way. kos32-gcc's default link
# drags in mingw32's import libraries (-lmsvcrt, -lkernel32, ...), none of
# which exist in this toolchain -- hence -nostdlib plus libapp.a, which is the
# static libc the browser itself links. And gcc emits a call to __main into
# every main() on this target, which nothing in the toolchain defines; a
# one-line stub supplies it.
#
# Getting this wrong is quiet and expensive: an earlier version used a
# relocatable link (-Wl,-r) to satisfy the probe, which resolves NOTHING, so
# every check_func "succeeded" and config.h claimed mmap(), sysctl() and
# friends -- the build then died on <sys/mman.h>.
if [ ! -f "$TMPDIR/ffconf-main.o" ]; then
	# `environ` goes with it: newlib's getenv() references it, the port
	# defines it (kolibri_stubs.c) and the probe link does not see that
	# file -- so without it configure concluded getenv() was missing and
	# wrote `#define getenv(x) NULL` into config.h, which then ate the
	# declaration in <stdlib.h> ("expected identifier before 'void'").
	printf 'void __main(void){}\nchar **environ;\n' > "$TMPDIR/ffconf-main.c"
	$NS_CC -c -o "$TMPDIR/ffconf-main.o" "$TMPDIR/ffconf-main.c"
fi

# configure works out the symbol mangling by running nm over a probe object,
# and the kos32 toolchain ships no nm -- so with the default it read nothing,
# concluded that C symbols carry no leading underscore, and told nasm the same
# (EXTERN_PREFIX ""). The C side does use one, so every hand-written assembly
# routine ended up unreferenceable: several hundred `undefined reference to
# ff_pred16x16_vertical_8_mmx' when the browser linked. The host mingw nm
# reads these i386 COFF objects perfectly well.

# Keep the configure result: it takes minutes and nothing about it changes
# between builds. Delete ffmpeg-src/config.h to force a re-run.
if [ ! -f config.h ]; then
	echo "  CONF ffmpeg"
	# --disable-everything then re-enable by name. The parsers matter as
	# much as the decoders: without them the mov demuxer hands over frames
	# the decoder cannot start on.
	#
	# The audio set is what <audio> on the web actually carries: MP3, AAC
	# in MP4, Vorbis/Opus in Ogg and WebM, FLAC (bare and in Ogg), and WAV
	# in its common sample formats. Dolby and MPEG-H are not here on
	# purpose: no decoder of this size exists for them.
	#
	# mpegts is here for HLS. An HLS variant playlist from the BBC (and
	# from most broadcasters) lists .ts segments, not fragmented MP4, so
	# mov cannot read them however neatly they are concatenated -- and
	# with --disable-everything the demuxer was simply absent, which is
	# an "Invalid data found" from avformat with nothing to say why.
	# NOT mpegtsraw: its probe takes almost anything, and it won a
	# fragmented MP4 away from the mov demuxer -- which then opened
	# with no streams at all and no error to say why.
	./configure \
		--enable-static --disable-shared \
		--enable-cross-compile --arch=x86_32 --target-os=mingw32 \
		--cc=kos32-gcc --ar=kos32-ar --ranlib=: \
		--nm="$HOSTTOOLS/mingw32/bin/nm.exe -g" \
		--yasmexe="$NASM" \
		--enable-memalign-hack --enable-runtime-cpudetect \
		--disable-debug --disable-doc --disable-programs \
		--disable-network --disable-pthreads --disable-w32threads \
		--disable-os2threads --disable-iconv --disable-zlib \
		--disable-bzlib --disable-lzma --disable-sdl \
		--disable-avdevice --disable-avfilter --disable-postproc \
		--disable-vaapi --disable-vdpau --disable-dxva2 --disable-vda \
		--disable-everything \
		--enable-decoder=h264 \
		--enable-decoder=aac --enable-decoder=aac_latm \
		--enable-decoder=mp3 \
		--enable-decoder=vp8 --enable-decoder=vp9 \
		--enable-decoder=opus --enable-decoder=vorbis \
		--enable-decoder=pcm_s16le --enable-decoder=pcm_s16be \
		--enable-decoder=pcm_u8 --enable-decoder=pcm_s24le \
		--enable-decoder=pcm_s32le --enable-decoder=pcm_f32le \
		--enable-decoder=pcm_alaw --enable-decoder=pcm_mulaw \
		--enable-decoder=flac \
		--enable-decoder=mjpeg \
		--enable-demuxer=mov --enable-demuxer=matroska \
		--enable-demuxer=mp3 --enable-demuxer=ogg \
		--enable-demuxer=wav --enable-demuxer=aac \
		--enable-demuxer=flac \
		--enable-demuxer=mpegts \
		--enable-parser=h264 --enable-parser=aac \
		--enable-parser=aac_latm --enable-parser=mpegaudio \
		--enable-parser=vp8 --enable-parser=vp9 \
		--enable-parser=opus --enable-parser=vorbis \
		--enable-parser=flac \
		--enable-bsf=h264_mp4toannexb \
		--enable-protocol=file \
		--extra-cflags="-U_Win32 -U_WIN32 -U__MINGW32__ -I$NEWLIB" \
		--extra-cflags="-fno-ident -fomit-frame-pointer" \
		--extra-ldflags="-nostdlib" \
		--extra-libs="$TMPDIR/ffconf-main.o $TC/lib/libapp.a -lgcc"
fi

# The top Makefile includes tests/Makefile unconditionally and the test suite
# was left out of the copy (it is a third of the tree and builds nothing we
# link). An empty one satisfies the include.
mkdir -p tests
[ -f tests/Makefile ] || : > tests/Makefile

echo "  MAKE ffmpeg"
make -j8 libavcodec/libavcodec.a libavformat/libavformat.a \
	libavutil/libavutil.a libswscale/libswscale.a \
	libswresample/libswresample.a

mkdir -p "$INST/lib" "$INST/include"
for l in avcodec avformat avutil swscale swresample; do
	cp "lib$l/lib$l.a" "$INST/lib/"
	mkdir -p "$INST/include/lib$l"
	cp lib$l/*.h "$INST/include/lib$l/" 2>/dev/null || true
done
# config.h is not installed on purpose: nothing outside ffmpeg may include it,
# and libavutil/common.h reaches for it only when building ffmpeg itself.
cp libavutil/avconfig.h "$INST/include/libavutil/" 2>/dev/null || true

ls -la "$INST/lib"/libav*.a "$INST/lib"/libsw*.a
echo "built ffmpeg into $INST/lib"
