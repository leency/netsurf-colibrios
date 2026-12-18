/* Host harness: does the xe.com hero gradient survive the cascade?
 *
 * The hero is Tailwind v4:
 *   class="from-blue-850 bg-linear-to-l to-blue-700"
 * which resolves to
 *   background-image: linear-gradient(var(--tw-gradient-stops))
 * with --tw-gradient-stops a var() chain rooted in @property-registered
 * custom properties. Reports whether a gradient came out the other end.
 */
#include "cssselect_harness.h"
#include <libcss/gradient.h>

static const char *sidename(int s)
{
	switch (s) {
	case CSS_GRADIENT_SIDE_NONE:		return "none";
	case CSS_GRADIENT_SIDE_TOP:		return "top";
	case CSS_GRADIENT_SIDE_BOTTOM:		return "bottom";
	case CSS_GRADIENT_SIDE_LEFT:		return "left";
	case CSS_GRADIENT_SIDE_RIGHT:		return "right";
	case CSS_GRADIENT_SIDE_TOP_LEFT:	return "top-left";
	case CSS_GRADIENT_SIDE_TOP_RIGHT:	return "top-right";
	case CSS_GRADIENT_SIDE_BOTTOM_LEFT:	return "bottom-left";
	case CSS_GRADIENT_SIDE_BOTTOM_RIGHT:	return "bottom-right";
	}
	return "?";
}

static void run(const char *label, const char *sheet_text)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	css_computed_style *st;
	lwc_string *url = NULL;
	const css_gradient *g = NULL;
	uint32_t idx;
	uint8_t t;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) {
		printf("%-28s CREATE FAILED\n", label);
		return;
	}
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	css_stylesheet_data_done(sheet);
	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(1253);
	media.height = INTTOFIX(743);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = media.width;
	unit_ctx.viewport_height = media.height;
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) {
		printf("%-28s SELECT FAILED\n", label);
		return;
	}
	st = res->styles[CSS_PSEUDO_ELEMENT_NONE];

	t = css_computed_background_image(st, &url);
	idx = css_computed_background_gradient(st);

	printf("%-28s img-type=%d gradient=%u", label, t, idx);
	if (idx != 0 && css_gradient_get(idx, &g) == CSS_OK) {
		unsigned i;
		printf(" kind=%d side=%s stops=%u [",
			g->kind, sidename(g->side), g->n_stops);
		for (i = 0; i < g->n_stops; i++)
			printf("%s%08x@%d", i ? " " : "",
				(unsigned) g->stops[i].color,
				g->stops[i].has_position ?
					FIXTOINT(g->stops[i].position) : -1);
		printf("]");
	}
	printf("\n");

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

/* The @property block Tailwind v4 emits, verbatim in shape. */
#define PROPS \
	"@property --tw-gradient-position{syntax:\"*\";inherits:false}" \
	"@property --tw-gradient-from{syntax:\"<color>\";inherits:false;initial-value:#0000}" \
	"@property --tw-gradient-via{syntax:\"<color>\";inherits:false;initial-value:#0000}" \
	"@property --tw-gradient-to{syntax:\"<color>\";inherits:false;initial-value:#0000}" \
	"@property --tw-gradient-stops{syntax:\"*\";inherits:false}" \
	"@property --tw-gradient-via-stops{syntax:\"*\";inherits:false}" \
	"@property --tw-gradient-from-position{syntax:\"<length-percentage>\";inherits:false;initial-value:0}" \
	"@property --tw-gradient-via-position{syntax:\"<length-percentage>\";inherits:false;initial-value:50%}" \
	"@property --tw-gradient-to-position{syntax:\"<length-percentage>\";inherits:false;initial-value:100%}"

#define STOPS \
	"--tw-gradient-stops:var(--tw-gradient-via-stops," \
	"var(--tw-gradient-position)," \
	"var(--tw-gradient-from) var(--tw-gradient-from-position)," \
	"var(--tw-gradient-to) var(--tw-gradient-to-position))"

/* What nscss_rewrite_at_property() actually hands libcss: the @property
 * initial values pasted in as var() fallbacks. */
#define STOPS_RW \
	"--tw-gradient-stops:var(--tw-gradient-via-stops," \
	"var(--tw-gradient-position)," \
	"var(--tw-gradient-from,#0000) var(--tw-gradient-from-position,0)," \
	"var(--tw-gradient-to,#0000) var(--tw-gradient-to-position,100%))"

