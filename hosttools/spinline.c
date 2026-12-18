/* Host harness: do declarations AFTER `width: calc(100% - 0px)` survive an
 * INLINE style attribute?
 *
 * weather.com's Sourcepoint consent modal sets, via element.style, the row
 * style `... width: calc(100% - 0px); height: auto; justify-content: center;
 * align-items: flex-start;`. On the device the row selects as
 * justify-content:flex-start / align-items:stretch -- the initial values --
 * so the column stretches to the shrunk scroll row and centering pushes the
 * "Our Cookies. Your Choice." heading above the reachable scroll area.
 *
 * This asks the same css_select_style() call the browser makes, with the
 * attribute text as the inline sheet, whether the declarations after the calc
 * are alive.
 *
 * Build & run:  ./build-spinline.sh && ./spinline.exe
 */
#include "cshandler.inc"

static int fails;

static const css_computed_style *select_inline(const char *inline_text,
		css_select_results **res_out)
{
	css_stylesheet_params params;
	css_stylesheet *sheet, *inline_sheet = NULL;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return NULL;
	css_stylesheet_append_data(sheet, (const uint8_t *) "", 0);
	if (css_stylesheet_data_done(sheet) != CSS_OK)
		return NULL;

	if (inline_text != NULL) {
		params.inline_style = true;
		if (css_stylesheet_create(&params, &inline_sheet) != CSS_OK)
			return NULL;
		css_stylesheet_append_data(inline_sheet,
				(const uint8_t *) inline_text,
				strlen(inline_text));
		if (css_stylesheet_data_done(inline_sheet) != CSS_OK) {
			printf("  (inline style failed to parse)\n");
			return NULL;
		}
	}

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return NULL;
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

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, inline_sheet,
			&handler, NULL, &res) != CSS_OK)
		return NULL;

	*res_out = res;
	return res->styles[CSS_PSEUDO_ELEMENT_NONE];
}

static void chk(const char *what, const char *inl,
		uint8_t want_jc, uint8_t want_ai)
{
	css_select_results *res = NULL;
	const css_computed_style *st = select_inline(inl, &res);
	uint8_t jc, ai;
	int ok;

	if (st == NULL) {
		printf("%-44s FAIL (no style)\n", what);
		fails++;
		return;
	}

	jc = css_computed_justify_content(st);
	ai = css_computed_align_items(st);
	ok = (jc == want_jc) && (ai == want_ai);

	printf("%-44s %s  justify-content=%u want %u  align-items=%u want %u\n",
			what, ok ? "ok  " : "FAIL",
			jc, want_jc, ai, want_ai);
	if (!ok)
		fails++;
}

int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	/* Control: no calc in the block. */
	chk("no calc",
		"height: auto; justify-content: center; align-items: flex-start;",
		CSS_JUSTIFY_CONTENT_CENTER, CSS_ALIGN_ITEMS_FLEX_START);

	/* The suspect: the row's exact attribute text. */
	chk("after width: calc(100% - 0px)",
		"padding: 0px; margin: 0px; border-width: 0px; "
		"border-color: rgb(0, 0, 0); border-radius: 0px; "
		"border-style: solid; width: calc(100% - 0px); height: auto; "
		"justify-content: center; align-items: flex-start;",
		CSS_JUSTIFY_CONTENT_CENTER, CSS_ALIGN_ITEMS_FLEX_START);

	/* Minimal pair. */
	chk("width: calc(100% - 0px) alone before",
		"width: calc(100% - 0px); justify-content: center; "
		"align-items: flex-start;",
		CSS_JUSTIFY_CONTENT_CENTER, CSS_ALIGN_ITEMS_FLEX_START);

	printf("%s\n", fails ? "FAILURES" : "all pass");
	return fails != 0;
}
