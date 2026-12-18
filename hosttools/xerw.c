/* Host harness: run the CURRENT html_css_rewrite_sheet() pass sequence over a
 * sheet and dump the result, so a rule can be read as libcss will see it.
 *
 * rwdump.c predates the fused prevar/decls walks, the @property pass and the
 * media prune, so it no longer reproduces what the device does.
 *
 *   ./build-xerw.sh && ./xerw.exe xe.css xe.out.css [viewport]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "content/handlers/css/customprops.h"
#include "html/gradient.h"

static int viewport = 1253;
static const char *needle;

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

#define NS_CSS_VAR_ADDS (NSCSS_SCAN_INVERT | NSCSS_SCAN_TRANSLATE |	\
		NSCSS_SCAN_GRADIENT | NSCSS_SCAN_LOGICAL |		\
		NSCSS_SCAN_INSET | NSCSS_SCAN_INTRINSIC |		\
		NSCSS_SCAN_HIDDEN)

/* With XERW_NEEDLE set, report after every pass how many times that byte
 * string is still in the sheet: the pass where the count drops is the one that
 * ate it. A rewrite silently swallowing an `@media` prelude is the recurring
 * failure mode here (shopify.com's header, 2026-08-10). */
static int needle_count(const char *s, size_t n)
{
	size_t nl = strlen(needle), k;
	int c = 0;

	for (k = 0; nl > 0 && k + nl <= n; k++)
		if (memcmp(s + k, needle, nl) == 0)
			c++;

	return c;
}

static void needle_report(const char *pass, const char *s, size_t n)
{
	if (needle != NULL)
		fprintf(stderr, "  %-34s %d\n", pass, needle_count(s, n));
}

#define STEP(mask, adds, expr) do {					\
		const char *base = res != NULL ? res : src;		\
		size_t blen = res != NULL ? rlen : srclen;		\
		size_t nlen = 0;					\
		char *nres;						\
									\
		if ((mask) != 0 && (scan & (mask)) == 0)			\
			break;						\
		nres = (expr);						\
		if (nres != NULL) {					\
			free(res);					\
			res = nres;					\
			rlen = nlen;					\
			scan |= (adds);					\
		}							\
		needle_report(#expr, res ? res : src,			\
				res ? rlen : srclen);			\
	} while (0)

static char *pipeline(const char *src, size_t srclen, size_t *out_len)
{
	size_t rlen = 0;
	char *res = NULL;
	unsigned int scan = nscss_prescan_sheet(src, srclen);

	needle_report("(input)", src, srclen);

	/* Mirror html_css_rewrite_sheet()'s CURRENT order (css.c step 0.3
	 * onwards): prune first, prune again for what the flatteners hoist,
	 * @property folded into the prevar walk, and no custom-property
	 * substitution pass at all -- libcss resolves var() per element now.
	 * Keeping the old order here made the harness disagree with the
	 * device's SHEETSZ line by ~1.8KB, which is exactly the sort of
	 * mismatch that sends an investigation the wrong way. */
	STEP(NSCSS_SCAN_MEDIA_TOP, 0,
		nscss_prune_media(base, blen, viewport, &nlen));
	scan &= ~NSCSS_SCAN_MEDIA_TOP;
	STEP(NSCSS_SCAN_SHADOW, 0,
		nscss_drop_shadow_selectors_scoped(base, blen, &nlen, false));
	STEP(NSCSS_SCAN_CONTAINER, NSCSS_SCAN_MEDIA_TOP,
		nscss_unwrap_container(base, blen, viewport, &nlen));
	STEP(NSCSS_SCAN_NESTING, NSCSS_SCAN_MEDIA_TOP,
		nscss_flatten_css_nesting(base, blen, &nlen));
	STEP(NSCSS_SCAN_MEDIA, NSCSS_SCAN_MEDIA_TOP,
		nscss_flatten_nested_media(base, blen, viewport, &nlen));
	STEP(NSCSS_SCAN_MEDIA_TOP, 0,
		nscss_prune_media(base, blen, viewport, &nlen));
	STEP(NSCSS_SCAN_COLOR_SCHEME | NSCSS_SCAN_SUBGRID |
			NSCSS_SCAN_MODERN_SEL | NSCSS_SCAN_SEL_COMPAT |
			NSCSS_SCAN_ASPECT | NSCSS_SCAN_TEXTFILL |
			NSCSS_SCAN_ATPROPERTY | NSCSS_SCAN_VAR, 0,
		nscss_rewrite_prevar(base, blen, scan, &nlen));
	STEP(NSCSS_SCAN_INVERT | NSCSS_SCAN_TRANSLATE |
			NSCSS_SCAN_GRADIENT | NSCSS_SCAN_LOGICAL |
			NSCSS_SCAN_INSET | NSCSS_SCAN_INTRINSIC |
			NSCSS_SCAN_HIDDEN, 0,
		nscss_rewrite_decls(base, blen, scan, &nlen));

	*out_len = rlen;
	return res;
}

int main(int argc, char **argv)
{
	size_t len = 0, out = 0;
	char *data, *res;
	FILE *o;

	if (argc < 3) {
		fprintf(stderr, "usage: xerw <in.css> <out.css> [viewport]\n");
		return 1;
	}
	if (argc > 3)
		viewport = atoi(argv[3]);

	data = readall(argv[1], &len);
	if (data == NULL) {
		fprintf(stderr, "read fail\n");
		return 2;
	}
	needle = getenv("XERW_NEEDLE");
	/* XERW_NOJS=1 answers `(scripting: none)` the way a JS-off run does. */
	nscss_customprops_set_scripting(getenv("XERW_NOJS") == NULL);
	/* The @media prune answers height queries too, so the harness has to
	 * be told the viewport height the device had (XERW_VH), and whether
	 * it was in dark mode (XERW_DARK) -- without them the rewritten size
	 * does not match the device's SHEETSZ line. */
	if (getenv("XERW_VH") != NULL)
		nscss_customprops_set_viewport_height(atoi(getenv("XERW_VH")));
	nscss_customprops_set_dark_mode(getenv("XERW_DARK") != NULL);
	nscss_customprops_reset();
	res = pipeline(data, len, &out);
	o = fopen(argv[2], "wb");
	if (o == NULL) {
		fprintf(stderr, "write fail\n");
		return 2;
	}
	if (res != NULL)
		fwrite(res, 1, out, o);
	else
		fwrite(data, 1, len, o);
	fclose(o);
	fprintf(stderr, "%u -> %u bytes%s\n", (unsigned) len,
		(unsigned) (res ? out : len), res ? "" : " (unchanged)");
	return 0;
}
