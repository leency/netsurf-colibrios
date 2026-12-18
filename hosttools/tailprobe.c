/* For which ASCII-prefix lengths does the codec pair emit U+FFFD for a
 * trailing bare continuation byte? Pinpoints the pivot-boundary dependence. */
#include <stdio.h>
#include <string.h>
#include <parserutils/charset/codec.h>

static size_t run(const uint8_t *in, size_t inlen, uint8_t *out, size_t cap)
{
	parserutils_charset_codec *rd, *wr;
	uint8_t *o = out;
	size_t ospace = cap;
	const uint8_t *d = in;
	size_t len = inlen;

	parserutils_charset_codec_create("UTF-8", &rd);
	parserutils_charset_codec_create("UTF-8", &wr);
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
			parserutils_charset_codec_encode(wr, &pp, &got,
					&o, &ospace);
	}
	parserutils_charset_codec_destroy(rd);
	parserutils_charset_codec_destroy(wr);
	return cap - ospace;
}

int main(void)
{
	uint8_t in[200], out[1024];
	size_t n;

	for (n = 0; n <= 140; n++) {
		size_t got;

		memset(in, 'a', n);
		in[n] = 0x96;
		got = run(in, n + 1, out, sizeof(out));
		printf("%c", got == n + 3 ? 'F' : got == n ? '.' : '?');
		if ((n + 1) % 70 == 0) printf("\n");
	}
	printf("\nF = trailing FFFD emitted, . = trailing byte silently lost\n");
	return 0;
}
