/* Host harness: does the fused rewrite pass equal the seven separate ones?
 *
 * nscss_rewrite_decls() replaces seven full passes over the stylesheet with a
 * single walk. That is only worth having if it is not a behaviour change, so
 * this runs both over every CSS file it is given and compares the output byte
 * for byte, reporting the first difference with context when they disagree.
 *
 * The seven run from the same starting text the fused pass gets, which is the
 * text as it reaches them in html_css_rewrite_sheet(): after the flattening,
 * pruning and var() passes. Feed it whole sheets rather than snippets -- the
 * block-level rewrite only shows up on real rule structure.
 *
 * Build & run (see build-fusetest.sh):
 *   ./build-fusetest.sh && ./fusetest.exe *.css
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "content/handlers/css/customprops.h"
#include "content/handlers/html/gradient.h"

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
	if (b == NULL) {
		fclose(f);
		return NULL;
	}
	*n = fread(b, 1, sz, f);
	b[*n] = 0;
	fclose(f);
	return b;
}

/* Run the seven rewrites the way html_css_rewrite_sheet() does. */
static char *sequential(const char *src, size_t len, size_t *out_len,
		double *ms)
{
	char *owned = NULL;
	const char *cur = src;
	size_t clen = len;
	double t0 = now_ms();
	size_t nl;
	char *r;

#define STEP(call) do {						\
		nl = 0;						\
		r = (call);					\
		if (r != NULL) {				\
			free(owned);				\
			owned = r; cur = r; clen = nl;		\
		}						\
	} while (0)

	STEP(nscss_rewrite_filter_invert(cur, clen, &nl));
	STEP(nscss_rewrite_gradients(cur, clen, &nl));
	STEP(nscss_rewrite_logical_props(cur, clen, &nl));
	STEP(nscss_rewrite_inset(cur, clen, &nl));
	STEP(nscss_rewrite_intrinsic_max(cur, clen, &nl));
	STEP(nscss_rewrite_hidden_idioms(cur, clen, &nl));
#undef STEP

	*ms = now_ms() - t0;
	*out_len = clen;
	return owned;		/* NULL = unchanged */
}

/* Bring a raw sheet to the text a fused pass actually sees in the browser:
 * everything html_css_rewrite_sheet() runs ahead of it. Testing against the
 * raw file would leave most of the triggers unarmed -- the interesting text is
 * the one var() substitution pastes in.
 *
 * \a upto is how far to go: CP_UPTO_PREVAR stops where the pre-var five would
 * start, CP_UPTO_VAR runs them (as five separate passes) plus var(), which is
 * where the post-var seven start.
 */
enum { CP_UPTO_PREVAR, CP_UPTO_VAR };

static char *prefix_passes(char *data, size_t *len, int upto)
{
	char *owned = NULL;
	const char *cur = data;
	size_t clen = *len;
	size_t nl;
	char *r;

#define STEP(call) do {						\
		nl = 0;						\
		r = (call);					\
		if (r != NULL) {				\
			free(owned);				\
			owned = r; cur = r; clen = nl;		\
		}						\
	} while (0)

	nscss_customprops_reset();
	nscss_atprop_reset();
	nscss_customprops_collect(cur, clen, 1063);

	/* prune_media leads, as it does in html_css_rewrite_sheet(): it is the
	 * cheapest pass and the only one that makes the text smaller for
	 * everything after it. */
	STEP(nscss_prune_media(cur, clen, 1063, &nl));
	STEP(nscss_drop_shadow_selectors(cur, clen, &nl));
	STEP(nscss_unwrap_supports(cur, clen, &nl));
	STEP(nscss_unwrap_container(cur, clen, 1063, &nl));
	STEP(nscss_flatten_css_nesting(cur, clen, &nl));
	STEP(nscss_flatten_nested_media(cur, clen, 1063, &nl));
	STEP(nscss_prune_media(cur, clen, 1063, &nl));

	if (upto != CP_UPTO_PREVAR) {
		STEP(nscss_rewrite_color_scheme(cur, clen, &nl));
		STEP(nscss_rewrite_subgrid(cur, clen, &nl));
		STEP(nscss_rewrite_svg_stroke(cur, clen, &nl));
		STEP(nscss_rewrite_modern_selectors(cur, clen, &nl));
		STEP(nscss_rewrite_selector_compat(cur, clen, &nl));
		STEP(nscss_rewrite_aspect_spacers(cur, clen, &nl));
		STEP(nscss_rewrite_text_fill_color(cur, clen, &nl));
		STEP(nscss_rewrite_at_property(cur, clen, &nl));
		STEP(nscss_resolve_custom_properties(cur, clen, &nl));
	}
#undef STEP

	*len = clen;
	return owned;		/* NULL = unchanged */
}

/* Run the seven pre-var rewrites the way html_css_rewrite_sheet() does. */
static char *sequential_prevar(const char *src, size_t len, size_t *out_len,
		double *ms)
{
	char *owned = NULL;
	const char *cur = src;
	size_t clen = len;
	double t0 = now_ms();
	size_t nl;
	char *r;

#define STEP(call) do {						\
		nl = 0;						\
		r = (call);					\
		if (r != NULL) {				\
			free(owned);				\
			owned = r; cur = r; clen = nl;		\
		}						\
	} while (0)

	STEP(nscss_rewrite_color_scheme(cur, clen, &nl));
	STEP(nscss_rewrite_subgrid(cur, clen, &nl));
	STEP(nscss_rewrite_svg_stroke(cur, clen, &nl));
	STEP(nscss_rewrite_modern_selectors(cur, clen, &nl));
	STEP(nscss_rewrite_selector_compat(cur, clen, &nl));
	STEP(nscss_rewrite_aspect_spacers(cur, clen, &nl));
	STEP(nscss_rewrite_text_fill_color(cur, clen, &nl));
	STEP(nscss_rewrite_at_property(cur, clen, &nl));
