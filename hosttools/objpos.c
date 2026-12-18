/* Host harness: does `object-position` parse, cascade and compute?
 *
 * Added for xe.com's `object-cover object-top` phone mock-up, which came out
 * centred (so the top of the phone was cropped away) because the property did
 * not exist.
 */
#include "cssselect_harness.h"

static int fails;

static void check(const char *decl, const char *want)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	css_computed_style *st;
	char sheet_text[512];
	char got[128];
	css_fixed a = 0, b = 0;
	css_unit ua = CSS_UNIT_PX, ub = CSS_UNIT_PX;

	snprintf(sheet_text, sizeof(sheet_text), ".x{%s}", decl);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) return;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	css_stylesheet_data_done(sheet);
	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(1000);
	media.height = INTTOFIX(800);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = media.width;
	unit_ctx.viewport_height = media.height;
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) return;
	st = res->styles[CSS_PSEUDO_ELEMENT_NONE];

	css_computed_object_position(st, &a, &ua, &b, &ub);
	snprintf(got, sizeof(got), "%d u%d %d u%d",
			FIXTOINT(a), (int) ua, FIXTOINT(b), (int) ub);

	if (strcmp(got, want) != 0) {
		fails++;
		printf("FAIL %-40s got [%s] want [%s]\n", decl, got, want);
	} else {
		printf("ok   %-40s %s\n", decl, got);
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	/* CSS_UNIT_PCT is 21 in this build; the initial value is 50% 50%. */
	check("color:red", "50 u21 50 u21");
	check("object-position:top", "50 u21 0 u21");
	check("object-position:bottom", "50 u21 100 u21");
	check("object-position:left", "0 u21 50 u21");
	check("object-position:right", "100 u21 50 u21");
	check("object-position:center", "50 u21 50 u21");
	check("object-position:0 0", "0 u0 0 u0");
	check("object-position:10px 20px", "10 u0 20 u0");
	check("object-position:25% 75%", "25 u21 75 u21");
	check("object-position:right top", "100 u21 0 u21");
	check("object-position:top right", "100 u21 0 u21");
	/* !important must skip the right number of bytecode words. */
	check("object-position:top!important;color:red", "50 u21 0 u21");

	printf("%s (%d failures)\n", fails ? "FAILURES" : "all ok", fails);

	return fails != 0;
}
