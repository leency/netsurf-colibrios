/* Host harness: what does a `calc()` padding built out of var()s compute to,
 * and what does layout get when it resolves it against a containing block?
 *
 * abcnews.com's page gutter is
 *   --band-width: 100%;
 *   --band-content-width: 704px;
 *   --band-paddingX: calc((var(--band-width) - var(--band-content-width))/2);
 *   padding: 2.5rem var(--band-paddingX);
 * and the port rendered every band flush to the left edge with no gutter at
 * all, so the used padding came out 0 while the box-sizing path (which reads
 * the same value through css_unit_calc_parts()) clearly saw the real one.
 *
 * Prints the computed value/unit, the interned (px, pct) pair, and the
 * resolution against a 997px basis -- the two numbers layout actually uses.
 *
 * Build & run:
 *   ./build-calcpadtest.sh && ./calcpadtest.exe
 */
#include "cssselect_harness.h"

#include <libcss/unit.h>

static int fails;

static void show(const char *label, const char *sheet_text, int basis,
		int expect_px)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type;
	int got = -999999;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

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

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) {
		printf("%-28s STYLESHEET FAIL\n", label);
		fails++;
		return;
	}
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	css_stylesheet_data_done(sheet);

	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	g_has_parent = false;
	g_parent_style = NULL;

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) {
		printf("%-28s SELECT FAIL\n", label);
		fails++;
		return;
	}

	type = css_computed_padding_left(res->styles[CSS_PSEUDO_ELEMENT_NONE],
			&value, &unit);

	printf("%-28s type=%u unit=%u raw=%d", label,
			(unsigned) type, (unsigned) unit, (int) value);

	if (unit == CSS_UNIT_CALC) {
		css_fixed px = 0, pct = 0, resolved = 0;

		if (css_unit_calc_parts(value, &px, &pct) == CSS_OK) {
			printf(" parts(px=%.2f pct=%.2f)",
					FIXTOFLT(px), FIXTOFLT(pct));
		} else {
			printf(" parts=INVALID");
		}

		if (css_unit_calc_resolve(value, INTTOFIX(basis),
				&resolved) == CSS_OK) {
			got = FIXTOINT(resolved);
			printf(" resolve(%d)=%d", basis, got);
		} else {
			printf(" resolve=INVALID");
		}
	} else if (unit == CSS_UNIT_PCT) {
		got = FIXTOINT(FDIV(value * basis, F_100));
		printf(" pct -> %d", got);
	} else {
		got = FIXTOINT(css_unit_len2device_px(
				res->styles[CSS_PSEUDO_ELEMENT_NONE],
				&unit_ctx, value, unit));
		printf(" len -> %d", got);
	}

	if (expect_px != -999999) {
		bool ok = (got == expect_px);
		printf("   expect %d  %s", expect_px, ok ? "ok" : "FAIL");
		if (!ok)
			fails++;
	}
	printf("\n");

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	/* Plain shapes first, so a failure says which step broke. */
	show("padding:50%", ".x{padding-left:50%}", 997, 498);
	show("calc(50%)", ".x{padding-left:calc(50%)}", 997, 498);
	show("calc(100% - 704px)",
			".x{padding-left:calc(100% - 704px)}", 997, 293);
	show("calc((100% - 704px)/2)",
			".x{padding-left:calc((100% - 704px)/2)}", 997, 146);

	/* The same expression assembled out of custom properties. */
	show("var chain, direct",
			".x{--w:100%;--c:704px;"
			"--p:calc((var(--w) - var(--c))/2);"
			"padding-left:var(--p)}", 997, 146);

	/* abcnews' actual shape: the shorthand, and the definitions spread
	 * over several rules the way the minified sheet has them. */
	show("var chain, shorthand",
			".x{--band-width:100%}"
			".x{--band-content-width:704px}"
			".x{--band-paddingX:calc((var(--band-width) - "
			"var(--band-content-width))/2)}"
			".x{padding:2.5rem var(--band-paddingX)}", 997, 146);

	printf("\n%s (%d failures)\n", fails ? "FAILED" : "all ok", fails);
	return fails ? 1 : 0;
}
