/* Host harness: `:is()` / `:where()` selector matching in libcss.
 *
 * The element under test is <div class="x">, optionally inside a parent whose
 * class is set per check, so both the compound form (`div:is(.x)`) and the
 * ancestor form (`:is(.p) .x`) can be exercised. Each check reports the
 * computed `width`, which the sheet sets only when the selector matched.
 *
 * Build & run:
 *   ./build-istest.sh && ./istest.exe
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

/* Optional parent element, so inherited custom properties can be tested:
 * node (void *) 1 is the element under test, (void *) 2 its parent, present
 * only while s_parent_cls is set. */
#define N_SELF   ((void *) 1)
#define N_PARENT ((void *) 2)
static lwc_string *s_parent_cls;
static const css_computed_style *g_parent_style;

static css_error parent_style(void *pw, void *n,
		const css_computed_style **style)
{
	(void) pw; (void) n;
	*style = g_parent_style;
	return CSS_OK;
}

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
	(void) pw;
	c = malloc(sizeof(*c));
	c[0] = lwc_string_ref(n == N_PARENT ? s_parent_cls : s_x);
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
	(void) pw;
	*parent = (s_parent_cls != NULL && n != N_PARENT) ? N_PARENT : NULL;
	return CSS_OK;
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
	(void) pw;
	return lwc_string_caseless_isequal(name,
			n == N_PARENT ? s_parent_cls : s_x, match) ==
			lwc_error_ok ? CSS_OK : CSS_NOMEM;
}
static css_error node_has_id(void *pw, void *n, lwc_string *name, bool *match)
{
	(void) pw; (void) n; (void) name; *match = false; return CSS_OK;
}
static css_error node_has_attribute(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	(void) pw; (void) n; (void) qname; *match = false; return CSS_OK;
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
	(void) pw;
	*match = (s_parent_cls == NULL || n == N_PARENT);
	return CSS_OK;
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
	parent_style,
};


static int fails;

/* Select for the test element with the given sheet and viewport width, and
 * report the computed `width` in px (-1 = auto). */
static int calc_basis = -1;
static int want_height;	/* read height instead of width */
static int want_ws;	/* read white-space instead (CSS_WHITE_SPACE_*) */

static int selected_width(const char *sheet_text, int vw)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_computed_style *composed = NULL;
	css_media media;
	css_unit_ctx unit_ctx;
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type;
	int out = -1;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return -2;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	if (css_stylesheet_data_done(sheet) != CSS_OK)
		return -3;

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return -4;
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(vw);
	media.height = INTTOFIX(768);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(vw);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.root_style = NULL;

	/* With a parent present, select for it first and hand its computed
	 * style back through parent_style() -- that is the only route by which
	 * an inherited custom property reaches the child.
	 *
	 * The child's style must then be COMPOSED with the parent's, exactly
	 * as the client does: css_select_style() only runs
	 * css__compute_absolute_values() for the root, so without the compose
	 * every length on a non-root element is still in its authored unit and
	 * a calc() is still a bare expression index. */
	if (s_parent_cls != NULL) {
		css_select_results *pres;

		if (css_select_style(ctx, N_PARENT, &unit_ctx, &media, NULL,
				&handler, NULL, &pres) != CSS_OK)
			return -6;
		g_parent_style = pres->styles[CSS_PSEUDO_ELEMENT_NONE];

		if (css_select_style(ctx, N_SELF, &unit_ctx, &media, NULL,
				&handler, NULL, &res) != CSS_OK)
			return -5;

		if (css_computed_style_compose(g_parent_style,
				res->styles[CSS_PSEUDO_ELEMENT_NONE],
				&unit_ctx, &composed) != CSS_OK)
			return -7;
		g_parent_style = NULL;
	} else if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) {
		return -5;
	}

	if (want_ws) {
		const css_computed_style *st = (composed != NULL) ? composed :
				res->styles[CSS_PSEUDO_ELEMENT_NONE];

		out = (int) css_computed_white_space(st);
		if (composed != NULL)
			css_computed_style_destroy(composed);
		css_select_results_destroy(res);
		css_select_ctx_destroy(ctx);
		css_stylesheet_destroy(sheet);
		return out;
	}

	if (composed != NULL) {
		type = want_height ?
			css_computed_height(composed, &len, &unit) :
			css_computed_width(composed, &len, &unit);
	} else
	type = want_height ?
		css_computed_height(res->styles[CSS_PSEUDO_ELEMENT_NONE],
			&len, &unit) :
		css_computed_width(res->styles[CSS_PSEUDO_ELEMENT_NONE],
			&len, &unit);
	if (type == CSS_WIDTH_SET)
		out = FIXTOINT(len);
	if (type == CSS_WIDTH_SET && unit == CSS_UNIT_CALC &&
			calc_basis >= 0) {
		css_fixed r = 0;
		if (css_unit_calc_resolve(len, INTTOFIX(calc_basis), &r) ==
				CSS_OK)
			out = FIXTOINT(r);
		else
			out = -9;
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
	return out;
}

