/* Host harness for lib/ffmod.dll (build-ffmod.sh): map the real DLL with the
 * browser's own loader (frontends/kolibrios/kolibri_pedll.c), bind its newlib
 * imports to the host C library, and decode clips through the nskm_api table
 * the way kolibri_media.c does. Loader, relocation, import binding, ABI and
 * alignment faults show up here without booting ColibriOS -- the ff_cos_32
 * misalignment described in build-ffmod.sh died here first.
 *
 * From the port root:
 *   export PATH="$PWD/hosttools/mingw32/bin:$PATH"
 *   gcc -O1 -g -Ihosttools/ffmodtest/shim \
 *       -Inetsurf-all-3.11/netsurf/frontends -o ffmodtest.exe \
 *       hosttools/ffmodtest/ffmodtest.c \
 *       netsurf-all-3.11/netsurf/frontends/kolibrios/kolibri_pedll.c
 *   ./ffmodtest.exe netsurf-all-3.11/netsurf/lib/ffmod.dll \
 *       tests/media/clip320.mp4 tests/media/clip320.webm \
 *       tests/media/alpha.webm tests/media/clip640.mp4 \
 *       tests/media/tone.mp3 tests/media/tone.m4a tests/media/tone.ogg \
 *       tests/media/tone.opus tests/media/tone.wav tests/media/tone.flac
 * (kolibri_pedll.c references gui.c's `respaths`; a one-line
 * `char **respaths;` stub file on the command line satisfies the link.)
 *
 * Audio is decoded (the AAC path is what uses the aligned FFT tables) but
 * never played: the sound calls are ColibriOS system calls. A sound-only file
 * (width 0) is checked for how far advance() runs the decoder ahead, seeking,
 * and that render() declines. */
#define __USE_MINGW_ANSI_STDIO 1
#include <ctype.h>
#include <errno.h>
#include <malloc.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "kolibrios/kolibri_pedll.h"
#include "kolibrios/kolibri_ffmod.h"

/* ---- newlib ABI differences ---- */

/* newlib here: time_t is 32-bit. */
static int32_t w_time(int32_t *t)
{
	int32_t v = (int32_t) time(NULL);
	if (t) *t = v;
	return v;
}
static struct tm *w_gmtime_r(const int32_t *t, struct tm *out)
{
	time_t v = *t;
	struct tm *r = gmtime(&v);
	if (!r) return NULL;
	*out = *r;
	return out;
}
static struct tm *w_localtime_r(const int32_t *t, struct tm *out)
{
	time_t v = *t;
	struct tm *r = localtime(&v);
	if (!r) return NULL;
	*out = *r;
	return out;
}
static int32_t w_mktime(struct tm *tm) { return (int32_t) mktime(tm); }

/* The FILE * is newlib's; ignore it. */
static int w_fputs(const char *s, void *f) { (void) f; return fputs(s, stderr); }
static int w_fprintf(void *f, const char *fmt, ...)
{
	va_list ap;
	int r;
	(void) f;
	va_start(ap, fmt);
	r = vfprintf(stderr, fmt, ap);
	va_end(ap);
	return r;
}
static int w_snprintf(char *b, size_t n, const char *fmt, ...)
{
	va_list ap;
	int r;
	va_start(ap, fmt);
	r = vsnprintf(b, n, fmt, ap);
	va_end(ap);
	return r;
}
static int w_vsnprintf(char *b, size_t n, const char *fmt, va_list ap)
{
	return vsnprintf(b, n, fmt, ap);
}
static int w_sscanf(const char *s, const char *fmt, ...)
{
	va_list ap;
	int r;
	va_start(ap, fmt);
	r = vsscanf(s, fmt, ap);
	va_end(ap);
	return r;
}
static int *w_errno(void) { return &errno; }
static int w_strerror_r(int e, char *b, size_t n) { snprintf(b, n, "error %d", e); return 0; }
static int w_fail(void) { return -1; }
static int w_isatty(int fd) { (void) fd; return 0; }
static void *w_fdopen(int fd, const char *m) { (void) fd; (void) m; return NULL; }
static char *w_getenv(const char *n) { (void) n; return NULL; }
static void w_nsk_log(const char *s) { fputs(s, stdout); }

