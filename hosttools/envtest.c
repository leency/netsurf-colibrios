/* Host harness: custom-property environments across a parent chain.
 *
 * Exists for the finalise fast path added 2026-08-07: an element whose every
 * custom-property declaration restates the blob it would inherit anyway (a
 * `*{--x:...}` reset, brave.com-style) must share the parent's interned
 * environment instead of building its own -- and an element that genuinely
 * overrides a property must NOT take that shortcut.
 *
 * Three checks on one sheet:
 *   root      `:root{--a}` + `*{--b}`     -> width 11px, margin-top 22px
 *   child     same `*{--b}` blob, no-op   -> inherits, same values
 *   grandchild? no -- instead `* *{--a}`  -> matches the child only, so the
 *              child overrides --a        -> width 33px, margin-top 22px
 * The middle case exercises the ref-parent path, the last the build path.
 *
 *   ./build-envtest.sh && ./envtest.exe
 */
#include "cssselect_harness.h"

static int fails;

static void chk_dim(const char *what, uint8_t type, css_fixed value,
		css_unit unit, int want_px)
{
	int ok = type != 0 &&
			unit == CSS_UNIT_PX && value == INTTOFIX(want_px);

	printf("%-28s %s (got type=%u %d.%02upx)\n", what,
			ok ? "PASS" : "FAIL", (unsigned) type,
			FIXTOINT(value),
			(unsigned) ((value & 0x3ff) * 100 / 1024));
	if (!ok)
		fails++;
}

/* --ni is registered `inherits: false` in main(); --c is a plain inherited
 * custom property and is the control for it. Both are declared only on the
 * root, so the child's values say whether each one reached it. */
static const char SHEET[] =
	":root { --a: 11px; --ni: 55px; --c: 66px; }\n"
	"* { --b: 22px; }\n"
	"* * { --a: 33px; }\n"
	"div { width: var(--a); margin-top: var(--b);"
	" height: var(--ni, 44px); padding-top: var(--c, 44px); }\n";

int main(void)
{
	css_select_ctx *ctx;
	css_media media;
	css_unit_ctx unit_ctx;
	css_stylesheet *sheet;
	css_select_results *root = NULL, *child = NULL;
	css_stylesheet_params p;
	uint8_t t;
	css_fixed v;
	css_unit u;

	lwc_intern_string("div", 3, &s_div);

	/* `@property --ni { inherits: false }`: only the element that declares
	 * it sees it, everything below falls back. Tailwind v4's `--tw-leading`
	 * is the case that matters -- see cp_inheritable() in customprop.c. */
	css_custom_property_set_non_inheriting("--ni", 4);
	lwc_intern_string("x", 1, &s_x);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(1024);
	media.height = INTTOFIX(768);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(1024);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = FDIV(INTTOFIX(16), INTTOFIX(1));
	unit_ctx.device_dpi = INTTOFIX(96);

	memset(&p, 0, sizeof(p));
	p.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	p.level = CSS_LEVEL_DEFAULT;
	p.url = "http://test/";
	p.resolve = resolve_url;
	css_stylesheet_create(&p, &sheet);
	css_stylesheet_append_data(sheet, (const uint8_t *) SHEET,
			sizeof(SHEET) - 1);
	css_stylesheet_data_done(sheet);

	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	/* Root: no parent. `* *` cannot match it. */
	g_has_parent = false;
	css_select_style(ctx, (void *) 2, &unit_ctx, &media, NULL,
			&handler, NULL, &root);

	t = css_computed_width(root->styles[CSS_PSEUDO_ELEMENT_NONE], &v, &u);
	chk_dim("root width var(--a)", t, v, u, 11);
	t = css_computed_margin_top(root->styles[CSS_PSEUDO_ELEMENT_NONE],
			&v, &u);
	chk_dim("root margin var(--b)", t, v, u, 22);
	t = css_computed_height(root->styles[CSS_PSEUDO_ELEMENT_NONE],
			&v, &u);
	chk_dim("root non-inh var(--ni)", t, v, u, 55);
	t = css_computed_padding_top(root->styles[CSS_PSEUDO_ELEMENT_NONE],
			&v, &u);
	chk_dim("root inherited var(--c)", t, v, u, 66);

	/* Child of root: `*{--b}` restates the inherited blob (no-op path),
	 * `* *{--a}` overrides --a (build path). */
	g_parent_style = root->styles[CSS_PSEUDO_ELEMENT_NONE];
	g_has_parent = true;
	css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &child);

	t = css_computed_width(child->styles[CSS_PSEUDO_ELEMENT_NONE], &v, &u);
	chk_dim("child width var(--a)", t, v, u, 33);
	t = css_computed_margin_top(child->styles[CSS_PSEUDO_ELEMENT_NONE],
			&v, &u);
	chk_dim("child margin var(--b)", t, v, u, 22);
	/* The whole point: --ni does not reach the child, so its var() takes
	 * the author fallback rather than the parent's 55px. */
	t = css_computed_height(child->styles[CSS_PSEUDO_ELEMENT_NONE],
			&v, &u);
	chk_dim("child non-inh falls back", t, v, u, 44);
	t = css_computed_padding_top(child->styles[CSS_PSEUDO_ELEMENT_NONE],
			&v, &u);
	chk_dim("child inherited var(--c)", t, v, u, 66);

	printf("%d failures\n", fails);
	return fails != 0;
}
