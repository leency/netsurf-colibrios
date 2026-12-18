/* Host harness: `::part()` matching in libcss.
 *
 * `::part()` is the one selector that deliberately crosses a shadow boundary:
 * a document rule reaches an element inside a component's tree, but only one
 * the component has named. Two things therefore have to be true at once, and
 * only a real selection run shows both:
 *
 *   - `x-card::part(label)` matches the inner element whose `part` attribute
 *     holds "label" and whose shadow host is an `x-card`;
 *   - nothing ELSE in that document sheet reaches inside the component.
 *
 * The mock tree:
 *
 *   <div class="page">                                   (1)  scope 0
 *     <x-card class="host">                              (2)  hosts 7
 *       #shadow      <div class="wrap" part="body">      (3)  scope 7
 *                      <span class="lbl" part="label a"> (4)  scope 7
 *     <x-other class="other">                            (5)  hosts 9
 *       #shadow      <div class="in" part="label">       (6)  scope 9
 *     <span class="loose" part="label">                  (7)  scope 0
 *
 * Each check names the element to select for and reports its computed `width`,
 * which the sheet sets only when the selector matched.
 *
 * Build & run:
 *   ./build-parttest.sh && ./parttest.exe
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <libcss/libcss.h>
#include "stylesheet.h"

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

/* --- the tree ------------------------------------------------------------ */

struct tnode {
	const char *tag;
	const char *cls;
	const char *part;	/* `part` attribute, NULL for none */
	uint32_t scope;		/* tree the node lives in, 0 = document */
	uint32_t host_scope;	/* tree the node hosts, 0 = none */
	int host;		/* shadow host, 0 = not in a shadow tree */
	int parent;
	int first_child;
	int next_sibling;
	int hover;
	lwc_string *i_tag;
	lwc_string *i_cls;
};

/* Index 0 is unused: nodes are passed to libcss as (void *)(intptr_t) index,
 * and NULL has to mean "no such node". */
static struct tnode tree[] = {
	{ NULL,      NULL,    NULL,      0, 0, 0, 0, 0, 0, 0, NULL, NULL },
	{ "div",     "page",  NULL,      0, 0, 0, 0, 2, 0, 0, NULL, NULL },
	{ "x-card",  "host",  NULL,      0, 7, 0, 1, 3, 5, 0, NULL, NULL },
	{ "div",     "wrap",  "body",    7, 0, 2, 2, 4, 0, 0, NULL, NULL },
	{ "span",    "lbl",   "label a", 7, 0, 2, 3, 0, 0, 1, NULL, NULL },
	{ "x-other", "other", NULL,      0, 9, 0, 1, 6, 7, 0, NULL, NULL },
	{ "div",     "in",    "label",   9, 0, 5, 5, 0, 0, 0, NULL, NULL },
	{ "span",    "loose", "label",   0, 0, 0, 1, 0, 0, 0, NULL, NULL },
};
#define N_NODES ((int) (sizeof(tree) / sizeof(tree[0])))

#define NODE(i)  ((void *) (size_t) (i))
#define INDEX(n) ((int) (size_t) (n))

