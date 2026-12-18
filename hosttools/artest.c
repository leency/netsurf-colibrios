/* Host harness: libcss aspect-ratio, end to end -- parse, cascade, computed.
 * Selects for <div class="x"> against .x{<decl>} and prints
 * css_computed_aspect_ratio() as w/h * 1000 (-1 = auto).
 *
 * Build & run:  ./build-artest.sh && ./artest.exe
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

#include <libcss/libcss.h>
#include "stylesheet.h"

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

/* --- select handler: one element, <div class="x"> ------------------------- */

static lwc_string *s_div, *s_x;

static css_error node_name(void *pw, void *n, css_qname *qname)
{
	(void) pw; (void) n;
	qname->ns = NULL;
	qname->name = lwc_string_ref(s_div);
	return CSS_OK;
}
static css_error node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	lwc_string **c;
	(void) pw; (void) n;
	c = malloc(sizeof(*c));
	c[0] = lwc_string_ref(s_x);
	*classes = c;
	*n_classes = 1;
	return CSS_OK;
}
static css_error node_id(void *pw, void *n, lwc_string **id)
{
	(void) pw; (void) n; *id = NULL; return CSS_OK;
}
static css_error named_ancestor_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	(void) pw; (void) n; (void) qname; *parent = NULL; return CSS_OK;
}
static css_error named_parent_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	(void) pw; (void) n; (void) qname; *parent = NULL; return CSS_OK;
}
static css_error named_sibling_node(void *pw, void *n,
		const css_qname *qname, void **sibling)
{
	(void) pw; (void) n; (void) qname; *sibling = NULL; return CSS_OK;
}
static css_error named_generic_sibling_node(void *pw, void *n,
		const css_qname *qname, void **sibling)
{
	(void) pw; (void) n; (void) qname; *sibling = NULL; return CSS_OK;
}
static css_error parent_node(void *pw, void *n, void **parent)
{
	(void) pw; (void) n; *parent = NULL; return CSS_OK;
}
static css_error sibling_node(void *pw, void *n, void **sibling)
{
	(void) pw; (void) n; *sibling = NULL; return CSS_OK;
}
static css_error node_has_name(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	(void) pw; (void) n;
	return lwc_string_caseless_isequal(qname->name, s_div, match) ==
			lwc_error_ok ? CSS_OK : CSS_NOMEM;
}
static css_error node_has_class(void *pw, void *n,
		lwc_string *name, bool *match)
{
	(void) pw; (void) n;
	return lwc_string_caseless_isequal(name, s_x, match) ==
			lwc_error_ok ? CSS_OK : CSS_NOMEM;
}
static css_error node_has_id(void *pw, void *n, lwc_string *name, bool *match)
{
	(void) pw; (void) n; (void) name; *match = false; return CSS_OK;
}
static css_error node_has_attribute(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	(void) pw; (void) n; (void) qname; *match = true; return CSS_OK;
}
static css_error node_has_attribute_equal(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	(void) pw; (void) n; (void) qname; (void) value;
	*match = false; return CSS_OK;
}
static css_error node_has_attribute_dashmatch(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	(void) pw; (void) n; (void) qname; (void) value;
	*match = false; return CSS_OK;
}
static css_error node_has_attribute_includes(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	(void) pw; (void) n; (void) qname; (void) value;
	*match = false; return CSS_OK;
}
static css_error node_has_attribute_prefix(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	(void) pw; (void) n; (void) qname; (void) value;
	*match = false; return CSS_OK;
}
static css_error node_has_attribute_suffix(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	(void) pw; (void) n; (void) qname; (void) value;
	*match = false; return CSS_OK;
}
static css_error node_has_attribute_substring(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	(void) pw; (void) n; (void) qname; (void) value;
	*match = false; return CSS_OK;
}
static css_error node_is_root(void *pw, void *n, bool *match)
{
	(void) pw; (void) n; *match = true; return CSS_OK;
}
static css_error node_count_siblings(void *pw, void *n,
		bool same_name, bool after, int32_t *count)
{
	(void) pw; (void) n; (void) same_name; (void) after;
	*count = 0; return CSS_OK;
}
static css_error node_is_empty(void *pw, void *n, bool *match)
{
	(void) pw; (void) n; *match = true; return CSS_OK;
}
static css_error node_is_link(void *pw, void *n, bool *match)
{
	(void) pw; (void) n; *match = false; return CSS_OK;
}
static css_error node_is_visited(void *pw, void *n, bool *match)
{
	(void) pw; (void) n; *match = false; return CSS_OK;
}
static css_error node_is_hover(void *pw, void *n, bool *match)
{
	(void) pw; (void) n; *match = false; return CSS_OK;
}
static css_error node_is_active(void *pw, void *n, bool *match)
{
	(void) pw; (void) n; *match = false; return CSS_OK;
}
static css_error node_is_focus(void *pw, void *n, bool *match)
{
	(void) pw; (void) n; *match = false; return CSS_OK;
}
static css_error node_is_enabled(void *pw, void *n, bool *match)
{
	(void) pw; (void) n; *match = false; return CSS_OK;
}
static css_error node_is_disabled(void *pw, void *n, bool *match)
{
	(void) pw; (void) n; *match = false; return CSS_OK;
}
static css_error node_is_checked(void *pw, void *n, bool *match)
{
	(void) pw; (void) n; *match = false; return CSS_OK;
}
static css_error node_is_target(void *pw, void *n, bool *match)
{
	(void) pw; (void) n; *match = false; return CSS_OK;
}
static css_error node_is_lang(void *pw, void *n,
		lwc_string *lang, bool *match)
{
	(void) pw; (void) n; (void) lang; *match = false; return CSS_OK;
}
static css_error node_presentational_hint(void *pw, void *node,
		uint32_t *nhints, css_hint **hints)
{
	(void) pw; (void) node; *nhints = 0; *hints = NULL; return CSS_OK;
}
static css_error ua_default_for_property(void *pw,
		uint32_t property, css_hint *hint)
{
	(void) pw;
	if (property == CSS_PROP_COLOR) {
		hint->data.color = 0x00000000;
		hint->status = CSS_COLOR_COLOR;
	} else if (property == CSS_PROP_FONT_FAMILY) {
		hint->data.strings = NULL;
		hint->status = CSS_FONT_FAMILY_SANS_SERIF;
	} else if (property == CSS_PROP_QUOTES) {
		hint->data.strings = NULL;
		hint->status = CSS_QUOTES_NONE;
	} else if (property == CSS_PROP_VOICE_FAMILY) {
		hint->data.strings = NULL;
		hint->status = 0;
	} else {
		return CSS_INVALID;
	}
	return CSS_OK;
}
static css_error set_libcss_node_data(void *pw, void *n, void *data)
{
	(void) pw; (void) n; (void) data; return CSS_OK;
}
static css_error get_libcss_node_data(void *pw, void *n, void **data)
{
	(void) pw; (void) n; *data = NULL; return CSS_OK;
}