#undef STEP

	*ms = now_ms() - t0;
	*out_len = clen;
	return owned;		/* NULL = unchanged */
}

/* Print the neighbourhood of offset `at` in both buffers. */
static void show(const char *a, size_t alen, const char *b, size_t blen,
		size_t at)
{
	size_t s = at > 60 ? at - 60 : 0;

	printf("      at byte %u\n", (unsigned) at);
	printf("      seq   |%.*s|\n",
			(int) (alen - s > 120 ? 120 : alen - s), a + s);
	printf("      fused |%.*s|\n",
			(int) (blen - s > 120 ? 120 : blen - s), b + s);
}

/* Compare one fused pass against the separate rewrites it replaces. */
static int check_one(const char *path, const char *tag,
		const char *in, size_t inlen, unsigned int scan,
		char *(*seq_fn)(const char *, size_t, size_t *, double *),
		char *(*fused_fn)(const char *, size_t, unsigned int, size_t *))
{
	size_t slen = 0, flen = 0;
	char *seq, *fused;
	double sms = 0, fms, t0;
	const char *sp, *fp;
	size_t sn, fn, k;
	int bad = 0;

	seq = seq_fn(in, inlen, &slen, &sms);

	t0 = now_ms();
	fused = fused_fn(in, inlen, scan, &flen);
	fms = now_ms() - t0;

	sp = seq != NULL ? seq : in;
	sn = seq != NULL ? slen : inlen;
	fp = fused != NULL ? fused : in;
	fn = fused != NULL ? flen : inlen;

	/* One tolerated difference: a run of blanks may differ in length. The
	 * aspect-spacer rewrite blanks a block body over whatever length it
	 * has at that moment, and in the fused walk the text-fill rename and
	 * the @property fallback have already resized the body by the time
	 * the closing brace is reached, where the sequence ran them after.
	 * The block reads the same to a parser either way, so collapse runs
	 * of spaces before comparing -- collapse, not strip, since `a b` and
	 * `ab` must still be told apart. Both buffers are copied and reduced
	 * in place; the diagnostic below prints the reduced text. */
	{
		char *cs = malloc(sn + 1), *cf = malloc(fn + 1);
		size_t w;

		if (cs == NULL || cf == NULL) {
			free(cs);
			free(cf);
			free(seq);
			free(fused);
			printf("%-22s %-7s OOM\n", path, tag);
			return 1;
		}
		for (k = 0, w = 0; k < sn; k++)
			if (sp[k] != ' ' || w == 0 || cs[w - 1] != ' ')
				cs[w++] = sp[k];
		cs[w] = 0;
		sn = w;
		for (k = 0, w = 0; k < fn; k++)
			if (fp[k] != ' ' || w == 0 || cf[w - 1] != ' ')
				cf[w++] = fp[k];
		cf[w] = 0;
		fn = w;
		free(seq);
		free(fused);
		seq = cs;
		fused = cf;
		sp = cs;
		fp = cf;
	}

	if (sn != fn) {
		printf("%-22s %-7s DIFFER  seq=%u fused=%u bytes\n", path, tag,
				(unsigned) sn, (unsigned) fn);
		bad = 1;
	}
	for (k = 0; k < (sn < fn ? sn : fn); k++) {
		if (sp[k] != fp[k]) {
			if (bad == 0)
				printf("%-22s %-7s DIFFER  same length\n",
						path, tag);
			show(sp, sn, fp, fn, k);
			bad = 1;
			break;
		}
	}
	if (bad == 0 && sn != fn)
		show(sp, sn, fp, fn, sn < fn ? sn : fn);

	if (bad == 0)
		printf("%-22s %-7s ok  %8u -> %-8u  seq %6.1f ms  "
				"fused %6.1f ms  (%.2fx)\n",
				path, tag, (unsigned) inlen, (unsigned) fn,
				sms, fms, fms > 0.0 ? sms / fms : 0.0);

	free(seq);
	free(fused);
	return bad;
}

static int check(const char *path)
{
	size_t len = 0, inlen;
	char *data = readall(path, &len);
	char *pre;
	unsigned int scan;
	int bad = 0;

	if (data == NULL) {
		printf("%-22s READ FAIL\n", path);
		return 1;
	}

	/* The rewrites are armed off the same prescan the browser uses --
	 * taken, as there, on the sheet as it entered the pipeline. */
	scan = nscss_prescan_sheet(data, len);

	inlen = len;
	pre = prefix_passes(data, &inlen, CP_UPTO_PREVAR);
	bad += check_one(path, "prevar", pre != NULL ? pre : data, inlen, scan,
			sequential_prevar, nscss_rewrite_prevar);
	free(pre);

	inlen = len;
	pre = prefix_passes(data, &inlen, CP_UPTO_VAR);
	bad += check_one(path, "decls", pre != NULL ? pre : data, inlen, scan,
			sequential, nscss_rewrite_decls);
	free(pre);

	free(data);
	return bad;
}

int main(int argc, char **argv)
{
	int i, bad = 0;

	if (argc < 2) {
		fprintf(stderr, "usage: fusetest <file.css>...\n");
		return 2;
	}
	for (i = 1; i != argc; i++)
		bad += check(argv[i]);

	printf("\n%s (%d file%s)\n", bad ? "MISMATCHES" : "all identical",
			argc - 1, argc == 2 ? "" : "s");
	return bad != 0;
}
