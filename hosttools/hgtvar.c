/* Host harness: `height: var(--undefined, 52px)`.
 *
 * airbnb.com's "one price" dialog sizes the animated heading wrapper with
 *
 *   .atm_e2_h3di85 { height: var(--text-height, 52px); }
 *
 * and never defines --text-height anywhere, so the fallback is the whole
 * story. On the device the wrapper computed height:0px, collapsed to its
 * 0.25em min-height, and the "Got it" button landed on top of the text.
 * This asks libcss the question directly, next to the controls that work.
 *
 * Build & run (needs obj-csstest from build-csstest.sh):
 *   ./build-csstest.sh && ./build-hgtvar.sh && ./hgtvar.exe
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
	printf("%-58s %s\n", what, ok ? "PASS" : "FAIL");
	if (!ok)
		fails++;
}

static void show_height(const char *label, const char *sheet)
{
	css_select_results *r = select_div(sheet);
	css_fixed v = 0;
	css_unit u = CSS_UNIT_PX;
	uint8_t t;

	if (r == NULL) {
		printf("%-40s SELECT FAILED\n", label);
		fails++;
		return;
	}
	t = css_computed_height(r->styles[CSS_PSEUDO_ELEMENT_NONE], &v, &u);
	printf("%-40s type=%u value=%d unit=%u\n", label,
		(unsigned) t, (int) FIXTOINT(v), (unsigned) u);
}

int main(void)
{
	css_select_results *r;
	css_fixed v;
	css_unit u;
	uint8_t t;

	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	show_height("height: 52px (control)",
		"div { height: 52px; }\n");
	show_height("height: var(--th, 52px), --th undefined",
		"div { height: var(--text-height, 52px); }\n");
	show_height("height: var(--th, 52px), --th: 88px",
		"div { --text-height: 88px; }\n"
		"div { height: var(--text-height, 52px); }\n");
	show_height("width-shaped control: var(--w, 52px)",
		"div { width: var(--nope, 52px); }\n");
	show_height("height: var(--th) bare, undefined",
		"div { height: var(--text-height); }\n");
	show_height("min-height: 0.25em + height var fallback",
		"div { min-height: 0.25em; height: var(--text-height, 52px); }\n");

	/* React writes `style={{'--text-height': `${F}px`}}`, and F is
	 * undefined on the first render -- so the declared value really is
	 * the string "undefinedpx". That substitutes into `height:` as an
	 * IDENT, which is invalid at computed-value time: css-variables-1
	 * says the property becomes `unset`, i.e. `auto` for height. It must
	 * NOT come out 0px, which is what the device showed. */
	show_height("--th: undefinedpx (React first render)",
		"div { --text-height: undefinedpx; }\n"
		"div { height: var(--text-height, 52px); }\n");
	show_height("--th: 0px (JS measured an unlaid box)",
		"div { --text-height: 0px; }\n"
		"div { height: var(--text-height, 52px); }\n");
	show_height("--th: garbage ident",
		"div { --text-height: banana; }\n"
		"div { height: var(--text-height, 52px); }\n");
	show_height("--th: empty",
		"div { --text-height: ; }\n"
		"div { height: var(--text-height, 52px); }\n");

	r = select_div("div { height: var(--text-height, 52px); }\n");
	t = css_computed_height(r->styles[CSS_PSEUDO_ELEMENT_NONE], &v, &u);
	chk("undefined var falls back to 52px",
		t == CSS_HEIGHT_SET && FIXTOINT(v) == 52 && u == CSS_UNIT_PX);

	r = select_div("div { width: var(--nope, 52px); }\n");
	t = css_computed_width(r->styles[CSS_PSEUDO_ELEMENT_NONE], &v, &u);
	chk("width control: undefined var falls back to 52px",
		t == CSS_WIDTH_SET && FIXTOINT(v) == 52 && u == CSS_UNIT_PX);

	printf("%d failure(s)\n", fails);
	return fails != 0;
}
