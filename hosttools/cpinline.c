/* Host harness: does a custom property survive the INLINE style?
 *
 * `getComputedStyle(el).getPropertyValue("--x")` answers from the cascade
 * (css_computed_custom_property). It works for a property declared in a
 * stylesheet and comes back empty for one the script has just written with
 * `el.style.setProperty("--x", ...)`, which is how a design system checks its
 * own theme. The port writes that into the element's style attribute and
 * re-runs the cascade -- so either the attribute never reaches libcss, or
 * libcss drops custom properties out of an inline style.
 *
 * This settles which, without booting ColibriOS: select once with the same
 * two inputs the browser hands css_select_style(), and read both properties
 * back.
 *
 * Build & run:  ./build-cpinline.sh && ./cpinline.exe
 */
#include "cshandler.inc"

static int fails;

/* Select for <div class="x"> with `sheet_text` as the author sheet and
 * `inline_text` as the element's style attribute, and print what
 * css_computed_custom_property() reports for `name`. */
static char *selected_custom(const char *sheet_text, const char *inline_text,
		const char *name)
{
	css_stylesheet_params params;
	css_stylesheet *sheet, *inline_sheet = NULL;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	lwc_string *iname = NULL;
	char *value = NULL;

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

	/* The style attribute, created exactly as nscss_create_inline_style()
	 * does: same params, plus inline_style. */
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

	if (lwc_intern_string(name, strlen(name), &iname) != lwc_error_ok)
		return NULL;

	if (css_computed_custom_property(res->styles[CSS_PSEUDO_ELEMENT_NONE],
			iname, &value) != CSS_OK)
		value = NULL;

	lwc_string_unref(iname);

	return value;
}

static void chk(const char *what, const char *sheet, const char *inl,
		const char *name, const char *want)
{
	char *got = selected_custom(sheet, inl, name);
	int ok = (got != NULL) && strcmp(got, want) == 0;

	printf("%-34s %s  got [%s] want [%s]\n", what,
		ok ? "ok  " : "FAIL", got ? got : "(null)", want);
	if (!ok)
		fails++;
	free(got);
}

int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	/* The control: a custom property from the author sheet. This one is
	 * known to work in the browser. */
	chk("--y from the sheet", ".x{--y:7px}", NULL, "--y", "7px");

	/* The case under test: the same property in the style attribute. */
	chk("--y from the style attribute", "", "--y:7px", "--y", "7px");

	/* And with the sheet present too, since that is the real situation:
	 * an inline write on an element the sheet also matches. */
	chk("style attribute beats the sheet", ".x{--y:7px}", "--y:9px",
			"--y", "9px");

	/* A normal property in the same inline style, as a control for the
	 * inline path itself: if this fails, custom properties are not the
	 * problem, the style attribute is. */
	{
		char *v = selected_custom(".x{--y:7px}", "color:red;--z:3px",
				"--z");

		printf("%-34s %s  got [%s] want [3px]\n",
			"--z beside a normal decl",
			(v && strcmp(v, "3px") == 0) ? "ok  " : "FAIL",
			v ? v : "(null)");
		if (!(v && strcmp(v, "3px") == 0))
			fails++;
		free(v);
	}

	printf("%s\n", fails ? "FAILURES" : "all pass");
	return fails != 0;
}
