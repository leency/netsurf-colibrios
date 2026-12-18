/* Host harness: what `:not()` arguments libcss actually accepts.
 *
 * The element under test is <input type="checkbox" class="x">, optionally
 * inside a parent whose class is set per check. Each check reports the
 * computed `width`, which the sheet sets only when the selector matched.
 *
 * The port used to text-rewrite every `:not()` libcss could not parse out of
 * the selector (cp_sel_strip_bad_not in css/customprops.c), which turns the
 * guard into a no-op and applies the rule where the site excluded it. Gitea
 * writes `.ui.form input:not([type=checkbox],[type=radio]){padding:.67em 1em}`,
 * so with the guard gone the "Remember This Device" checkbox was laid out as a
 * text field. This harness pins down which shapes libcss handles for real, so
 * the strip only has to catch the rest.
 *
 * Build & run:
 *   ./build-nottest.sh && ./nottest.exe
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
	/* The universal selector matches every element -- the real client's
	 * handler tests for it first, and `:not(*)` depends on it. */
	if (lwc_string_length(qname->name) == 1 &&
			lwc_string_data(qname->name)[0] == '*') {
		*match = true;
		return CSS_OK;
	}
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
/* The element carries one attribute: type="checkbox". */
static lwc_string *s_type, *s_checkbox;

static css_error node_has_attribute(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	(void) pw; (void) n;
	return lwc_string_caseless_isequal(qname->name, s_type, match) ==
			lwc_error_ok ? CSS_OK : CSS_NOMEM;
}
static css_error node_has_attribute_equal(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	bool name_match = false;

	(void) pw; (void) n;
	*match = false;
	if (lwc_string_caseless_isequal(qname->name, s_type, &name_match) !=
			lwc_error_ok)
		return CSS_NOMEM;
	if (name_match == false)
		return CSS_OK;
	return lwc_string_caseless_isequal(value, s_checkbox, match) ==
			lwc_error_ok ? CSS_OK : CSS_NOMEM;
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

int main(void)
{
	lwc_intern_string("input", 5, &s_div);
	lwc_intern_string("x", 1, &s_x);
	lwc_intern_string("type", 4, &s_type);
	lwc_intern_string("checkbox", 8, &s_checkbox);

	/* The element: <input type="checkbox" class="x"> */

	/* Sanity: the attribute selector itself works both ways round. */
	chk("[type=checkbox]", "[type=checkbox]{width:1px}", 997, 1);
	chk("[type=radio] misses", "[type=radio]{width:2px}", 997, -1);

	/* The Gitea shape: a list of attribute selectors inside :not(). */
	chk("input:not([type=checkbox],[type=radio]) misses",
		"input:not([type=checkbox],[type=radio]){width:10px}", 997, -1);
	chk("input:not([type=text],[type=radio])",
		"input:not([type=text],[type=radio]){width:11px}", 997, 11);
	chk("input:not([type=checkbox]) misses",
		"input:not([type=checkbox]){width:12px}", 997, -1);
	chk("input:not([type]) misses", "input:not([type]){width:13px}",
		997, -1);
	chk("input:not([disabled])", "input:not([disabled]){width:14px}",
		997, 14);

	/* Other level 4 :not() shapes the port's text strip used to remove. */
	chk(":not(.zz.yy)", ".x:not(.zz.yy){width:20px}", 997, 20);
	chk(":not(.x.zz)", ".x:not(.x.zz){width:21px}", 997, 21);
	chk(":not(.zz,.yy)", ".x:not(.zz,.yy){width:22px}", 997, 22);
	chk(":not(.zz,.x) misses", ".x:not(.zz,.x){width:23px}", 997, -1);
	chk(":not(:is(.zz,.yy))", ".x:not(:is(.zz,.yy)){width:24px}", 997, 24);
	chk(":not(:is(.zz,.x)) misses", ".x:not(:is(.zz,.x)){width:25px}",
		997, -1);
	chk(":not(:not(.x))", ".x:not(:not(.x)){width:26px}", 997, 26);
	chk(":not(:hover)", ".x:not(:hover){width:27px}", 997, 27);
	chk(":not(:checked)", ".x:not(:checked){width:28px}", 997, 28);
	chk(":not(*) misses", ".x:not(*){width:29px}", 997, -1);

	/* Unknown / unimplemented arguments: :not() is not forgiving, so the
	 * rule must be dropped rather than have the guard let it through. */
	chk(":not(:nonesuch(a),.zz) dropped",
		".x:not(:nonesuch(a),.zz){width:30px}", 997, -1);
	chk(":not(:nonesuch) dropped", ".x:not(:nonesuch){width:31px}",
		997, -1);

	/* Combinators inside :not() -- with no parent the descendant form
	 * cannot match, so a rule that survives parsing reports its width. */
	/* No parent here, so `.p .x` cannot match and the guard holds. */
	chk(":not(.p .x), no parent", ".x:not(.p .x){width:40px}", 997, 40);
	chk(":not(.p > .x)", ".x:not(.p > .x){width:41px}", 997, 41);
	chk(":not(.p ~ .x)", ".x:not(.p ~ .x){width:42px}", 997, 42);
	chk(":not(.p *)", ".x:not(.p *){width:43px}", 997, 43);

	/* Ancestor forms: the parent is <input class="p"> here. */
	chk_in(":not(.q) .x", "p", ".p:not(.q) .x{width:50px}", 50);
	chk_in(":not(.p) .x misses", "p", ".p:not(.p) .x{width:51px}", -1);
	chk_in("child of .p, :not(.q .x) misses", "p", ".x:not(.q .x){width:52px}",
		52);
	chk_in("child of .p, :not(.p .x) misses", "p", ".x:not(.p .x){width:53px}",
		-1);
	chk_in(":not([type=checkbox],[type=radio]) under .p", "p",
		".p input:not([type=checkbox],[type=radio]){width:54px}", -1);

	printf("
%s (%d failure%s)
", fails == 0 ? "PASS" : "FAIL", fails,
			fails == 1 ? "" : "s");

	return fails != 0;
}
