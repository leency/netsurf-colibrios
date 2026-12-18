/*
 * Host harness for the brotli side of nsk_gzip.h: nsk_brotli_decompress()
 * and nsk_content_encoding_parse().
 *
 * nsk_brotli.c has no fetcher dependencies at all (stdlib + brotli), so it
 * compiles here byte-for-byte as the device build sees it -- which is the
 * point: the buffer-growth loop is the only hand-written part of the brotli
 * path, and its NEEDS_MORE_OUTPUT branch only fires on inputs big enough that
 * 6x the compressed size is not enough. Feed it a real page asset.
 *
 *   brtest.exe                      -- header-parse table + self-check
 *   brtest.exe <file.br> [expected] -- decompress, print size, compare
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../netsurf-all-3.11/netsurf/content/fetchers/nsk_cenc.h"

/* nsk_gzip.c is not linked here (see build-brtest.sh); nsk_content_decode()
 * still references it, and NSK_CE_GZIP is never asked for. */
bool nsk_gzip_inflate(const unsigned char *src, size_t srclen,
		unsigned char **out, size_t *out_len)
{
	(void)src; (void)srclen; (void)out; (void)out_len;
	return false;
}

static int fails = 0;

static void expect_out(const char *what, const unsigned char *in, size_t inlen,
		bool want_ok, size_t want_len)
{
	unsigned char *out = NULL;
	size_t outlen = 12345;      /* poison: only a success may set it */
	bool got = nsk_brotli_decompress(in, inlen, &out, &outlen);

	if (got != want_ok || (got && outlen != want_len)) {
		printf("  %-28s -> %s %lu   *** FAIL (want %s %lu)\n", what,
				got ? "ok" : "fail",
				(unsigned long)(got ? outlen : 0),
				want_ok ? "ok" : "fail",
				(unsigned long)want_len);
		fails++;
	} else {
		printf("  %-28s -> %s %lu\n", what, got ? "ok" : "fail",
				(unsigned long)(got ? outlen : 0));
	}
	if (got)
		free(out);
}

static void expect_enc(const char *hdr, enum nsk_content_encoding want)
{
	enum nsk_content_encoding got = nsk_content_encoding_parse(hdr);

	printf("  %-28s -> %d %s\n", hdr, (int)got,
			got == want ? "" : "  *** FAIL");
	if (got != want)
		fails++;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		printf("Content-Encoding parse:\n");
		expect_enc("gzip", NSK_CE_GZIP);
		expect_enc("deflate", NSK_CE_GZIP);
		expect_enc("GZIP", NSK_CE_GZIP);
		expect_enc("br", NSK_CE_BROTLI);
		expect_enc("BR", NSK_CE_BROTLI);
		expect_enc("br;q=1.0", NSK_CE_BROTLI);
		expect_enc("identity, br", NSK_CE_BROTLI);
		expect_enc("gzip, br", NSK_CE_GZIP);  /* first decoder wins */
		expect_enc("identity", NSK_CE_NONE);
		expect_enc("", NSK_CE_NONE);
		/* The reason "br" is not matched with strcasestr: these must
		 * NOT be taken for brotli. */
		expect_enc("x-brand", NSK_CE_NONE);
		expect_enc("zebra", NSK_CE_NONE);

		/* A ZERO-LENGTH asset is a valid brotli stream, and for a
		 * long time this reported failure -- on which the fetchers
		 * pass the body through UNDECODED, so those two bytes reached
		 * the JS engine as the module source and QuickJS answered
		 * "SyntaxError: invalid UTF-8 sequence". Discourse's vendor.js
		 * is exactly this (everything moved into chunks), and
		 * discuss.codemirror.net is where it showed.
		 *
		 * `a1 01` is what nginx serves for an empty file: WBITS, then
		 * ISLAST + ISLASTEMPTY. Success with a length of 0 is the
		 * required answer -- not failure, and not a fabricated byte. */
		printf("\ndecode:\n");
		expect_out("empty stream (a1 01)",
				(const unsigned char *) "\xa1\x01", 2,
				true, 0);
		/* "" compressed with a stored (uncompressed) meta-block: the
		 * other spelling of nothing, and the one a proxy re-encoding
		 * a body tends to emit. */
		expect_out("empty stream (3b)",
				(const unsigned char *) "\x3b", 1, true, 0);
		/* Still a failure: a truncated/garbage stream that yields
		 * nothing must NOT be turned into an empty body, or a torn
		 * response would render as a blank page instead of an error. */
		expect_out("garbage", (const unsigned char *) "\xff\xff\xff\xff",
				4, false, 0);
		expect_out("no input at all", (const unsigned char *) "", 0,
				false, 0);

		printf(fails ? "\n%d FAILED\n" : "\nall ok\n", fails);
		return fails ? 1 : 0;
	}

	{
		FILE *fp = fopen(argv[1], "rb");
		unsigned char *in, *out = NULL;
		size_t inlen, outlen = 0;
		long sz;

		if (fp == NULL) {
			fprintf(stderr, "cannot open %s\n", argv[1]);
			return 1;
		}
		fseek(fp, 0, SEEK_END);
		sz = ftell(fp);
		fseek(fp, 0, SEEK_SET);
		in = malloc((size_t)sz);
		inlen = fread(in, 1, (size_t)sz, fp);
		fclose(fp);

		if (!nsk_brotli_decompress(in, inlen, &out, &outlen)) {
			printf("decompress FAILED (%lu bytes in)\n",
					(unsigned long)inlen);
			return 1;
		}

		printf("%lu -> %lu bytes\n", (unsigned long)inlen,
				(unsigned long)outlen);
		printf("first 60: %.60s\n", (char *)out);

		if (argc > 2) {
			unsigned long want = strtoul(argv[2], NULL, 10);
			if (outlen != want) {
				printf("*** FAIL: expected %lu\n", want);
				return 1;
			}
			printf("size matches\n");
		}
		free(out);
		free(in);
	}
	return 0;
}
