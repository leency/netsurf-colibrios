
/* Host harness: ibm.com card outline. Does
 *   outline: 1px solid var(--cds-border-tile-01,#c6c6c6)
 * survive to the computed style?  And does an invalid declaration
 * (grid-template-columns: subgrid) earlier in the SAME block eat the ones
 * after it?
 */
#include "cssselect_harness.h"

static int fails;

static css_select_results *select_div(const char *sheet_text)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res = NULL;
	css_media media;
	css_unit_ctx unit_ctx;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return NULL;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	if (css_stylesheet_data_done(sheet) != CSS_OK)
		return NULL;

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return NULL;
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(768);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(997);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.root_style = NULL;

	g_has_parent = false;
	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return NULL;

	return res;
}

static void chk(const char *what, int ok)
{
	printf("%-62s %s\n", what, ok ? "PASS" : "FAIL");
	if (!ok)
		fails++;
}

static void report(const char *tag, const char *sheet)
{
	css_select_results *r = select_div(sheet);
	const css_computed_style *st;
	css_fixed v = 0;
	css_unit u = CSS_UNIT_PX;
	css_color col = 0;
	uint8_t t;

	if (r == NULL) { printf("%-20s selection FAILED\n", tag); fails++; return; }
	st = r->styles[CSS_PSEUDO_ELEMENT_NONE];

	t = css_computed_outline_width(st, &v, &u);
	printf("%-14s outline-style=%d width_t=%d width=%d",
		tag, (int) css_computed_outline_style(st), (int) t,
		(int) FIXTOINT(v));
	t = css_computed_outline_color(st, &col);
	printf(" color_t=%d color=%08x", (int) t, (unsigned) col);
	{
		css_fixed mv = 0; css_unit mu = CSS_UNIT_PX;
		uint8_t mt = css_computed_margin_bottom(st, &mv, &mu);
		printf(" mb_t=%d mb=%d", (int) mt, (int) FIXTOINT(mv));
	}
	printf("\n");
}

int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	report("plain",   "div { outline: 1px solid #c6c6c6; }");
	report("var-fb",  "div { outline: 1px solid var(--nope,#c6c6c6); }");
	report("var-set", "div { --c: #c6c6c6; }  div { outline: 1px solid var(--c); }");
	report("after-subgrid",
		"div { border: 0; display: grid; grid-row: span 10;"
		" grid-template-columns: subgrid; grid-template-rows: subgrid;"
		" margin-block-end: 2rem;"
		" outline: 1px solid var(--nope,#c6c6c6); outline-offset: 0; }");
	report("no-subgrid",
		"div { border: 0; display: grid; grid-row: span 10;"
		" margin-block-end: 2rem;"
		" outline: 1px solid var(--nope,#c6c6c6); outline-offset: 0; }");
	report("real-rule-nofallbackvar",
		"div { border: 0; display: grid; grid-row: span 10;"
		" grid-template-columns: subgrid; grid-template-rows: subgrid;"
		" margin-block-end: 2rem;"
		" outline: 1px solid #c6c6c6; outline-offset: 0; }");

	printf("%s (%d fail)\n", fails ? "FAILURES" : "ok", fails);
	return 0;
}
