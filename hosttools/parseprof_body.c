/* Where does libcss's PARSE of a big author sheet go?
 *
 * On ibm.com the compile of ~5MB of rewritten CSS (TIMECSS rebuild) is 25.8s
 * of a 142.9s load -- the largest CSS item left after the palette scan became
 * incremental. This harness parses the given sheets N times so gprof gets
 * enough samples to rank libcss internals.
 *
 *   ./parseprof.exe <n> <sheet.css> ...
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <libcss/libcss.h>

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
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

int real_main(int argc, char **argv)
{
	int loops, l, i;
	double t0;

	if (argc < 3) {
		fprintf(stderr, "usage: %s <loops> <sheet.css> ...\n", argv[0]);
		return 1;
	}
	loops = atoi(argv[1]);

	t0 = (double) clock();
	for (l = 0; l < loops; l++) {
		for (i = 2; i < argc; i++) {
			size_t len = 0;
			char *src = readall(argv[i], &len);
			css_stylesheet_params params;
			css_stylesheet *sheet;
			css_error err;
			size_t sz = 0;

			if (src == NULL) {
				fprintf(stderr, "cannot read %s\n", argv[i]);
				return 1;
			}
			memset(&params, 0, sizeof(params));
			params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
			params.level = CSS_LEVEL_DEFAULT;
			params.charset = "UTF-8";
			params.url = argv[i];
			params.title = NULL;
			params.resolve = resolve_url;

			err = css_stylesheet_create(&params, &sheet);
			if (err != CSS_OK)
				return 1;
			err = css_stylesheet_append_data(sheet,
					(const uint8_t *) src, len);
			if (err != CSS_OK && err != CSS_NEEDDATA)
				return 1;
			err = css_stylesheet_data_done(sheet);
			if (err != CSS_OK)
				return 1;
			css_stylesheet_size(sheet, &sz);
			if (l == 0)
				printf("%s: parsed, %u KB compiled\n",
					argv[i], (unsigned) (sz >> 10));
			css_stylesheet_destroy(sheet);
			free(src);
		}
	}
	printf("%d loops in %.0f ms\n", loops,
		((double) clock() - t0) * 1000.0 / CLOCKS_PER_SEC);
	return 0;
}

/* libcss's ColibriOS diagnostics call out to the browser's logger. */
void nsk_log(const char *s) { (void) s; }
