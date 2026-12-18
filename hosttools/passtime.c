/* Host harness: the whole author-sheet rewrite pipeline, timed pass by pass
 * with the SAME labels the device logs as CSSPASS.
 *
 * The point is the ratio column. A profile taken on the host is only worth
 * acting on if the device agrees about the SHAPE, and the way to check that
 * is to divide: if every pass is the same multiple of its host cost, the host
 * is a valid model and a win there is a win on the device. A pass whose ratio
 * is out of line is doing something the host does not charge for.
 *
 * Build with build-passtime.sh (gcc -O2 -m32, matching the device's -O2 and
 * word size). The tcc build of any of these harnesses reports a different
 * shape again -- tcc does no optimisation at all.
 *
 * Run:  ./passtime.exe sheet.css [viewport_px]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "content/handlers/css/customprops.h"

#define REPS 15

static double now_ms(void)
{
	return (double) clock() * 1000.0 / (double) CLOCKS_PER_SEC;
}

static int cmpd(const void *a, const void *b)
{
	double x = *(const double *) a, y = *(const double *) b;
	return x < y ? -1 : x > y ? 1 : 0;
}

/* State the pipeline threads through the passes. */
static char *cur;
static size_t curlen;
static char *owned;
static unsigned int scan;
static int g_vw;

/* Time one pass over the CURRENT text without advancing, then run it once for
 * real and advance. Timing a pass repeatedly over its own output would measure
 * the wrong input. */
#define TIME_PASS(label, call) do {					\
		double s[REPS];						\
		size_t m;						\
		char *r = NULL;						\
		int k;							\
									\
		for (k = 0; k < REPS; k++) {				\
			double t0;					\
			m = 0;						\
			t0 = now_ms();					\
			r = (call);					\
			s[k] = now_ms() - t0;				\
			if (k + 1 < REPS)				\
				free(r);				\
		}							\
		qsort(s, REPS, sizeof(s[0]), cmpd);			\
		printf("%-14s %7.1f ms   %u -> %u%s\n", (label),		\
			s[REPS / 2], (unsigned) curlen,			\
			(unsigned) (r != NULL ? m : curlen),		\
			r != NULL ? "" : "  (nop)");			\
		if (r != NULL) {					\
			free(owned);					\
			owned = r;					\
			cur = r;					\
			curlen = m;					\
		}							\
	} while (0)

int main(int argc, char **argv)
{
	FILE *f;
	long sz;
	size_t n, m;
	char *src;
	double s[REPS];
	int k;

	if (argc < 2) {
		fprintf(stderr, "usage: passtime <file.css> [vw]\n");
		return 2;
	}
	g_vw = argc > 2 ? atoi(argv[2]) : 997;

	f = fopen(argv[1], "rb");
	if (f == NULL) { perror(argv[1]); return 2; }
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	src = malloc(sz + 1);
	n = fread(src, 1, sz, f);
	src[n] = 0;
	fclose(f);

	cur = src;
	curlen = n;

	nscss_customprops_reset();
	nscss_atprop_reset();
	nscss_customprops_collect(cur, curlen, g_vw);

	for (k = 0; k < REPS; k++) {
		double t0 = now_ms();
		scan = nscss_prescan_sheet(cur, curlen);
		s[k] = now_ms() - t0;
	}
	qsort(s, REPS, sizeof(s[0]), cmpd);
	printf("%s   scan=0x%x\n\n", argv[1], scan);
	printf("%-14s %7.1f ms   %u -> %u\n", "prescan", s[REPS / 2],
		(unsigned) curlen, (unsigned) curlen);

	TIME_PASS("prune-media",  nscss_prune_media(cur, curlen, g_vw, &m));
	TIME_PASS("shadow-sel",   nscss_drop_shadow_selectors(cur, curlen, &m));
	TIME_PASS("container",    nscss_unwrap_container(cur, curlen, g_vw, &m));
	TIME_PASS("nesting",      nscss_flatten_css_nesting(cur, curlen, &m));
	TIME_PASS("nested-media", nscss_flatten_nested_media(cur, curlen, g_vw, &m));
	TIME_PASS("prune-hoisted", nscss_prune_media(cur, curlen, g_vw, &m));
	TIME_PASS("fuse-prevar",  nscss_rewrite_prevar(cur, curlen, scan, &m));
	TIME_PASS("fuse-decls",   nscss_rewrite_decls(cur, curlen, scan, &m));

	free(owned);
	free(src);
	return 0;
}
