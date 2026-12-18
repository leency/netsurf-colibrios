/* Host harness: how long does one css_select_style() take, and what drives it?
 *
 * Loads the stylesheets named on the command line into one select context,
 * then selects a style for a single <div class="x"> N times and reports the
 * per-select cost. Run it once per sheet and once with all of them to see
 * whether the cost is per-sheet fixed overhead or rule volume.
 *
 *   ./build-selperf.sh && ./selperf.exe [-n iters] sheet.css...
 */
#include "cssselect_harness.h"

/* Count allocations the way ColibriOS charges for them.
 *
 * The guest counts mallocs inside the select zone because its kernel serves
 * every block as a whole 4 KiB page; to bisect WHERE those come from without a
 * guest rebuild per hypothesis, the harness needs the same count. Defining the
 * four entry points here beats the CRT's (tcc resolves the local definition
 * first), so every allocation in libcss, libwapcaplet and libparserutils lands
 * on the counters. The real memory comes from the process heap, and each block
 * carries its size in a header word so free() can be counted by size too.
 */
/* Declared by hand: windows.h defines an enumerator FIXED that collides with
 * libcss's own. */
void *__stdcall GetProcessHeap(void);
void *__stdcall HeapAlloc(void *heap, unsigned long flags, size_t size);
int __stdcall HeapFree(void *heap, unsigned long flags, void *mem);

static unsigned long g_alloc_calls, g_alloc_bytes, g_alloc_pages;

/* Size histogram, so the per-select allocations can be attributed to structs
 * without a debugger: every block libcss asks for on this path has a distinct
 * sizeof(), so the size IS the call site. Only recorded while g_hist is on,
 * which main() turns on for a single select. */
int g_hist;
static struct { size_t size; unsigned long n; } g_sizes[64];
static int g_nsizes;

/* Site attribution: temporarily drop
 *   { extern int css_alloc_site __attribute__((weak)); if (&css_alloc_site) css_alloc_site = N; }
 * around a suspect region in libcss and every allocation it makes is charged
 * to site N here (the weak extern keeps the guest build linking). Site 0 is
 * "untagged". This is how the 2026-08-07 hunt attributed the per-select
 * doubling chains to the custom-property env builder. */
int css_alloc_site;
static const char *const site_name[16] = {
	"untagged", "site1", "site2", "site3", "site4", "site5", "site6",
	"site7", "site8", "site9", "?", "?", "?", "?", "?", "?"
};
static unsigned long g_site_calls[16], g_site_bytes[16];

static void hist_add(size_t size)
{
	int i;

	for (i = 0; i < g_nsizes; i++) {
		if (g_sizes[i].size == size) {
			g_sizes[i].n++;
			return;
		}
	}
	if (g_nsizes < (int) (sizeof(g_sizes) / sizeof(g_sizes[0]))) {
		g_sizes[g_nsizes].size = size;
		g_sizes[g_nsizes].n = 1;
		g_nsizes++;
	}
}

static void alloc_charge(size_t size)
{
	g_alloc_calls++;
	g_alloc_bytes += size;
	g_alloc_pages += (size + 4095) / 4096;
	if (g_hist) {
		hist_add(size);
		g_site_calls[css_alloc_site & 15]++;
		g_site_bytes[css_alloc_site & 15] += size;
	}
}

/* SELPERF_POOL=1 replaces the allocator with a bump pointer whose free() is a
 * no-op. It leaks, which is fine for a measurement: the gap between a pooled
 * and an ordinary run is an UPPER BOUND on what removing every allocation from
 * the select path could ever buy, and there is no point hunting individual
 * malloc sites if that bound is small. */
static char *g_pool, *g_pool_base, *g_pool_end;

void *malloc(size_t size)
{
	size_t *p;

	alloc_charge(size);

	if (g_pool != NULL) {
		size = (size + sizeof(size_t) + 7u) & ~(size_t) 7u;
		if (g_pool + size <= g_pool_end) {
			p = (size_t *) g_pool;
			g_pool += size;
			*p = size;
			return p + 1;
		}
		/* Pool exhausted: fall through to the heap. */
	}

	p = HeapAlloc(GetProcessHeap(), 0, size + sizeof(size_t));
	if (p == NULL)
		return NULL;
	*p = size;
	return p + 1;
}

void free(void *ptr)
{
	if (ptr == NULL)
		return;
	if ((char *) ptr > g_pool_base && (char *) ptr <= g_pool_end)
		return;		/* pooled block: nothing to give back */
	HeapFree(GetProcessHeap(), 0, (size_t *) ptr - 1);
}

void *calloc(size_t n, size_t size)
{
	void *p = malloc(n * size);

	if (p != NULL)
		memset(p, 0, n * size);
	return p;
}

void *realloc(void *ptr, size_t size)
{
	size_t old;
	void *p;

	if (ptr == NULL)
		return malloc(size);

	old = ((size_t *) ptr)[-1];
	p = malloc(size);
	if (p != NULL) {
		memcpy(p, ptr, old < size ? old : size);
		free(ptr);
	}
	return p;
}

