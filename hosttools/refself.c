/* Is the OLD codec-pair path itself chunking-dependent on invalid input?
 * Compare reference vs reference at two different chunkings. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <parserutils/charset/codec.h>

static size_t reference(const uint8_t *in, size_t inlen, uint8_t *out,
		size_t outcap, const size_t *cuts, int ncuts)
{
	parserutils_charset_codec *rd, *wr;
	uint8_t *o = out;
	size_t ospace = outcap;
	size_t pos = 0;
	int seg;

	parserutils_charset_codec_create("UTF-8", &rd);
	parserutils_charset_codec_create("UTF-8", &wr);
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

int main(void)
{
	/* trailing bare continuation, preceded by ASCII */
	static const uint8_t t1[] = { 'a', 'b', 0x96 };
	/* invalid in the middle, cut right after it or not */
	static const uint8_t t2[] = { 'a', 0x96, 'b', 'c', 0x96 };
	static uint8_t a[4096], b[4096];
	size_t cut;
	int diffs = 0;

	for (cut = 1; cut < sizeof(t1); cut++) {
		size_t na = reference(t1, sizeof(t1), a, sizeof(a), NULL, 0);
		size_t nb = reference(t1, sizeof(t1), b, sizeof(b), &cut, 1);
		if (na != nb || memcmp(a, b, na)) {
			printf("t1 cut=%u: whole=%u cut=%u\n",
				(unsigned) cut, (unsigned) na, (unsigned) nb);
			diffs++;
		}
	}
	for (cut = 1; cut < sizeof(t2); cut++) {
		size_t na = reference(t2, sizeof(t2), a, sizeof(a), NULL, 0);
		size_t nb = reference(t2, sizeof(t2), b, sizeof(b), &cut, 1);
		if (na != nb || memcmp(a, b, na)) {
			printf("t2 cut=%u: whole=%u cut=%u\n",
				(unsigned) cut, (unsigned) na, (unsigned) nb);
			diffs++;
		}
	}
	printf(diffs ? "OLD PATH IS CHUNKING-DEPENDENT (%d diffs)\n"
		     : "old path chunk-invariant\n", diffs);
	return 0;
}
