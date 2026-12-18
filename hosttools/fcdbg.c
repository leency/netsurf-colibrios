#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <libcss/libcss.h>
#include "stylesheet.h"
#include "selharness.h"
static css_computed_style *sel(const char *sheet_text, css_stylesheet **sh, css_select_ctx **cx, css_select_results **rs)
{
	css_stylesheet_params params; css_media media; css_unit_ctx unit_ctx;
	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1; params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/"; params.resolve = resolve_url;
	css_stylesheet_create(&params, sh);
	css_stylesheet_append_data(*sh, (const uint8_t *) sheet_text, strlen(sheet_text));
	css_stylesheet_data_done(*sh);
	css_select_ctx_create(cx); css_select_ctx_append_sheet(*cx, *sh, CSS_ORIGIN_AUTHOR, NULL);
	memset(&media, 0, sizeof(media)); media.type = CSS_MEDIA_SCREEN; media.width = INTTOFIX(997); media.height = INTTOFIX(768);
	memset(&unit_ctx, 0, sizeof(unit_ctx)); unit_ctx.viewport_width = INTTOFIX(997); unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = INTTOFIX(16); unit_ctx.font_size_minimum = INTTOFIX(6); unit_ctx.device_dpi = INTTOFIX(96);
	g_parent_style = NULL;
	css_select_style(*cx, (void *) 1, &unit_ctx, &media, NULL, &handler, NULL, rs);
	return (*rs)->styles[0];
}
int main(void)
{
	const char *tests[] = { ".x{width:fit-content(4em)}", ".x{width:fit-content(10%)}", ".x{width:fit-content(30px)}", ".x{width:4em}", ".x{width:fit-content(4rem)}", ".x{width:fit-content(1ex)}", NULL };
	int i;
	elem("div"); cls("x");
	for (i = 0; tests[i]; i++) {
		css_stylesheet *sh; css_select_ctx *cx; css_select_results *rs;
		css_fixed len = 0; css_unit unit = 0; uint8_t t;
		css_computed_style *s = sel(tests[i], &sh, &cx, &rs);
		t = css_computed_width(s, &len, &unit);
		printf("%-32s type=%u len=%d unit=%u\n", tests[i], t, FIXTOINT(len), unit);
		css_select_results_destroy(rs); css_select_ctx_destroy(cx); css_stylesheet_destroy(sh);
	}
	return 0;
}
