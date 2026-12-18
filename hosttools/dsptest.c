/* Host harness: does libcss actually APPLY a Media Queries level 4 range
 * condition? Builds a tiny sheet, selects for a <div class="x"> at a given
 * viewport width and prints the resulting `width` property.
 *
 * Build & run (tcc, all of libcss + libparserutils + libwapcaplet compiled in;
 * see build-csstest.sh):
 *   ./build-csstest.sh && ./csstest.exe
 *
 * Exists because `@media (width>=960px)` parsed fine yet never matched: the
 * range parser stored the FEATURE NAME as the value (see parse/mq.c).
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

/* --- flex shorthand ------------------------------------------------------
 * `flex: <grow> <shrink> <basis>`: the second component is a plain number, and
 * flex-basis accepts a unitless 0 as a length, so a parser that tries basis
 * before shrink eats the shrink of `flex:1 0 auto` and then chokes on `auto`.
 * Report the three longhands as "grow/shrink/basis" (basis: -1 auto, -2 other).
 */
static void chk_flex(const char *decl, const char *want)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	css_fixed grow = 0, shrink = 0, blen = 0;
	css_unit bunit = CSS_UNIT_PX;
	uint8_t btype;
	char sheet_text[160], got[64];

	snprintf(sheet_text, sizeof(sheet_text), ".x{%s}", decl);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return;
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
	unit_ctx.font_size_minimum = INTTOFIX(6);

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return;

	css_computed_flex_grow(res->styles[CSS_PSEUDO_ELEMENT_NONE], &grow);
	css_computed_flex_shrink(res->styles[CSS_PSEUDO_ELEMENT_NONE], &shrink);
	btype = css_computed_flex_basis(res->styles[CSS_PSEUDO_ELEMENT_NONE],
			&blen, &bunit);

	snprintf(got, sizeof(got), "%d/%d/%d", FIXTOINT(grow), FIXTOINT(shrink),
		btype == CSS_FLEX_BASIS_AUTO ? -1 :
		btype == CSS_FLEX_BASIS_SET ? FIXTOINT(blen) : -2);

	printf("%-34s -> %-12s%s
", decl, got,
		strcmp(got, want) ? "  <-- FAIL" : "");
	if (strcmp(got, want)) {
		printf("%-34s    want %s
", "", want);
		fails++;
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

/* Like chk(), but for a width that comes back as CSS_UNIT_CALC: resolve it
 * against a containing block of `basis` px, the way layout does. */
static int calc_width(const char *sheet_text, int vw, int basis);

static void chk_calc(const char *what, const char *sheet, int basis, int expect)
{
	int got = calc_width(sheet, 800, basis);

	printf("%-44s cb=%-5d width=%-5d (want %d)%s\n", what, basis, got,
		expect, got == expect ? "" : "   <-- FAIL");
	if (got != expect)
		fails++;
}

static int calc_width(const char *sheet_text, int vw, int basis)
{
	int r;
	calc_basis = basis;
	r = selected_width(sheet_text, vw);
	calc_basis = -1;
	return r;
}

/* Same, but with the element carrying an arbitrary class name -- tailwind's
 * arbitrary-value utilities put the whole declaration in the class, and the
 * matching selector escapes every non-ident character. */
static void chk_cls(const char *what, const char *cls, const char *sheet,
		int basis, int expect)
{
	lwc_string *save = s_x;
	int got;

	lwc_intern_string(cls, strlen(cls), &s_x);
	got = basis >= 0 ? calc_width(sheet, 800, basis) :
			selected_width(sheet, 800);
	s_x = save;

	printf("%-44s width=%-5d (want %d)%s
", what, got, expect,
		got == expect ? "" : "   <-- FAIL");
	if (got != expect)
		fails++;
}

/* Same again, with the element parented to one carrying `pcls`. */
static void chk_inherit(const char *what, const char *pcls, const char *cls,
		const char *sheet, int basis, int expect)
{
	lwc_string *save = s_x;
	int got;

	lwc_intern_string(cls, strlen(cls), &s_x);
	lwc_intern_string(pcls, strlen(pcls), &s_parent_cls);
	got = basis >= 0 ? calc_width(sheet, 800, basis) :
			selected_width(sheet, 800);
	s_parent_cls = NULL;
	s_x = save;

	printf("%-44s width=%-5d (want %d)%s\n", what, got, expect,
		got == expect ? "" : "   <-- FAIL");
	if (got != expect)
		fails++;
}

static void chk(const char *what, const char *sheet, int vw, int expect)
{
	int got = selected_width(sheet, vw);

	printf("%-44s vw=%-5d width=%-5d (want %d)%s\n", what, vw, got, expect,
		got == expect ? "" : "   <-- FAIL");
	if (got != expect)
		fails++;
}

static uint32_t seltotal;

/* Walk the rule list, descending into @media/@supports bodies -- the top-level
 * list counts a whole @media block as ONE rule. */
static void count_list(css_rule *list, uint32_t *rules, uint32_t *sel)
{
	css_rule *r;

	for (r = list; r != NULL; r = r->next) {
		(*rules)++;
		if (r->type == CSS_RULE_SELECTOR) {
			(*sel)++;
			seltotal += r->items;
		} else if (r->type == CSS_RULE_MEDIA) {
			count_list(((css_rule_media *) r)->first_child,
					rules, sel);
		}
	}
}

/* Parse a whole sheet and report how many rules libcss kept. Selectors it
 * cannot parse make it drop the rule silently, so this is the measure of how
 * much of a real site's CSS actually survives. */
static int count_rules(const char *path)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	FILE *f = fopen(path, "rb");
	char *src;
	long sz;
	size_t n;
	uint32_t rules = 0, sel = 0;

	seltotal = 0;

	if (f == NULL) {
		perror(path);
		return 2;
	}
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	src = malloc(sz + 1);
	n = fread(src, 1, sz, f);
	src[n] = 0;
	fclose(f);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return 2;
	css_stylesheet_append_data(sheet, (const uint8_t *) src, n);
	css_stylesheet_data_done(sheet);

	count_list(sheet->rule_list, &rules, &sel);
	printf("%s: %u bytes -> %u rules (%u selector rules, "
		"%u selectors)\n", path, (unsigned) n, rules, sel, seltotal);

	/* Parse + selection cost, so the price of expanding :is() lists into
	 * extra selectors can be measured rather than guessed. */
	{
		css_select_ctx *ctx;
		css_media media;
		css_unit_ctx unit_ctx;
		clock_t t0, t1;
		int k;

		t0 = clock();
		{
			css_stylesheet *s2;
			css_stylesheet_create(&params, &s2);
			css_stylesheet_append_data(s2, (const uint8_t *) src, n);
			css_stylesheet_data_done(s2);
			css_stylesheet_destroy(s2);
		}
		t1 = clock();
		printf("   parse:  %.0f ms\n",
			(double) (t1 - t0) * 1000.0 / CLOCKS_PER_SEC);

		css_select_ctx_create(&ctx);
		css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);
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

		t0 = clock();
		for (k = 0; k < 2000; k++) {
			css_select_results *r;
			if (css_select_style(ctx, (void *) 1, &unit_ctx,
					&media, NULL, &handler, NULL,
					&r) == CSS_OK)
				css_select_results_destroy(r);
		}
		t1 = clock();
		printf("   select: %.4f ms/element (2000 elements)\n",
			(double) (t1 - t0) * 1000.0 / CLOCKS_PER_SEC / 2000.0);
		css_select_ctx_destroy(ctx);
	}

	css_stylesheet_destroy(sheet);
	free(src);
	return 0;
}


