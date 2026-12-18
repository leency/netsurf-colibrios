/* Host harness: light-dark() (CSS Color 5).
 *
 * Two halves have to line up: the front end mirrors `color-scheme` into the
 * custom property `--ns-color-scheme` (nscss_rewrite_color_scheme), and libcss
 * picks the light or dark argument from it while substituting var()
 * (css__custom_expand_light_dark).  redhat.com's footer is the case that
 * matters: `--rh-color-text-primary: light-dark(#151515, #ffffff)` under
 * `color-scheme: only dark`, which must come out white.
 *
 * Build & run (see build-ldtest.sh, needs obj-csstest from build-csstest.sh):
 *   ./build-csstest.sh && ./build-ldtest.sh && ./ldtest.exe
 */
#include "cssselect_harness.h"

#include "content/handlers/css/customprops.h"

static int fails;

/* Run the front end's color-scheme rewrite over \a text, select for a
 * <rh-footer class="x">, and report the computed `color`. */
static css_color selected_color(const char *text)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	css_color out = 0;
	size_t rlen = 0;
	char *rewritten = nscss_rewrite_color_scheme(text, strlen(text),
			&rlen);
	const char *sheet_text = rewritten ? rewritten : text;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return 1;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	if (css_stylesheet_data_done(sheet) != CSS_OK)
		return 2;
	if (css_select_ctx_create(&ctx) != CSS_OK)
		return 3;
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(1024);
	media.height = INTTOFIX(768);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(1024);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return 4;

	css_computed_color(res->styles[CSS_PSEUDO_ELEMENT_NONE], &out);

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
	free(rewritten);
	return out;
}

static void chk(const char *sheet, css_color want)
{
	css_color got = selected_color(sheet);

	printf("%-64s color=%08x%s\n", sheet, (unsigned) got,
		got == want ? "" : "   <-- FAIL");
	if (got != want) {
		printf("%-64s   want %08x\n", "", (unsigned) want);
		fails++;
	}
}

#define LIGHT 0xff112233
#define DARK  0xff445566

int main(void)
{
	lwc_intern_string("rh-footer", 9, &s_div);
	lwc_intern_string("x", 1, &s_x);

	/* no color-scheme anywhere: this port is a light UA */
	chk("rh-footer{color:light-dark(#112233,#445566)}", LIGHT);
	chk("rh-footer{--c:light-dark(#112233,#445566);color:var(--c)}", LIGHT);

	/* an explicit scheme decides */
	chk("rh-footer{color-scheme:dark;color:light-dark(#112233,#445566)}",
		DARK);
	chk("rh-footer{color-scheme:only dark;"
	    "color:light-dark(#112233,#445566)}", DARK);
	chk("rh-footer{color-scheme:light;"
	    "color:light-dark(#112233,#445566)}", LIGHT);
	/* both offered -> the UA's own, which is light */
	chk("rh-footer{color-scheme:light dark;"
	    "color:light-dark(#112233,#445566)}", LIGHT);
	/* `normal` resets to the UA default */
	chk("rh-footer{color-scheme:normal;"
	    "color:light-dark(#112233,#445566)}", LIGHT);

	/* through a custom property, as design systems write it */
	chk("rh-footer{color-scheme:only dark;"
	    "--c:light-dark(#112233,#445566);color:var(--c)}", DARK);
	/* ...and with a var() inside each arm */
	chk("rh-footer{color-scheme:only dark;--l:#112233;--d:#445566;"
	    "--c:light-dark(var(--l),var(--d));color:var(--c)}", DARK);

	/* a media prelude must not be mistaken for a declaration */
	chk("@media (prefers-color-scheme:dark){x{color:#0f0}}"
	    "rh-footer{color:light-dark(#112233,#445566)}", LIGHT);

	/* one argument only: use it whatever the scheme */
	chk("rh-footer{color-scheme:dark;color:light-dark(#112233)}", LIGHT);

	printf("\n%s (%d failures)\n", fails ? "FAILED" : "ok", fails);
	return fails != 0;
}
