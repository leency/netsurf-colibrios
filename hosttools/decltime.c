/* Host harness: where does the fused decl walk spend its time?
 *
 * nscss_rewrite_decls() takes the prescan mask, so each of its seven
 * rewrites can be armed on its own -- exact per-rewrite attribution with no
 * instrumentation in the product. The walk skeleton (scan the text, copy the
 * untouched runs, grow the buffer) is measured by arming one rewrite whose
 * trigger bytes are rare, and is charged to every column.
 *
 * Input must be the text the pass actually sees in the browser, so run the
 * earlier pipeline first -- exactly as pipetest does.
 *
 * Build & run:
 *   ./build-decltime.sh && ./decltime.exe sheet.css [viewport_px]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "content/handlers/css/customprops.h"

static double now_ms(void)
{
	return (double) clock() * 1000.0 / (double) CLOCKS_PER_SEC;
}

static const struct { const char *name; unsigned int flag; } RW[] = {
	{ "filter:invert",   NSCSS_SCAN_INVERT    },
	{ "translate",       NSCSS_SCAN_TRANSLATE },
	{ "gradients",       NSCSS_SCAN_GRADIENT  },
	{ "logical props",   NSCSS_SCAN_LOGICAL   },
	{ "inset",           NSCSS_SCAN_INSET     },
	{ "intrinsic max",   NSCSS_SCAN_INTRINSIC },
	{ "hidden idioms",   NSCSS_SCAN_HIDDEN    },
	{ NULL, 0 }
};

/* Median of REPS runs: one run of a 1.5MB walk is a few tens of ms and the
 * host clock is coarse enough that a single sample wanders. */
#define REPS 25

static int cmpd(const void *a, const void *b)
{
	double x = *(const double *) a, y = *(const double *) b;
	return x < y ? -1 : x > y ? 1 : 0;
}

static double timed(const char *src, size_t len, unsigned int mask,
		size_t *out_len)
{
	double s[REPS];
	int k;

	for (k = 0; k < REPS; k++) {
		size_t n = 0;
		double t0 = now_ms();
		char *r = nscss_rewrite_decls(src, len, mask, &n);

		s[k] = now_ms() - t0;
		if (k == 0)
			*out_len = (r != NULL) ? n : len;
		free(r);
	}
	qsort(s, REPS, sizeof(s[0]), cmpd);
	return s[REPS / 2];
}

int main(int argc, char **argv)
{
	FILE *f;
	long sz;
	size_t n, len, outn;
	int vw = argc > 2 ? atoi(argv[2]) : 997;
	char *src, *cur, *owned = NULL, *r;
	unsigned int scan, all = 0;
	double skel, total, sum = 0;
	int i;

	if (argc < 2) {
		fprintf(stderr, "usage: decltime <file.css> [vw]\n");
		return 2;
	}
	f = fopen(argv[1], "rb");
	if (f == NULL) { perror(argv[1]); return 2; }
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	src = malloc(sz + 1);
	n = fread(src, 1, sz, f);
	src[n] = 0;
	fclose(f);

	scan = nscss_prescan_sheet(src, n);

	/* Everything html_css_rewrite_sheet() runs ahead of the decl walk. */
	cur = src;
	len = n;
	nscss_customprops_reset();
	nscss_atprop_reset();
	nscss_customprops_collect(cur, len, vw);

#define STEP(call) do { size_t m = 0; r = (call); \
	if (r != NULL) { free(owned); owned = r; cur = r; len = m; } } while (0)
	STEP(nscss_prune_media(cur, len, vw, &m));
	STEP(nscss_drop_shadow_selectors(cur, len, &m));
	STEP(nscss_unwrap_container(cur, len, vw, &m));
	STEP(nscss_flatten_css_nesting(cur, len, &m));
	STEP(nscss_flatten_nested_media(cur, len, vw, &m));
	STEP(nscss_prune_media(cur, len, vw, &m));
	STEP(nscss_rewrite_prevar(cur, len, scan, &m));
#undef STEP

	printf("%s  %u bytes into the decl walk  (prescan armed 0x%x)\n\n",
		argv[1], (unsigned) len, scan);

	/* Skeleton: arm only filter:invert. Its triggers are 'f'/'F'/'-' and
	 * on these sheets it rewrites nothing, so what this costs is the walk
	 * itself plus a few rejected probes. */
	skel = timed(cur, len, NSCSS_SCAN_INVERT, &outn);

	printf("%-16s %8s %8s   %s\n", "rewrite", "armed", "net", "bytes out");
	printf("%-16s %7.1fms %8s   %u   (walk + copy, no rewrite)\n",
		"[skeleton]", skel, "-", (unsigned) outn);

	for (i = 0; RW[i].name != NULL; i++) {
		double ms;

		if ((scan & RW[i].flag) == 0) {
			printf("%-16s %8s %8s   -   (not armed by prescan)\n",
				RW[i].name, "-", "-");
			continue;
		}
		all |= RW[i].flag;
		ms = timed(cur, len, RW[i].flag, &outn);
		sum += ms - skel;
		printf("%-16s %7.1fms %7.1fms   %u\n", RW[i].name, ms,
			ms - skel, (unsigned) outn);
	}

	total = timed(cur, len, all, &outn);
	printf("\n%-16s %7.1fms %7.1fms   %u\n", "ALL FUSED", total,
		total - skel, (unsigned) outn);
	printf("%-16s %7.1fms %7.1fms   (rewrites measured alone)\n",
		"  skeleton+sum", skel + sum, sum);

	/* Marginal cost in context: what the whole walk sheds when one
	 * rewrite is taken out of it. Measuring a rewrite alone misses the
	 * dispatch, which is shared -- each is probed at every byte in its
	 * trigger set, and the sets overlap heavily. */
	printf("\n%-16s %8s\n", "leave one out", "delta");
	for (i = 0; RW[i].name != NULL; i++) {
		double ms;

		if ((scan & RW[i].flag) == 0)
			continue;
		ms = timed(cur, len, all & ~RW[i].flag, &outn);
		printf("%-16s %7.1fms\n", RW[i].name, total - ms);
	}

	/* How much of the text is even offered to a try function. The trigger
	 * sets mirror cp_rw_postvar in customprops.c. */
	{
		static const char *trig[] = { "fF-", "tTsSrR", "lLrR",
			"impbt", "iI", "mM", "" };
		unsigned char any[256];
		size_t k, hits = 0, probes = 0;

		memset(any, 0, sizeof(any));
		for (i = 0; RW[i].name != NULL && trig[i][0] != '\0'; i++) {
			const char *t;

			if ((scan & RW[i].flag) == 0)
				continue;
			for (t = trig[i]; *t != '\0'; t++)
				any[(unsigned char) *t]++;
		}
		for (k = 0; k < len; k++) {
			unsigned char c = (unsigned char) cur[k];

			if (any[c] != 0) {
				hits++;
				probes += any[c];
			}
		}
		printf("\ntrigger bytes    %u of %u (%.0f%%), %u try-calls\n",
			(unsigned) hits, (unsigned) len,
			100.0 * (double) hits / (double) len,
			(unsigned) probes);
	}

	free(owned);
	free(src);
	return 0;
}
