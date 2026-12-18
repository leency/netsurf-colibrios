/* Host harness: does `:not(:defined)` -- the no-JS fallback styling that design
 * systems ship for their custom elements (redhat.com's footer) -- reach the
 * element?  libcss dropped the whole rule because `defined` was not a pseudo it
 * knew; see pseudoNeverMatches() in libcss/src/parse/language.c.
 *
 * Build & run (see build-deftest.sh, needs obj-csstest from build-csstest.sh):
 *   ./build-csstest.sh && ./build-deftest.sh && ./deftest.exe
 *   ./deftest.exe "<sheet>"   -- dump every selector detail at each step
 */
#include "cssselect_harness.h"

static int fails;
static int g_probe;	/* check the parsed selectors between pipeline steps */
static int g_verbose;	/* ...and print them all, not just the broken ones */

/* Walk every selector detail of every rule in \a sheet and report any that has
 * lost its negate flag -- `:not(:defined)` reading back as a plain `:defined`.
 * \a when names the pipeline step, so a corruption can be pinned to one. */
static int probe(css_stylesheet *sheet, const char *when)
{
	css_rule *r;
	int lost = 0;

	for (r = sheet->rule_list; r != NULL; r = r->next) {
		uint32_t i;

		if (r->type != CSS_RULE_SELECTOR)
			continue;
		for (i = 0; i < r->items; i++) {
			css_selector *sel =
				((css_rule_selector *) r)->selectors[i];

			for (; sel != NULL; sel = sel->combinator) {
				css_selector_detail *d = &sel->data;

				for (;;) {
					size_t n = lwc_string_length(
							d->qname.name);
					const char *nm = lwc_string_data(
							d->qname.name);
					int never =
						(n == 7 && memcmp(nm,
							"defined", 7) == 0) ||
						(n == 4 && memcmp(nm,
							"host", 4) == 0);

					if (g_verbose)
						fprintf(stderr, "[%s sel=%p "
							"d=%p type=%u neg=%u "
							"%.*s]\n",
							when, (void *) sel,
							(void *) d,
							(unsigned) d->type,
							(unsigned) d->negate,
							(int) n, nm);
					if (never && d->negate == 0) {
						lost++;
						fprintf(stderr, "[%s LOST "
							"negate on %.*s "
							"sel=%p d=%p "
							"type=%u]\n",
							when, (int) n, nm,
							(void *) sel,
							(void *) d,
							(unsigned) d->type);
					}
					if (!d->next)
						break;
					d++;
				}
			}
		}
	}
	return lost;
}

/* Select for a <rh-footer class="x"> and report computed `display`. */
static uint8_t selected_display(const char *sheet_text)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	uint8_t out;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return 0xfe;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	if (css_stylesheet_data_done(sheet) != CSS_OK)
		return 0xfd;

	if (g_probe)
		probe(sheet, "after-parse ");

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return 0xfc;
	if (g_probe)
		probe(sheet, "after-ctx   ");

	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);
	if (g_probe)
		probe(sheet, "after-append");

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

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return 0xfb;

	out = css_computed_display_static(res->styles[CSS_PSEUDO_ELEMENT_NONE]);

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
	return out;
}

/* Same, reading back the computed `color` instead. */
static css_color selected_color(const char *sheet_text)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	css_color out = 0;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return 1;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	if (css_stylesheet_data_done(sheet) != CSS_OK)
		return 2;
	if (css_select_ctx_create(&ctx) != CSS_OK)
		return 3;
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

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return 4;

	css_computed_color(res->styles[CSS_PSEUDO_ELEMENT_NONE], &out);

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
	return out;
}

static void chk(const char *sheet, uint8_t want)
{
	uint8_t got = selected_display(sheet);

	printf("%-52s -> display=%u%s\n", sheet, got,
		got == want ? "" : "   <-- FAIL");
	if (got != want) {
		printf("%-52s    want %u\n", "", want);
		fails++;
	}
}

int main(int argc, char **argv)
{
	static const char *stable[] = {
		"rh-footer{display:grid}z i{display:block}",
		"rh-footer:not(.q){display:grid}z i{display:block}",
		"rh-footer:not(:host){display:grid}z i{display:block}",
		"rh-footer:not(:defined){display:grid}z i{display:block}",
		"rh-footer:not(:defined){display:grid}",
		"rh-footer:not(:host){display:grid}",
		NULL
	};
	int c, k;

	lwc_intern_string("rh-footer", 9, &s_div);
	lwc_intern_string("x", 1, &s_x);

	if (argc > 1) {
		g_probe = 1;
		g_verbose = 1;
		for (k = 1; k < argc; k++)
			printf("%s -> display=%u\n", argv[k],
				selected_display(argv[k]));
		return 0;
	}

	/* baseline: the engine can style this element at all */
	chk("rh-footer{display:grid}", CSS_DISPLAY_GRID);

	/* a custom element never upgrades here, so :not(:defined) holds and
	 * :defined does not */
	chk("rh-footer:not(:defined){display:grid}", CSS_DISPLAY_GRID);
	chk("rh-footer:defined{display:grid}", CSS_DISPLAY_INLINE);

	/* the real shape: the flattener has already hoisted the nested body
	 * out from behind the :not(:defined) guard */
	chk("rh-footer:not(:defined){display:grid}"
	    "rh-footer:not(:defined) > *{display:block}",
		CSS_DISPLAY_GRID);

	{	/* light-dark(): does a var() that resolves to it survive? */
		static const char *cs[] = {
			"rh-footer{color:#00ff00}",
			"rh-footer{color:light-dark(#112233,#445566)}",
			"rh-footer{--c:#00ff00;color:var(--c)}",
			"rh-footer{--c:light-dark(#112233,#445566);"
				"color:var(--c)}",
			NULL
		};
		int j;

		for (j = 0; cs[j] != NULL; j++)
			printf("%-56s color=%08x\n", cs[j],
				(unsigned) selected_color(cs[j]));
	}

	/* an unrelated unknown pseudo still kills the rule (unchanged) */
	chk("rh-footer:not(:bogus){display:grid}", CSS_DISPLAY_INLINE);

	/* Stability: the same sheet must be answered the same way every time.
	 * A negated never-matching pseudo used to flake about one run in
	 * three -- the detail lost its negate flag between parse and match. */
	g_probe = 1;
	for (c = 0; stable[c] != NULL; c++) {
		int bad = 0;

		for (k = 0; k < 200; k++)
			if (selected_display(stable[c]) != CSS_DISPLAY_GRID)
				bad++;
		printf("%-56s %3d/200 wrong\n", stable[c], bad);
		if (bad != 0)
			fails++;
	}

	printf("\n%s (%d failures)\n", fails ? "FAILED" : "ok", fails);
	return fails != 0;
}
