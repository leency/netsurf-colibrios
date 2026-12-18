/* Host harness: does libcss read the `unicode-range` descriptor?
 *
 * A font served as unicode-range subsets declares one @font-face per subset,
 * identical in family, weight and style and differing only in `src` and
 * `unicode-range`. Until libcss stored the ranges, NetSurf could not tell the
 * slices apart: it kept the first (for Inter as Next.js emits it, the
 * Cyrillic-ext one) and every latin character on the page fell back. The
 * digits then disappeared outright, because the emoji face claims '0'-'9' as
 * keycap bases -- see frontends/kolibrios/font_freetype.c.
 *
 *   ./build-urangetest.sh && ./urangetest.exe
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <libcss/libcss.h>
#include "stylesheet.h"

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

static int failures;

static const css_font_face *nth_face(css_stylesheet *sheet, unsigned int n)
{
	const css_rule *r;
	unsigned int seen = 0;

	for (r = sheet->rule_list; r != NULL; r = r->next) {
		if (r->type != CSS_RULE_FONT_FACE)
			continue;
		if (seen++ == n)
			return ((const css_rule_font_face *) r)->font_face;
	}

	return NULL;
}

static void check(const char *what, unsigned long got, unsigned long want)
{
	if (got == want) {
		printf("  ok   %-34s %lu\n", what, got);
	} else {
		printf("  FAIL %-34s got %lu want %lu\n", what, got, want);
		failures++;
	}
}

int main(void)
{
	static const char sheet_text[] =
		"@font-face{font-family:Inter;src:url(a.woff2);"
		"unicode-range:U+460-52F,U+1C80-1C8A,U+20B4}\n"
		"@font-face{font-family:Inter;src:url(b.woff2);"
		"unicode-range:U+??,U+131,U+2000-206F}\n"
		"@font-face{font-family:Inter;src:url(c.woff2);"
		"unicode-range:U+1F??}\n"
		"@font-face{font-family:Inter;src:url(d.woff2)}\n";
	css_stylesheet_params params;
	css_stylesheet *sheet;
	const css_font_face *ff;
	uint32_t n = 0, start = 0, end = 0;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) {
		fprintf(stderr, "sheet create failed\n");
		return 1;
	}
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			sizeof(sheet_text) - 1);
	if (css_stylesheet_data_done(sheet) != CSS_OK) {
		fprintf(stderr, "sheet parse failed\n");
		return 1;
	}

	printf("face 0: three ranges\n");
	ff = nth_face(sheet, 0);
	if (ff == NULL) { printf("  FAIL no face 0\n"); return 1; }
	css_font_face_count_unicode_ranges(ff, &n);
	check("count", n, 3);
	css_font_face_get_unicode_range(ff, 0, &start, &end);
	check("[0].start", start, 0x460);
	check("[0].end", end, 0x52F);
	css_font_face_get_unicode_range(ff, 2, &start, &end);
	check("[2].start", start, 0x20B4);
	check("[2].end", end, 0x20B4);

	printf("face 1: wildcard, single, explicit\n");
	ff = nth_face(sheet, 1);
	if (ff == NULL) { printf("  FAIL no face 1\n"); return 1; }
	css_font_face_count_unicode_ranges(ff, &n);
	check("count", n, 3);
	css_font_face_get_unicode_range(ff, 0, &start, &end);
	check("U+?? start", start, 0);
	check("U+?? end", end, 0xFF);
	css_font_face_get_unicode_range(ff, 1, &start, &end);
	check("U+131 start", start, 0x131);
	check("U+131 end", end, 0x131);
	css_font_face_get_unicode_range(ff, 2, &start, &end);
	check("U+2000-206F start", start, 0x2000);
	check("U+2000-206F end", end, 0x206F);

	printf("face 2: U+1F?? is a 256-wide range\n");
	ff = nth_face(sheet, 2);
	if (ff == NULL) { printf("  FAIL no face 2\n"); return 1; }
	css_font_face_get_unicode_range(ff, 0, &start, &end);
	check("start", start, 0x1F00);
	check("end", end, 0x1FFF);

	printf("face 3: no descriptor means no ranges (= everything)\n");
	ff = nth_face(sheet, 3);
	if (ff == NULL) { printf("  FAIL no face 3\n"); return 1; }
	css_font_face_count_unicode_ranges(ff, &n);
	check("count", n, 0);

	css_stylesheet_destroy(sheet);

	printf("%s\n", failures == 0 ? "PASS" : "FAIL");

	return failures == 0 ? 0 : 1;
}
