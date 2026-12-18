/* Host harness: where does a big stylesheet's time actually go?
 *
 * Runs the same sequence html_css_rewrite_sheet() does over a CSS file,
 * timing every pass, then parses the result with libcss -- once fed in
 * slices and once in a single append, so the cost of the raw-buffer rebase
 * in libparserutils is visible rather than inferred.
 *
 * Build & run (see build-csstime.sh):
 *   ./build-csstime.sh && ./csstime.exe some.css
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <libcss/libcss.h>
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
	*n = fread(b, 1, sz, f);
	b[*n] = 0;
	fclose(f);
	return b;
}

static double total_rewrite;

#define STEP(fn) do {							\
	size_t nl = 0;							\
	double t0 = now_ms(), dt;					\
	char *r = fn(src, len, &nl);					\
	dt = now_ms() - t0;						\
	total_rewrite += dt;						\
	if (r != NULL) { free(owned); owned = r; src = r; len = nl; }	\
	printf("%8.1f ms  %-34s %s len=%u\n", dt, #fn,			\
		r ? "rewrote" : "no-op ", (unsigned) len);		\
} while (0)

#define STEPW(fn, w) do {						\
	size_t nl = 0;							\
	double t0 = now_ms(), dt;					\
	char *r = fn(src, len, w, &nl);					\
	dt = now_ms() - t0;						\
	total_rewrite += dt;						\
	if (r != NULL) { free(owned); owned = r; src = r; len = nl; }	\
	printf("%8.1f ms  %-34s %s len=%u\n", dt, #fn,			\
		r ? "rewrote" : "no-op ", (unsigned) len);		\
} while (0)

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

/* Parse `len` bytes, feeding libcss `slice` bytes at a time (0 = all at
 * once). Returns milliseconds. */
static double parse_ms(const char *data, size_t len, size_t slice)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	double t0;
	size_t off;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.charset = "UTF-8";
	params.url = "http://x/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return -1;

	if (slice == 0)
		slice = len ? len : 1;

	t0 = now_ms();
	for (off = 0; off < len; off += slice) {
		size_t n = len - off;

		if (n > slice)
			n = slice;
		css_stylesheet_append_data(sheet,
				(const uint8_t *) data + off, n);
	}
	css_stylesheet_data_done(sheet);
	t0 = now_ms() - t0;

	css_stylesheet_destroy(sheet);
	return t0;
}

int main(int argc, char **argv)
{
	size_t len, srclen;
	char *owned = NULL;
	const char *src;
	char *data;
	double t0;

	if (argc < 2) {
		fprintf(stderr, "usage: csstime <file.css>\n");
		return 1;
	}

	data = readall(argv[1], &len);
	if (data == NULL) {
		fprintf(stderr, "read fail\n");
		return 1;
	}
	srclen = len;
	src = data;

	printf("source %u bytes\n\n", (unsigned) len);

	t0 = now_ms();
	nscss_customprops_collect(src, len, 1063);
	printf("%8.1f ms  %-34s\n", now_ms() - t0, "nscss_customprops_collect");

	STEP(nscss_drop_shadow_selectors);
	STEP(nscss_unwrap_supports);
	STEPW(nscss_unwrap_container, 1063);
	STEP(nscss_flatten_css_nesting);
	STEPW(nscss_flatten_nested_media, 1063);
	/* Step 0.575 in html/css.c. It was missing here, which mattered: it
	 * is the one pass that makes the text SMALLER, so without it the
	 * parse timings below were for a sheet the device never parses. */
	STEPW(nscss_prune_media, 1063);
	/* color_scheme, subgrid, modern_selectors, selector_compat and
	 * aspect_spacers are one walk now; so are the seven below. */
	{
		size_t nl = 0;
		double t0 = now_ms(), dt;
		char *r = nscss_rewrite_prevar(src, len,
				nscss_prescan_sheet(data, srclen), &nl);

		dt = now_ms() - t0;
		total_rewrite += dt;
		if (r != NULL) { free(owned); owned = r; src = r; len = nl; }
		printf("%8.1f ms  %-34s %s len=%u\n", dt,
				"nscss_rewrite_prevar [x5]",
				r ? "rewrote" : "no-op ", (unsigned) len);
	}
	STEP(nscss_resolve_custom_properties);
	/* The seven that used to run here -- filter_invert, translate,
	 * gradients, logical_props, inset, intrinsic_max, hidden_idioms --
	 * are one walk now (nscss_rewrite_decls). The line below is what the
	 * browser runs; fusetest.exe is what proves it equals the seven. */
	{
		size_t nl = 0;
		double t0 = now_ms(), dt;
		char *r = nscss_rewrite_decls(src, len,
				nscss_prescan_sheet(data, srclen), &nl);

		dt = now_ms() - t0;
		total_rewrite += dt;
		if (r != NULL) { free(owned); owned = r; src = r; len = nl; }
		printf("%8.1f ms  %-34s %s len=%u\n", dt,
				"nscss_rewrite_decls [x7]",
				r ? "rewrote" : "no-op ", (unsigned) len);
	}

	printf("\n%8.1f ms  rewrite pipeline total\n", total_rewrite);

	printf("\n%8.1f ms  libcss parse of rewritten (16K slices)\n",
			parse_ms(src, len, 16 * 1024));
	printf("%8.1f ms  libcss parse of rewritten (single append)\n",
			parse_ms(src, len, 0));
	printf("%8.1f ms  libcss parse of ORIGINAL   (16K slices)\n",
			parse_ms(data, srclen, 16 * 1024));

	free(owned);
	free(data);
	return 0;
}