char *strdup(const char *s)
{
	size_t n = strlen(s) + 1;
	char *p = malloc(n);

	if (p != NULL)
		memcpy(p, s, n);
	return p;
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

static css_stylesheet *load(const char *path)
{
	css_stylesheet_params p;
	css_stylesheet *sheet;
	size_t len = 0;
	char *src = readall(path, &len);

	if (src == NULL) {
		fprintf(stderr, "cannot read %s\n", path);
		return NULL;
	}

	memset(&p, 0, sizeof(p));
	p.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	p.level = CSS_LEVEL_DEFAULT;
	p.url = "http://test/";
	p.resolve = resolve_url;
	css_stylesheet_create(&p, &sheet);
	css_stylesheet_append_data(sheet, (const uint8_t *) src, len);
	css_stylesheet_data_done(sheet);
	free(src);
	return sheet;
}

int main(int argc, char **argv)
{
	css_select_ctx *ctx;
	css_media media;
	css_unit_ctx unit_ctx;
	int iters = 2000;
	int i, first = 1;
	double t0, t1;
	int nsheets = 0;

	if (argc > 2 && strcmp(argv[1], "-n") == 0) {
		iters = atoi(argv[2]);
		first = 3;
	}

	if (getenv("SELPERF_POOL") != NULL) {
		size_t sz = 512u * 1024u * 1024u;
		g_pool_base = HeapAlloc(GetProcessHeap(), 0, sz);
		if (g_pool_base != NULL) {
			g_pool = g_pool_base;
			g_pool_end = g_pool_base + sz;
		}
	}

	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(1024);
	media.height = INTTOFIX(768);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(1024);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = FDIV(INTTOFIX(16), INTTOFIX(1));
	unit_ctx.device_dpi = INTTOFIX(96);

	css_select_ctx_create(&ctx);

	for (i = first; i < argc; i++) {
		css_stylesheet *s = load(argv[i]);
		if (s == NULL)
			continue;
		css_select_ctx_append_sheet(ctx, s, CSS_ORIGIN_AUTHOR, NULL);
		nsheets++;
	}

	/* Child mode: select the root first and feed its computed style back
	 * as the parent, so the timed selects are of a non-root element that
	 * merely inherits the root's custom properties. */
	if (getenv("SELPERF_CHILD") != NULL) {
		css_select_results *root = NULL;
		g_has_parent = false;
		css_select_style(ctx, (void *) 2, &unit_ctx, &media, NULL,
				&handler, NULL, &root);
		g_parent_style = root->styles[CSS_PSEUDO_ELEMENT_NONE];
		g_has_parent = true;
	}

	/* warm up */
	for (i = 0; i < 20; i++) {
		css_select_results *r = NULL;
		css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
				&handler, NULL, &r);
		if (r != NULL)
			css_select_results_destroy(r);
	}

	/* One traced select, to attribute the allocations by size. */
	{
		css_select_results *r = NULL;
		g_hist = 1;
		css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
				&handler, NULL, &r);
		if (r != NULL) {
			if (getenv("SELPERF_COMPOSE") != NULL &&
					g_parent_style != NULL) {
				css_computed_style *composed = NULL;
				css_computed_style_compose(g_parent_style,
					r->styles[CSS_PSEUDO_ELEMENT_NONE],
					&unit_ctx, &composed);
				if (composed != NULL)
					css_computed_style_destroy(composed);
			}
			css_select_results_destroy(r);
		}
		g_hist = 0;
		for (i = 0; i < g_nsizes; i++)
			printf("  alloc size=%-6u n=%lu\n",
					(unsigned) g_sizes[i].size,
					g_sizes[i].n);
		for (i = 0; i < 16; i++)
			if (g_site_calls[i] != 0)
				printf("  site %-18s n=%lu bytes=%lu\n",
						site_name[i], g_site_calls[i],
						g_site_bytes[i]);
	}

	g_alloc_calls = g_alloc_bytes = g_alloc_pages = 0;
	t0 = (double) clock();
	for (i = 0; i < iters; i++) {
		css_select_results *r = NULL;
		css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
				&handler, NULL, &r);
		if (r != NULL) {
			/* NetSurf composes with the parent style right after
			 * selecting; that is inside the profiled zone too. */
			if (getenv("SELPERF_COMPOSE") != NULL &&
					g_parent_style != NULL) {
				css_computed_style *composed = NULL;
				css_computed_style_compose(g_parent_style,
					r->styles[CSS_PSEUDO_ELEMENT_NONE],
					&unit_ctx, &composed);
				if (composed != NULL)
					css_computed_style_destroy(composed);
			}
			css_select_results_destroy(r);
		}
	}
	t1 = (double) clock();


	printf("sheets=%d iters=%d per-select=%.1fus alloc=%lu/select "
			"%lub asked %lub paged\n",
			nsheets, iters,
			(t1 - t0) * 1e6 / CLOCKS_PER_SEC / iters,
			g_alloc_calls / (unsigned long) iters,
			g_alloc_bytes / (unsigned long) iters,
			g_alloc_pages * 4096 / (unsigned long) iters);
	return 0;
}
