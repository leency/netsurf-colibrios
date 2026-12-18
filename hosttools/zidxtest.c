/* Host harness: does `z-index: calc(...)` survive the parser?
 *
 * tv.apple.com gives every button's scrim
 *   .theme-primary:before{position:absolute;inset:0;
 *     background-color:var(--systemPrimary-onDark);
 *     z-index:calc(var(--z-default) - 2)}   (--z-default: 1, so -1)
 * and the generated z-index parser took only IDENT or NUMBER, so the
 * declaration was dropped and the scrim kept `z-index: auto`. An auto
 * absolutely positioned child paints after its parent's in-flow content
 * rather than behind it, so the white .92 scrim covered "Accept Free Trial".
 *
 * Build & run:
 *   ./build-zidxtest.sh && ./zidxtest.exe
 */
#include "cssselect_harness.h"

static int fails;

static void show(const char *label, const char *sheet_text, int expect_type,
		int expect_index)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	int32_t index = 0;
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
		printf("%-34s SELECT FAIL\n", label);
		fails++;
		return;
	}

	type = css_computed_z_index(res->styles[CSS_PSEUDO_ELEMENT_NONE],
			&index);

	printf("%-34s type=%u index=%d", label, (unsigned) type, (int) index);

	if (type != (uint8_t) expect_type ||
			(expect_type == CSS_Z_INDEX_SET && index != expect_index)) {
		printf("   expect type=%d index=%d  FAIL",
				expect_type, expect_index);
		fails++;
	} else {
		printf("   ok");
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

	/* The shapes that always worked, so a failure names its step. */
	show("auto", ".x{z-index:auto}", CSS_Z_INDEX_AUTO, 0);
	show("3", ".x{z-index:3}", CSS_Z_INDEX_SET, 3);
	show("-1", ".x{z-index:-1}", CSS_Z_INDEX_SET, -1);

	/* calc(), plain and through the custom property tv.apple.com uses. */
	show("calc(1 - 2)", ".x{z-index:calc(1 - 2)}", CSS_Z_INDEX_SET, -1);
	show("calc(2*3)", ".x{z-index:calc(2*3)}", CSS_Z_INDEX_SET, 6);
	show("apple scrim",
			":root{--z-default:1}"
			".x{--z-default:1;z-index:calc(var(--z-default) - 2)}",
			CSS_Z_INDEX_SET, -1);

	/* Still invalid: a calc() that resolves with a unit. */
	show("calc(1px + 1px)", ".x{z-index:calc(1px + 1px)}",
			CSS_Z_INDEX_AUTO, 0);

	printf("\n%s (%d failures)\n", fails ? "FAILED" : "all ok", fails);
	return fails ? 1 : 0;
}
