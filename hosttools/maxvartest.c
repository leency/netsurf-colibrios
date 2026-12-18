/* Host harness: max()/calc() over var() in a margin, as chatgpt.com's
 * wm-button computes its hit-target overhang.
 *
 * The answer's copy/share buttons came out margin:-44px on every side (Chrome:
 * -6px), so both 44px-wide buttons collapsed to zero outer width and drew on
 * top of each other. This walks the chain from plain numbers up to the page's
 * own declarations, to find the step that goes wrong.
 *
 * Build & run (needs obj-csstest from build-csstest.sh):
 *   ./build-csstest.sh && ./build-maxvartest.sh && ./maxvartest.exe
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

	g_has_parent = false;
	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return NULL;
	return res;
}

/* margin-left in px, through calc if it is one. */
static void chk_ml(const char *sheet_text, int want)
{
	css_select_results *r = select_div(sheet_text);
	const css_computed_style *st;
	css_fixed v = 0;
	css_unit u = CSS_UNIT_PX;
	uint8_t t;
	double px;

	if (r == NULL) {
		printf("selection failed: %s\n", sheet_text);
		fails++;
		return;
	}
	st = r->styles[CSS_PSEUDO_ELEMENT_NONE];
	t = css_computed_margin_left(st, &v, &u);
	if (t == CSS_MARGIN_SET && u != CSS_UNIT_PX) {
		css_unit_ctx uc;

		memset(&uc, 0, sizeof(uc));
		uc.viewport_width = INTTOFIX(997);
		uc.viewport_height = INTTOFIX(768);
		uc.font_size_default = INTTOFIX(16);
		uc.font_size_minimum = INTTOFIX(6);
		uc.device_dpi = INTTOFIX(96);
		v = css_unit_len2device_px(st, &uc, v, u);
		u = CSS_UNIT_PX;
	}
	px = FIXTOFLT(v);
	printf("%-5s t=%u u=%u ml=%7.2f want %4d | %s\n",
		(t == CSS_MARGIN_SET && u == CSS_UNIT_PX &&
		 (int) (px < 0 ? px - 0.5 : px + 0.5) == want) ? "PASS" : "FAIL",
		t, (unsigned) u, px, want, sheet_text);
	if (!(t == CSS_MARGIN_SET && u == CSS_UNIT_PX &&
	      (int) (px < 0 ? px - 0.5 : px + 0.5) == want))
		fails++;
}

