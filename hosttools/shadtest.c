/* Host harness for `box-shadow` as a real CSS value (libcss src/shadow.c).
 *
 * Checks the whole way through -- parse, cascade, select, descriptor read
 * back -- because a shadow that parses but arrives with its lengths in the
 * wrong slots is not something a test of the parser alone would notice.
 *
 *   ./build-shadtest.sh && ./shadtest.exe
 */
#include "cssselect_harness.h"

#include <libcss/shadow.h>

static int fails;
static int checks;

/**
 * Select for <div class="x"> against one declaration and hand back the shadow
 * list `box-shadow` computed to, or NULL for `none`.
 */
static const css_shadow_list *selected_shadow(const char *decl)
{
	static css_shadow_list copy;
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	const css_shadow_list *l = NULL;
	char text[512];
	uint32_t index;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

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

	snprintf(text, sizeof(text), ".x{%s}", decl);

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return NULL;
	css_stylesheet_append_data(sheet, (const uint8_t *) text, strlen(text));
	if (css_stylesheet_data_done(sheet) != CSS_OK)
		return NULL;

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return NULL;
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	g_has_parent = false;
	g_parent_style = NULL;

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return NULL;

	index = css_computed_box_shadow(res->styles[CSS_PSEUDO_ELEMENT_NONE]);

	if (index != 0 && css_shadow_get(index, &l) == CSS_OK) {
		copy = *l;
		l = &copy;
	} else {
		l = NULL;
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);

	return l;
}

static void ok(const char *what)
{
	checks++;
	printf("ok    %s\n", what);
}

static void fail(const char *what, const char *why)
{
	checks++;
	fails++;
	printf("FAIL  %-56s %s\n", what, why);
}

static void chk_int(const char *what, int got, int want)
{
	char buf[128];

	if (got == want) {
		ok(what);
		return;
	}
	snprintf(buf, sizeof(buf), "got %d wanted %d", got, want);
	fail(what, buf);
}

int main(void)
{
	const css_shadow_list *l;

	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	printf("-- the two-length form\n");

	l = selected_shadow("box-shadow: 2px 4px");
	if (l == NULL) {
		fail("2px 4px", "no shadow computed");
	} else {
		chk_int("one shadow", (int) l->n_shadows, 1);
		chk_int("x", FIXTOINT(l->shadows[0].x), 2);
		chk_int("y", FIXTOINT(l->shadows[0].y), 4);
		chk_int("no blur", FIXTOINT(l->shadows[0].blur), 0);
		chk_int("not inset", l->shadows[0].inset, 0);
		chk_int("colour is currentColor", l->shadows[0].has_color, 0);
	}

	printf("-- blur, spread and a colour\n");

	l = selected_shadow("box-shadow: 1px 2px 3px 4px #ff0000");
	if (l == NULL) {
		fail("1px 2px 3px 4px #ff0000", "no shadow computed");
	} else {
		chk_int("x", FIXTOINT(l->shadows[0].x), 1);
		chk_int("y", FIXTOINT(l->shadows[0].y), 2);
		chk_int("blur", FIXTOINT(l->shadows[0].blur), 3);
		chk_int("spread", FIXTOINT(l->shadows[0].spread), 4);
		chk_int("has colour", l->shadows[0].has_color, 1);
		chk_int("colour is red",
			(int) (l->shadows[0].color & 0xffffff), 0xff0000);
	}

	printf("-- the colour may come first, and `inset` anywhere\n");

	l = selected_shadow("box-shadow: inset 0 0 0 100px white");
	if (l == NULL) {
		fail("inset 0 0 0 100px white", "no shadow computed");
	} else {
		chk_int("inset", l->shadows[0].inset, 1);
		chk_int("spread", FIXTOINT(l->shadows[0].spread), 100);
		chk_int("colour is white",
			(int) (l->shadows[0].color & 0xffffff), 0xffffff);
	}

	l = selected_shadow("box-shadow: rgba(0,0,0,0.5) 0 1px 2px inset");
	if (l == NULL) {
		fail("rgba() first, inset last", "no shadow computed");
	} else {
		chk_int("inset", l->shadows[0].inset, 1);
		chk_int("blur", FIXTOINT(l->shadows[0].blur), 2);
		chk_int("alpha is a half",
			(int) ((l->shadows[0].color >> 24) & 0xff), 127);
	}

	printf("-- a comma list, and em lengths\n");

	l = selected_shadow("box-shadow: 0 1px 2px red, inset 0 -1px 0 blue");
	if (l == NULL) {
		fail("two shadows", "no shadow computed");
	} else {
		chk_int("two shadows", (int) l->n_shadows, 2);
		chk_int("first is outer", l->shadows[0].inset, 0);
		chk_int("second is inset", l->shadows[1].inset, 1);
		chk_int("second y is -1px", FIXTOINT(l->shadows[1].y), -1);
	}

	l = selected_shadow("box-shadow: 0 0.5em 1em black");
	if (l == NULL) {
		fail("em lengths", "no shadow computed");
	} else {
		chk_int("em unit survives", l->shadows[0].y_unit,
			CSS_UNIT_EM);
	}

	printf("-- the -webkit- spelling is the same property\n");

	l = selected_shadow("-webkit-box-shadow: 3px 3px 0 lime");
	if (l == NULL) {
		fail("-webkit-box-shadow", "no shadow computed");
	} else {
		chk_int("x", FIXTOINT(l->shadows[0].x), 3);
	}

	printf("-- what must NOT parse\n");

	chk_int("none", selected_shadow("box-shadow: none") == NULL, 1);
	chk_int("a single length", selected_shadow("box-shadow: 2px") == NULL,
		1);
	chk_int("a negative blur",
		selected_shadow("box-shadow: 0 0 -3px red") == NULL, 1);
	chk_int("a percentage",
		selected_shadow("box-shadow: 10% 10%") == NULL, 1);
	chk_int("two colours",
		selected_shadow("box-shadow: 0 0 red blue") == NULL, 1);

	printf("\n%d checks, %d failures\n", checks, fails);

	return fails != 0;
}
