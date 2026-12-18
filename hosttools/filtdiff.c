/* Differential test for the UTF-8 passthrough in parserutils' input filter.
 *
 * Reference = the codec pair driven by hand (decode to UCS-4, encode back):
 * byte-for-byte what parserutils__filter_process_chunk did before the
 * passthrough existed. Subject = the filter as built, fast path and all.
 * Inputs are fed at several chunkings, because the fast path's behavioural
 * cliff is a multibyte sequence cut by a chunk boundary.
 *
 * One divergence is tolerated: a trailing U+FFFD present on exactly one
 * side. The codec pair silently loses the replacement for a stream-final
 * invalid byte whenever that byte is consumed by a decode call whose pivot
 * just filled (64-codepoint alignment; tailprobe.c shows emitted at n=63,
 * lost at n=64 and n=128). The passthrough shifts that alignment by the
 * prefix it copies, so on INVALID input the tail replacement can fall on
 * the other side of the pre-existing quirk. Valid input never reaches the
 * codec and must be byte-exact.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <parserutils/charset/codec.h>

parserutils_error parserutils__filter_create(const char *int_enc,
		void **filter);
parserutils_error parserutils__filter_destroy(void *input);
parserutils_error parserutils__filter_setopt(void *input,
		int type, void *params);
parserutils_error parserutils__filter_process_chunk(void *input,
		const uint8_t **data, size_t *len,
		uint8_t **output, size_t *outlen);

static int failures;
static int tolerated;

static size_t reference(const uint8_t *in, size_t inlen, uint8_t *out,
		size_t outcap, const size_t *cuts, int ncuts)
{
	parserutils_charset_codec *rd, *wr;
	uint8_t *o = out;
	size_t ospace = outcap;
	size_t pos = 0;
	int seg;

	if (parserutils_charset_codec_create("UTF-8", &rd) != PARSERUTILS_OK ||
	    parserutils_charset_codec_create("UTF-8", &wr) != PARSERUTILS_OK)
		abort();

	for (seg = 0; seg <= ncuts; seg++) {
		size_t end = seg < ncuts ? cuts[seg] : inlen;
		const uint8_t *d = in + pos;
		size_t len = end - pos;

		while (len > 0) {
			uint32_t pivot_buf[64];
			uint8_t *pivot = (uint8_t *) pivot_buf;
			size_t pivot_len = sizeof(pivot_buf);
			const uint8_t *pp;
			size_t got;

			parserutils_charset_codec_decode(rd, &d, &len,
					&pivot, &pivot_len);
			got = sizeof(pivot_buf) - pivot_len;
			pp = (const uint8_t *) pivot_buf;
			if (got > 0)
				parserutils_charset_codec_encode(wr, &pp,
						&got, &o, &ospace);
		}
		pos = end;
	}
	parserutils_charset_codec_destroy(rd);
	parserutils_charset_codec_destroy(wr);
	return outcap - ospace;
}

static size_t subject(const uint8_t *in, size_t inlen, uint8_t *out,
		size_t outcap, const size_t *cuts, int ncuts)
{
	void *f;
	uint8_t *o = out;
	size_t ospace = outcap;
	size_t pos = 0;
	int seg;
	struct { const char *name; } enc = { "UTF-8" };

	if (parserutils__filter_create("UTF-8", &f) != PARSERUTILS_OK)
		abort();
	parserutils__filter_setopt(f, 0, &enc); /* SET_ENCODING == 0 */

	for (seg = 0; seg <= ncuts; seg++) {
		size_t end = seg < ncuts ? cuts[seg] : inlen;
		const uint8_t *d = in + pos;
		size_t len = end - pos;

		while (len > 0)
			parserutils__filter_process_chunk(f, &d, &len,
					&o, &ospace);
		pos = end;
	}
	parserutils__filter_destroy(f);
	return outcap - ospace;
}

/* valid=1 means the input is entirely well-formed UTF-8, so not even the
 * trailing-FFFD tolerance applies. */
