/* Host harness: `:has()` relational selector matching in libcss.
 *
 * Unlike istest.c, this one needs a real tree -- `:has()` is the only selector
 * that looks forwards -- so the handler is backed by a small static DOM:
 *
 *   <div class="root">          (1)
 *     <p class="z"/>            (8)
 *     <div class="a">           (2)
 *       <span class="b"/>       (3)
 *       <div class="e">         (6)
 *         <span class="f"/>     (7)
 *       </div>
 *     </div>
 *     <p class="c"/>            (4)
 *     <p class="d"/>            (5)
 *   </div>
 *
 * The .e/.f branch gives descendant chains two candidate <div> ancestors,
 * and .z gives only the OUTER one a preceding sibling: together they pin
 * down the match_chain_tail() backtracking rules -- when the nearest
 * candidate fails, whether trying the next one can be skipped depends on
 * what the next link is anchored to.
 *
 * Each check names the element to select for and reports its computed `width`,
 * which the sheet sets only when the selector matched.
 *
 * Build & run:
 *   ./build-hastest.sh && ./hastest.exe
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
	int parent;
	int first_child;
	int next_sibling;
	lwc_string *i_tag;
	lwc_string *i_cls;
};

/* Index 0 is unused: nodes are passed to libcss as (void *)(intptr_t) index,
 * and NULL has to mean "no such node". */
