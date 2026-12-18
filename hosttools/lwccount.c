/* How loaded is lwc's fixed 4091-bucket table after parsing the ibm sheets? */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libcss/libcss.h>
#include <libwapcaplet/libwapcaplet.h>

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

static void counter(lwc_string *str, void *pw)
{
	(void) str;
	(*(unsigned *) pw)++;
}

int main(int argc, char **argv)
{
	int i;
	unsigned n = 0;

	for (i = 1; i < argc; i++) {
		FILE *f = fopen(argv[i], "rb");
		char *b;
		long sz;
		css_stylesheet_params params;
		css_stylesheet *sheet;

		fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
		b = malloc(sz);
		if (fread(b, 1, sz, f) != (size_t) sz) return 1;
		fclose(f);

		memset(&params, 0, sizeof(params));
		params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
		params.level = CSS_LEVEL_DEFAULT;
		params.charset = "UTF-8";
		params.url = argv[i];
		params.resolve = resolve_url;
		css_stylesheet_create(&params, &sheet);
		css_stylesheet_append_data(sheet, (const uint8_t *) b, sz);
		css_stylesheet_data_done(sheet);
		/* leak sheet deliberately: count LIVE strings */
	}
	lwc_iterate_strings(counter, &n);
	printf("live lwc strings: %u (4091 buckets -> load factor %.1f)\n",
		n, n / 4091.0);
	return 0;
}

void nsk_log(const char *s) { (void) s; }
