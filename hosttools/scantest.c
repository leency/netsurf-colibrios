/* Host harness: does gating the rewrite passes on nscss_prescan_sheet()
 * change the output, and what does it save?
 *
 * Runs html_css_rewrite_sheet()'s pass sequence over each CSS file twice --
 * once calling every pass (as before), once skipping the passes the scan
 * says have nothing to do -- and compares the two results byte for byte.
 *
 * Build & run (see build-scantest.sh):
 *   ./build-scantest.sh && ./scantest.exe *.css
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "content/handlers/css/customprops.h"
#include "html/gradient.h"

#define VIEWPORT 1063
#define REPS 5

static double now_ms(void)
{
	return (double) clock() * 1000.0 / (double) CLOCKS_PER_SEC;
}

static char *readall(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	char *b;
	long sz;

	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1);
	*n = fread(b, 1, sz, f);
	b[*n] = 0;
	fclose(f);
	return b;
}

static int calls;
static int scans;

/* The ungated run is the code as it was before the scan existed: every pass
 * called, no scanning at all. It is both the timing baseline and the
 * reference output the gated run has to reproduce byte for byte. */
#define NS_CSS_VAR_ADDS (NSCSS_SCAN_INVERT | NSCSS_SCAN_GRADIENT |				NSCSS_SCAN_LOGICAL | NSCSS_SCAN_INSET |					NSCSS_SCAN_INTRINSIC | NSCSS_SCAN_HIDDEN)

#define STEP(mask, adds, expr) do {					\
		const char *base = res != NULL ? res : src;		\
		size_t blen = res != NULL ? rlen : srclen;		\
		size_t nlen = 0;					\
		char *nres;						\
									\
		if (gated && (mask) != 0 && (scan & (mask)) == 0)	\
			break;						\
		calls++;						\
		nres = (expr);						\
		if (nres != NULL) {					\
			free(res);					\
			res = nres;					\
			rlen = nlen;					\
			scan |= (adds);					\
		}							\
	} while (0)

static char *pipeline(const char *src, size_t srclen, size_t *out_len,
		int gated)
{
	size_t rlen = 0;
	char *res = NULL;
	unsigned int scan = 0;

	if (gated) {
		scan = nscss_prescan_sheet(src, srclen);
		scans++;
	}

	STEP(NSCSS_SCAN_SHADOW, 0,
		nscss_drop_shadow_selectors(base, blen, &nlen));
	STEP(NSCSS_SCAN_SUPPORTS, 0, nscss_unwrap_supports(base, blen, &nlen));
	STEP(NSCSS_SCAN_CONTAINER, 0,
		nscss_unwrap_container(base, blen, VIEWPORT, &nlen));
	STEP(NSCSS_SCAN_NESTING, 0,
		nscss_flatten_css_nesting(base, blen, &nlen));
	STEP(NSCSS_SCAN_MEDIA, 0,
		nscss_flatten_nested_media(base, blen, VIEWPORT, &nlen));
	STEP(NSCSS_SCAN_COLOR_SCHEME, NSCSS_SCAN_CUSTOMPROP,
		nscss_rewrite_color_scheme(base, blen, &nlen));
	STEP(NSCSS_SCAN_MODERN_SEL, 0,
		nscss_rewrite_modern_selectors(base, blen, &nlen));
	STEP(NSCSS_SCAN_SEL_COMPAT, 0,
		nscss_rewrite_selector_compat(base, blen, &nlen));
	STEP(NSCSS_SCAN_ASPECT, 0,
		nscss_rewrite_aspect_spacers(base, blen, &nlen));
	STEP(NSCSS_SCAN_VAR | NSCSS_SCAN_CUSTOMPROP, NS_CSS_VAR_ADDS,
		nscss_resolve_custom_properties(base, blen, &nlen));
	STEP(NSCSS_SCAN_INVERT, 0,
		nscss_rewrite_filter_invert(base, blen, &nlen));
	STEP(NSCSS_SCAN_GRADIENT, 0, nscss_rewrite_gradients(base, blen, &nlen));
	STEP(NSCSS_SCAN_LOGICAL, 0,
		nscss_rewrite_logical_props(base, blen, &nlen));
	STEP(NSCSS_SCAN_INSET, 0, nscss_rewrite_inset(base, blen, &nlen));
	STEP(NSCSS_SCAN_INTRINSIC, 0,
		nscss_rewrite_intrinsic_max(base, blen, &nlen));
	STEP(NSCSS_SCAN_HIDDEN, 0,
		nscss_rewrite_hidden_idioms(base, blen, &nlen));

	*out_len = rlen;
	return res;
}

int main(int argc, char **argv)
{
	int i, bad = 0;

	if (argc < 2) {
		fprintf(stderr, "usage: scantest <file.css> ...\n");
		return 1;
	}

	for (i = 1; i != argc; i++) {
		size_t len = 0, alen = 0, blen2 = 0;
		char *data = readall(argv[i], &len);
		char *plain, *fast;
		int plain_calls, fast_calls, plain_scans, fast_scans, rep;
		double t0, t_plain, t_fast;

		if (data == NULL) {
			fprintf(stderr, "%s: read fail\n", argv[i]);
			bad = 1;
			continue;
		}

		/* Best of N, not one shot: clock() has millisecond resolution
		 * and a loaded machine swings a single run by 2x, which is
		 * wider than the effect being measured.
		 *
		 * Every repetition resets the palette first, or the second
		 * one resolves var()s the first one registered. */
		plain = NULL;
		fast = NULL;
		t_plain = t_fast = 1e30;
		plain_calls = fast_calls = plain_scans = fast_scans = 0;

		for (rep = 0; rep != REPS; rep++) {
			double dt;

			nscss_customprops_reset();
			calls = scans = 0;
			free(plain);
			t0 = now_ms();
			plain = pipeline(data, len, &alen, 0);
			dt = now_ms() - t0;
			if (dt < t_plain)
				t_plain = dt;
			plain_calls = calls;
			plain_scans = scans;

			nscss_customprops_reset();
			calls = scans = 0;
			free(fast);
			t0 = now_ms();
			fast = pipeline(data, len, &blen2, 1);
			dt = now_ms() - t0;
			if (dt < t_fast)
				t_fast = dt;
			fast_calls = calls;
			fast_scans = scans;
		}

		if (alen != blen2 ||
		    (plain == NULL) != (fast == NULL) ||
		    (plain != NULL && memcmp(plain, fast, alen) != 0)) {
			printf("MISMATCH %s: %u vs %u bytes\n", argv[i],
				(unsigned) alen, (unsigned) blen2);
			bad = 1;
		} else {
			double t_scan;

			t0 = now_ms();
			nscss_prescan_sheet(data, len);
			t_scan = now_ms() - t0;

			printf("ok %-30s %7u B  %2d->%2d calls  "
				"%d->%d scans  %6.1f -> %6.1f ms"
				"  (scan %.1f ms)\n",
				argv[i], (unsigned) len,
				plain_calls, fast_calls,
				plain_scans, fast_scans,
				t_plain, t_fast, t_scan);
		}

		free(plain);
		free(fast);
		free(data);
	}

	return bad;
}