int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	/* plain numbers */
	chk_ml(".x{margin-left:max(44px, 2.75rem)}", 44);
	chk_ml(".x{margin-left:max(0px, calc((44px - 32px) / 2))}", 6);
	chk_ml(".x{margin-left:calc(-1 * max(0px, calc((44px - 32px) / 2)))}", -6);
	chk_ml(".x{margin-left:calc((max(44px, 2.75rem) - 2rem) / 2)}", 6);

	/* one var at a time */
	chk_ml(".x{--m:max(44px, 2.75rem);margin-left:var(--m)}", 44);
	chk_ml(".x{--m:max(44px, 2.75rem);margin-left:calc(var(--m) - 2rem)}", 12);
	chk_ml(".x{--m:max(44px, 2.75rem);margin-left:calc((var(--m) - 2rem) / 2)}", 6);
	chk_ml(".x{--e:44px;--v:2rem;--o:max(0px, calc((var(--e) - var(--v)) / 2));"
	       "margin-left:var(--o)}", 6);
	chk_ml(".x{--e:44px;--v:2rem;--o:max(0px, calc((var(--e) - var(--v)) / 2));"
	       "margin-left:calc(-1 * var(--o))}", -6);
	chk_ml(".x{--m:max(44px, 2.75rem);--e:max(var(--m), 2rem);margin-left:var(--e)}", 44);
	chk_ml(".x{--m:max(44px, 2.75rem);--e:max(var(--m), var(--h,var(--d)));"
	       "--d:2rem;margin-left:var(--e)}", 44);

	/* bisect: a comparison nested in a comparison */
	chk_ml(".x{margin-left:max(max(44px, 2.75rem), 2rem)}", 44);
	chk_ml(".x{margin-left:max(2rem, max(44px, 2.75rem))}", 44);
	chk_ml(".x{margin-left:calc(max(max(44px, 2.75rem), 2rem) - 2rem)}", 12);
	chk_ml(".x{margin-left:calc((max(max(44px, 2.75rem), 2rem) - 2rem) / 2)}", 6);
	chk_ml(".x{margin-left:max(0px, calc((max(max(44px, 2.75rem), 2rem) - 2rem) / 2))}", 6);
	chk_ml(".x{margin-left:calc(-1 * max(0px, calc((max(max(44px, 2.75rem), 2rem) - 2rem) / 2)))}", -6);

	/* bisect: nested var() fallbacks */
	chk_ml(".x{margin-left:var(--h,32px)}", 32);
	chk_ml(".x{margin-left:var(--h,var(--k,32px))}", 32);
	chk_ml(".x{margin-left:calc(-1 * var(--h,32px))}", -32);
	chk_ml(".x{margin-left:calc(-1 * var(--h,var(--k,32px)))}", -32);
	chk_ml(".x{margin-left:calc((44px - var(--h,32px)) / 2)}", 6);
	chk_ml(".x{margin-left:calc((44px - var(--h,var(--k,32px))) / 2)}", 6);
	chk_ml(".x{--v:var(--h,var(--k,32px));margin-left:var(--v)}", 32);
	chk_ml(".x{--v:var(--h,var(--k,32px));margin-left:calc((44px - var(--v)) / 2)}", 6);
	chk_ml(".x{--v:var(--h,var(--hs,var(--cs,2rem)));margin-left:var(--v)}", 32);
	chk_ml(".x{--v:var(--h,var(--hs,var(--cs,2rem)));margin-left:calc((44px - var(--v)) / 2)}", 6);
	chk_ml(".x{--d:var(--hs,var(--cs,2rem));--e:max(44px, var(--h,var(--d)));margin-left:var(--e)}", 44);
	chk_ml(".x{--d:var(--hs,var(--cs,2rem));--e:max(44px, var(--h,var(--d)));margin-left:calc((var(--e) - 32px) / 2)}", 6);

	/* bisect: long names, one rule */
	chk_ml(".x{--button-effective-height:44px;--button-visual-height:32px;"
	       "--button-target-block-overhang:max(0px, calc((var(--button-effective-height) - var(--button-visual-height)) / 2));"
	       "margin-left:calc(-1 * var(--button-target-block-overhang))}", -6);
	/* bisect: vars used before they are declared */
	chk_ml(".x{--o:max(0px, calc((var(--e) - var(--v)) / 2));--e:44px;--v:32px;"
	       "margin-left:calc(-1 * var(--o))}", -6);
	/* bisect: --v defined through --e, then overridden by a later rule */
	chk_ml(".x{--v:var(--e);--o:max(0px, calc((var(--e) - var(--v)) / 2));--e:44px}\n"
	       ".x{--v:32px}\n.x{margin-left:calc(-1 * var(--o))}", -6);
	chk_ml(".x{--v:var(--e);--o:max(0px, calc((var(--e) - var(--v)) / 2));--e:44px}\n"
	       ".x{margin-left:calc(-1 * var(--o))}", 0);
	/* bisect: margin-inline shorthand vs margin-left */
	chk_ml(".x{--o:6px;margin-inline:calc(-1 * var(--o))}", -6);
	/* bisect: effective through nested fallback */
	chk_ml(".x{--m:max(44px, 2.75rem);--e:max(var(--m), var(--h,var(--d)));--d:var(--hs,var(--cs,2rem));"
	       "--v:var(--h,var(--hs,var(--cs,2rem)));"
	       "--o:max(0px, calc((var(--e) - var(--v)) / 2));margin-left:calc(-1 * var(--o))}", -6);
	/* bisect: :where specificity override of a custom property */
	chk_ml(":where(.x){--v:var(--e);--e:44px;--o:max(0px, calc((var(--e) - var(--v)) / 2))}\n"
	       ":where(.x.x){--v:32px}\n:where(.x){margin-left:calc(-1 * var(--o))}", -6);

	/* the page's own declarations (chatgpt wm-button, small, icon target) */
	chk_ml(":where(.x){--button-visual-height:var(--button-effective-height);"
	       "--button-target-block-overhang:max(0px, calc((var(--button-effective-height) - var(--button-visual-height)) / 2))}\n"
	       ":where(.x){--button-effective-height:max(var(--button-minimum-target-size), var(--button-height,var(--button-default-height)));"
	       "--button-minimum-target-size:max(44px, 2.75rem);--button-default-height:var(--button-height-md,2.75rem)}\n"
	       ".x:where(.x){--button-default-height:var(--button-height-sm,var(--control-size-sm,2rem))}\n"
	       ":where(.x.x){--button-visual-height:var(--button-height,var(--button-height-sm,var(--control-size-sm,2rem)))}\n"
	       ":where(.x){margin-inline:calc(-1 * var(--button-target-block-overhang))}\n", -6);

	printf("\n%s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL",
		fails, fails == 1 ? "" : "s");
	return fails != 0;
}