int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	/* Baseline: plain literal gradient. */
	run("literal to-left",
		".x{background-image:linear-gradient(to left,#001a72,#0055b8)}");

	/* Interpolation hint, which @supports should have kept off the page,
	 * but which shows up if the test wrongly passes. */
	run("literal to-left in oklab",
		".x{background-image:linear-gradient(to left in oklab,#001a72,#0055b8)}");

	/* One var() indirection for the whole stop list. */
	run("var stops (simple)",
		".x{--s:to left,#001a72,#0055b8;"
		"background-image:linear-gradient(var(--s))}");

	/* Narrowing the chain, one indirection at a time. */
	run("stops via 2 vars",
		".x{--pos:to left;--from:#001a72;--to:#0055b8;"
		"--s:var(--pos),var(--from),var(--to);"
		"background-image:linear-gradient(var(--s))}");
	run("stops via unset fallback",
		".x{--pos:to left;--from:#001a72;--to:#0055b8;"
		"--s:var(--via,var(--pos),var(--from),var(--to));"
		"background-image:linear-gradient(var(--s))}");
	run("registered * fallback",
		"@property --via{syntax:\"*\";inherits:false}"
		".x{--pos:to left;--from:#001a72;--to:#0055b8;"
		"--s:var(--via,var(--pos),var(--from),var(--to));"
		"background-image:linear-gradient(var(--s))}");
	run("registered lp initial",
		"@property --fp{syntax:\"<length-percentage>\";inherits:false;initial-value:0}"
		".x{--pos:to left;--from:#001a72;--to:#0055b8;"
		"--s:var(--pos),var(--from) var(--fp),var(--to);"
		"background-image:linear-gradient(var(--s))}");
	run("root var indirection",
		":root{--c1:#001a72}"
		".x{--pos:to left;--from:var(--c1);--to:#0055b8;"
		"--s:var(--pos),var(--from),var(--to);"
		"background-image:linear-gradient(var(--s))}");

	/* The real tailwind chain. */
	run("tailwind chain",
		PROPS
		":root{--color-blue-850:#001a72;--color-blue-700:#0055b8}"
		".x{--tw-gradient-position:to left}"
		".x{--tw-gradient-from:var(--color-blue-850);" STOPS "}"
		".x{--tw-gradient-to:var(--color-blue-700);" STOPS "}"
		".x{background-image:linear-gradient(var(--tw-gradient-stops))}");

	/* Same, with the oklab spelling @supports would add. */
	run("tailwind chain (oklab)",
		PROPS
		":root{--color-blue-850:#001a72;--color-blue-700:#0055b8}"
		".x{--tw-gradient-position:to left in oklab}"
		".x{--tw-gradient-from:var(--color-blue-850);" STOPS "}"
		".x{--tw-gradient-to:var(--color-blue-700);" STOPS "}"
		".x{background-image:linear-gradient(var(--tw-gradient-stops))}");

	/* The chain as the rewrite pipeline hands it over. */
	run("rewritten chain",
		":root{--color-blue-850:#001a72;--color-blue-700:#0055b8}"
		".x{--tw-gradient-position:to left}"
		".x{--tw-gradient-from:var(--color-blue-850);" STOPS_RW "}"
		".x{--tw-gradient-to:var(--color-blue-700);" STOPS_RW "}"
		".x{background-image:linear-gradient(var(--tw-gradient-stops))}");
	run("rewritten chain (oklab)",
		":root{--color-blue-850:#001a72;--color-blue-700:#0055b8}"
		".x{--tw-gradient-position:to left}"
		".x{--tw-gradient-position:to left in oklab}"
		".x{--tw-gradient-from:var(--color-blue-850);" STOPS_RW "}"
		".x{--tw-gradient-to:var(--color-blue-700);" STOPS_RW "}"
		".x{background-image:linear-gradient(var(--tw-gradient-stops))}");

	/* Does @supports get the oklab question right? */
	run("supports-gated",
		PROPS
		":root{--color-blue-850:#001a72;--color-blue-700:#0055b8}"
		".x{--tw-gradient-position:to left}"
		"@supports (background-image:linear-gradient(in lab,red,red)){"
		".x{--tw-gradient-position:to left in oklab}}"
		".x{--tw-gradient-from:var(--color-blue-850);" STOPS "}"
		".x{--tw-gradient-to:var(--color-blue-700);" STOPS "}"
		".x{background-image:linear-gradient(var(--tw-gradient-stops))}");

	return 0;
}
