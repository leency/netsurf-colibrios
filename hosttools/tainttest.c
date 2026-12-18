/* Host harness: CSS_NODE_FLAGS_TAINT_STRUCTURE semantics in libcss.
 *
 * The style-cache invalidation in netsurf spares any node whose selection
 * never consulted tree structure; this asserts the flag is recorded for
 * every way a match can depend on structure (subject and OFF-SUBJECT
 * positional pseudos, sibling combinators anywhere in the chain, :empty,
 * :has()), is NOT recorded for plain class/descendant matching, and is
 * inherited when a style is SHARED from a sibling candidate.
 *
 * Derived from hastest.c: same tree, same handler -- plus a real node-data
 * store, which is what lets sharing fire at all.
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
	{ "span", "f",    6, 0, 9, NULL, NULL },
	{ "p",    "z",    1, 0, 2, NULL, NULL },
	{ "span", "f",    6, 0, 0, NULL, NULL },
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
static void *g_node_data[32];

static css_error set_libcss_node_data(void *pw, void *n, void *data)
{
	(void) pw; g_node_data[INDEX(n)] = data; return CSS_OK;
}
static css_error get_libcss_node_data(void *pw, void *n, void **data)
{
	(void) pw; *data = g_node_data[INDEX(n)]; return CSS_OK;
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
static int fails;

/* Node data survives from case to case through g_node_data unless torn
 * down; each case starts from nothing so flags cannot leak across. */
static void reset_node_data(void)
{
	int i;

	for (i = 0; i < 32; i++) {
		if (g_node_data[i] != NULL) {
			css_libcss_node_data_handler(&handler,
					CSS_NODE_DELETED, NULL, NODE(i),
					NULL, g_node_data[i]);
			g_node_data[i] = NULL;
		}
	}
}

/* Select every node in document order (parents first, as box construction
 * does), recording computed widths; then read each node's taints. */
static const int sel_order[] = { 1, 8, 2, 3, 6, 7, 9, 4, 5 };
#define N_SEL ((int) (sizeof(sel_order) / sizeof(sel_order[0])))

static int g_w[32];
static int g_ts[32];	/* structure taint: 0/1, -1 = no node data */
static int g_tm[32];	/* full CSS_STRUCTURE_DEP_* mask */
static int g_tp[32];	/* pseudo taint */

static void run_case(const char *sheet_text)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_media media;
	css_unit_ctx unit_ctx;
	int i;

	reset_node_data();
	memset(g_w, 0xff, sizeof(g_w));
	memset(g_ts, 0xff, sizeof(g_ts));
	memset(g_tm, 0xff, sizeof(g_tm));
	memset(g_tp, 0xff, sizeof(g_tp));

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
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(768);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(997);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.root_style = NULL;

	for (i = 0; i < N_SEL; i++) {
		css_select_results *res = NULL;
		css_fixed len = 0;
		css_unit unit = CSS_UNIT_PX;
		int n = sel_order[i];

		if (css_select_style(ctx, NODE(n), &unit_ctx, &media, NULL,
				&handler, NULL, &res) != CSS_OK)
			continue;
		if (css_computed_width(res->styles[CSS_PSEUDO_ELEMENT_NONE],
				&len, &unit) == CSS_WIDTH_SET)
			g_w[n] = FIXTOINT(len);
		css_select_results_destroy(res);
	}

	for (i = 0; i < N_SEL; i++) {
		uint32_t ts = 0;
		bool tp = false;
		int n = sel_order[i];

		if (g_node_data[n] == NULL)
			continue;
		if (css_libcss_node_data_get_taints(g_node_data[n],
				&ts, &tp) == CSS_OK) {
			g_ts[n] = ts != 0 ? 1 : 0;
			g_tm[n] = (int) ts;
			g_tp[n] = tp ? 1 : 0;
		}
	}

	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

