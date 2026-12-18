/* Implementation of the callsite-attributing shim declared in salloc.h.
 *
 * Compiled WITHOUT -include salloc.h, so malloc/calloc/realloc/free here are
 * the real ones.
 *
 * Each block gets a header carrying its callsite and size, which is what lets
 * realloc report growth against the site that grew it and free report the
 * churn. The header costs 16 bytes and is invisible to the caller.
 *
 * The "pages" column mirrors what ColibriOS actually charges: a malloc there
 * takes at least a 4 KiB kernel page, so a run of small blocks costs far more
 * than its byte total suggests -- that is the whole reason this harness
 * exists.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "salloc.h"
#undef malloc
#undef calloc
#undef realloc
#undef free

#define KOS_PAGE 4096
#define MAX_SITES 512

struct site {
	const char *file;	/* __FILE__ is a literal: comparing pointers
				 * would split one site across translation
				 * units, so key on the string. */
	int line;
	unsigned long calls;
	unsigned long long bytes;
	unsigned long long pages;
};

static struct site sites[MAX_SITES];
static int n_sites;
static int armed;

struct hdr {
	int site;		/* index into sites, or -1 if unattributed */
	size_t size;
	char pad[16 - sizeof(int) - sizeof(size_t)];
};

static int site_for(const char *file, int line)
{
	const char *base = strrchr(file, '/');
	int i;

	if (base == NULL)
		base = strrchr(file, '\\');
	base = (base == NULL) ? file : base + 1;

	for (i = 0; i < n_sites; i++) {
		if (sites[i].line == line && strcmp(sites[i].file, base) == 0)
			return i;
	}
	if (n_sites == MAX_SITES)
		return -1;
	sites[n_sites].file = base;
	sites[n_sites].line = line;
	return n_sites++;
}

static void charge(int site, size_t n)
{
	if (site < 0)
		return;
	sites[site].calls++;
	sites[site].bytes += n;
	sites[site].pages += (n + KOS_PAGE - 1) / KOS_PAGE;
}

static void *wrap(void *raw, size_t n, const char *file, int line)
{
	struct hdr *h = raw;

	if (raw == NULL)
		return NULL;

	h->site = armed ? site_for(file, line) : -1;
	h->size = n;
	charge(h->site, n);

	return (char *) raw + sizeof(*h);
}

void *salloc_malloc(size_t n, const char *file, int line)
{
	return wrap(malloc(n + sizeof(struct hdr)), n, file, line);
}

void *salloc_calloc(size_t n, size_t sz, const char *file, int line)
{
	size_t want = n * sz;
	void *raw = calloc(1, want + sizeof(struct hdr));

	return wrap(raw, want, file, line);
}

void *salloc_realloc(void *p, size_t n, const char *file, int line)
{
	struct hdr *h;

	if (p == NULL)
		return salloc_malloc(n, file, line);

	h = (struct hdr *) ((char *) p - sizeof(struct hdr));
	h = realloc(h, n + sizeof(struct hdr));
	if (h == NULL)
		return NULL;

	/* Charge only the growth: a doubling chain that ends at 4 KiB should
	 * read as 4 KiB asked, but as the several PAGES it really touched. */
	{
		int site = armed ? site_for(file, line) : -1;
		size_t grew = (n > h->size) ? n - h->size : 0;

		if (site >= 0) {
			sites[site].calls++;
			sites[site].bytes += grew;
			sites[site].pages +=
				(n + KOS_PAGE - 1) / KOS_PAGE;
		}
		h->site = site;
		h->size = n;
	}

	return (char *) h + sizeof(struct hdr);
}

void salloc_free(void *p)
{
	if (p == NULL)
		return;
	free((char *) p - sizeof(struct hdr));
}

void salloc_arm(void)
{
	memset(sites, 0, sizeof(sites));
	n_sites = 0;
	armed = 1;
}

void salloc_disarm(void)
{
	armed = 0;
}

static int by_calls(const void *a, const void *b)
{
	const struct site *x = a, *y = b;

	if (x->calls != y->calls)
		return (y->calls > x->calls) ? 1 : -1;
	return 0;
}

void salloc_report(const char *title, unsigned long per)
{
	unsigned long long tc = 0, tb = 0, tp = 0;
	int i;

	if (per == 0)
		per = 1;

	qsort(sites, n_sites, sizeof(sites[0]), by_calls);

	printf("\n%s -- per select over %lu selects\n", title, per);
	printf("  %-34s %8s %10s %10s\n",
	       "callsite", "calls", "bytes", "4K pages");
	for (i = 0; i < n_sites; i++) {
		char where[40];

		tc += sites[i].calls;
		tb += sites[i].bytes;
		tp += sites[i].pages;

		if (sites[i].calls < per / 4)
			continue;	/* fires on fewer than 1 select in 4 */

		snprintf(where, sizeof(where), "%s:%d",
			 sites[i].file, sites[i].line);
		printf("  %-34s %8.2f %10.1f %10.2f\n", where,
		       (double) sites[i].calls / per,
		       (double) sites[i].bytes / per,
		       (double) sites[i].pages / per);
	}
	printf("  %-34s %8.2f %10.1f %10.2f\n", "TOTAL",
	       (double) tc / per, (double) tb / per, (double) tp / per);
}