/* Where in the module an abort() came from: the DLL is built without the
 * debug machinery that would say, and exit code 3 on its own says nothing.
 * Look the offset up in build/ffmod/ffmod.map or nm -n ffmod.sym.dll. */
static uintptr_t dll_base;

/* A fault inside the module would otherwise be a silent exit code 3: the
 * mingw runtime turns an access violation into SIGSEGV whose default action
 * is _exit(3). Name the place instead -- eip as module+offset, and the
 * address touched -- the way the browser's own handler does in NSDBG. */
#include <windows.h>
static LONG CALLBACK on_fault(EXCEPTION_POINTERS *ep)
{
	EXCEPTION_RECORD *er = ep->ExceptionRecord;
	CONTEXT *cx = ep->ContextRecord;
	uintptr_t eip = (uintptr_t) er->ExceptionAddress;

	printf("FAULT code=0x%08lx eip=%p", (unsigned long) er->ExceptionCode,
	       (void *) eip);
	if (dll_base != 0 && eip >= dll_base) {
		printf(" = module+0x%x", (unsigned) (eip - dll_base));
	}
	if (er->NumberParameters >= 2) {
		printf(" %s %p", er->ExceptionInformation[0] ? "write" : "read",
		       (void *) er->ExceptionInformation[1]);
	}
#ifdef _M_IX86
	printf(" esp=%p eax=%p ecx=%p edx=%p", (void *) cx->Esp, (void *) cx->Eax,
	       (void *) cx->Ecx, (void *) cx->Edx);
	printf("\n");
	/* A poor man's backtrace: every word on the stack that points into
	 * the module's code, nearest first. Return addresses are among them. */
	if (dll_base != 0) {
		uintptr_t *sp = (uintptr_t *) cx->Esp;
		int i, shown = 0;

		printf("  stack words in module:");
		for (i = 0; i < 4096 && shown < 24; i++) {
			uintptr_t w;

			if (IsBadReadPtr(sp + i, sizeof w)) {
				break;
			}
			w = sp[i];
			if (w > dll_base && w < dll_base + 0x600000) {
				printf(" +0x%x", (unsigned) (w - dll_base));
				shown++;
			}
		}
		printf("\n");
	}
#else
	printf("\n");
#endif
	fflush(stdout);
	return EXCEPTION_CONTINUE_SEARCH;
}
static void w_abort(void)
{
	void *ra = __builtin_return_address(0);
	printf("ABORT called from %p = module+0x%x\n", ra,
	       (unsigned) ((uintptr_t) ra - dll_base));
	fflush(stdout);
	exit(3);
}

static unsigned resolved;