static int prev_sibling(int i)
{
	int p = tree[i].parent, c;

	if (p == 0)
		return 0;
	for (c = tree[p].first_child; c != 0; c = tree[c].next_sibling) {
		if (tree[c].next_sibling == i)
			return c;
	}
	return 0;
}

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
	(void) pw;
	qname->ns = NULL;
	qname->name = lwc_string_ref(tree[INDEX(n)].i_tag);
	return CSS_OK;
}
static css_error node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	lwc_string **c;
	(void) pw;
	c = malloc(sizeof(*c));
	c[0] = lwc_string_ref(tree[INDEX(n)].i_cls);
	*classes = c;
	*n_classes = 1;
	return CSS_OK;
}
static css_error node_id(void *pw, void *n, lwc_string **id)
{
	(void) pw; (void) n; *id = NULL; return CSS_OK;
}
static css_error node_has_name(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	(void) pw;
	return lwc_string_caseless_isequal(qname->name, tree[INDEX(n)].i_tag,
			match) == lwc_error_ok ? CSS_OK : CSS_NOMEM;
}
static css_error node_has_class(void *pw, void *n,
		lwc_string *name, bool *match)
{
	(void) pw;
	return lwc_string_caseless_isequal(name, tree[INDEX(n)].i_cls,
			match) == lwc_error_ok ? CSS_OK : CSS_NOMEM;
}
static css_error named_ancestor_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	int i = tree[INDEX(n)].parent;

	*parent = NULL;
	for (; i != 0; i = tree[i].parent) {
		bool m = false;
		node_has_name(pw, NODE(i), qname, &m);
		if (m) {
			*parent = NODE(i);
			break;
		}
	}
	return CSS_OK;
}
static css_error named_parent_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	int i = tree[INDEX(n)].parent;
	bool m = false;

	*parent = NULL;
	if (i != 0) {
		node_has_name(pw, NODE(i), qname, &m);
		if (m)
			*parent = NODE(i);
	}
	return CSS_OK;
}
static css_error named_sibling_node(void *pw, void *n,
		const css_qname *qname, void **sibling)
{
	int i = prev_sibling(INDEX(n));
	bool m = false;

	*sibling = NULL;
	if (i != 0) {
		node_has_name(pw, NODE(i), qname, &m);
		if (m)
			*sibling = NODE(i);
	}
	return CSS_OK;
}
static css_error named_generic_sibling_node(void *pw, void *n,
		const css_qname *qname, void **sibling)
{
	int i = prev_sibling(INDEX(n));

	*sibling = NULL;
	for (; i != 0; i = prev_sibling(i)) {
		bool m = false;
		node_has_name(pw, NODE(i), qname, &m);
		if (m) {
			*sibling = NODE(i);
			break;
		}
	}
	return CSS_OK;
}
static css_error parent_node(void *pw, void *n, void **parent)
{
	int i = tree[INDEX(n)].parent;
	(void) pw;
	*parent = i != 0 ? NODE(i) : NULL;
	return CSS_OK;
}
static css_error sibling_node(void *pw, void *n, void **sibling)
{
	int i = prev_sibling(INDEX(n));
	(void) pw;
	*sibling = i != 0 ? NODE(i) : NULL;
	return CSS_OK;
}
static css_error node_first_child(void *pw, void *n, void **child)
{
	int i = tree[INDEX(n)].first_child;
	(void) pw;
	*child = i != 0 ? NODE(i) : NULL;
	return CSS_OK;
}
static css_error node_next_sibling(void *pw, void *n, void **sibling)
{
	int i = tree[INDEX(n)].next_sibling;
	(void) pw;
	*sibling = i != 0 ? NODE(i) : NULL;
	return CSS_OK;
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
	*match = tree[INDEX(n)].parent == 0;
	return CSS_OK;
}
static css_error node_count_siblings(void *pw, void *n,
		bool same_name, bool after, int32_t *count)
{
	int i = INDEX(n);
	(void) pw; (void) same_name;

	*count = 0;
	if (after) {
		for (i = tree[i].next_sibling; i != 0; i = tree[i].next_sibling)
			(*count)++;
	} else {
		for (i = prev_sibling(i); i != 0; i = prev_sibling(i))
			(*count)++;
	}
	return CSS_OK;
}
static css_error node_is_empty(void *pw, void *n, bool *match)
{
	(void) pw;
	*match = tree[INDEX(n)].first_child == 0;
	return CSS_OK;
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
	(void) pw;
	*match = tree[INDEX(n)].hover != 0;
	return CSS_OK;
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
static css_error node_scope(void *pw, void *n, uint32_t *scope,
		uint32_t *host_scope, uint32_t *slot_scopes,
		uint32_t *n_slot_scopes)
{
	(void) pw; (void) slot_scopes;
	*scope = tree[INDEX(n)].scope;
	*host_scope = tree[INDEX(n)].host_scope;
	*n_slot_scopes = 0;
	return CSS_OK;
}
static css_error node_shadow_host(void *pw, void *n, void **host)
{
	int i = tree[INDEX(n)].host;
	(void) pw;
	*host = i != 0 ? NODE(i) : NULL;
	return CSS_OK;
}
static css_error node_has_part(void *pw, void *n,
		lwc_string *name, bool *match)
{
	const char *p = tree[INDEX(n)].part;
	const char *want = lwc_string_data(name);
	size_t want_len = lwc_string_length(name);

	(void) pw;
	*match = false;

	while (p != NULL && *p != 0) {
		const char *tok;

		while (*p == ' ')
			p++;
		tok = p;
		while (*p != 0 && *p != ' ')
			p++;

		if ((size_t) (p - tok) == want_len &&
				memcmp(tok, want, want_len) == 0) {
			*match = true;
			break;
		}
	}
	return CSS_OK;
}

static css_select_handler handler = {
	CSS_SELECT_HANDLER_VERSION_4,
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
	parent_style, node_scope,
	node_first_child, node_next_sibling,
	node_shadow_host, node_has_part,
};

/* The same table with the part callbacks withheld, to check that a client
 * that has not moved up to handler version 4 degrades to "never matches"
 * rather than crashing. */
static css_select_handler handler_v3;


static int fails;

/* Tree scope the sheet under test is bound to. `::part()` only means anything
 * when the sheet and the node are in different trees, which is the document
 * sheet (0) reaching a shadow node. */
static uint32_t g_sheet_scope;

/* The client's shadow-tree count, handed to css_select_ctx_set_shadow_probe()
 * when non-NULL. */
static const unsigned int *g_probe;

/* Select for node \a subject with the given sheet and report its computed
 * `width` in px (-1 = auto). */
static int selected_width(const char *sheet_text, int subject,
		css_select_handler *h)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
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
	if (g_probe != NULL)
		css_select_ctx_set_shadow_probe(ctx, g_probe);
	css_select_ctx_append_sheet_scoped(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL,
			g_sheet_scope);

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
	unit_ctx.root_style = NULL;

	if (css_select_style(ctx, NODE(subject), &unit_ctx, &media, NULL,
			h, NULL, &res) != CSS_OK)
		return -5;

	type = css_computed_width(res->styles[CSS_PSEUDO_ELEMENT_NONE],
			&len, &unit);
	if (type == CSS_WIDTH_SET)
		out = FIXTOINT(len);

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
	return out;
}