static struct tnode tree[] = {
	{ NULL,   NULL,   0, 0, 0, NULL, NULL },
	{ "div",  "root", 0, 8, 0, NULL, NULL },
	{ "div",  "a",    1, 3, 4, NULL, NULL },
	{ "span", "b",    2, 0, 6, NULL, NULL },
	{ "p",    "c",    1, 0, 5, NULL, NULL },
	{ "p",    "d",    1, 0, 0, NULL, NULL },
	{ "div",  "e",    2, 7, 0, NULL, NULL },
	{ "span", "f",    6, 0, 0, NULL, NULL },
	{ "p",    "z",    1, 0, 2, NULL, NULL },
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
static css_error node_scope(void *pw, void *n, uint32_t *scope,
		uint32_t *host_scope, uint32_t *slot_scopes,
		uint32_t *n_slot_scopes)
{
	(void) pw; (void) n; (void) slot_scopes;
	*scope = 0; *host_scope = 0; *n_slot_scopes = 0;
	return CSS_OK;
}

static css_select_handler handler = {
	CSS_SELECT_HANDLER_VERSION_3,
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
};

/* The same table with the forward callbacks withheld, to check that a client
 * that has not moved up to handler version 3 degrades to "never matches"
 * rather than crashing. */
static css_select_handler handler_v2;


static int fails;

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

static void chk_on(const char *what, int subject, const char *sheet,
		int expect)
{
	int got = selected_width(sheet, subject, &handler);

	printf("%-46s on .%-5s width=%-5d (want %d)%s\n", what,
		tree[subject].cls, got, expect,
		got == expect ? "" : "   <-- FAIL");
	if (got != expect)
		fails++;
}

/* Most checks are about the root, which is the element with a subtree. */
static void chk(const char *what, const char *sheet, int expect)
{
	chk_on(what, 1, sheet, expect);
}

#define N_ROOT 1
#define N_A    2
#define N_B    3
#define N_C    4
#define N_D    5
#define N_E    6
#define N_F    7

int main(void)
{
	int i;

	for (i = 1; i < N_NODES; i++) {
		lwc_intern_string(tree[i].tag, strlen(tree[i].tag),
				&tree[i].i_tag);
		lwc_intern_string(tree[i].cls, strlen(tree[i].cls),
				&tree[i].i_cls);
	}

	/* Descendant (the implied combinator) */
	chk(":has(.a) child", ".root:has(.a){width:10px}", 10);
	chk(":has(.b) grandchild", ".root:has(.b){width:11px}", 11);
	chk(":has(.zz) misses", ".root:has(.zz){width:12px}", -1);
	chk(":has(span)", ".root:has(span){width:13px}", 13);
	chk(":has(div.a)", ".root:has(div.a){width:14px}", 14);
	chk(":has(p.a) misses", ".root:has(p.a){width:15px}", -1);
	chk("subject itself does not count", ".root:has(.root){width:16px}",
			-1);
	chk_on("leaf :has(.zz)", N_B, ".b:has(.zz){width:17px}", -1);
	chk("bare :has(*)", ".root:has(*){width:18px}", 18);

	/* Child */
	chk(":has(> .a)", ".root:has(> .a){width:20px}", 20);
	chk(":has(> .b) misses (grandchild)", ".root:has(> .b){width:21px}",
			-1);
	chk_on(":has(> .b) on .a", N_A, ".a:has(> .b){width:22px}", 22);
	chk("no space: :has(>.a)", ".root:has(>.a){width:23px}", 23);

	/* Adjacent and general sibling */
	chk_on(":has(+ .d) on .c", N_C, ".c:has(+ .d){width:30px}", 30);
	chk_on(":has(+ .d) on .a misses", N_A, ".a:has(+ .d){width:31px}", -1);
	chk_on(":has(~ .d) on .a", N_A, ".a:has(~ .d){width:32px}", 32);
	chk_on(":has(~ .a) on .d looks back", N_D, ".d:has(~ .a){width:33px}",
			-1);
	chk_on("no space: :has(+.d)", N_C, ".c:has(+.d){width:34px}", 34);

	/* Lists, chains and nesting */
	chk(":has(.zz, .b)", ".root:has(.zz,.b){width:40px}", 40);
	chk(":has(.zz, .yy) misses", ".root:has(.zz,.yy){width:41px}", -1);
	chk("two guards", ".root:has(.c):has(.d){width:42px}", 42);
	chk("two guards, one missing", ".root:has(.c):has(.zz){width:43px}",
			-1);
	chk("chain argument :has(.a .b)", ".root:has(.a .b){width:44px}", 44);
	chk("chain argument :has(.c .b) misses",
			".root:has(.c .b){width:45px}", -1);
	chk(":has() matches nothing", ".root:has(){width:46px}", -1);
	chk("forgiving: :has(:nope(x), .b)",
			".root:has(:nope(x),.b){width:47px}", 47);
	chk("nested :has() is invalid", ".root:has(:has(.b)){width:48px}", -1);
	chk("case: :HAS(.b)", ".root:HAS(.b){width:49px}", 49);

	/* Combined with the rest of the selector machinery */
	chk(":not(:has(.b)) misses", ".root:not(:has(.b)){width:50px}", -1);
	chk(":not(:has(.zz))", ".root:not(:has(.zz)){width:51px}", 51);
	chk(":is(.zz,.root):has(.b)", ":is(.zz,.root):has(.b){width:52px}", 52);
	chk_on("descendant of a :has() subject", N_B,
			".root:has(.c) .b{width:53px}", 53);
	chk_on(":has() on the right of a combinator", N_A,
			".root > .a:has(.b){width:54px}", 54);

	/* Specificity: `:has()` counts as its most specific argument, so
	 * `:has(#i,.b)` outranks a bare class even though it is written
	 * first. */
	chk(":has(#i,.b) beats .root",
			".root:has(#i,.b){width:60px} .root{width:61px}", 60);

	/* Descendant-combinator backtracking. Subject .f has two candidate
	 * <div> ancestors, .e (nearest) and .a; the monotonicity rule in
	 * match_chain_tail() may only skip the second when the link past the
	 * candidate is another descendant hop. Each unsafe anchor gets a case
	 * where the nearest candidate FAILS that link and the match exists
	 * only through the further one -- a wrong prune returns -1 here. */
	chk_on("backtrack over `>` anchor", N_F,
			".root > div span.f{width:80px}", 80);
	chk_on("backtrack over `~` anchor", N_F,
			".z ~ div span.f{width:81px}", 81);
	chk_on("backtrack over `+` anchor", N_F,
			".z + div span.f{width:82px}", 82);
	/* Monotone case: both candidates fail identically; just correct. */
	chk_on("pure descendant miss stays a miss", N_F,
			".c div span.f{width:83px}", -1);
	chk_on("pure descendant chain", N_F,
			".root div div span.f{width:84px}", 84);
	/* Sibling-axis candidates (`~`): anchors at the candidate share the
	 * parent and ancestors, so only `+` distinguishes them. .e's
	 * preceding siblings are .b then nothing useful for `+`. */
	chk_on(":has(~ .e) on .b", N_B, ".b:has(~ .e){width:85px}", 85);

	/* A client still on handler version 2 has no forward traversal: the
	 * rule must simply not match. */
	handler_v2 = handler;
	handler_v2.handler_version = CSS_SELECT_HANDLER_VERSION_2;
	handler_v2.node_first_child = NULL;
	handler_v2.node_next_sibling = NULL;
	{
		int got = selected_width(".root:has(.b){width:70px}", N_ROOT,
				&handler_v2);
		printf("%-46s on .%-5s width=%-5d (want %d)%s\n",
			"handler v2 never matches", "root", got, -1,
			got == -1 ? "" : "   <-- FAIL");
		if (got != -1)
			fails++;
	}

	printf("\n%s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL", fails,
			fails == 1 ? "" : "s");

	return fails != 0;
}
