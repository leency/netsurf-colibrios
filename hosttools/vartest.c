/* Host harness: which PROPERTIES accept a var() substitution.
 *
 * microsoft.com's hero slider positions the carousel's indicator strip with
 *
 *   .carousel__indicators-container {
 *     position: var(--ds-carousel-indicators-container-position, static);
 *     bottom:   var(--ds-carousel-indicators-container-bottom, auto);
 *     ...
 *   }
 *
 * and sets the vars to absolute/0 on the hero's :host. On the device the
 * strip came out position:static while align-items/z-index vars from the
 * SAME block applied -- so the question is per-property, and this asks it
 * of exactly the ones that failed, next to controls that worked.
 *
 * Build & run (needs obj-csstest from build-csstest.sh):
 *   ./build-csstest.sh && ./build-vartest.sh && ./vartest.exe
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

int main(void)
{
	css_select_results *r;
	const css_computed_style *st;
	css_fixed v;
	css_unit u;
	uint8_t t;

	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	/* One element, every var on itself: inheritance is envtest's job. */
	r = select_div(
		"div { --p: absolute; --b0: 0px; --zi: 7; --ai: center;"
		" --disp: flex; }\n"
		"div { position: var(--p); bottom: var(--b0);"
		" z-index: var(--zi); align-items: var(--ai);"
		" display: var(--disp); }\n");
	if (r == NULL) {
		printf("selection failed outright\n");
		return 1;
	}
	st = r->styles[CSS_PSEUDO_ELEMENT_NONE];

	chk("position: var(--p) with --p:absolute",
		css_computed_position(st) == CSS_POSITION_ABSOLUTE);
	t = css_computed_bottom(st, &v, &u);
	chk("bottom: var(--b0) with --b0:0px",
		t == CSS_BOTTOM_SET && FIXTOINT(v) == 0);
	{
		int32_t z = 0;
		t = css_computed_z_index(st, &z);
		/* z-index is a raw int32 in the computed style, not a
		 * css_fixed -- see css__cascade_z_index(). */
		chk("z-index: var(--zi) with --zi:7 (control)",
			t == CSS_Z_INDEX_SET && z == 7);
	}
	chk("align-items: var(--ai) with --ai:center (control)",
		css_computed_align_items(st) == CSS_ALIGN_ITEMS_CENTER);
	chk("display: var(--disp) with --disp:flex (control)",
		css_computed_display(st, false) == CSS_DISPLAY_FLEX);

	/* Piggy-back: the freshly computed `scrollbar-width` (stored in the
	 * spare bits of word 17) both directly and through a var. */
	{
		css_select_results *sr = select_div(
			"div { --sw: none; }
"
			"div { scrollbar-width: var(--sw, auto); }
");
		css_select_results *sr2 = select_div(
			"div { scrollbar-width: thin; }
");

		chk("scrollbar-width: var(--sw) with --sw:none",
			css_computed_scrollbar_width(
				sr->styles[CSS_PSEUDO_ELEMENT_NONE]) ==
				CSS_SCROLLBAR_WIDTH_NONE);
		chk("scrollbar-width: thin, direct",
			css_computed_scrollbar_width(
				sr2->styles[CSS_PSEUDO_ELEMENT_NONE]) ==
				CSS_SCROLLBAR_WIDTH_THIN);
		chk("scrollbar-width initial is auto",
			css_computed_scrollbar_width(st) ==
				CSS_SCROLLBAR_WIDTH_AUTO);
	}

	/* Dependency cycles (css-variables-1 3): a custom property that
	 * references itself -- even through its own fallback -- is
	 * guaranteed-invalid, and the fallback does NOT rescue it. The
	 * "re-declare with a default" idiom microsoft.com's store-icon uses
	 * (`--x: var(--x, absolute)`) must NOT produce `absolute`; Chrome
	 * computes the guaranteed-invalid value and `position: var(--x)`
	 * falls to `static`. A var() referencing the cycle from OUTSIDE
	 * still uses its own fallback. */
	{
		css_select_results *c1 = select_div(
			"div { --p: var(--p, absolute); }
"
			"div { position: var(--p); }
");
		css_select_results *c2 = select_div(
			"div { --x: var(--x, 1px); }
"
			"div { width: var(--x, 55px); }
");
		css_select_results *c3 = select_div(
			"div { --a: var(--b); --b: var(--a); }
"
			"div { position: var(--a); margin-top: var(--b, 7px); }
");

		chk("self-reference: position stays static",
			css_computed_position(
				c1->styles[CSS_PSEUDO_ELEMENT_NONE]) ==
				CSS_POSITION_STATIC);
		t = css_computed_width(c2->styles[CSS_PSEUDO_ELEMENT_NONE],
				&v, &u);
		chk("outside var() of a cyclic prop uses ITS fallback",
			t == CSS_WIDTH_SET && FIXTOINT(v) == 55);
		chk("mutual cycle: position stays static",
			css_computed_position(
				c3->styles[CSS_PSEUDO_ELEMENT_NONE]) ==
				CSS_POSITION_STATIC);
		t = css_computed_margin_top(c3->styles[CSS_PSEUDO_ELEMENT_NONE],
				&v, &u);
		chk("mutual cycle: outside fallback still works",
			t == CSS_MARGIN_SET && FIXTOINT(v) == 7);
	}

	/* Now the page's real shape: the vars are declared on an ANCESTOR and
	 * inherit into the element that consumes them. */
	{
		css_select_results *pr = select_div(
			"div { --p: absolute; --b0: 0px; --ai: center; }
");
		css_select_results *cr;
		css_stylesheet_params params;
		css_stylesheet *sheet;
		css_select_ctx *ctx;
		css_media media;
		css_unit_ctx unit_ctx;
		const char *child_sheet =
			"div { position: var(--p); bottom: var(--b0);"
			" align-items: var(--ai); }
";

		memset(&params, 0, sizeof(params));
		params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
		params.level = CSS_LEVEL_DEFAULT;
		params.url = "http://test/";
		params.resolve = resolve_url;
		css_stylesheet_create(&params, &sheet);
		css_stylesheet_append_data(sheet,
			(const uint8_t *) child_sheet, strlen(child_sheet));
		css_stylesheet_data_done(sheet);
		css_select_ctx_create(&ctx);
		css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR,
			NULL);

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

		g_parent_style = pr->styles[CSS_PSEUDO_ELEMENT_NONE];
		g_has_parent = true;
		cr = NULL;
		css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &cr);
		st = cr->styles[CSS_PSEUDO_ELEMENT_NONE];

		chk("inherited env: position var",
			css_computed_position(st) == CSS_POSITION_ABSOLUTE);
		t = css_computed_bottom(st, &v, &u);
		chk("inherited env: bottom var",
			t == CSS_BOTTOM_SET && FIXTOINT(v) == 0);
		chk("inherited env: align-items var (control)",
			css_computed_align_items(st) ==
				CSS_ALIGN_ITEMS_CENTER);
	}

	printf("\n%s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL",
		fails, fails == 1 ? "" : "s");
	return fails != 0;
}