static css_select_handler handler = {
	CSS_SELECT_HANDLER_VERSION_1,
	node_name, node_classes, node_id,
	named_ancestor_node, named_parent_node, named_sibling_node,
	named_generic_sibling_node, parent_node, sibling_node,
	node_has_name, node_has_class, node_has_id,
	node_has_attribute, node_has_attribute_equal,
	node_has_attribute_dashmatch, node_has_attribute_includes,
	node_has_attribute_prefix, node_has_attribute_suffix,
	node_has_attribute_substring,
	node_is_root, node_count_siblings, node_is_empty,
	node_is_link, node_is_visited, node_is_hover, node_is_active,
	node_is_focus, node_is_enabled, node_is_disabled, node_is_checked,
	node_is_target, node_is_lang,
	node_presentational_hint, ua_default_for_property,
	set_libcss_node_data, get_libcss_node_data,
};

/* --- aspect-ratio checks --------------------------------------------------- */

static int fails;

/* Select `.x{<decl>}` and print css_computed_aspect_ratio as num/1000. */
static void chk(const char *decl, long want_milli)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	char sheet_text[512];
	const css_computed_style *st;
	css_fixed n = 0, d = 0;
	long got = -1;

	snprintf(sheet_text, sizeof(sheet_text), ".x{%s}", decl);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) return;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	css_stylesheet_data_done(sheet);
	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(600);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = media.width;
	unit_ctx.viewport_height = media.height;
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.font_size_default = INTTOFIX(16);

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) return;

	st = res->styles[CSS_PSEUDO_ELEMENT_NONE];
	if (css_computed_aspect_ratio(st, &n, &d) == CSS_ASPECT_RATIO_SET &&
			d > 0)
		got = FIXTOINT(css_divide_fixed(
				css_multiply_fixed(n, INTTOFIX(1000)), d));

	printf("%-40s -> %6ld %s\n", decl, got,
		got == want_milli ? "" : "<-- FAIL");
	if (got != want_milli)
		fails++;

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}


