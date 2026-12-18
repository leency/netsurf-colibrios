/* Walk \a in as UTF-8 per the WHATWG encoding standard, writing the sanitised
 * form to \a out when it is non-NULL and only measuring when it is NULL.
 * Every ill-formed run becomes one U+FFFD. Returns the length of the
 * sanitised form; *bad_out, when given, receives the number of replacements,
 * so a zero there means "\a in was already well-formed". Backs
 * __nsUtf8Decode() below.
 */
static size_t nsk_utf8_sanitise(const unsigned char *in, size_t len,
				unsigned char *out, size_t *bad_out)
{
	size_t i = 0, o = 0, bad = 0;

	while (i < len) {
		unsigned char b = in[i];
		unsigned int lower = 0x80, upper = 0xBF;
		unsigned int needed = 0, seen = 0;
		size_t start = i;
		bool ok;

		if (b < 0x80) {
			if (out != NULL) {
				out[o] = b;
			}
			o++;
			i++;
			continue;
		}

		/* Narrowing the accepted range of the FIRST continuation byte
		 * is what rejects overlongs, surrogates and > U+10FFFF, and it
		 * rejects them one byte in -- so an ill-formed run yields one
		 * U+FFFD and the byte that broke it starts afresh, which is
		 * what the standard asks for. */
		if (b >= 0xC2 && b <= 0xDF) {
			needed = 1;
		} else if (b >= 0xE0 && b <= 0xEF) {
			needed = 2;
			if (b == 0xE0) {
				lower = 0xA0;	/* no overlong 3-byte */
			} else if (b == 0xED) {
				upper = 0x9F;	/* no surrogate */
			}
		} else if (b >= 0xF0 && b <= 0xF4) {
			needed = 3;
			if (b == 0xF0) {
				lower = 0x90;	/* no overlong 4-byte */
			} else if (b == 0xF4) {
				upper = 0x8F;	/* no > U+10FFFF */
			}
		}

		i++;				/* past the leading byte */

		if (needed == 0) {
			ok = false;		/* continuation, C0/C1, F5+ */
		} else {
			while (seen < needed && i < len) {
				unsigned char cb = in[i];

				if (cb < lower || cb > upper) {
					break;	/* leave i: it starts afresh */
				}
				lower = 0x80;
				upper = 0xBF;
				i++;
				seen++;
			}
			ok = (seen == needed);
		}

		if (ok) {
			if (out != NULL) {
				memcpy(out + o, in + start, i - start);
			}
			o += i - start;
		} else {
			if (out != NULL) {
				out[o] = 0xEF;
				out[o + 1] = 0xBF;
				out[o + 2] = 0xBD;
			}
			o += 3;
			bad++;
		}
	}

	if (bad_out != NULL) {
		*bad_out = bad;
	}
	return o;
}
