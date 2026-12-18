/* Host harness: what does the custom-property collector actually cost?
 *
 * phase1-vars is the single biggest item in ibm.com's CSS budget (13.9s of
 * 51.4s on the 2009 QEMU), and 65% of the bytes it reads are byte-identical
 * copies of one component sheet -- Lit ships the whole Carbon bundle into
 * every shadow root. Before deduplicating that, it is worth knowing WHICH
 * half of the collector the time is in: the byte walk over the sheet, or the
 * cp_map_set() work per declaration. Only the first is saved by skipping a
 * duplicate; a "replay the recorded definitions" scheme still pays the
 * second.
 *
 *   ./build-cpcollect.sh && ./cpcollect.exe sheet.css [reps]
 *
 * Reports, for one sheet:
 *   full   -- nscss_customprops_collect() as the browser calls it
 *   scan   -- the same bytes with the declarations mangled away, so the walk
 *             runs and the map is never touched
 *   again  -- collecting the SAME bytes a second time, which is exactly what
 *             a duplicate sheet costs today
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
	b[*n] = '\0';
	fclose(f);
	return b;
}

/* Same bytes, no declarations: every "--" becomes "__" except the first, so
 * the collector's cheap "no -- anywhere" early-out still fails and the whole
 * walk runs. */
static char *mangle(const char *src, size_t len)
{
	char *m = malloc(len + 1);
	size_t i;
	int kept = 0;

	memcpy(m, src, len);
	m[len] = '\0';
	for (i = 0; i + 1 < len; i++) {
		if (m[i] == '-' && m[i + 1] == '-') {
			if (!kept) {
				kept = 1;
				i++;
				continue;
			}
			m[i] = '_';
			m[i + 1] = '_';
			i++;
		}
	}
	return m;
}

int main(int argc, char **argv)
{
	size_t len = 0;
	char *src, *mng;
	int reps = (argc > 2) ? atoi(argv[2]) : 1;
	int r;
	double t, t_full, t_scan, t_again;
	unsigned n1, n2;

	if (argc < 2) {
		fprintf(stderr, "usage: cpcollect <sheet.css> [reps]\n");
		return 2;
	}
	src = readall(argv[1], &len);
	if (src == NULL) {
		perror(argv[1]);
		return 2;
	}
	mng = mangle(src, len);

	/* full */
	nscss_customprops_reset();
	t = now_ms();
	for (r = 0; r < reps; r++) {
		nscss_customprops_reset();
		nscss_customprops_collect(src, len, 997);
	}
	t_full = (now_ms() - t) / reps;
	n1 = nscss_customprops_debug_count();

	/* the walk alone */
	nscss_customprops_reset();
	t = now_ms();
	for (r = 0; r < reps; r++) {
		nscss_customprops_reset();
		nscss_customprops_collect(mng, len, 997);
	}
	t_scan = (now_ms() - t) / reps;
	n2 = nscss_customprops_debug_count();

	/* a duplicate, as things stand: collected all over again into a map
	 * that already holds every one of its names */
	nscss_customprops_reset();
	nscss_customprops_collect(src, len, 997);
	t = now_ms();
	for (r = 0; r < reps; r++)
		nscss_customprops_collect(src, len, 997);
	t_again = (now_ms() - t) / reps;

	printf("%s: %u bytes, %u definitions (%u after mangling)\n",
		argv[1], (unsigned) len, n1, n2);
	printf("  full          %8.2f ms   (walk + %u x cp_map_set)\n",
		t_full, n1);
	printf("  walk only     %8.2f ms   %5.1f%% of full\n",
		t_scan, 100.0 * t_scan / (t_full > 0 ? t_full : 1));
	printf("  map work      %8.2f ms   %5.1f%% of full   %6.2f us/def\n",
		t_full - t_scan,
		100.0 * (t_full - t_scan) / (t_full > 0 ? t_full : 1),
		n1 ? (t_full - t_scan) * 1000.0 / n1 : 0.0);
	printf("  duplicate now %8.2f ms   (what a second identical sheet costs)\n",
		t_again);

	/* What the cheapest possible duplicate TEST costs, for comparison: one
	 * memcmp against the copy already collected. */
	{
		char *cp = malloc(len);
		double t_cmp;
		volatile int sink = 0;

		memcpy(cp, src, len);
		t = now_ms();
		for (r = 0; r < reps; r++)
			sink += (memcmp(cp, src, len) == 0);
		t_cmp = (now_ms() - t) / reps;
		printf("  memcmp        %8.2f ms   (%.0fx cheaper than collecting it)\n",
			t_cmp, t_cmp > 0.0 ? t_again / t_cmp : 999.0);
		free(cp);
		(void) sink;
	}

	free(src);
	free(mng);
	return 0;
}
