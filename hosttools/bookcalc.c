/* Host harness: booking.com's 12-column grid width.
 *
 *   .afd3558156{--bui_grid_number_of_gaps:calc(var(--bui_grid_column_size) - 1);
 *               --bui_grid_column_gap_width:var(--bui_stack_gap);
 *               --bui_grid_column_width:calc(100% / var(--bui_grid_column_size)
 *                   - (var(--bui_grid_column_gap_width)
 *                      * var(--bui_grid_number_of_gaps)
 *                      / var(--bui_grid_column_size)));
 *               width:var(--bui_grid_column_width)}
 *   .ccd5b150e3{--bui_grid_column_size:calc(var(--bui_grid_columns) / 12)}
 *   .f7aa4721a5{--bui_grid_columns:12}
 *
 * The guest laid the column out 1000px wide inside a 997px flex container,
 * which is the page's horizontal scrollbar.  Print what `width` computes to
 * and what it resolves to against a 997px basis.
 */
#include "cssselect_harness.h"

#include <libcss/unit.h>

static void show(const char *label, const char *sheet_text, int basis)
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
		printf("%-34s STYLESHEET FAIL\n", label);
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
		printf("%-34s SELECT FAIL\n", label);
		return;
	}

	type = css_computed_width(res->styles[CSS_PSEUDO_ELEMENT_NONE],
			&value, &unit);

	printf("%-34s type=%u unit=%u raw=%d", label,
			(unsigned) type, (unsigned) unit, (int) value);

	if (unit == CSS_UNIT_CALC) {
		css_fixed px = 0, pct = 0, resolved = 0;

		if (css_unit_calc_parts(value, &px, &pct) == CSS_OK)
			printf(" parts(px=%.3f pct=%.3f)",
					FIXTOFLT(px), FIXTOFLT(pct));
		else
			printf(" parts=INVALID");

		if (css_unit_calc_resolve(value, INTTOFIX(basis),
				&resolved) == CSS_OK)
			printf(" resolve(%d)=%d", basis, FIXTOINT(resolved));
		else
			printf(" resolve=INVALID");
	} else if (unit == CSS_UNIT_PCT) {
		printf(" pct -> %d", FIXTOINT(FDIV(value * basis, F_100)));
	} else {
		printf(" len -> %d", FIXTOINT(css_unit_len2device_px(
				res->styles[CSS_PSEUDO_ELEMENT_NONE],
				&unit_ctx, value, unit)));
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

	/* Step by step, so a failure says which piece broke. */
	show("width:100%", ".x{width:100%}", 997);
	show("calc(100% / 1)", ".x{width:calc(100% / 1)}", 997);
	show("calc(100% / 1 - 0px)", ".x{width:calc(100% / 1 - 0px)}", 997);
	show("var: size=1 direct",
			".x{--size:1;width:calc(100% / var(--size))}", 997);
	show("var: size=calc(12/12)",
			".x{--cols:12;--size:calc(var(--cols) / 12);"
			"width:calc(100% / var(--size))}", 997);
	show("gap term only",
			".x{--cols:12;--size:calc(var(--cols) / 12);"
			"--gaps:calc(var(--size) - 1);--gapw:8px;"
			"width:calc(var(--gapw) * var(--gaps) / var(--size))}",
			997);
	show("booking, whole thing",
			".x{--bui_grid_columns:12}"
			".x{--bui_grid_column_size:calc(var(--bui_grid_columns) / 12)}"
			".x{--bui_stack_gap:8px;"
			"--bui_grid_number_of_gaps:calc(var(--bui_grid_column_size) - 1);"
			"--bui_grid_column_gap_width:var(--bui_stack_gap);"
			"--bui_grid_column_width:calc(100% / var(--bui_grid_column_size)"
			" - (var(--bui_grid_column_gap_width)"
			" * var(--bui_grid_number_of_gaps)"
			" / var(--bui_grid_column_size)));"
			"width:var(--bui_grid_column_width)}", 997);

	/* Where exactly does the extra 0.39% come from? */
	show("calc(100% / calc(12/12))",
			".x{width:calc(100% / calc(12 / 12))}", 997);
	show("--size:calc(12/12) literal",
			".x{--size:calc(12 / 12);width:calc(100% / var(--size))}", 997);
	show("--size:1.0 literal",
			".x{--size:1.0;width:calc(100% / var(--size))}", 997);
	show("probe --size as px",
			".x{--cols:12;--size:calc(var(--cols) / 12);"
			"width:calc(1000px * var(--size))}", 997);
	show("probe --cols as px",
			".x{--cols:12;width:calc(100px * var(--cols))}", 997);
	show("calc(100% / 12 * 12)",
			".x{width:calc(100% / 12 * 12)}", 997);
	show("calc(100% / 3)", ".x{width:calc(100% / 3)}", 997);
	show("calc(100% / 6 )", ".x{width:calc(100% / 6)}", 997);

	return 0;
}
