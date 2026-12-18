/* selctxbench SHEET...: time css parse and css_select_ctx_append_sheet. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <libcss/libcss.h>

static css_error resolve_url(void *pw, const char *base, lwc_string *rel,
		lwc_string **abs)
{ (void) pw; (void) base; *abs = lwc_string_ref(rel); return CSS_OK; }

static double now_ms(void) { return clock() * 1000.0 / CLOCKS_PER_SEC; }

int main(int argc, char **argv)
{
	int rep = 3, r, i;
	for (r = 0; r < rep; r++) {
		css_select_ctx *ctx;
		double tp = 0, ta = 0, t0;
		css_select_ctx_create(&ctx);
		for (i = 1; i < argc; i++) {
			FILE *f = fopen(argv[i], "rb"); long n; char *t;
			css_stylesheet_params p; css_stylesheet *sheet;
			fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
			t = malloc(n); fread(t, 1, n, f); fclose(f);
			memset(&p, 0, sizeof p);
			p.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
			p.level = CSS_LEVEL_DEFAULT; p.url = "http://test/";
			p.resolve = resolve_url;
			t0 = now_ms();
			css_stylesheet_create(&p, &sheet);
			css_stylesheet_append_data(sheet, (const uint8_t *) t, n);
			css_stylesheet_data_done(sheet);
			tp += now_ms() - t0; t0 = now_ms();
			css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);
			ta += now_ms() - t0;
		}
		printf("parse %.1f ms  append %.1f ms\n", tp, ta);
	}
	return 0;
}