/* Select for \a subject with TWO sheets bound to different tree scopes,
 * so that the cascade tree-context step can be exercised: the document
 * sheet (scope 0) and the component own sheet (scope 7) both reach the
 * host, and CSS Cascade 5 6.2 says the outer one wins normal declarations.
 */
static int selected_width2(const char *doc_text, const char *shadow_text,
		int subject)
{
	css_stylesheet_params params;
	css_stylesheet *doc = NULL, *shadow = NULL;
	css_select_ctx *ctx;
	css_select_results *res;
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

	if (css_stylesheet_create(&params, &doc) != CSS_OK)
		return -2;
	css_stylesheet_append_data(doc, (const uint8_t *) doc_text,
			strlen(doc_text));
	if (css_stylesheet_data_done(doc) != CSS_OK)
		return -3;

	if (css_stylesheet_create(&params, &shadow) != CSS_OK)
		return -2;
	css_stylesheet_append_data(shadow, (const uint8_t *) shadow_text,
			strlen(shadow_text));
	if (css_stylesheet_data_done(shadow) != CSS_OK)
		return -3;

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return -4;
	/* Document sheet first, as a browser appends them: a component sheet
	 * arrives when its element is met, so it is always the later of the
	 * two and would win every tie on source order alone. */
	css_select_ctx_append_sheet_scoped(ctx, doc, CSS_ORIGIN_AUTHOR, NULL, 0);
	css_select_ctx_append_sheet_scoped(ctx, shadow, CSS_ORIGIN_AUTHOR, NULL,
			7);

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
	unit_ctx.root_style = NULL;

	if (css_select_style(ctx, NODE(subject), &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return -5;

	type = css_computed_width(res->styles[CSS_PSEUDO_ELEMENT_NONE],
			&len, &unit);
	if (type == CSS_WIDTH_SET)
		out = FIXTOINT(len);

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(shadow);
	css_stylesheet_destroy(doc);
	return out;
}

#define N_PAGE  1
#define N_CARD  2
#define N_WRAP  3
#define N_LBL   4
#define N_OTHER 5
#define N_IN    6
#define N_LOOSE 7

static void chk_on(const char *what, int subject, const char *sheet,
		int expect)
{
	int got;

	g_sheet_scope = 0;
	got = selected_width(sheet, subject, &handler);

	printf("%-48s on .%-6s width=%-5d (want %d)%s\n", what,
		tree[subject].cls, got, expect,
		got == expect ? "" : "   <-- FAIL");
	if (got != expect)
		fails++;
}

static void chk2(const char *what, int subject, const char *doc,
		const char *shadow, int expect)
{
	int got = selected_width2(doc, shadow, subject);

	printf("%-48s on .%-6s width=%-5d (want %d)%s\n", what,
		tree[subject].cls, got, expect,
		got == expect ? "" : "   <-- FAIL");
	if (got != expect)
		fails++;
}

int main(void)
{
	int i;

	for (i = 1; i < N_NODES; i++) {
		lwc_intern_string(tree[i].tag, strlen(tree[i].tag),
				&tree[i].i_tag);
		lwc_intern_string(tree[i].cls, strlen(tree[i].cls),
				&tree[i].i_cls);
	}

	printf("--- a document rule reaches a named part ---\n");
	chk_on("x-card::part(label)", N_LBL,
			"x-card::part(label){width:10px}", 10);
	chk_on("x-card::part(body)", N_WRAP,
			"x-card::part(body){width:11px}", 11);
	chk_on(".host::part(label)", N_LBL,
			".host::part(label){width:12px}", 12);
	chk_on("bare ::part(label)", N_LBL,
			"::part(label){width:13px}", 13);
	chk_on("bare ::part(label) in the other tree", N_IN,
			"::part(label){width:14px}", 14);

	printf("--- and only that part, in only that tree ---\n");
	chk_on("x-card::part(label) on the body part", N_WRAP,
			"x-card::part(label){width:20px}", -1);
	chk_on("x-card::part(label) on the other component", N_IN,
			"x-card::part(label){width:21px}", -1);
	chk_on("x-other::part(label)", N_IN,
			"x-other::part(label){width:22px}", 22);
	chk_on("::part(nope)", N_LBL, "::part(nope){width:23px}", -1);
	/* Not in a shadow tree at all: `part` on a plain element is inert. */
	chk_on("::part(label) on a document element", N_LOOSE,
			"::part(label){width:24px}", -1);

	printf("--- the rest of the document sheet stays outside ---\n");
	/* This is the encapsulation half. The sheet is admitted for the shadow
	 * node because it contains a part rule; every other rule in it must
	 * still be refused. */
	chk_on("plain span rule alongside a part rule", N_LBL,
			"span{width:30px} ::part(nope){width:31px}", -1);
	chk_on("descendant rule alongside a part rule", N_LBL,
			".page span{width:32px} ::part(nope){width:33px}", -1);
	chk_on("part rule reaches where a plain one cannot", N_LBL,
			"span{width:34px} ::part(label){width:35px}", 35);

	printf("--- the argument is a token list ---\n");
	chk_on("::part(a), second token", N_LBL, "::part(a){width:40px}", 40);
	chk_on("::part(label a), both present", N_LBL,
			"::part(label a){width:41px}", 41);
	chk_on("::part(label b), one missing", N_LBL,
			"::part(label b){width:42px}", -1);
	chk_on("::part() is invalid", N_LBL, "::part(){width:43px}", -1);
	chk_on(":part(label) is invalid", N_LBL,
			":part(label){width:44px}", -1);

	printf("--- pseudo-classes after ::part() test the part element ---\n");
	chk_on("::part(label):hover", N_LBL,
			"::part(label):hover{width:50px}", 50);
	chk_on("::part(body):hover, not hovered", N_WRAP,
			"::part(body):hover{width:51px}", -1);
	chk_on("::part(label):not(.lbl)", N_LBL,
			"::part(label):not(.lbl){width:52px}", -1);
	chk_on("::part(label):is(.lbl,.zz)", N_LBL,
			"::part(label):is(.lbl,.zz){width:53px}", 53);

	printf("--- the compound on the left is the host ---\n");
	chk_on(".page x-card::part(label)", N_LBL,
			".page x-card::part(label){width:60px}", 60);
	chk_on(".zz x-card::part(label)", N_LBL,
			".zz x-card::part(label){width:61px}", -1);
	chk_on("x-card.host::part(label)", N_LBL,
			"x-card.host::part(label){width:62px}", 62);
	/* .wrap is the part element's PARENT, not its host. */
	chk_on(".wrap::part(label)", N_LBL,
			".wrap::part(label){width:63px}", -1);

	printf("--- specificity: ::part() counts as a pseudo-element ---\n");
	/* Both sides carry the same part step, so the host compound decides:
	 * a class outranks a tag however it is ordered. */
	chk_on("class host beats tag host", N_LBL,
			"x-card::part(label){width:70px}"
			".host::part(label){width:71px}", 71);
	chk_on("class host beats tag host, reversed", N_LBL,
			".host::part(label){width:72px}"
			"x-card::part(label){width:73px}", 72);

	printf("--- no scoped sheet at all: the probe keeps the boundary ---\n");
	/* A shadow tree with no <style> of its own puts no scoped sheet in the
	 * context, so libcss used to skip node_scope() entirely and let the
	 * document sheet in (tests/phshown.html). The probe is the client's
	 * "a shadow tree exists" count, read at selection time. */
	{
		static unsigned int armed;

		g_probe = &armed;
		armed = 1;
		chk_on("document rule, shadow tree without a sheet", N_LBL,
				"span{width:90px}", -1);
		chk_on("same rule still styles the document", N_LOOSE,
				"span{width:91px}", 91);
		armed = 0;
		chk_on("count at zero: document-only page as before", N_LOOSE,
				"span{width:92px}", 92);
		g_probe = NULL;
	}

	printf("--- a component's own sheet is unaffected ---\n");
	{
		int got;

		g_sheet_scope = 7;
		got = selected_width(".lbl{width:80px}", N_LBL, &handler);
		printf("%-48s on .%-6s width=%-5d (want %d)%s\n",
			"scoped sheet still styles its own tree", "lbl", got,
			80, got == 80 ? "" : "   <-- FAIL");
		if (got != 80)
			fails++;
	}

	printf("--- tree context outranks specificity (Cascade 5 6.2) ---\n");
	/* ibm.com <c4d-button-group>: the page class rule has to beat the
	 * component own `:host(...)` rule even though that is the more
	 * specific of the two.
	 *
	 * The shadow side is written with the rewrite's `:-ns-host` marker,
	 * because that is the only way a component sheet reaches its host now
	 * -- a plain compound describes the inside of the tree and is refused
	 * there (host_only). `:host(x-card.host)` rewrites to
	 * `x-card:-ns-host.host`, type selector first. */
	chk2("document class beats shadow :host compound", N_CARD,
			".host{width:10px}", "x-card:-ns-host.host{width:20px}",
			10);
	chk2("document tag beats shadow class", N_CARD,
			"x-card{width:11px}", ":-ns-host.host{width:21px}", 11);
	/* !important reverses it: that is the component one way to insist. */
	chk2("important reverses the order", N_CARD,
			".host{width:12px!important}",
			"x-card:-ns-host.host{width:22px!important}", 22);
	chk2("important shadow beats important document tag", N_CARD,
			"x-card{width:13px!important}",
			":-ns-host.host{width:23px!important}", 23);
	/* And the plain compound really is refused: this is the rule that
	 * used to let a component's whole sheet be matched against its own
	 * host. */
	chk2("a plain shadow compound no longer reaches the host", N_CARD,
			"", "x-card.host{width:29px}", -1);
	/* Nothing changes for a node the boundary is not crossed for: inside
	 * the shadow tree only the shadow sheet applies at all. */
	chk2("inside the tree, only the shadow sheet applies", N_WRAP,
			"div.wrap{width:14px}", ".wrap{width:24px}", 24);
	/* `::part()` is the outer tree reaching in, so it wins the same way. */
	chk2("::part() from the document beats the shadow rule", N_LBL,
			"x-card::part(label){width:15px}",
			"span.lbl{width:25px}", 15);

	printf("--- a client on handler version 3 never matches ---\n");
	handler_v3 = handler;
	handler_v3.handler_version = CSS_SELECT_HANDLER_VERSION_3;
	handler_v3.node_shadow_host = NULL;
	handler_v3.node_has_part = NULL;
	{
		int got;

		g_sheet_scope = 0;
		got = selected_width("::part(label){width:90px}", N_LBL,
				&handler_v3);
		printf("%-48s on .%-6s width=%-5d (want %d)%s\n",
			"handler v3 never matches", "lbl", got, -1,
			got == -1 ? "" : "   <-- FAIL");
		if (got != -1)
			fails++;
	}

	printf("\n%s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL", fails,
			fails == 1 ? "" : "s");

	return fails != 0;
}