/* Host harness: does a UA-origin sheet's element-name rule actually apply?
 *
 *   ./dsptest.exe <element> <sheet.css>
 *
 * Exists because `style { display: none; }` and `slot { display: contents; }`
 * from the port's default.css did not reach www.redhat.com's shadow-tree
 * elements, and the box dump could not say whether the rule failed to match or
 * was being outranked.
 */
int main(int argc, char **argv)
{
	const char *elem = (argc > 1) ? argv[1] : "style";
	/* The port's own UA sheet, so a bare ./dsptest.exe tests something. */
	const char *path = (argc > 2) ? argv[2] :
			"../netsurf-all-3.11/netsurf/frontends/kolibrios/res/default.css";
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	FILE *f;
	char *src;
	long sz;
	size_t n;
	uint8_t disp;

	lwc_intern_string(elem, strlen(elem), &s_div);
	lwc_intern_string("x", 1, &s_x);

	f = fopen(path, "rb");
	if (f == NULL) {
		perror(path);
		return 2;
	}
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	src = malloc(sz + 1);
	n = fread(src, 1, sz, f);
	src[n] = 0;
	fclose(f);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return 2;
	css_stylesheet_append_data(sheet, (const uint8_t *) src, n);
	css_stylesheet_data_done(sheet);

	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_UA, NULL);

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

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) {
		printf("select failed\n");
		return 2;
	}

	disp = css_computed_display_static(
			res->styles[CSS_PSEUDO_ELEMENT_NONE]);

	printf("<%s> vs %s: display = %u (%s)\n", elem, path,
		(unsigned) disp,
		disp == CSS_DISPLAY_NONE ? "none" :
		disp == CSS_DISPLAY_INLINE ? "inline" :
		disp == CSS_DISPLAY_BLOCK ? "block" :
		disp == CSS_DISPLAY_CONTENTS ? "contents" : "other");

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
	free(src);
	return 0;
}