static void *resolve(const char *dll, const char *name)
{
	static const struct { const char *n; void *a; } t[] = {
#define F(x) { #x, (void *) x }
#define W(x, y) { #x, (void *) y }
		W(__errno, w_errno), W(__xpg_strerror_r, w_strerror_r),
		W(abort, w_abort), F(acos), F(asin), F(atan), F(atan2), F(atan2f),
		F(atanf), F(atoi), F(bsearch), F(calloc), F(cbrtf), F(ceil),
		F(clock), W(close, w_fail), F(cos), F(cosf), F(cosh), F(exp),
		F(exp2), F(exp2f), F(fabs), W(fdopen, w_fdopen), F(floor),
		W(fprintf, w_fprintf), W(fputs, w_fputs), F(free), F(frexp),
		W(fstat, w_fail), W(getenv, w_getenv), F(gettimeofday),
		W(gmtime_r, w_gmtime_r), F(hypot), W(isatty, w_isatty),
		F(ldexp), W(localtime_r, w_localtime_r), F(log), F(log2f),
		W(lseek, w_fail), F(malloc), F(memchr), F(memcmp), F(memcpy),
		F(memmove), F(memset), W(mktime, w_mktime),
		W(nsk_log, w_nsk_log), W(open, w_fail), F(pow), F(powf),
		F(qsort), W(read, w_fail), F(realloc), F(rint), F(sin),
		F(sinf), F(sinh), W(snprintf, w_snprintf), F(sqrt), F(sqrtf),
		W(sscanf, w_sscanf), F(strchr), F(strcmp), F(strcpy),
		F(strcspn), F(strftime), F(strlen), F(strncmp), F(strrchr),
		F(strspn), F(strstr), F(strtod), F(strtol), F(strtoll),
		F(strtoul), F(tan), F(tanh), W(time, w_time), F(trunc),
		W(vsnprintf, w_vsnprintf), W(write, w_fail),
#undef F
#undef W
	};
	size_t i;

	for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		if (strcmp(t[i].n, name) == 0) {
			resolved++;
			return t[i].a;
		}
	}
	printf("  harness has no %s!%s\n", dll, name);
	return NULL;
}

/* newlib's _ctype_: [0] is EOF, [c + 1] the flags of c. */
static char ctab[1 + 256];

static void build_ctype(void)
{
	int c;
	for (c = 0; c < 128; c++) {
		int f = 0;
		if (isupper(c)) f |= 01;
		if (islower(c)) f |= 02;
		if (isdigit(c)) f |= 04;
		if (isspace(c)) f |= 010;
		if (ispunct(c)) f |= 020;
		if (iscntrl(c)) f |= 040;
		if (isxdigit(c)) f |= 0100;
		if (c == ' ') f |= 0200;
		ctab[c + 1] = (char) f;
	}
}

static void stats(const char *what, const uint8_t *px, int w, int h)
{
	double s[4] = { 0, 0, 0, 0 };
	long lit = 0, n = (long) w * h, i;

	for (i = 0; i < n; i++) {
		const uint8_t *p = px + i * 4;
		s[0] += p[0]; s[1] += p[1]; s[2] += p[2]; s[3] += p[3];
		if (p[0] + p[1] + p[2] > 30) lit++;
	}
	printf("    %-14s mean RGBA %5.1f %5.1f %5.1f %5.1f  lit %3ld%%\n",
	       what, s[0] / n, s[1] / n, s[2] / n, s[3] / n, lit * 100 / n);
}

/* ---- Media Source Extensions ----
 *
 * `ffmodtest ffmod.dll --mse video.mp4 audio.mp4 video2.mp4`: three
 * fragmented MP4s (tests/media/mse-v320.mp4, mse-a.mp4, mse-v160.mp4) cut
 * into their init segment and moof+mdat pairs and fed to a MediaSource the
 * way a page's player does it -- in odd-sized pieces, out of order, with a
 * seek into a hole, a quality switch, a remove() and endOfStream(). */

struct mse_file {
	uint8_t *buf;
	long len;
	long init_end;          /* ftyp + moov */
	long seg[64];           /* start of each moof */
	long seg_end[64];
	int nseg;
};