/* As chk(), but the element also carries a style attribute -- so a custom
 * property declared inline can be read back by a var() in the sheet. This is
 * ebay.com's item-card idiom:
 *   .su-image [style*=--aspect-ratio]{aspect-ratio:var(--aspect-ratio)}
 *   <div class="image-treatment" style="--aspect-ratio: 1;">
 */
static void chk_inline(const char *sheet_decl, const char *inline_decl,
		long want_milli)
{
	css_stylesheet_params params;
	css_stylesheet *sheet, *istyle;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	char sheet_text[512], label[256];
	const css_computed_style *st;
	css_fixed n = 0, d = 0;
	long got = -1;

	snprintf(sheet_text, sizeof(sheet_text), ".x{%s}", sheet_decl);
	snprintf(label, sizeof(label), "%s | style=\"%s\"",
			sheet_decl, inline_decl);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) return;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	css_stylesheet_data_done(sheet);

	params.inline_style = true;
	if (css_stylesheet_create(&params, &istyle) != CSS_OK) return;
	css_stylesheet_append_data(istyle, (const uint8_t *) inline_decl,
			strlen(inline_decl));
	css_stylesheet_data_done(istyle);

	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(600);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = media.width;
	unit_ctx.viewport_height = media.height;
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.font_size_default = INTTOFIX(16);

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, istyle,
			&handler, NULL, &res) != CSS_OK) return;

	st = res->styles[CSS_PSEUDO_ELEMENT_NONE];
	if (css_computed_aspect_ratio(st, &n, &d) == CSS_ASPECT_RATIO_SET &&
			d > 0)
		got = FIXTOINT(css_divide_fixed(
				css_multiply_fixed(n, INTTOFIX(1000)), d));

	printf("%-60s -> %6ld %s\n", label, got,
		got == want_milli ? "" : "<-- FAIL");
	if (got != want_milli)
		fails++;

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(istyle);
	css_stylesheet_destroy(sheet);
}