static void chk(const char *what, const char *sheet, int vw, int expect)
{
	int got = selected_width(sheet, vw);

	printf("%-44s vw=%-5d width=%-5d (want %d)%s\n", what, vw, got, expect,
		got == expect ? "" : "   <-- FAIL");
	if (got != expect)
		fails++;
}


/* Run one check with a parent element of class \a pcls in the tree. */
static void chk_in(const char *what, const char *pcls, const char *sheet,
		int expect)
{
	lwc_intern_string(pcls, strlen(pcls), &s_parent_cls);
	chk(what, sheet, 997, expect);
	lwc_string_unref(s_parent_cls);
	s_parent_cls = NULL;
}

/* `white-space` after `text-wrap` has had its say. The wrapping half of the
 * legacy keyword is what `text-wrap-mode` edits, so these read the whole
 * five-value keyword back: 1 normal, 2 pre, 3 nowrap, 4 pre-wrap, 5 pre-line.
 */
static void chk_ws(const char *what, const char *sheet, int expect)
{
	int got;

	want_ws = 1;
	got = selected_width(sheet, 997);
	want_ws = 0;

	printf("%-44s ws=%-6d (want %d)%s\n", what, got, expect,
		got == expect ? "" : "   <-- FAIL");
	if (got != expect)
		fails++;
}

static void chk_ws_in(const char *what, const char *pcls, const char *sheet,
		int expect)
{
	lwc_intern_string(pcls, strlen(pcls), &s_parent_cls);
	chk_ws(what, sheet, expect);
	lwc_string_unref(s_parent_cls);
	s_parent_cls = NULL;
}