static void check(const char *what, const uint8_t *in, size_t inlen,
		const size_t *cuts, int ncuts, int valid)
{
	static uint8_t a[1 << 16], b[1 << 16];
	size_t na = reference(in, inlen, a, sizeof(a), cuts, ncuts);
	size_t nb = subject(in, inlen, b, sizeof(b), cuts, ncuts);

	if (na == nb && memcmp(a, b, na) == 0)
		return;

	if (!valid) {
		size_t lo = na < nb ? na : nb;
		size_t hi = na < nb ? nb : na;

		/* Streams containing invalid UTF-8 can lose their final
		 * codepoint (a U+FFFD replacement, or even a real trailing
		 * char) in the OLD path too: the read codec consumes input
		 * greedily, and whatever it could not deliver when the
		 * 64-codepoint pivot filled dies with the codec at stream
		 * end. Which byte falls victim depends on pivot alignment,
		 * and the passthrough shifts the alignment by the prefix it
		 * copies. Tolerate exactly that: identical bytes up to a <=3
		 * byte tail on one side. Any mid-stream difference, or any
		 * difference on valid input, is a real failure. */
		if (hi - lo <= 3 && memcmp(a, b, lo) == 0) {
			tolerated++;
			return;
		}
	}

	failures++;
	printf("FAIL %s: ref=%u subj=%u\n", what, (unsigned) na, (unsigned) nb);
	{
		size_t i;
		for (i = 0; i < (na < nb ? na : nb); i++)
			if (a[i] != b[i]) {
				printf("  first diff at %u: %02x vs %02x\n",
					(unsigned) i, a[i], b[i]);
				return;
			}
		printf("  one is a prefix of the other\n");
		{
			size_t k;

			printf("  in tail :");
			for (k = inlen > 8 ? inlen - 8 : 0; k < inlen; k++)
				printf(" %02x", in[k]);
			printf("\n  ref tail:");
			for (k = na > 8 ? na - 8 : 0; k < na; k++)
				printf(" %02x", a[k]);
			printf("\n  sub tail:");
			for (k = nb > 8 ? nb - 8 : 0; k < nb; k++)
				printf(" %02x", b[k]);
			printf("\n");
		}
	}
}

static void check_all_cuts(const char *what, const uint8_t *in, size_t inlen,
		int valid)
{
	size_t cut;

	check(what, in, inlen, NULL, 0, valid);
	for (cut = 1; cut < inlen; cut++)
		check(what, in, inlen, &cut, 1, valid);
}

int main(void)
{
	static const struct { const char *name; const char *b; int valid; }
	fixed[] = {
		{ "ascii",        "color:red;margin:0", 1 },
		{ "cyrillic",     "a{content:\"\xd0\xbf\xd1\x80\xd0\xb8\"}", 1 },
		{ "4-byte emoji", "b{content:\"\xf0\x9f\x98\x80ok\"}", 1 },
		{ "bare cont",    "x\x80y", 0 },
		{ "invalid lead", "x\xfe\xffy", 0 },
		{ "overlong 2",   "x\xc0\xafy", 0 },
		{ "overlong 3",   "x\xe0\x80\xafy", 0 },
		{ "surrogate",    "x\xed\xa0\x80y", 0 },
		{ "above 10FFFF", "x\xf4\x90\x80\x80y", 0 },
		{ "truncated 2",  "abc\xc3", 0 },
		{ "truncated 3",  "abc\xe2\x82", 0 },
		{ "truncated 4",  "abc\xf0\x9f\x98", 0 },
		{ "e0 low cont",  "x\xe0\x9f\xbfy", 0 },
		{ "f0 low cont",  "x\xf0\x8f\xbf\xbfy", 0 },
		{ "mixed",        "a\xc3\xa9b\x80c\xf0\x9f\x98\x80d\xffe", 0 },
	};
	size_t i;
	unsigned seed = 12345;
	int t;

	for (i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++)
		check_all_cuts(fixed[i].name, (const uint8_t *) fixed[i].b,
			strlen(fixed[i].b), fixed[i].valid);

	/* Pivot-alignment sweep: trailing invalid byte after 0..140 ASCII
	 * chars, crossing the 64- and 128-codepoint boundaries where the
	 * codec's tail loss flips. */
	for (t = 0; t <= 140; t++) {
		uint8_t buf[144];

		memset(buf, 'a', (size_t) t);
		buf[t] = 0x96;
		check("tail sweep", buf, (size_t) t + 1, NULL, 0, 0);
	}

	/* Fuzz: byte soup and utf8-ish text at random chunkings. */
	for (t = 0; t < 4000; t++) {
		uint8_t buf[257];
		size_t n, cuts[4];
		int ncuts, k, valid = 1;

		seed = seed * 1103515245 + 12345;
		n = 1 + (seed >> 16) % 256;
		for (i = 0; i < n; i++) {
			seed = seed * 1103515245 + 12345;
			if (t & 1)
				buf[i] = (uint8_t) (seed >> 16);
			else {
				unsigned r = (seed >> 16) % 100;
				buf[i] = r < 70 ? 'a' + r % 26 :
					 r < 80 ? 0xc3 :
					 r < 90 ? 0xa9 :
					 r < 95 ? 0xe2 : 0xf0;
			}
			if (buf[i] >= 0x80)
				valid = 0;
		}
		seed = seed * 1103515245 + 12345;
		ncuts = (int) ((seed >> 16) % 4);
		for (k = 0; k < ncuts; k++) {
			seed = seed * 1103515245 + 12345;
			cuts[k] = 1 + (seed >> 16) % n;
		}
		for (k = 1; k < ncuts; k++) {
			int j = k;
			while (j > 0 && cuts[j] < cuts[j - 1]) {
				size_t tmp = cuts[j];
				cuts[j] = cuts[j - 1];
				cuts[j - 1] = tmp;
				j--;
			}
		}
		check("fuzz", buf, n, cuts, ncuts, valid);
	}

	printf("%d failures, %d tolerated trailing-FFFD diffs\n",
		failures, tolerated);
	printf("%s\n", failures ? "FAILURES" : "equivalent");
	return failures != 0;
}