static uint32_t be32(const uint8_t *p)
{
	return ((uint32_t) p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static bool mse_load(const char *path, struct mse_file *f)
{
	FILE *fp = fopen(path, "rb");
	long p = 0;

	memset(f, 0, sizeof *f);
	if (fp == NULL) {
		return false;
	}
	fseek(fp, 0, SEEK_END);
	f->len = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	f->buf = malloc(f->len);
	fread(f->buf, 1, f->len, fp);
	fclose(fp);

	while (p + 8 <= f->len) {
		uint32_t size = be32(f->buf + p);
		const uint8_t *t = f->buf + p + 4;

		if (size < 8) {
			break;
		}
		if (memcmp(t, "moov", 4) == 0) {
			f->init_end = p + size;
		} else if (memcmp(t, "moof", 4) == 0 && f->nseg < 64) {
			f->seg[f->nseg] = p;
			f->seg_end[f->nseg] = p + size;
		} else if (memcmp(t, "mdat", 4) == 0 && f->nseg < 64 &&
			   f->seg[f->nseg] != 0) {
			f->seg_end[f->nseg] = p + size;
			f->nseg++;
		}
		p += size;
	}
	return f->init_end > 0 && f->nseg > 0;
}

/* Append [a, b) in pieces of `piece` bytes (0: whole). */
static int mse_feed(const struct nskm_api *api, struct nsk_mse *mse, int sb,
		const uint8_t *buf, long a, long b, long piece, double now)
{
	struct nsk_mse_append io;
	int rc = NSK_MSE_OK;

	memset(&io, 0, sizeof io);
	io.window_end = HUGE_VAL;
	io.now = now;
	while (a < b && rc == NSK_MSE_OK) {
		long n = piece > 0 && b - a > piece ? piece : b - a;

		rc = api->mse_append(mse, sb, buf + a, (size_t) n, &io);
		a += n;
	}
	return rc;
}

static int mse_segs(const struct nskm_api *api, struct nsk_mse *mse, int sb,
		const struct mse_file *f, int from, int to, long piece)
{
	int i, rc = NSK_MSE_OK;

	for (i = from; i < to && i < f->nseg && rc == NSK_MSE_OK; i++) {
		rc = mse_feed(api, mse, sb, f->buf, f->seg[i], f->seg_end[i],
			      piece, 0.0);
	}
	return rc;
}

static void mse_print_ranges(const struct nskm_api *api, struct nsk_mse *mse,
		int sb, const char *what)
{
	double r[32];
	int n = api->mse_buffered(mse, sb, r, 16), i;

	printf("    buffered %-6s", what);
	for (i = 0; i < n; i++) {
		printf(" [%.3f, %.3f)", r[2 * i], r[2 * i + 1]);
	}
	printf("%s\n", n == 0 ? " (none)" : "");
}

static int mse_test(const struct nskm_api *api, char **paths)
{
	struct mse_file v, a, v2;
	struct nsk_mse *mse;
	struct nsk_media *m;
	int sv, sa, w, h, fails = 0, rc, frames;
	unsigned st;
	double t, p, e;
	uint8_t *px = calloc(320 * 240, 4);

	/* swscale's MMXEXT fast-bilinear scaler writes its own code into a
	 * heap block (there is no mmap for it on ColibriOS, which has no NX
	 * either). Windows runs the harness with DEP, and the first upscale
	 * jumps into that block and faults. Not the DLL's bug. */
	SetProcessDEPPolicy(0);

	if (!mse_load(paths[0], &v) || !mse_load(paths[1], &a) ||
	    !mse_load(paths[2], &v2)) {
		printf("MSE: cannot read the three files\n");
		return 1;
	}
	printf("MSE video %d segments, audio %d, video2 %d\n", v.nseg, a.nseg,
	       v2.nseg);

	mse = api->mse_new();
	sv = api->mse_add_source(mse);
	sa = api->mse_add_source(mse);
	printf("  sources %d %d\n", sv, sa);

	/* Init segments, the video one in pieces smaller than a box header. */
	rc = mse_feed(api, mse, sv, v.buf, 0, v.init_end, 5, 0.0);
	st = api->mse_state(mse, &w, &h);
	printf("  video init rc=%d state=%u (want no INIT bit yet) %dx%d\n",
	       rc, st, w, h);
	if (rc != NSK_MSE_OK || (st & NSK_MSE_STATE_INIT)) fails++;
	rc = mse_feed(api, mse, sa, a.buf, 0, a.init_end, 0, 0.0);
	st = api->mse_state(mse, &w, &h);
	printf("  audio init rc=%d state=%u %dx%d\n", rc, st, w, h);
	if (rc != NSK_MSE_OK || st != (NSK_MSE_STATE_INIT |
			NSK_MSE_STATE_VIDEO | NSK_MSE_STATE_AUDIO) ||
	    w != 320 || h != 240) fails++;

	m = api->open_mse(mse);
	api->mse_set_duration(mse, 30.0);
	if (api->advance(m, 0.0)) { printf("  advance with no frames said yes\n"); fails++; }
	printf("  ended with no frames=%d (want 0)\n", api->ended(m));
	if (api->ended(m)) fails++;

	/* Five segments of each (0..10 s); video in 7777-byte pieces. */
	rc = mse_segs(api, mse, sv, &v, 0, 5, 7777);
	rc |= mse_segs(api, mse, sa, &a, 0, 5, 0);
	printf("  appended 0..10s rc=%d\n", rc);
	if (rc != NSK_MSE_OK) fails++;
	mse_print_ranges(api, mse, sv, "video");
	mse_print_ranges(api, mse, sa, "audio");
	mse_print_ranges(api, mse, -1, "all");

	frames = 0;
	for (t = 0.0; t <= 9.0; t += 0.25) {
		if (api->advance(m, t)) {
			frames++;
		}
	}
	p = api->position(m);
	api->render(m, px, 320 * 4, 320, 240, NSK_MEDIA_RGBA);
	printf("  played to 9.0: pos=%.3f ticks-with-frames=%d\n", p, frames);
	stats("frame @9", px, 320, 240);
	if (p < 8.9 || p > 9.2 || frames < 30) fails++;

	e = api->buffered_until(m, 5.0);
	printf("  buffered_until(5)=%.3f (want ~10) until(12)=%.3f (want <0)\n",
	       e, api->buffered_until(m, 12.0));
	if (e < 9.5 || e > 10.5 || api->buffered_until(m, 12.0) >= 0) fails++;

	api->advance(m, 11.0);
	p = api->position(m);
	printf("  advance(11) at the edge: pos=%.3f ended=%d\n", p,
	       api->ended(m));
	if (p > 10.1 || api->ended(m)) fails++;

	/* Seek into the hole, then fill it: 20..26 s. */
	api->seek(m, 20.0);
	if (api->advance(m, 20.0)) { printf("  decoded in a hole\n"); fails++; }
	rc = mse_segs(api, mse, sa, &a, 10, 13, 0);
	rc |= mse_segs(api, mse, sv, &v, 10, 13, 3000);
	mse_print_ranges(api, mse, -1, "all");
	api->advance(m, 20.0);
	p = api->position(m);
	api->render(m, px, 320 * 4, 320, 240, NSK_MEDIA_RGBA);
	printf("  seek 20 + append: pos=%.3f (want ~20)\n", p);
	stats("frame @20", px, 320, 240);
	if (p < 19.9 || p > 20.2) fails++;
	for (t = 20.0; t <= 25.5; t += 0.25) {
		api->advance(m, t);
	}
	printf("  played to 25.5: pos=%.3f\n", api->position(m));

	/* Quality switch: the 160x120 init + 26..28 s into the video source. */
	rc = mse_feed(api, mse, sv, v2.buf, 0, v2.init_end, 0, 25.0);
	rc |= mse_segs(api, mse, sv, &v2, 13, 14, 0);
	rc |= mse_segs(api, mse, sa, &a, 13, 14, 0);
	st = api->mse_state(mse, &w, &h);
	printf("  switch rc=%d size now %dx%d (want 160x120)\n", rc, w, h);
	if (rc != NSK_MSE_OK || w != 160 || h != 120) fails++;
	for (t = 25.5; t <= 27.5; t += 0.25) {
		api->advance(m, t);
	}
	p = api->position(m);
	/* At the new picture's own size: an upscale goes through swscale's
	 * run-time generated MMXEXT code, which DEP stops on the host (see
	 * above; SetProcessDEPPolicy fails where DEP is AlwaysOn). */
	memset(px, 0, 320 * 240 * 4);
	if (!api->render(m, px, 160 * 4, 160, 120, NSK_MEDIA_RGBA)) {
		printf("  render after switch failed\n");
		fails++;
	}
	printf("  after switch pos=%.3f\n", p);
	stats("frame @27.5", px, 160, 120);
	if (p < 27.3 || p > 27.8) fails++;

	/* remove() the first ten seconds of video. */
	api->mse_remove(mse, sv, 0.0, 10.0);
	mse_print_ranges(api, mse, sv, "video");
	mse_print_ranges(api, mse, -1, "all");

	/* The rest, then the end of the stream. */
	rc = mse_segs(api, mse, sv, &v2, 14, v2.nseg, 0);
	rc |= mse_segs(api, mse, sa, &a, 14, a.nseg, 0);
	api->mse_set_eos(mse, true);
	mse_print_ranges(api, mse, -1, "eos");
	printf("  ended before playing out=%d (want 0)\n", api->ended(m));
	if (api->ended(m)) fails++;
	frames = 0;
	for (t = 27.5; t < 40.0 && !api->ended(m); t += 0.25) {
		if (api->advance(m, t)) {
			frames++;
		}
	}
	printf("  played out: pos=%.3f ended=%d at t=%.2f frames=%d\n",
	       api->position(m), api->ended(m), t, frames);
	if (!api->ended(m) || api->position(m) < 29.5) fails++;

	/* Parse error: garbage after a valid init. */
	{
		static const uint8_t junk[16] = { 0, 0, 0, 4, 'j', 'u', 'n', 'k' };
		struct nsk_mse_append io;

		memset(&io, 0, sizeof io);
		io.window_end = HUGE_VAL;
		rc = api->mse_append(mse, sa, junk, sizeof junk, &io);
		printf("  junk rc=%d (want %d)\n", rc, NSK_MSE_PARSE_ERROR);
		if (rc != NSK_MSE_PARSE_ERROR) fails++;
	}

	api->close(m);
	api->mse_remove_source(mse, sa);
	st = api->mse_state(mse, &w, &h);
	printf("  after removing audio source state=%u\n", st);
	api->mse_free(mse);

	printf("MSE %s (%d failures)\n", fails ? "FAILED" : "ok", fails);
	free(px);
	return fails ? 1 : 0;
}

static double now_ms(void)
{
	struct timeval tv;

	gettimeofday(&tv, NULL);
	return tv.tv_sec * 1000.0 + tv.tv_usec / 1000.0;
}

/* Sound the way video.c gets it from a fetch: open_stream() on the first
 * 256 KB, then the whole buffer so far fed on every further chunk, with an
 * advance() between them. Each call is timed. */
static int stream_test(const struct nskm_api *api, const char *path)
{
	FILE *f = fopen(path, "rb");
	uint8_t *buf;
	long len;
	size_t have = 256 * 1024;
	struct nsk_media *m;
	double t0;

	if (f == NULL) { printf("cannot open %s\n", path); return 1; }
	fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
	buf = malloc(len);
	fread(buf, 1, len, f);
	fclose(f);

	t0 = now_ms();
	m = api->open_stream(buf, have, len);
	printf("open_stream(%uK of %ldK) -> %p  %.0f ms\n",
	       (unsigned) (have >> 10), len >> 10, (void *) m, now_ms() - t0);
	if (m == NULL) return 1;
	printf("  dur=%.2f\n", api->duration(m));
	t0 = now_ms();
	api->advance(m, 0.0);
	printf("  advance(0) pos=%.2f  %.0f ms\n", api->position(m),
	       now_ms() - t0);

	while (have < (size_t) len) {
		have += 256 * 1024;
		if (have > (size_t) len) have = len;
		t0 = now_ms();
		api->feed(m, buf, have, have == (size_t) len);
		printf("  feed %uK  %.0f ms", (unsigned) (have >> 10),
		       now_ms() - t0);
		t0 = now_ms();
		api->advance(m, api->position(m));
		printf("  advance pos=%.2f  %.0f ms\n", api->position(m),
		       now_ms() - t0);
	}
	api->close(m);
	free(buf);
	return 0;
}

static int real_main(int argc, char **argv)
{
	char why[160];
	struct nsk_pedll *dll;
	nskm_get_api_fn get;
	const struct nskm_api *api;
	struct nskm_host host;
	int i, fails = 0;

	setvbuf(stdout, NULL, _IONBF, 0);

	/* The kos32 libgcc's __chkstk_ms compares each probed page against
	 * fs:[8] -- ColibriOS's stack bottom -- and traps (int3, "Stack
	 * overflow") below it. On Windows fs:[8] is the TEB's StackLimit, the
	 * lowest page COMMITTED so far, so an 8 KB frame (ff_init_vlc_sparse,
	 * reached by the MP3 decoder's init) tripped it whenever the stack had
	 * not yet grown that deep -- exit code 3, no message, and fine under
	 * gdb, which happens to have committed more. Commit a megabyte up
	 * front so the check has room. */
	{
		volatile char *deep = alloca(1 << 20);
		size_t i;

		/* Through the volatile pointer, one write per page, from the
		 * top down the way the guard page expects to be hit -- a
		 * memset here is dead code to the optimiser. */
		for (i = 4096; i <= (1u << 20); i += 4096) {
			deep[(1u << 20) - i] = 0;
		}
	}

	if (argc < 3) {
		fprintf(stderr, "usage: %s ffmod.dll clip...\n", argv[0]);
		return 2;
	}

	dll = nsk_pedll_load(argv[1], resolve, why, sizeof why);
	if (dll == NULL) {
		printf("LOAD FAILED: %s\n", why);
		return 1;
	}
	dll_base = nsk_pedll_base(dll);
	AddVectoredExceptionHandler(1, on_fault);
	printf("loaded base=0x%08x size=%u imports=%u (resolver %u)\n",
	       (unsigned) nsk_pedll_base(dll), (unsigned) nsk_pedll_size(dll),
	       nsk_pedll_imports(dll), resolved);

	printf("sym(nope)=%p\n", nsk_pedll_sym(dll, "nope"));
	get = (nskm_get_api_fn) nsk_pedll_sym(dll, NSKM_ENTRY);
	if (get == NULL) {
		printf("no %s\n", NSKM_ENTRY);
		return 1;
	}

	build_ctype();
	host.abi = NSKM_ABI + 1;
	host.ctype_ptr = ctab;
	printf("wrong ABI -> %p (want NULL)\n", (void *) get(&host));
	host.abi = NSKM_ABI;
	api = get(&host);
	if (api == NULL || api->abi != NSKM_ABI) {
		printf("get_api failed\n");
		return 1;
	}

	if (argc >= 6 && strcmp(argv[2], "--mse") == 0) {
		return mse_test(api, argv + 3);
	}
	if (argc >= 4 && strcmp(argv[2], "--stream") == 0) {
		return stream_test(api, argv[3]);
	}

	for (i = 2; i < argc; i++) {
		FILE *f = fopen(argv[i], "rb");
		uint8_t *buf, *px;
		long len;
		struct nsk_media *m;
		int w, h;
		double t;

		printf("%s\n", argv[i]);
		if (f == NULL) { printf("  cannot open\n"); fails++; continue; }
		fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
		buf = malloc(len);
		fread(buf, 1, len, f);
		fclose(f);

		m = api->open(buf, len);
		if (m == NULL) { printf("  OPEN FAILED\n"); fails++; free(buf); continue; }
		w = api->width(m);
		h = api->height(m);
		printf("  %dx%d dur=%.2f alpha=%d audio=%d\n", w, h,
		       api->duration(m), api->has_alpha(m), api->has_audio(m));

		if (w == 0 && h == 0) {
			/* Sound only: no frame to render. advance() runs the
			 * decoder a second past the clock; the position it
			 * reports is how far the FIFO has been filled. */
			double p;

			if (!api->has_audio(m)) { printf("  audio-only with no audio\n"); fails++; }
			if (!api->advance(m, 0.0)) { printf("  advance(0) decoded nothing\n"); fails++; }
			p = api->position(m);
			printf("  advance(0.0) -> pos=%.2f (want ~1.0)\n", p);
			if (p < 0.5) fails++;
			/* Without a sound device the FIFO is never drained,
			 * so a second call must not run further ahead. */
			api->advance(m, 0.0);
			printf("  advance(0.0) again -> pos=%.2f\n", api->position(m));
			if (api->render(m, NULL, 0, 0, 0, NSK_MEDIA_RGBA)) { printf("  render said yes\n"); fails++; }
			if (!api->seek(m, 3.0)) { printf("  seek failed\n"); fails++; }
			api->advance(m, 3.0);
			p = api->position(m);
			printf("  seek 3.0, advance(3.0) -> pos=%.2f (want ~4.0)\n", p);
			if (p < 3.4 || p > 4.6) fails++;
			printf("  ended=%d before the end (want 0)\n", api->ended(m));
			if (api->ended(m)) fails++;
			api->close(m);
			free(buf);
			continue;
		}

		px = calloc((size_t) w * h, 4);
		for (t = 0.2; t < 1.3; t += 0.5) {
			char lbl[32];
			bool adv = api->advance(m, t);
			bool r = api->render(m, px, w * 4, w, h, NSK_MEDIA_RGBA);
			snprintf(lbl, sizeof lbl, "t=%.1f pos=%.2f", t,
				 api->position(m));
			if (!adv || !r) { printf("    %s advance=%d render=%d\n", lbl, adv, r); fails++; }
			stats(lbl, px, w, h);
		}
		/* A different box size: the scaler is rebuilt. */
		api->render(m, px, (w / 2) * 4, w / 2, h / 2, NSK_MEDIA_BGRA);
		stats("half, BGRA", px, w / 2, h / 2);

		if (!api->seek(m, 0.5)) { printf("    seek failed\n"); fails++; }
		api->advance(m, 0.6);
		api->render(m, px, w * 4, w, h, NSK_MEDIA_RGBA);
		stats("after seek", px, w, h);

		while (api->advance(m, 1e9)) {
			;
		}
		printf("  ended=%d at pos=%.2f\n", api->ended(m), api->position(m));

		api->close(m);
		free(px);
		free(buf);
	}

	printf(fails ? "FAILURES: %d\n" : "all ok\n", fails);
	return fails != 0;
}


/* The DLL runs on a thread whose stack is COMMITTED up front. The kos32
 * libgcc's __chkstk_ms compares each probed page against fs:[8] -- the stack
 * bottom on ColibriOS -- and traps (int3, "Stack overflow") below it. On
 * Windows fs:[8] is the TEB's StackLimit, the lowest page committed SO FAR,
 * so ff_init_vlc_sparse's 8 KB frame (the MP3 decoder's init) tripped it on
 * the main thread whenever the stack had not yet grown that deep: exit code
 * 3, no message, and fine under gdb by accident. CreateThread's size is the
 * initial commit, which puts StackLimit 32 MB down where nothing reaches. */
struct main_args { int argc; char **argv; int ret; };

static DWORD WINAPI main_thread(void *p)
{
	struct main_args *a = p;

	a->ret = real_main(a->argc, a->argv);
	return 0;
}

int main(int argc, char **argv)
{
	struct main_args a = { argc, argv, 1 };
	HANDLE t = CreateThread(NULL, 32u << 20, main_thread, &a, 0, NULL);

	if (t == NULL) {
		return real_main(argc, argv);
	}
	WaitForSingleObject(t, INFINITE);
	CloseHandle(t);
	return a.ret;
}
