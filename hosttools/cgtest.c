/* Host harness for <gradient> as a real CSS value (libcss src/gradient.c).
 *
 * Gradients used to reach the engine as `url(x-grad:<hex>)`, written there by
 * a textual pass over the stylesheet before the parser saw it. They are now
 * parsed by the grammar and interned, and the computed style carries the
 * index. This checks the whole way through: parse, cascade, select, and the
 * descriptor read back -- because a gradient that parses but arrives with the
 * wrong angle or half its stops is not something a test of the parser alone
 * would notice.
 *
 *   ./build-cgtest.sh && ./cgtest.exe
 */
#include "cssselect_harness.h"

#include <libcss/gradient.h>

static int fails;
static int checks;

/**
 * Select for <div class="x"> against one declaration and hand back the
 * gradient its background-image computed to, or NULL if it is not one.
 */
static const css_gradient *selected_gradient(const char *decl)
{
	static css_gradient copy;
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	const css_gradient *g = NULL;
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

	index = css_computed_background_gradient(
			res->styles[CSS_PSEUDO_ELEMENT_NONE]);

	if (index != 0 && css_gradient_get(index, &g) == CSS_OK) {
		/* The results are destroyed below; the table outlives them,
		 * but copying keeps the caller honest about lifetimes. */
		copy = *g;
		g = &copy;
	} else {
		g = NULL;
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);

	return g;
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
	const css_gradient *g;

	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	printf("-- a gradient reaches the computed style\n");

	g = selected_gradient("background-image: linear-gradient(red, blue)");
	if (g == NULL) {
		fail("linear-gradient(red, blue)", "no gradient computed");
	} else {
		chk_int("linear: kind", g->kind, CSS_GRADIENT_LINEAR);
		chk_int("linear: two stops", (int) g->n_stops, 2);
		chk_int("linear: default direction is `to bottom`",
			g->side, CSS_GRADIENT_SIDE_BOTTOM);
		chk_int("linear: first stop is red",
			(int) (g->stops[0].color & 0xffffff), 0xff0000);
	}

	g = selected_gradient(
		"background-image: linear-gradient(to right, white, black)");
	if (g == NULL)
		fail("to right", "no gradient computed");
	else
		chk_int("linear: `to right`", g->side, CSS_GRADIENT_SIDE_RIGHT);

	g = selected_gradient(
		"background-image: linear-gradient(45deg, red, blue)");
	if (g == NULL)
		fail("45deg", "no gradient computed");
	else {
		chk_int("linear: an angle displaces the side",
			g->side, CSS_GRADIENT_SIDE_NONE);
		chk_int("linear: the angle survives", FIXTOINT(g->angle), 45);
	}

	printf("\n-- radial keeps its shape, extent and centre\n");
	g = selected_gradient("background-image: "
		"radial-gradient(circle closest-side at 20% 30%, red, blue)");
	if (g == NULL) {
		fail("radial", "no gradient computed");
	} else {
		chk_int("radial: kind", g->kind, CSS_GRADIENT_RADIAL);
		chk_int("radial: circle", g->shape, CSS_GRADIENT_SHAPE_CIRCLE);
		chk_int("radial: closest-side",
			g->extent, CSS_GRADIENT_EXTENT_CLOSEST_SIDE);
		chk_int("radial: centre x", FIXTOINT(g->pos_x), 20);
		chk_int("radial: centre y", FIXTOINT(g->pos_y), 30);
	}

	printf("\n-- conic, repeating and the legacy prefixed spelling\n");
	g = selected_gradient(
		"background-image: conic-gradient(from 90deg, red, blue)");
	if (g == NULL)
		fail("conic", "no gradient computed");
	else {
		chk_int("conic: kind", g->kind, CSS_GRADIENT_CONIC);
		chk_int("conic: from angle", FIXTOINT(g->angle), 90);
	}

	g = selected_gradient("background-image: "
		"repeating-linear-gradient(red, blue 20px)");
	if (g == NULL)
		fail("repeating", "no gradient computed");
	else
		chk_int("repeating is recorded", g->repeating ? 1 : 0, 1);

	/* The prefixed grammar names the side the gradient comes FROM. */
	g = selected_gradient("background-image: "
		"-webkit-linear-gradient(top, red, blue)");
	if (g == NULL)
		fail("-webkit-linear-gradient(top,...)", "no gradient computed");
	else
		chk_int("prefixed `top` means `to bottom`",
			g->side, CSS_GRADIENT_SIDE_BOTTOM);

	printf("\n-- and what is not a gradient still is not\n");
	if (selected_gradient("background-image: url(a.png)") != NULL)
		fail("url()", "reported a gradient");
	else
		ok("url() is not a gradient");

	if (selected_gradient("background-image: none") != NULL)
		fail("none", "reported a gradient");
	else
		ok("none is not a gradient");

	/* A later url() has to displace an earlier gradient. */
	if (selected_gradient("background-image: linear-gradient(red, blue);"
			"background-image: url(a.png)") != NULL)
		fail("url() after a gradient", "the gradient survived");
	else
		ok("a later url() clears the gradient");

	printf("\n%d checks, %d failures\n", checks, fails);

	return fails == 0 ? 0 : 1;
}
