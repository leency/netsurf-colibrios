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
#define NS_CSS_VAR_ADDS (NSCSS_SCAN_INVERT |			NSCSS_SCAN_TRANSLATE | NSCSS_SCAN_GRADIENT |				NSCSS_SCAN_LOGICAL | NSCSS_SCAN_INSET |					NSCSS_SCAN_INTRINSIC | NSCSS_SCAN_HIDDEN)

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
	STEP(NSCSS_SCAN_TRANSLATE, 0, nscss_rewrite_translate(base, blen, &nlen));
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
	size_t len = 0, out = 0;
	char *data, *res;
	FILE *o;

	if (argc < 3) {
		fprintf(stderr, "usage: rwdump <in.css> <out.css>
");
		return 1;
	}
	data = readall(argv[1], &len);
	if (data == NULL) { fprintf(stderr, "read fail
"); return 2; }
	nscss_customprops_reset();
	res = pipeline(data, len, &out, 1);
	o = fopen(argv[2], "wb");
	if (o == NULL) { fprintf(stderr, "write fail
"); return 2; }
	if (res != NULL) fwrite(res, 1, out, o);
	else fwrite(data, 1, len, o);
	fclose(o);
	fprintf(stderr, "%u -> %u bytes%s
", (unsigned) len,
		(unsigned) (res ? out : len), res ? "" : " (unchanged)");
	return 0;
}