int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	/* Compound forms: the element is <div class="x"> */
	chk(":is(.x)", ":is(.x){width:10px}", 997, 10);
	chk(":is(.y,.x)", ":is(.y,.x){width:11px}", 997, 11);
	chk(":is(.y,.z) misses", ":is(.y,.z){width:12px}", 997, -1);
	chk("div:is(.x)", "div:is(.x){width:13px}", 997, 13);
	chk("div:is(span,div)", "div:is(span,div){width:14px}", 997, 14);
	chk(":is(div.x)", ":is(div.x){width:15px}", 997, 15);
	chk(":is(span) misses", ":is(span){width:16px}", 997, -1);
	chk(":where(.x)", ":where(.x){width:17px}", 997, 17);
	chk("nested :is(:is(.x))", ":is(:is(.x)){width:18px}", 997, 18);
	chk(":is() matches nothing", ":is(){width:19px}", 997, -1);
	chk(":is(.x):not(.y)", ":is(.x):not(.y){width:20px}", 997, 20);
	chk("whitespace in args", ":is( .y , .x ){width:21px}", 997, 21);

	/* Forgiving: an alternative the engine cannot parse is dropped, the
	 * rest of the list still applies. */
	chk("forgiving :is(:nope(a),.x)", ":is(:nope(a),.x){width:22px}", 997, 22);
	chk("forgiving :is(.x,:nope(a))", ":is(.x,:nope(a)){width:23px}", 997, 23);
	chk("forgiving, nothing left", ":is(:nope(a)){width:24px}", 997, -1);

	/* Specificity: `:is()` takes its most specific argument, `:where()`
	 * contributes nothing. Later rule wins ties, so order the pairs so
	 * that only specificity can decide. */
	chk(":is(#i,.x) beats .x", ":is(#i,.x){width:30px} .x{width:31px}",
			997, 30);
	chk(":where(.x) loses to .x", ":where(.x){width:32px} .x{width:33px}",
			997, 33);
	chk(".x beats :where(#i,.x)", ":where(#i,.x){width:34px} .x{width:35px}",
			997, 35);

	/* `:not()` shares the machinery once its argument is more than one
	 * simple selector. It is not forgiving: an unparsable argument must
	 * invalidate the rule, not be dropped and let the guard through. */
	chk(":not(.zz.yy)", ".x:not(.zz.yy){width:50px}", 997, 50);
	chk(":not(.x.zz)", ".x:not(.x.zz){width:51px}", 997, 51);
	chk(":not(div.x) misses", ".x:not(div.x){width:52px}", 997, -1);
	chk(":not(.zz,.yy)", ".x:not(.zz,.yy){width:53px}", 997, 53);
	chk(":not(.zz,.x) misses", ".x:not(.zz,.x){width:54px}", 997, -1);
	chk(":not(.zz) still simple", ".x:not(.zz){width:55px}", 997, 55);
	/* `:has()` used to be the unimplemented thing to test this with; now
	 * that it parses, the argument has to be something genuinely unknown. */
	chk(":not() not forgiving", ".x:not(:nonesuch(a),.zz){width:56px}",
			997, -1);
	chk(":not(:is(.zz,.yy))", ".x:not(:is(.zz,.yy)){width:57px}", 997, 57);

	/* Ancestor forms need a parent element */
	chk_in(":is(.p) .x", "p", ":is(.p) .x{width:40px}", 40);
	chk_in(":is(.q) .x misses", "p", ":is(.q) .x{width:41px}", -1);
	chk_in(":is(.q,.p) > .x", "p", ":is(.q,.p) > .x{width:42px}", 42);
	chk_in("complex arg :is(div.p) .x", "p", ":is(div.p) .x{width:43px}",
			43);
	chk_in(":is(.p .x) as subject", "p", ":is(.p .x){width:44px}", 44);
	/* An empty `:is()` standing alone as the ancestor compound. Real
	 * sheets ship it: chatgpt.com's root.css has
	 * `:is() .icon{color:var(--interactive-button-icon-hover-secondary)}`,
	 * and matching it painted every icon on the page with the hover
	 * colour -- black on the black submit button. */
	chk_in(":is() .x misses", "p", ":is() .x{width:45px}", -1);
	chk_in(":is() > .x misses", "p", ":is() > .x{width:46px}", -1);
	chk_in(":is(.zz) .x misses", "p", ":is(.zz) .x{width:47px}", -1);

	/* `text-wrap` (CSS Text 4) edits the wrapping half of `white-space`.
	 * chatgpt.com is the case that needed it: a `whitespace-nowrap`
	 * scrollport with a `text-wrap` paragraph inside, which is the only
	 * thing that lets that paragraph wrap. */
	printf("\n-- text-wrap --\n");
	chk_ws("initial", ".x{color:red}", 1);
	chk_ws("white-space:nowrap", ".x{white-space:nowrap}", 3);
	chk_ws("text-wrap:nowrap", ".x{text-wrap:nowrap}", 3);
	chk_ws("text-wrap:wrap", ".x{text-wrap:wrap}", 1);
	chk_ws("nowrap then text-wrap",
			".x{white-space:nowrap;text-wrap:wrap}", 1);
	chk_ws("pre + text-wrap:wrap -> pre-wrap",
			".x{white-space:pre;text-wrap:wrap}", 4);
	chk_ws("pre-wrap + text-wrap:nowrap -> pre",
			".x{white-space:pre-wrap;text-wrap:nowrap}", 2);
	chk_ws("text-wrap:balance leaves wrapping alone",
			".x{white-space:nowrap;text-wrap:balance wrap}", 1);
	chk_ws("text-wrap-mode longhand",
			".x{white-space:nowrap;text-wrap-mode:wrap}", 1);
	/* The inherited case: the ancestor says nowrap, the element says
	 * text-wrap. This is the one the site depends on, and the one that
	 * needs the deferred marker in the computed value. */
	chk_ws_in("inherited nowrap, no override", "p",
			".p{white-space:nowrap}", 3);
	chk_ws_in("inherited nowrap + text-wrap:wrap", "p",
			".p{white-space:nowrap} .x{text-wrap:wrap}", 1);
	chk_ws_in("inherited pre + text-wrap:wrap", "p",
			".p{white-space:pre} .x{text-wrap:wrap}", 4);
	chk_ws_in("inherited normal + text-wrap:nowrap", "p",
			".p{white-space:normal} .x{text-wrap:nowrap}", 3);
	chk_ws_in("inherited pre + text-wrap:nowrap stays pre", "p",
			".p{white-space:pre} .x{text-wrap:nowrap}", 2);

	printf("\n%s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL", fails,
			fails == 1 ? "" : "s");

	return fails != 0;
}
