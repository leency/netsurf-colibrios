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

static lwc_string *s_div, *s_x, *s_class;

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
/* The tree is two nodes deep at most, and both are <div>, so a named lookup
 * is "is the caller asking for div, and is there a parent to hand back?".
 * Answering NULL unconditionally made every descendant selector unmatchable
 * -- `div .x` looked like an engine bug when it was this stub. */
static css_error named_ancestor_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	bool match = false;

	(void) pw;
	*parent = NULL;

	if (n == N_PARENT || s_parent_cls == NULL)
		return CSS_OK;
	if (lwc_string_caseless_isequal(qname->name, s_div, &match) !=
			lwc_error_ok)
		return CSS_NOMEM;
	if (match)
		*parent = N_PARENT;
	return CSS_OK;
}
static css_error named_parent_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	return named_ancestor_node(pw, n, qname, parent);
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
	/* The fake node carries exactly one attribute -- the class that
	 * node_classes() reports -- so `[class]` matches and nothing else
	 * does. Answering false for everything made `div[class]` untestable. */
	(void) pw; (void) n;
	return lwc_string_caseless_isequal(qname->name, s_class, match) ==
			lwc_error_ok ? CSS_OK : CSS_NOMEM;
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
static double mq_font_px;	/* != 0: override font_size_default */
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
	/* The port's default text size, not 16: a media query must resolve
	 * `rem` independently of it (see css_unit_len2px_mq). */
	unit_ctx.font_size_default = mq_font_px > 0 ?
			FLTTOFIX(mq_font_px) : INTTOFIX(16);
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
	{
		const char *dbg = getenv("CSSTEST_CURSOR");

		if (dbg != NULL) {
			lwc_string **urls = NULL;
			const css_computed_style *st = composed != NULL ?
					composed :
					res->styles[CSS_PSEUDO_ELEMENT_NONE];

			printf("cursor=0x%02x
",
			       css_computed_cursor(st, &urls));
		}
	}

	if (type == CSS_WIDTH_SET)
		out = FIXTOINT(len);
	if (type == CSS_WIDTH_SET && (unit == CSS_UNIT_CALC ||
			unit == CSS_UNIT_CALC_CQW) && calc_basis >= 0) {
		css_fixed r = 0;
		if (css_unit_calc_resolve(len, INTTOFIX(calc_basis), &r) ==
				CSS_OK)
			out = FIXTOINT(r);
		else
			out = -9;
	}
	if (type == CSS_WIDTH_SET && unit == CSS_UNIT_CQW &&
			calc_basis >= 0) {
		/* cqw is resolved by layout, against the query container --
		 * approximated here, as in the browser, by the containing
		 * block the caller passes as the basis. */
		out = FIXTOINT(FDIV(len * calc_basis, F_100));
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

/* --- border shorthand colour --------------------------------------------
 * `border: 1px solid <colour>`: an unparsable colour takes the WHOLE shorthand
 * down, so a colour function libcss does not know leaves border-style at
 * `none` and the border simply never draws. Report the computed border-top as
 * "<style>/<AARRGGBB>" (style 0 = none, 1 = solid, per CSS_BORDER_STYLE_*).
 */
static void chk_border(const char *decl, const char *want)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	css_color col = 0;
	char sheet_text[256], got[64];
	uint8_t style;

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
	if (css_stylesheet_data_done(sheet) != CSS_OK)
		return;

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return;
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(800);
	media.height = INTTOFIX(768);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(800);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);

	if (css_select_style(ctx, N_SELF, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return;

	style = css_computed_border_top_style(
			res->styles[CSS_PSEUDO_ELEMENT_NONE]);
	css_computed_border_top_color(res->styles[CSS_PSEUDO_ELEMENT_NONE],
			&col);

	snprintf(got, sizeof(got), "%d/%08x", (int) style, (unsigned) col);

	printf("%-58s %-16s (want %s)%s\n", decl, got, want,
		strcmp(got, want) == 0 ? "" : "   <-- FAIL");
	if (strcmp(got, want) != 0)
		fails++;

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

/* -font <sheet.css>: what font does the cascade give <div class="x"> and its
 * ::after? Acid3's `map::after { font: 20px/1 AcidAhemTest; content: "X" }`
 * is invisible in the reference rendering only because the Ahem-alike's X is
 * a solid white em block covering the fuchsia background behind it -- so
 * "there is a fuchsia rectangle at the top of the page" is either a cascade
 * question (the family never reached the pseudo's computed style) or a
 * frontend one (it did, and the face was not used). This answers the first
 * half without booting anything. */
static void dump_font(const css_computed_style *st, const char *what)
{
	lwc_string **fams = NULL;
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t generic;
	int i;

	if (st == NULL) {
		printf("%-8s (no style)\n", what);
		return;
	}

	generic = css_computed_font_family(st, &fams);
	css_computed_font_size(st, &len, &unit);

	printf("%-8s size=%g unit=%d generic=%u families=[", what,
	       FIXTOFLT(len), (int) unit, (unsigned) generic);
	for (i = 0; fams != NULL && fams[i] != NULL; i++)
		printf("%s%.*s", i ? ", " : "",
		       (int) lwc_string_length(fams[i]),
		       lwc_string_data(fams[i]));
	printf("]\n");
}

static int font_probe(const char *sheet_text)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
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
		return 2;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	if (css_stylesheet_data_done(sheet) != CSS_OK)
		return 3;

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return 4;
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(800);
	media.height = INTTOFIX(768);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(800);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.root_style = NULL;

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return 5;

	dump_font(res->styles[CSS_PSEUDO_ELEMENT_NONE], "element");
	dump_font(res->styles[CSS_PSEUDO_ELEMENT_BEFORE], "::before");
	dump_font(res->styles[CSS_PSEUDO_ELEMENT_AFTER], "::after");

	return 0;
}

int main(int argc, char **argv)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("class", 5, &s_class);
	lwc_intern_string("x", 1, &s_x);

	if (argc > 2 && strcmp(argv[1], "-font") == 0) {
		FILE *f = fopen(argv[2], "rb");
		char *src;
		long sz;

		if (f == NULL) {
			printf("cannot open %s\n", argv[2]);
			return 1;
		}
		fseek(f, 0, SEEK_END);
		sz = ftell(f);
		fseek(f, 0, SEEK_SET);
		src = malloc(sz + 1);
		if (fread(src, 1, sz, f) != (size_t) sz)
			return 1;
		src[sz] = '\0';
		fclose(f);

		return font_probe(src);
	}

	if (argc > 3 && strcmp(argv[1], "-f") == 0) {
		/* -f <sheet.css> <class>: select for <div class="<class>">
		 * against a real sheet and report the computed width
		 * (-1 = auto, i.e. the declaration never made it through). */
		FILE *f = fopen(argv[2], "rb");
		char *src;
		long sz;

		if (f == NULL) {
			printf("cannot open %s\n", argv[2]);
			return 1;
		}
		fseek(f, 0, SEEK_END);
		sz = ftell(f);
		fseek(f, 0, SEEK_SET);
		src = malloc(sz + 1);
		if (fread(src, 1, sz, f) != (size_t) sz)
			return 1;
		src[sz] = '\0';
		fclose(f);

		chk_cls(argv[3], argv[3], src, -1, 1);
		return fails != 0;
	}

	if (argc > 1) {
		int i;
		for (i = 1; i < argc; i++)
			count_rules(argv[i]);
		return 0;
	}

	/* Container query units. There is no container query support, so
	 * cqw/cqh/cqi/cqb/cqmin/cqmax are approximated by the matching
	 * VIEWPORT unit (viewport here is 800x768); the alternative was
	 * dropping the declaration, which cost x.com's avatar its
	 * `clamp(48px,25cqw,136px)` size and left it 400px wide.
	 *
	 * Not a percentage: the same value feeds tailwind's `size-*` into
	 * both width and height, and a percentage height against an
	 * indefinite containing block collapses to nothing. */
	/* Long fractional lengths, as minifiers emit them: font-awesome's
	 * `.fa-fw{width:1.28571429em}` survives the 22.10 fixed-point number
	 * parser intact (em lengths stay in em here -- NetSurf resolves them
	 * at layout -- so the check is only that the declaration is kept). */
	printf("--- long fractional numbers ---\n");
	chk("width:1.28571429em", ".x{width:1.28571429em}", 800, 1);
	chk("width:20.5714286px", ".x{width:20.5714286px}", 800, 20);

	/* A `rem` in a MEDIA QUERY is 16px whatever the reader's preferred text
	 * size: Media Queries 4 s1.3 resolves font-relative units against the
	 * INITIAL font size, and 16 is what responsive sheets are authored for.
	 * Sizing it by this port's 11pt default made 64rem worth 938px, so a
	 * 997px window took the desktop branch of breakpoints Chrome resolves
	 * as mobile -- paypal.com then served its QR-code row (a 118px
	 * placeholder over a transparent link) instead of the black
	 * "Get the App" pill.
	 *
	 * nscss_media_condition_matches() must agree exactly; hosttools/mqtest
	 * asserts the same numbers on that side. */
	printf("--- rem in @media ignores the default font size ---\n");
	mq_font_px = 14.667;
	chk("64rem at 997", "@media (min-width:64rem){.x{width:5px}}", 997, -1);
	chk("64rem at 1024", "@media (min-width:64rem){.x{width:5px}}", 1024, 5);
	chk("65em at 997", "@media (min-width:65em){.x{width:5px}}", 997, -1);
	chk("62rem at 997", "@media (min-width:62rem){.x{width:5px}}", 997, 5);
	mq_font_px = 0;

	printf("--- container query units ---\n");
	/* cqw/cqi carry CSS_UNIT_CQW, which layout resolves against the query
	 * container -- approximated, for want of @container support, by the
	 * containing block, which is what the cb= basis below stands for. With
	 * no basis the bare number comes back unchanged, exactly as a plain
	 * percentage does. */
	chk("width:25cqw", ".x{width:25cqw}", 800, 25);
	chk("width:50cqi", ".x{width:50cqi}", 800, 50);
	chk_calc("25cqw of a 400px container", ".x{width:25cqw}", 400, 100);
	chk_calc("100cqi of a 458px container", ".x{width:100cqi}", 458, 458);
	/* nbcnews' multistory headline: it has to fit beside its 147px
	 * thumbnail inside a 458px story item, not come out 842px (which is
	 * what a 997px viewport gave while cqw meant vw) and wrap under it. */
	chk_calc("calc(100cqw - 155px) in a 458px container",
			".x{width:calc(100cqw - 155px)}", 458, 303);
	/* x.com's avatar: a comparison survives to layout, and takes the same
	 * basis, so the clamp still bites at both ends. */
	chk_calc("clamp(48px,25cqw,136px) cb=800",
			".x{width:clamp(48px,25cqw,136px)}", 800, 136);
	chk_calc("clamp(48px,25cqw,136px) cb=400",
			".x{width:clamp(48px,25cqw,136px)}", 400, 100);
	chk_calc("clamp(48px,25cqw,136px) cb=100",
			".x{width:clamp(48px,25cqw,136px)}", 100, 48);
	/* The block-axis ones and the comparisons have no definite container
	 * size to measure against, so they stay viewport approximations:
	 * dropping them takes the whole declaration with them. */
	chk("width:10cqh", ".x{width:10cqh}", 800, 10);
	chk("width:10cqb", ".x{width:10cqb}", 800, 10);
	chk("width:30cqmin", ".x{width:30cqmin}", 800, 30);
	chk("width:30cqmax", ".x{width:30cqmax}", 800, 30);
	/* Inside a math function a viewport unit IS resolved, so these pin
	 * down which axis each maps to (viewport is <vw>x768). */
	chk("vh in clamp", ".x{width:clamp(0px,100vh,9999px)}", 800, 768);
	chk("vmin in clamp", ".x{width:clamp(0px,100vmin,9999px)}", 800, 768);
	chk("100cqh -> vh", ".x{width:clamp(0px,100cqh,9999px)}", 800, 768);
	chk("100cqb -> vb", ".x{width:clamp(0px,100cqb,9999px)}", 800, 768);
	chk("100cqmin -> vmin", ".x{width:clamp(0px,100cqmin,9999px)}",
			800, 768);
	chk("100cqmax -> vmax", ".x{width:clamp(0px,100cqmax,9999px)}",
			800, 800);
	/* Small / large / dynamic viewport units. They differ from vh/vw only
	 * in whether a retracting browser UI counts, which does not apply
	 * here, so each maps to the matching classic viewport unit. Rejecting
	 * them dropped the declaration, and meta.com's `height: 100svh` hero
	 * section collapsed to 0, clipping the hero image away. */
	printf("--- small/large/dynamic viewport units ---\n");
	chk("100svh -> vh", ".x{width:clamp(0px,100svh,9999px)}", 800, 768);
	chk("100lvh -> vh", ".x{width:clamp(0px,100lvh,9999px)}", 800, 768);
	chk("100dvh -> vh", ".x{width:clamp(0px,100dvh,9999px)}", 800, 768);
	chk("100svw -> vw", ".x{width:clamp(0px,100svw,9999px)}", 800, 800);
	chk("100dvw -> vw", ".x{width:clamp(0px,100dvw,9999px)}", 800, 800);
	chk("100dvi -> vw", ".x{width:clamp(0px,100dvi,9999px)}", 800, 800);
	chk("100dvb -> vh", ".x{width:clamp(0px,100dvb,9999px)}", 800, 768);
	chk("100svmin -> vmin", ".x{width:clamp(0px,100svmin,9999px)}",
			800, 768);
	chk("100dvmax -> vmax", ".x{width:clamp(0px,100dvmax,9999px)}",
			800, 800);
	chk("50svw bare", ".x{width:50svw}", 800, 50);
	/* neighbours that must stay invalid */
	chk("width:100xvh (invalid)", ".x{width:100xvh}", 800, -1);
	chk("width:100svq (invalid)", ".x{width:100svq}", 800, -1);
	chk("width:100svmid (invalid)", ".x{width:100svmid}", 800, -1);

	/* still nonsense, still rejected */
	chk("width:25cqz (invalid)", ".x{width:25cqz}", 800, -1);
	chk("width:25cq (invalid)", ".x{width:25cq}", 800, -1);
	/* The real thing: the custom property is declared by a tailwind
	 * arbitrary-value utility whose selector escapes every punctuation
	 * character, and consumed through `size-(--profile-avatar-size)`. */
	chk_cls("escaped class matches", "[--x:7px]",
		".\\[--x\\:7px\\]{width:9px}", -1, 9);
	chk_cls("escaped class, simple esc", "a:b",
		".a\\:b{width:9px}", -1, 9);
	chk_cls("escaped class, bracket", "[a]",
		".\\[a\\]{width:9px}", -1, 9);
	chk_cls("plain class + var", "p",
		".p{--x:7px}.p{width:var(--x)}", -1, 7);
	chk_cls("escaped-class defines --x",
		"[--x:7px]",
		".\\[--x\\:7px\\]{--x:7px}.\\[--x\\:7px\\]{width:var(--x)}",
		-1, 7);
	chk_cls("size-(--x) selector matches", "size-(--x)",
		".size-\\(--x\\){width:9px}", -1, 9);
	chk_cls("size-(--x) + same-element def", "size-(--x)",
		".size-\\(--x\\){--x:7px;width:var(--x)}", -1, 7);
	/* The shape the page actually has: the custom property is declared on
	 * an ANCESTOR and inherited down to the element that consumes it. */
	chk_inherit("inherited --x", "[--x:7px]", "size-(--x)",
		".\\[--x\\:7px\\]{--x:7px}"
		".size-\\(--x\\){width:var(--x);height:var(--x)}",
		-1, 7);
	chk_inherit("inherited calc()", "[--x]", "size-(--x)",
		".\\[--x\\]{--x:calc(50px)}"
		".size-\\(--x\\){width:var(--x)}", -1, 50);
	chk_inherit("inherited px, calc at use", "[--x]", "size-(--x)",
		".\\[--x\\]{--x:50px}"
		".size-\\(--x\\){width:calc(var(--x) + 10px)}", -1, 60);
	chk_inherit("inherited min()", "[--x]", "size-(--x)",
		".\\[--x\\]{--x:min(50px,60px)}"
		".size-\\(--x\\){width:var(--x)}", -1, 50);
	chk_inherit("inherited clamp, all px", "[--x]", "size-(--x)",
		".\\[--x\\]{--x:clamp(48px,50px,136px)}"
		".size-\\(--x\\){width:var(--x);height:var(--x)}",
		-1, 50);
	chk_inherit("inherited clamp with vw", "[--x]", "size-(--x)",
		".\\[--x\\]{--x:clamp(48px,25vw,136px)}"
		".size-\\(--x\\){width:var(--x);height:var(--x)}",
		-1, 136);
	/* cqw wants a basis now, so these pass one: 25% of 544 is 136 and
	 * the clamp still lands on its upper bound. */
	chk_inherit("inherited clamp with cqw", "[--x]", "size-(--x)",
		".\\[--x\\]{--x:clamp(48px,25cqw,136px)}"
		".size-\\(--x\\){width:var(--x);height:var(--x)}",
		544, 136);
	/* A var() inside an inherited custom property resolves on the
	 * element that DECLARED it (css-variables-1 2.3). music.youtube.com
	 * under 615px: html says `--sw: var(--cw)`, the search page says
	 * `--cw: var(--sw)` -- no cycle, the page's --cw is html's calc(). */
	chk_inherit("ytm: inherited var() resolves at origin", "p", "c",
		".p{--cw:calc(100px - 30px);--sw:var(--cw)}"
		".c{--cw:var(--sw);width:var(--cw)}", -1, 70);
	/* The classic gotcha, Chrome's way: a child's re-declaration of
	 * --accent does NOT reach into --btn declared on the parent. */
	chk_inherit("inherited var() ignores child redefinition", "p", "c",
		".p{--accent:10px;--btn:var(--accent)}"
		".c{--accent:20px;width:var(--btn)}", -1, 10);
	/* ...but a self-reference on the origin is still a cycle: invalid,
	 * fallback NOT consulted, so the consumer's own fallback wins. */
	chk_inherit("inherited self-cycle stays invalid", "p", "c",
		".p{--x:var(--x,absolute)}"
		".c{width:var(--x,5px)}", -1, 5);
	chk_inherit("x.com avatar, inherited",
		"[--profile-avatar-size:clamp(48px,25cqw,136px)]",
		"size-(--profile-avatar-size)",
		".\\[--profile-avatar-size\\:clamp\\(48px\\,25cqw\\,136px\\)\\]"
		"{--profile-avatar-size:clamp(48px, 25cqw, 136px)}"
		".size-\\(--profile-avatar-size\\)"
		"{width:var(--profile-avatar-size);"
		"height:var(--profile-avatar-size)}",
		544, 136);
	/* the regression that made the avatar vanish: same value, read as a
	 * HEIGHT, inside a containing block of indefinite height */
	want_height = 1;
	chk_inherit("x.com avatar height, inherited",
		"[--profile-avatar-size:clamp(48px,25cqw,136px)]",
		"size-(--profile-avatar-size)",
		".\\[--profile-avatar-size\\:clamp\\(48px\\,25cqw\\,136px\\)\\]"
		"{--profile-avatar-size:clamp(48px, 25cqw, 136px)}"
		".size-\\(--profile-avatar-size\\)"
		"{width:var(--profile-avatar-size);"
		"height:var(--profile-avatar-size)}",
		544, 136);
	want_height = 0;

	chk_cls("x.com avatar, verbatim",
		"[--profile-avatar-size:clamp(48px,25cqw,136px)]",
		".\\[--profile-avatar-size\\:clamp\\(48px\\,25cqw\\,136px\\)\\]"
		"{--profile-avatar-size:clamp(48px, 25cqw, 136px)}"
		".\\[--profile-avatar-size\\:clamp\\(48px\\,25cqw\\,136px\\)\\]"
		"{width:var(--profile-avatar-size)}",
		544, 136);
	printf("\n");

	/* Logical sizing, aliased onto the physical box (horizontal-tb only,
	 * which is all we lay out). redhat.com hides the label beside each
	 * header icon with
	 * `#summary-text{inline-size:1px;block-size:1px;overflow:hidden}`;
	 * dropped, every label printed over its icon at full size. */
	printf("--- logical sizing ---\n");
	chk("inline-size:5px", ".x{inline-size:5px}", -1, 5);
	/* min/max are layout's business, so the harness can only check they
	 * parse without swallowing the declaration beside them. */
	chk("min-inline-size beside width",
			".x{min-inline-size:5px;width:9px}", -1, 9);
	chk("max-inline-size beside width",
			".x{max-inline-size:5px;width:9px}", -1, 9);
	/* later declaration wins, either spelling */
	chk("width then inline-size", ".x{width:3px;inline-size:9px}", -1, 9);
	chk("inline-size then width", ".x{inline-size:9px;width:3px}", -1, 3);
	chk("inline-size:auto", ".x{width:9px;inline-size:auto}", -1, -1);
	want_height = 1;
	chk("block-size:5px", ".x{block-size:5px}", -1, 5);
	chk("min-block-size beside height",
			".x{min-block-size:5px;height:9px}", -1, 9);
	chk("max-block-size beside height",
			".x{max-block-size:5px;height:9px}", -1, 9);
	want_height = 0;
	printf("\n");

	printf("--- flex shorthand ---\n");
	/* Gitea's search field: shrink 0, basis auto */
	chk_flex("flex:1 0 auto", "1/0/-1");
	chk_flex("flex:1 1 auto", "1/1/-1");
	chk_flex("flex:0 0 auto", "0/0/-1");
	chk_flex("flex:1 1 0%", "1/1/0");
	chk_flex("flex:3 1 0px", "3/1/0");	/* the grid->flex injection */
	chk_flex("flex:2 3", "2/3/0");		/* omitted basis -> 0 */
	chk_flex("flex:1", "1/1/0");
	chk_flex("flex:auto", "1/1/-1");
	chk_flex("flex:none", "0/0/-1");
	chk_flex("flex:100px", "1/1/100");	/* lone basis -> grow/shrink 1 */
	chk_flex("flex:1 100px", "1/1/100");
	/* initial values survive a malformed shorthand */
	chk_flex("flex:red", "0/1/-1");
	printf("
");

	/* CSS Color 5 relative colour syntax. habr.com's article labels are
	 * `1px solid hsl(from var(--label-deluge) h s l / 40%)`. */
	chk_border("border:1px solid #6667a3", "5/ff6667a3");
	chk_border("border:1px solid rgb(from #6667a3 r g b)", "5/ff6667a3");
	chk_border("border:1px solid rgb(from #6667a3 r g b / 50%)",
			"5/806667a3");
	chk_border("border:1px solid rgb(from #6667a3 255 g b)",
			"5/ffff67a3");
	chk_border("border:1px solid rgb(from #6667a3 r none b)",
			"5/ff6600a3");
	/* the sRGB->HSL->sRGB round trip is exact: it runs in double now */
	chk_border("border:1px solid hsl(from #6667a3 h s l)", "5/ff6667a3");
	chk_border("border:1px solid hsl(from #6667a3 h s l / 40%)",
			"5/666667a3");
	chk_border("border:1px solid hsl(from #6667a3 h s l / alpha)",
			"5/ff6667a3");
	/* every space the absolute functions can express, the relative form
	 * can too -- and the components may be arithmetic over the channels */
	chk_border("border:1px solid oklch(from #6667a3 l c h)", "5/ff6667a3");
	chk_border("border:1px solid lab(from #6667a3 l a b)", "5/ff6667a3");
	chk_border("border:1px solid hwb(from #6667a3 h w b)", "5/ff6667a3");
	chk_border("border:1px solid color(from #6667a3 srgb r g b)",
			"5/ff6667a3");
	/* lightness forced to zero keeps the chroma, so the result is out of
	 * gamut and clips to very nearly black rather than exactly to it */
	chk_border("border:1px solid oklch(from #6667a3 calc(l * 0) c h)",
			"5/ff010009");
	/* `/` introduces the alpha here; it is only a division inside calc() */
	chk_border("border:1px solid oklch(from #6667a3 l c h / 50%)",
			"5/806667a3");
	printf("
");

	/* --- CSS Color 4: angle units on a hue --------------------------- */
	chk_border("border:1px solid hsl(210 50% 40%)", "5/ff336699");
	chk_border("border:1px solid hsl(210deg 50% 40%)", "5/ff336699");
	chk_border("border:1px solid hsl(0.5833333turn 50% 40%)",
			"5/ff336699");
	chk_border("border:1px solid hsl(233.33grad 50% 40%)", "5/ff336699");
	chk_border("border:1px solid hsl(3.66519rad 50% 40%)", "5/ff336699");
	chk_border("border:1px solid hsl(210, 50%, 40%)", "5/ff336699");
	/* an angle is a hue and nothing else */
	chk_border("border:1px solid rgb(10deg 20 30)", "1/00000000");
	chk_border("border:1px solid hsl(210 50deg 40%)", "1/00000000");
	chk_border("border:1px solid hsl(210 50% 40% / 1deg)", "1/00000000");
	chk_border("border:1px solid hsl(50% 50% 40%)", "1/00000000");
	printf("
");

	/* --- named colour added by Color 4 -------------------------------- */
	chk_border("border:1px solid rebeccapurple", "5/ff663399");
	printf("
");

	/* --- CSS Color 4: perceptual and CIE spaces ----------------------- */
	/* oklch(0.7 0.15 250) is the shape Tailwind 4 emits for every palette
	 * entry. Reference values from the CSS Color 4 sample conversions. */
	chk_border("border:1px solid oklch(0.7 0.15 250)", "5/ff4ba3f7");
	chk_border("border:1px solid oklch(70% 0.15 250)", "5/ff4ba3f7");
	chk_border("border:1px solid oklch(0.7 0.15 250 / 50%)",
			"5/804ba3f7");
	chk_border("border:1px solid oklch(0.7 0.15 250deg)", "5/ff4ba3f7");
	/* white and black must survive the round trip exactly */
	chk_border("border:1px solid oklch(1 0 0)", "5/ffffffff");
	chk_border("border:1px solid oklch(0 0 0)", "5/ff000000");
	chk_border("border:1px solid oklab(0.7 0 0)", "5/ff9e9e9e");
	chk_border("border:1px solid lab(100% 0 0)", "5/ffffffff");
	chk_border("border:1px solid lab(0% 0 0)", "5/ff000000");
	chk_border("border:1px solid lch(50% 0 0)", "5/ff777777");
	/* out of gamut clips per channel rather than failing */
	chk_border("border:1px solid oklch(0.9 0.4 140)", "5/ff00ff00");
	/* `none` is a missing channel, read as zero */
	chk_border("border:1px solid oklch(0.7 none 250)", "5/ff9e9e9e");
	printf("
");

	/* --- CSS Color 4: hwb() ------------------------------------------- */
	chk_border("border:1px solid hwb(0 0% 0%)", "5/ffff0000");
	chk_border("border:1px solid hwb(210 20% 30%)", "5/ff3373b3");
	chk_border("border:1px solid hwb(210deg 20% 30% / 50%)",
			"5/803373b3");
	/* white + black over 100% degenerates to their grey ratio */
	chk_border("border:1px solid hwb(120 60% 60%)", "5/ff808080");
	printf("
");

	/* --- CSS Color 4: color() ----------------------------------------- */
	chk_border("border:1px solid color(srgb 1 0 0)", "5/ffff0000");
	chk_border("border:1px solid color(srgb 0.4 0.4 0.64)",
			"5/ff6666a3");
	chk_border("border:1px solid color(srgb-linear 1 1 1)",
			"5/ffffffff");
	chk_border("border:1px solid color(display-p3 1 1 1)", "5/ffffffff");
	chk_border("border:1px solid color(display-p3 0 1 0)", "5/ff00ff00");
	chk_border("border:1px solid color(xyz-d65 0 0 0)", "5/ff000000");
	chk_border("border:1px solid color(srgb 1 0 0 / 25%)", "5/40ff0000");
	/* spaces this parser will not pretend to know */
	chk_border("border:1px solid color(prophoto-rgb 1 0 0)",
			"1/00000000");
	printf("
");

	/* --- CSS Color 5: color-mix() ------------------------------------- */
	chk_border("border:1px solid color-mix(in srgb, white, black)",
			"5/ff808080");
	chk_border("border:1px solid color-mix(in srgb, red 100%, blue)",
			"5/ffff0000");
	chk_border("border:1px solid color-mix(in srgb, red 0%, blue)",
			"5/ff0000ff");
	chk_border("border:1px solid color-mix(in srgb, red 25%, blue)",
			"5/ff4000bf");
	/* one percentage implies the other's complement */
	chk_border("border:1px solid color-mix(in srgb, red 25%, blue 75%)",
			"5/ff4000bf");
	/* a leading percentage is the same thing */
	chk_border("border:1px solid color-mix(in srgb, 25% red, blue)",
			"5/ff4000bf");
	/* percentages summing under 100 take the shortfall off alpha */
	chk_border("border:1px solid color-mix(in srgb, red 20%, blue 20%)",
			"5/66800080");
	chk_border("border:1px solid color-mix(in oklab, white, black)",
			"5/ff636363");
	/* a hue takes the shorter arc: 350 -> 10 crosses zero, not 180 */
	chk_border("border:1px solid "
			"color-mix(in hsl, hsl(350 100% 50%), "
			"hsl(10 100% 50%))", "5/ffff0000");
	chk_border("border:1px solid "
			"color-mix(in oklch, red, blue)", "5/ffba00c2");
	chk_border("border:1px solid "
			"color-mix(in oklch shorter hue, red, blue)",
			"5/ffba00c2");
	/* the mixed-in colour may itself be any colour value */
	chk_border("border:1px solid "
			"color-mix(in srgb, #ff0000 50%, oklch(0 0 0))",
			"5/ff800000");
	chk_border("border:1px solid color-mix(in srgb, red)", "1/00000000");
	chk_border("border:1px solid color-mix(red, blue)", "1/00000000");
	chk_border("border:1px solid color-mix(in rec2020, red, blue)",
			"1/00000000");
	printf("
");

	/* --- CSS Color 4: system colours ---------------------------------- */
	chk_border("border:1px solid Canvas", "5/ffffffff");
	chk_border("border:1px solid CanvasText", "5/ff000000");
	chk_border("border:1px solid buttonface", "5/ffefefef");
	chk_border("border:1px solid AccentColor", "5/ff0075ff");
	chk_border("border:1px solid LinkText", "5/ff0000ee");
	chk_border("border:1px solid GrayText", "5/ff808080");
	/* the CSS2 spellings stay unknown */
	chk_border("border:1px solid ThreeDFace", "1/00000000");
	printf("
");

	/* baseline: the level 3 spelling everyone agrees on */
	chk("min-width:960px", ".x{width:10px}@media (min-width:960px)"
			"{.x{width:100px}}", 997, 100);
	chk("min-width:960px", ".x{width:10px}@media (min-width:960px)"
			"{.x{width:100px}}", 800, 10);

	/* the level 4 range spelling every modern site now emits */
	chk("(width>=960px)", ".x{width:10px}@media (width>=960px)"
			"{.x{width:100px}}", 997, 100);
	chk("(width>=960px)", ".x{width:10px}@media (width>=960px)"
			"{.x{width:100px}}", 800, 10);
	chk("screen and (width>=960px)", ".x{width:10px}"
			"@media screen and (width>=960px){.x{width:100px}}",
			997, 100);
	chk("(width<=959px)", ".x{width:10px}@media (width<=959px)"
			"{.x{width:100px}}", 997, 10);
	chk("(width<=959px)", ".x{width:10px}@media (width<=959px)"
			"{.x{width:100px}}", 800, 100);
	/* boundaries: >= includes, > excludes */
	chk("(width>=960px) at 960", ".x{width:10px}@media (width>=960px)"
			"{.x{width:100px}}", 960, 100);
	chk("(width>960px) at 960", ".x{width:10px}@media (width>960px)"
			"{.x{width:100px}}", 960, 10);
	chk("(width<=960px) at 960", ".x{width:10px}@media (width<=960px)"
			"{.x{width:100px}}", 960, 100);
	chk("(width<960px) at 960", ".x{width:10px}@media (width<960px)"
			"{.x{width:100px}}", 960, 10);
	/* value-first and two-sided */
	chk("(960px<=width)", ".x{width:10px}@media (960px<=width)"
			"{.x{width:100px}}", 997, 100);
	chk("(400px<=width<=900px)", ".x{width:10px}"
			"@media (400px<=width<=900px){.x{width:100px}}",
			997, 10);
	chk("(400px<=width<=1200px)", ".x{width:10px}"
			"@media (400px<=width<=1200px){.x{width:100px}}",
			997, 100);
	chk("and-chained ranges", ".x{width:10px}"
			"@media screen and (width>=960px) and (width<=1279px)"
			"{.x{width:100px}}", 997, 100);
	chk("and-chained ranges", ".x{width:10px}"
			"@media screen and (width>=960px) and (width<=1279px)"
			"{.x{width:100px}}", 1400, 10);

	/* Nested @media. bbc.com/sport emits its responsive padding as
	 * `@media (min-width:0){.Wrap{padding:0 8px}
	 *  @media (min-width:25rem){.Wrap{padding:0 16px}}}`, so a parser that
	 * cannot descend into the inner block loses the padding entirely. */
	printf("\n--- nested @media ---\n");
	chk("outer only", ".x{width:10px}"
			"@media (min-width:0){.x{width:50px}}", 997, 50);
	chk("nested inner matches", ".x{width:10px}"
			"@media (min-width:0){.x{width:50px}"
			"@media (min-width:25rem){.x{width:100px}}}", 997, 100);
	chk("nested inner fails", ".x{width:10px}"
			"@media (min-width:0){.x{width:50px}"
			"@media (min-width:2000px){.x{width:100px}}}", 997, 50);
	chk("rule after nested block", ".x{width:10px}"
			"@media (min-width:0){"
			"@media (min-width:25rem){.x{width:100px}}"
			".x{width:70px}}", 997, 70);

	/* @supports. An unknown at-rule is skipped whole, so before this was
	 * implemented every rule inside one was lost -- which is how
	 * ebay.com's item carousel came to be 6000px wide: its
	 * `overflow-x:auto` sits inside
	 * `@supports ((scroll-snap-align: start) or ...)`. */
	printf("\n--- @supports ---\n");
	chk("supported decl", ".x{width:10px}"
			"@supports (display:block){.x{width:100px}}",
			997, 100);
	chk("unsupported value", ".x{width:10px}"
			"@supports (display:zzz){.x{width:100px}}", 997, 10);
	chk("unknown property", ".x{width:10px}"
			"@supports (frobnicate:1){.x{width:100px}}", 997, 10);
	chk("custom property", ".x{width:10px}"
			"@supports (--foo:bar){.x{width:100px}}", 997, 100);
	chk("not, unsupported", ".x{width:10px}"
			"@supports not (display:zzz){.x{width:100px}}",
			997, 100);
	chk("not, supported", ".x{width:10px}"
			"@supports not (display:block){.x{width:100px}}",
			997, 10);
	chk("or, one supported", ".x{width:10px}"
			"@supports ((display:zzz) or (display:block))"
			"{.x{width:100px}}", 997, 100);
	chk("or, none supported", ".x{width:10px}"
			"@supports ((display:zzz) or (frob:1))"
			"{.x{width:100px}}", 997, 10);
	chk("and, both supported", ".x{width:10px}"
			"@supports ((display:block) and (color:red))"
			"{.x{width:100px}}", 997, 100);
	chk("and, one unsupported", ".x{width:10px}"
			"@supports ((display:block) and (display:zzz))"
			"{.x{width:100px}}", 997, 10);
	chk("top-level and", ".x{width:10px}"
			"@supports (display:block) and (color:red)"
			"{.x{width:100px}}", 997, 100);
	chk("mixed and/or is invalid", ".x{width:10px}"
			"@supports (display:block) or (color:red) "
			"and (display:zzz){.x{width:100px}}", 997, 10);
	chk("unknown function", ".x{width:10px}"
			"@supports frobnicate(1){.x{width:100px}}", 997, 10);
	chk("not unknown function", ".x{width:10px}"
			"@supports not frobnicate(1){.x{width:100px}}",
			997, 100);
	chk("selector() supported", ".x{width:10px}"
			"@supports selector(a:hover){.x{width:100px}}",
			997, 100);
	chk("selector() unsupported", ".x{width:10px}"
			"@supports selector(a::-webkit-scrollbar)"
			"{.x{width:100px}}", 997, 10);
	chk("!important in test", ".x{width:10px}"
			"@supports (display:block!important){.x{width:100px}}",
			997, 100);
	chk("rule after @supports", ".x{width:10px}"
			"@supports (display:zzz){.x{width:100px}}"
			".x{width:70px}", 997, 70);
	chk("nested @media inside", ".x{width:10px}"
			"@supports (display:block){"
			"@media (min-width:0){.x{width:100px}}}", 997, 100);
	chk("nested @media, no match", ".x{width:10px}"
			"@supports (display:block){"
			"@media (min-width:2000px){.x{width:100px}}}",
			997, 10);
	chk("@supports inside @media", ".x{width:10px}"
			"@media (min-width:0){"
			"@supports (display:block){.x{width:100px}}}",
			997, 100);
	chk("@supports inside @media, false", ".x{width:10px}"
			"@media (min-width:0){"
			"@supports (display:zzz){.x{width:100px}}}",
			997, 10);
	chk("nested inside failed @supports", ".x{width:10px}"
			"@supports (display:zzz){"
			"@media (min-width:0){.x{width:100px}}}", 997, 10);
	/* CSS Scroll Snap, which is what ebay's guard actually asks about */
	chk("scroll-snap-align supported", ".x{width:10px}"
			"@supports (scroll-snap-align:start){.x{width:100px}}",
			997, 100);
	chk("scroll-snap-align: bad value", ".x{width:10px}"
			"@supports (scroll-snap-align:sideways)"
			"{.x{width:100px}}", 997, 10);
	chk("scroll-snap-type supported", ".x{width:10px}"
			"@supports (scroll-snap-type:x proximity)"
			"{.x{width:100px}}", 997, 100);
	chk("scroll-snap-type: bad value", ".x{width:10px}"
			"@supports (scroll-snap-type:sideways)"
			"{.x{width:100px}}", 997, 10);
	/* a declaration beside them must survive: a parser that mis-consumes
	 * the value swallows the rest of the block */
	chk("decl after scroll-snap-type",
			".x{scroll-snap-type:x mandatory;width:100px}",
			997, 100);
	chk("decl after two-value align",
			".x{scroll-snap-align:start end;width:100px}",
			997, 100);
	chk("decl after one-value align",
			".x{scroll-snap-align:center;width:100px}", 997, 100);
	chk("bad scroll-snap-type drops only itself",
			".x{width:100px;scroll-snap-type:1px}", 997, 100);

	/* the shape ebay.com actually emits */
	chk("ebay carousel guard", ".x{width:10px}"
			"@supports ((-webkit-scroll-snap-coordinate: 0 0) or "
			"(-ms-scroll-snap-coordinate: 0 0) or "
			"(scroll-snap-coordinate: 0 0) or "
			"(scroll-snap-align: start)){.x{width:100px}}",
			997, 100);

	/* Selector syntax libcss may or may not accept. The element is a bare
	 * <div class="x">, so every one of these SHOULD apply; a 10 means the
	 * whole rule was dropped at parse time. CNN puts a
	 * `body:not(.a.b):not(.c.d)` guard in front of essentially every
	 * layout rule, so this decides whether the page can lay out at all. */
	printf("\n--- selector support ---\n");
	chk(":not(simple)", ".x{width:10px}.x:not(.zz){width:100px}",
			997, 100);
	chk(":not(compound)", ".x{width:10px}.x:not(.zz.yy){width:100px}",
			997, 100);
	/* A compound `:not()` on the ANCESTOR half of a descendant selector.
	 * It needs a parent to match against -- the bare chk() tree has none,
	 * so this asked for 100px from a rule that could never apply. */
	chk_inherit("descendant of ancestor", "pp", "x", ".x{width:10px}"
			"div .x{width:100px}", -1, 100);
	chk_inherit("ancestor:not(simple) prefix", "pp", "x", ".x{width:10px}"
			"div:not(.zz) .x{width:100px}", -1, 100);
	chk_inherit("ancestor:not(a.b) prefix", "pp", "x", ".x{width:10px}"
			"div:not(.p.q) .x{width:100px}", -1, 100);
	chk(":is(list)", ".x{width:10px}:is(.x,.zz){width:100px}", 997, 100);
	/* `:where()` has zero specificity, so a competing `.x` rule would
	 * decide this rather than whether the selector parsed at all. */
	chk(":where(list)", ":where(.x,.zz){width:100px}", 997, 100);
	chk(":has()", ".x{width:10px}.x:has(.zz){width:10px}", 997, 10);
	chk("attr selector", ".x{width:10px}div[class]{width:100px}", 997, 100);

	printf("\n%s (%d failures)\n", fails ? "FAILED" : "ok", fails);
	return fails != 0;
}