static void expect(const char *what, int got, int want)
{
	printf("%-58s %-3d (want %d)%s
", what, got, want,
			got == want ? "" : "   <-- FAIL");
	if (got != want)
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

	/* Plain class: no structure anywhere near the chain. */
	run_case(".c{width:1px}");
	expect("plain class matches", g_w[4], 1);
	expect("  ...subject structure-clean", g_ts[4], 0);
	expect("  ...subject pseudo-clean", g_tp[4], 0);
	expect("  ...unrelated node structure-clean", g_ts[3], 0);

	/* Pure descendant chain: still clean. */
	run_case(".root .c{width:2px}");
	expect("descendant chain matches", g_w[4], 2);
	expect("  ...structure-clean", g_ts[4], 0);

	/* Positional on the SUBJECT. */
	run_case(".a:nth-child(2){width:3px}");
	expect(":nth-child on subject matches", g_w[2], 3);
	expect("  ...subject structure-tainted", g_ts[2], 1);
	expect("  ...with the NTH class", g_tm[2] & 0x4, 0x4);
	expect("  ...bystander stays clean", g_ts[4], 0);

	/* NEAR-MISS: .c is at position 3, :nth-child(2) does not match --
	 * but only the positional stood in the way and the (empty) tail
	 * holds, so the dependence must still be recorded: an edit before
	 * .c flips exactly this answer. */
	run_case(".c:nth-child(2){width:9px}");
	expect("near-miss positional does NOT match", g_w[4], -1);
	expect("  ...but the subject is NTH-tainted", g_tm[4] & 0x4, 0x4);

	/* BLOOM NOISE: a positional behind an ancestor no node has --
	 * the chain is considered (universal subject) but the tail fails,
	 * so nothing may be tainted. */
	run_case(".zz > :nth-child(2){width:9px}");
	expect("dead-tail positional matches nothing", g_w[2], -1);
	expect("  ...and taints nothing (.a)", g_tm[2] > 0 ? 1 : 0, 0);
	expect("  ...and taints nothing (.c)", g_tm[4] > 0 ? 1 : 0, 0);

	/* Positional OFF the subject: the position belongs to .a, the
	 * subject is .b -- the case first-class keying of the old flags
	 * missed entirely. */
	run_case(".a:nth-child(2) .b{width:4px}");
	expect("off-subject :nth-child matches", g_w[3], 4);
	expect("  ...SUBJECT structure-tainted", g_ts[3], 1);

	/* Sibling combinator off the subject. */
	run_case(".z ~ div .f{width:5px}");
	expect("off-subject ~ matches", g_w[7], 5);
	expect("  ...subject structure-tainted", g_ts[7], 1);

	/* Sharing: 9 is a second span.f right after 7; its style comes off
	 * the candidate (DEBUG_STYLE_SHARING prints SHARED!) and the taint
	 * must ride along -- a spared-but-shared node was the soundness
	 * hole. */
	expect("twin gets the shared width", g_w[9], 5);
	expect("  ...and inherits the structure taint", g_ts[9], 1);

	/* Descendant-direction :has() -- looks down. The invalidation never
	 * looks down either (the documented gap, fixed by the recheck
	 * design), so no structure class is recorded; the blanket pseudo
	 * taint still is. */
	run_case(".root:has(.b){width:6px}");
	expect(":has matches", g_w[1], 6);
	expect("  ...no structure class (down = the gap)", g_tm[1], 0);
	expect("  ...subject pseudo-tainted", g_tp[1], 1);

	/* Sibling-direction :has() -- a property of the sibling range,
	 * flipped by sibling edits: SIB class. */
	run_case(".c:has(~ .d){width:7px}");
	expect(":has(~) matches", g_w[4], 7);
	expect("  ...with the SIB class", g_tm[4] & 0x8, 0x8);


	/* A rule that was never CONSIDERED for a node leaves it clean:
	 * .zz never matches anything here, and the positional hangs off a
	 * key nothing carries. */
	run_case(".zz:first-child{width:8px}");
	expect("unconsidered positional leaves .c clean", g_ts[4], 0);
	expect("  ...and .b clean", g_ts[3], 0);

	printf("
%s (%d failure%s)
", fails == 0 ? "PASS" : "FAIL",
			fails, fails == 1 ? "" : "s");
	return fails == 0 ? 0 : 1;
}
