/* Host harness: what does libcss make of a sheet's @font-face rules?
 *
 * The browser's web font support (content/handlers/html/webfont.c) starts
 * from css_select_font_faces_all(), and everything downstream of it -- which
 * file gets downloaded, at what weight, for which family -- is only as good
 * as what the parser kept. This prints exactly that, for a sheet on the
 * command line, without booting ColibriOS.
 *
 *   ./build-ffacetest.sh
 *   ./ffacetest.exe fonts.css
 *
 * Each rule comes out as one line:
 *
 *   family "Inter" weight 100-900 style normal srcs 2
 *     [0] uri   fmt woff2   https://.../inter.woff2
 *     [1] uri   fmt -       https://.../inter.ttf
 *
 * A descriptor libcss cannot parse is dropped by CSS error recovery and the
 * rest of the rule survives, so a rule that comes back with the wrong weight
 * or no srcs at all is the thing to look for.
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

static const char *format_name(css_font_face_format fmt)
{
	switch (fmt) {
	case CSS_FONT_FACE_FORMAT_WOFF2:		return "woff2";
	case CSS_FONT_FACE_FORMAT_WOFF:			return "woff";
	case CSS_FONT_FACE_FORMAT_OPENTYPE:		return "opentype";
	case CSS_FONT_FACE_FORMAT_EMBEDDED_OPENTYPE:	return "eot";
	case CSS_FONT_FACE_FORMAT_SVG:			return "svg";
	case CSS_FONT_FACE_FORMAT_UNKNOWN:		return "unknown";
	case CSS_FONT_FACE_FORMAT_UNSPECIFIED:		return "-";
	default:					return "mixed";
	}
}

static const char *style_name(uint8_t style)
{
	switch (style) {
	case CSS_FONT_STYLE_ITALIC:  return "italic";
	case CSS_FONT_STYLE_OBLIQUE: return "oblique";
	default:                     return "normal";
	}
}

int main(int argc, char **argv)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_font_faces_results *results = NULL;
	css_media media;
	css_unit_ctx unit_ctx;
	char *text;
	long len;
	FILE *fp;
	uint32_t i;

	if (argc < 2) {
		fprintf(stderr, "usage: %s <sheet.css>\n", argv[0]);
		return 1;
	}

	fp = fopen(argv[1], "rb");
	if (fp == NULL) {
		fprintf(stderr, "cannot open %s\n", argv[1]);
		return 1;
	}
	fseek(fp, 0, SEEK_END);
	len = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	text = malloc((size_t) len + 1);
	if (text == NULL || fread(text, 1, (size_t) len, fp) != (size_t) len) {
		fprintf(stderr, "cannot read %s\n", argv[1]);
		return 1;
	}
	fclose(fp);
	text[len] = '\0';

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return 2;
	css_stylesheet_append_data(sheet, (const uint8_t *) text,
			(size_t) len);
	if (css_stylesheet_data_done(sheet) != CSS_OK) {
		fprintf(stderr, "sheet parse failed\n");
		return 2;
	}

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return 2;
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(1280);
	media.height = INTTOFIX(743);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = media.width;
	unit_ctx.viewport_height = media.height;
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);

	if (css_select_font_faces_all(ctx, &media, &unit_ctx, &results) !=
			CSS_OK) {
		fprintf(stderr, "font face selection failed\n");
		return 2;
	}

	if (results == NULL) {
		printf("no @font-face rules\n");
		return 0;
	}

	for (i = 0; i < results->n_font_faces; i++) {
		const css_font_face *ff = results->font_faces[i];
		lwc_string *family = NULL;
		uint16_t wmin = 0, wmax = 0;
		uint32_t n_srcs = 0, s;

		css_font_face_get_font_family(ff, &family);
		css_font_face_font_weight_range(ff, &wmin, &wmax);
		css_font_face_count_srcs(ff, &n_srcs);

		printf("family \"%s\" weight %u-%u style %s srcs %u\n",
			family != NULL ? lwc_string_data(family) : "(none)",
			(unsigned) wmin, (unsigned) wmax,
			style_name(css_font_face_font_style(ff)),
			(unsigned) n_srcs);

		for (s = 0; s < n_srcs; s++) {
			const css_font_face_src *src = NULL;
			lwc_string *loc = NULL;

			if (css_font_face_get_src(ff, s, &src) != CSS_OK)
				continue;
			css_font_face_src_get_location(src, &loc);

			printf("  [%u] %-5s fmt %-8s %s\n", (unsigned) s,
				css_font_face_src_location_type(src) ==
					CSS_FONT_FACE_LOCATION_TYPE_LOCAL ?
					"local" : "uri",
				format_name(css_font_face_src_format(src)),
				loc != NULL ? lwc_string_data(loc) : "(none)");
		}
	}

	printf("%u face(s)\n", (unsigned) results->n_font_faces);

	return 0;
}
