/* Host probe: does css_computed_custom_property() see a `:root{--x:...}`
 * definition from a real sheet, at the root and one level down?
 *
 * nike.com's search icon is `<path fill="var(--podium-cds-color-black)">`
 * inside an inline <svg>; svg_inline.c resolves that against the element's
 * computed style, and on the device the lookup misses, so the path keeps the
 * root's `fill="none"` and the icon is invisible.
 *
 *   ./build-cpnike.sh && ./cpnike.exe <sheet.css> --podium-cds-color-black
 */
#include "cssselect_harness.h"

static void show(const char *what, const css_computed_style *s,
		lwc_string *name)
{
	char *v = NULL;
	css_error e = css_computed_custom_property(s, name, &v);

	printf("%-10s %s value=%s\n", what,
		e == CSS_OK ? "CSS_OK" : "ERR",
		v == NULL ? "(none)" : v);
	free(v);
}

int main(int argc, char **argv)
{
	css_select_ctx *ctx;
	css_media media;
	css_unit_ctx unit_ctx;
	css_stylesheet *sheet;
	css_select_results *root = NULL, *child = NULL;
	css_stylesheet_params p;
	lwc_string *name;
	FILE *f;
	char *src;
	long len;

	if (argc < 3) {
		printf("usage: cpnike <sheet.css> --name\n");
		return 2;
	}

	f = fopen(argv[1], "rb");
	if (f == NULL) { printf("open failed\n"); return 2; }
	fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
	src = malloc(len + 1);
	len = (long) fread(src, 1, len, f);
	fclose(f);

	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);
	lwc_intern_string(argv[2], strlen(argv[2]), &name);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(1024);
	media.height = INTTOFIX(768);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(1024);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = FDIV(INTTOFIX(16), INTTOFIX(1));
	unit_ctx.device_dpi = INTTOFIX(96);

	memset(&p, 0, sizeof(p));
	p.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	p.level = CSS_LEVEL_DEFAULT;
	p.url = "http://test/";
	p.resolve = resolve_url;
	css_stylesheet_create(&p, &sheet);
	css_stylesheet_append_data(sheet, (const uint8_t *) src, (size_t) len);
	css_stylesheet_data_done(sheet);

	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	g_has_parent = false;
	css_select_style(ctx, (void *) 2, &unit_ctx, &media, NULL,
			&handler, NULL, &root);
	show("root", root->styles[CSS_PSEUDO_ELEMENT_NONE], name);

	g_parent_style = root->styles[CSS_PSEUDO_ELEMENT_NONE];
	g_has_parent = true;
	css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &child);
	show("child", child->styles[CSS_PSEUDO_ELEMENT_NONE], name);

	return 0;
}