/* Select `.x{<decl>}` and print the three keyword properties. */
static void chk_kw(const char *decl, const char *want)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	char sheet_text[512], got[80];
	const css_computed_style *st;

	snprintf(sheet_text, sizeof(sheet_text), ".x{%s}", decl);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) return;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	css_stylesheet_data_done(sheet);
	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(600);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = media.width;
	unit_ctx.viewport_height = media.height;
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.font_size_default = INTTOFIX(16);

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) return;

	st = res->styles[CSS_PSEUDO_ELEMENT_NONE];
	{
		int32_t lc = 0;

		if (css_computed_line_clamp(st, &lc) != CSS_LINE_CLAMP_SET)
			lc = 0;
		snprintf(got, sizeof(got), "pe=%d mix=%d bg=%d lc=%d",
			css_computed_pointer_events(st),
			css_computed_mix_blend_mode(st),
			css_computed_background_blend_mode(st),
			(int) lc);
	}

	printf("%-40s -> %-20s %s
", decl, got,
		strcmp(got, want) ? "<-- FAIL" : "");
	if (strcmp(got, want)) {
		printf("%-40s    want %s
", "", want);
		fails++;
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	printf("-- var() from the element's own style attribute --\n");
	chk_inline("aspect-ratio: var(--aspect-ratio)", "--aspect-ratio: 1;",
			1000);
	chk_inline("aspect-ratio: var(--aspect-ratio)", "--aspect-ratio: 4/3;",
			1333);
	chk_inline("aspect-ratio: var(--ar, 2)", "color: red;", 2000);
	printf("\n");

	chk("aspect-ratio: 1/1", 1000);
	chk("aspect-ratio: 16/9", 1777);
	chk("aspect-ratio: 16 / 9", 1777);
	chk("aspect-ratio: 2", 2000);
	chk("aspect-ratio: 1.85 / 1", 1849);	/* 22.10 fixed point */
	chk("aspect-ratio: auto", -1);
	chk("aspect-ratio: auto 4/3", 1333);
	chk("aspect-ratio: 0/1", -1);		/* degenerate -> auto */
	chk("aspect-ratio: banana", -1);
	chk("color:red;aspect-ratio:3/2;float:left", 1500);
	/* junk after the value must invalidate only this declaration */
	chk("aspect-ratio: 4/3 grape", -1);

	printf("\n-- pointer-events / blend modes --\n");
	/* initial values: auto / normal / normal */
	chk_kw("color:red", "pe=1 mix=1 bg=1 lc=0");
	chk_kw("pointer-events: none", "pe=2 mix=1 bg=1 lc=0");
	chk_kw("pointer-events: auto", "pe=1 mix=1 bg=1 lc=0");
	/* SVG-only values parse and behave as auto, rather than dropping */
	chk_kw("pointer-events: visiblePainted", "pe=1 mix=1 bg=1 lc=0");
	chk_kw("pointer-events: stroke", "pe=1 mix=1 bg=1 lc=0");
	chk_kw("pointer-events: banana", "pe=1 mix=1 bg=1 lc=0");
	chk_kw("mix-blend-mode: multiply", "pe=1 mix=2 bg=1 lc=0");
	chk_kw("mix-blend-mode: soft-light", "pe=1 mix=10 bg=1 lc=0");
	chk_kw("mix-blend-mode: exclusion", "pe=1 mix=12 bg=1 lc=0");
	/* non-separable modes parse but compute to normal */
	chk_kw("mix-blend-mode: luminosity", "pe=1 mix=1 bg=1 lc=0");
	chk_kw("background-blend-mode: screen", "pe=1 mix=1 bg=3 lc=0");
	/* multi-layer list: first layer kept, rest validated */
	chk_kw("background-blend-mode: screen, multiply",
		"pe=1 mix=1 bg=3 lc=0");
	chk_kw("background-blend-mode: screen, banana",
		"pe=1 mix=1 bg=1 lc=0");
	/* the two blend properties are independent */
	chk_kw("mix-blend-mode:darken;background-blend-mode:lighten",
		"pe=1 mix=5 bg=6 lc=0");
	/* a later rule of equal specificity wins, as for any property */
	chk_kw("mix-blend-mode:multiply;mix-blend-mode:overlay",
		"pe=1 mix=4 bg=1 lc=0");
	/* !important must not corrupt the rest of the block */
	chk_kw("pointer-events:none !important;mix-blend-mode:darken",
		"pe=2 mix=5 bg=1 lc=0");

	printf("\n-- line-clamp --\n");
	/* both spellings are one property */
	chk_kw("-webkit-line-clamp: 3", "pe=1 mix=1 bg=1 lc=3");
	chk_kw("line-clamp: 2", "pe=1 mix=1 bg=1 lc=2");
	chk_kw("-webkit-line-clamp: none", "pe=1 mix=1 bg=1 lc=0");
	chk_kw("-webkit-line-clamp: 0", "pe=1 mix=1 bg=1 lc=0");
	chk_kw("-webkit-line-clamp: banana", "pe=1 mix=1 bg=1 lc=0");
	/* the whole -webkit-box idiom, as cards actually ship it */
	chk_kw("display:-webkit-box;-webkit-line-clamp:2;overflow:hidden",
		"pe=1 mix=1 bg=1 lc=2");
	/* !important on an integer property must not desync the walker */
	chk_kw("-webkit-line-clamp:4 !important;pointer-events:none",
		"pe=2 mix=1 bg=1 lc=4");

	printf("%d failure(s)\n", fails);
	return fails != 0;
}
