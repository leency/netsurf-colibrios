/*
 * Host harness for the gzip/deflate side of nsk_cenc.h: nsk_gzip_inflate().
 *
 * The brotli twin (brtest.c) covers nsk_brotli.c; this one exists because the
 * two decoders answer the same question and have to answer it the same way,
 * and because the deflate path has a retry the brotli path does not (a raw,
 * headerless stream labelled "deflate" is inflated a second time with
 * windowBits -15).
 *
 * The case that matters most here is an EMPTY body. A zero-length asset is a
 * perfectly ordinary thing for a server to send under Content-Encoding, and
 * both decoders used to report it as a decode failure -- on which the
 * fetchers hand the RAW COMPRESSED BYTES on as the body. That is how
 * Discourse's (genuinely empty) vendor.js reached QuickJS as two bytes of
 * brotli header and came back "SyntaxError: invalid UTF-8 sequence". Success
 * with a length of zero is the required answer; a stream that merely FAILED
 * to produce anything must still be a failure, or a torn response would
 * render as a blank page instead of an error.
 *
 * Build & run: ./build-gztest.sh && ./gztest.exe
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../netsurf-all-3.11/netsurf/content/fetchers/nsk_cenc.h"

/* nsk_brotli.c is not linked here (see build-gztest.sh, and the mirror-image
 * comment in build-brtest.sh); nsk_content_decode() still references it. */
bool nsk_brotli_decompress(const unsigned char *src, size_t srclen,
		unsigned char **out, size_t *out_len)
{
	(void)src; (void)srclen; (void)out; (void)out_len;
	return false;
}

static int fails = 0;

/* Every stream below is a literal so the harness needs no fixture files and
 * no compressor. LEN() cannot use strlen(): these contain NUL bytes. */
#define LEN(lit) (sizeof(lit) - 1)

/* gzip of "" -- header, one empty stored block, CRC 0, ISIZE 0. */
static const char GZ_EMPTY[] =
	"\x1f\x8b\x08\x00\x00\x00\x00\x00\x02\xff\x03\x00"
	"\x00\x00\x00\x00\x00\x00\x00\x00";
/* gzip of "hello". */
static const char GZ_HELLO[] =
	"\x1f\x8b\x08\x00\x00\x00\x00\x00\x02\xff"
	"\xcb\x48\xcd\xc9\xc9\x07\x00\x86\xa6\x10\x36\x05\x00\x00\x00";
/* zlib-wrapped deflate of "" -- what a correct "Content-Encoding: deflate"
 * carries (RFC 1950). */
static const char ZL_EMPTY[] = "\x78\x9c\x03\x00\x00\x00\x00\x01";
/* RAW deflate of "", headerless: the OTHER thing servers label "deflate".
 * Only the windowBits -15 retry can read this one. */
static const char RAW_EMPTY[] = "\x03\x00";

static void expect(const char *what, const char *in, size_t inlen,
		bool want_ok, size_t want_len, const char *want_text)
{
	unsigned char *out = NULL;
	size_t outlen = 12345;      /* poison: only a success may set it */
	bool got = nsk_gzip_inflate((const unsigned char *) in, inlen,
			&out, &outlen);
	bool bad = (got != want_ok);

	if (got && !bad) {
		if (outlen != want_len)
			bad = true;
		else if (want_text != NULL &&
				memcmp(out, want_text, want_len) != 0)
			bad = true;
	}

	printf("  %-32s -> %s %lu%s\n", what, got ? "ok" : "fail",
			(unsigned long)(got ? outlen : 0),
			bad ? "   *** FAIL" : "");
	if (bad)
		fails++;
	if (got)
		free(out);
}

/* The same streams through the dispatcher both fetchers actually call, so a
 * header that names gzip really does reach this decoder. */
static void expect_via_cenc(const char *hdr, const char *in, size_t inlen,
		bool want_ok, size_t want_len)
{
	enum nsk_content_encoding enc = nsk_content_encoding_parse(hdr);
	unsigned char *out = NULL;
	size_t outlen = 12345;
	bool got = nsk_content_decode(enc, (const unsigned char *) in, inlen,
			&out, &outlen);
	bool bad = (got != want_ok) || (got && outlen != want_len);

	printf("  %-32s -> %s %lu%s\n", hdr, got ? "ok" : "fail",
			(unsigned long)(got ? outlen : 0),
			bad ? "   *** FAIL" : "");
	if (bad)
		fails++;
	if (got)
		free(out);
}

int main(void)
{
	printf("nsk_gzip_inflate:\n");

	/* An empty body is an ANSWER. Reporting failure here is what made the
	 * fetchers show the compressed bytes instead. */
	expect("gzip of \"\"", GZ_EMPTY, LEN(GZ_EMPTY), true, 0, "");
	expect("zlib deflate of \"\"", ZL_EMPTY, LEN(ZL_EMPTY), true, 0, "");
	/* Reaches Z_STREAM_END only on the headerless retry. */
	expect("raw deflate of \"\"", RAW_EMPTY, LEN(RAW_EMPTY), true, 0, "");

	/* ...and the ordinary case still works, so "always succeed" would not
	 * pass this file either. */
	expect("gzip of \"hello\"", GZ_HELLO, LEN(GZ_HELLO), true, 5, "hello");

	/* A stream that produced nothing because it is broken stays a
	 * failure: the caller falls back to showing the body verbatim, which
	 * is right for a mislabelled response and wrong for a torn one, but
	 * either way it must not be reported as an empty document. */
	expect("garbage", "\xff\xff\xff\xff", 4, false, 0, NULL);
	expect("gzip header, no body", "\x1f\x8b\x08\x00", 4, false, 0, NULL);
	expect("no input at all", "", 0, false, 0, NULL);

	/* A TRUNCATED stream keeps its prefix -- a partly rendered page beats
	 * no page -- which is the rule the empty-stream change had to leave
	 * alone. Cut the "hello" stream before its trailer. */
	expect("truncated gzip keeps the prefix", GZ_HELLO, 17,
			true, 5, "hello");

	printf("\nthrough nsk_content_decode:\n");
	expect_via_cenc("gzip", GZ_EMPTY, LEN(GZ_EMPTY), true, 0);
	expect_via_cenc("deflate", ZL_EMPTY, LEN(ZL_EMPTY), true, 0);
	expect_via_cenc("identity", GZ_EMPTY, LEN(GZ_EMPTY), false, 0);

	printf(fails ? "\n%d FAILED\n" : "\nall ok\n", fails);
	return fails ? 1 : 0;
}
