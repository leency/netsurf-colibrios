/* Host harness: the Selectors 4 form and UI pseudo-classes in libcss.
 *
 * These all arrive through one handler callback (node_is_state), so the thing
 * that can break is the wiring: a pseudo-class name resolving to the wrong
 * css_node_state, or to none at all. This checks each name reaches the state
 * it should, using a mock whose "state" is simply the node index -- node N is
 * in state N and no other -- so a mis-wired name shows up as a match on the
 * wrong element rather than as no match at all.
 *
 * `:any-link` and `:scope` are answered inside libcss (from node_is_link /
 * node_is_visited and node_is_root) and are checked against those.
 *
 * Build & run:
 *   ./build-statetest.sh && ./statetest.exe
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
	int state;		/* the one css_node_state this node is in */
	int link;
	int visited;
	lwc_string *i_tag;
	lwc_string *i_cls;
};

/* Index 0 is unused: nodes are passed to libcss as (void *)(intptr_t) index,
 * and NULL has to mean "no such node". Node 1 is the root; nodes 2.. each sit
 * in exactly one state, chosen so that index-2 is the css_node_state value. */
static struct tnode tree[] = {
	{ NULL,  NULL,  0, 0,  0,  -1, 0, 0, NULL, NULL },
	{ "div", "root", 0, 2, 0,  -1, 0, 0, NULL, NULL },
	{ "i",   "s0",  1, 0,  3,   0, 0, 0, NULL, NULL },
	{ "i",   "s1",  1, 0,  4,   1, 0, 0, NULL, NULL },
	{ "i",   "s2",  1, 0,  5,   2, 0, 0, NULL, NULL },
	{ "i",   "s3",  1, 0,  6,   3, 0, 0, NULL, NULL },
	{ "i",   "s4",  1, 0,  7,   4, 0, 0, NULL, NULL },
	{ "i",   "s5",  1, 0,  8,   5, 0, 0, NULL, NULL },
	{ "i",   "s6",  1, 0,  9,   6, 0, 0, NULL, NULL },
	{ "i",   "s7",  1, 0, 10,   7, 0, 0, NULL, NULL },
	{ "i",   "s8",  1, 0, 11,   8, 0, 0, NULL, NULL },
	{ "i",   "s9",  1, 0, 12,   9, 0, 0, NULL, NULL },
	{ "i",   "s10", 1, 0, 13,  10, 0, 0, NULL, NULL },
	{ "i",   "s11", 1, 0, 14,  11, 0, 0, NULL, NULL },
	{ "i",   "s12", 1, 0, 15,  12, 0, 0, NULL, NULL },
	{ "i",   "s13", 1, 0, 16,  13, 0, 0, NULL, NULL },
	{ "i",   "s14", 1, 0, 17,  14, 0, 0, NULL, NULL },
	{ "i",   "s15", 1, 0, 18,  15, 0, 0, NULL, NULL },
	{ "i",   "s16", 1, 0, 19,  16, 0, 0, NULL, NULL },
	{ "i",   "s17", 1, 0, 20,  17, 0, 0, NULL, NULL },
	{ "a",   "lnk", 1, 0, 21,  -1, 1, 0, NULL, NULL },
	{ "a",   "vis", 1, 0,  0,  -1, 0, 1, NULL, NULL },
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
	(void) pw;
	*match = tree[INDEX(n)].link != 0;
	return CSS_OK;
}
static css_error node_is_visited(void *pw, void *n, bool *match)
{
	(void) pw;
	*match = tree[INDEX(n)].visited != 0;
	return CSS_OK;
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
static css_error node_shadow_host(void *pw, void *n, void **host)
{
	(void) pw; (void) n; *host = NULL; return CSS_OK;
}
static css_error node_has_part(void *pw, void *n,
		lwc_string *name, bool *match)
{
	(void) pw; (void) n; (void) name; *match = false; return CSS_OK;
}
static css_error node_is_state(void *pw, void *n, uint32_t state, bool *match)
{
	(void) pw;
	*match = (tree[INDEX(n)].state == (int) state);
	return CSS_OK;
}

static css_select_handler handler = {
	CSS_SELECT_HANDLER_VERSION_5,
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
	node_is_state,
};

/* The same table with node_is_state withheld, to check that a client that has
 * not moved up to handler version 5 degrades to "never matches" rather than
 * crashing. */
static css_select_handler handler_v4;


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

#define N_ROOT 1
#define N_LINK 20
#define N_VIS  21

/* Node index for a css_node_state, matching the tree above. */
#define N_FOR(state) ((state) + 2)

static void chk_on(const char *what, int subject, const char *sheet,
		int expect)
{
	int got = selected_width(sheet, subject, &handler);

	printf("%-30s on .%-5s width=%-5d (want %d)%s\n", what,
		tree[subject].cls, got, expect,
		got == expect ? "" : "   <-- FAIL");
	if (got != expect)
		fails++;
}

/* A pseudo-class must match the node in its state and no other. */
static void chk_state(const char *pseudo, css_node_state state)
{
	char sheet[128];
	int subject = N_FOR(state);
	int other = (subject == N_FOR(0)) ? N_FOR(1) : N_FOR(0);

	snprintf(sheet, sizeof(sheet), "%s{width:10px}", pseudo);
	chk_on(pseudo, subject, sheet, 10);
	chk_on(pseudo, other, sheet, -1);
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

	printf("--- each name reaches its own state ---\n");
	chk_state(":default",           CSS_NODE_STATE_DEFAULT);
	chk_state(":indeterminate",     CSS_NODE_STATE_INDETERMINATE);
	chk_state(":placeholder-shown", CSS_NODE_STATE_PLACEHOLDER_SHOWN);
	chk_state(":required",          CSS_NODE_STATE_REQUIRED);
	chk_state(":optional",          CSS_NODE_STATE_OPTIONAL);
	chk_state(":read-only",         CSS_NODE_STATE_READ_ONLY);
	chk_state(":read-write",        CSS_NODE_STATE_READ_WRITE);
	chk_state(":valid",             CSS_NODE_STATE_VALID);
	chk_state(":invalid",           CSS_NODE_STATE_INVALID);
	chk_state(":in-range",          CSS_NODE_STATE_IN_RANGE);
	chk_state(":out-of-range",      CSS_NODE_STATE_OUT_OF_RANGE);
	chk_state(":user-valid",        CSS_NODE_STATE_USER_VALID);
	chk_state(":user-invalid",      CSS_NODE_STATE_USER_INVALID);
	chk_state(":open",              CSS_NODE_STATE_OPEN);
	chk_state(":focus-within",      CSS_NODE_STATE_FOCUS_WITHIN);
	chk_state(":focus-visible",     CSS_NODE_STATE_FOCUS_VISIBLE);
	chk_state(":dir(ltr)",          CSS_NODE_STATE_DIR_LTR);
	chk_state(":dir(rtl)",          CSS_NODE_STATE_DIR_RTL);

	printf("--- case and negation go through the same path ---\n");
	chk_on(":REQUIRED", N_FOR(CSS_NODE_STATE_REQUIRED),
			":REQUIRED{width:11px}", 11);
	chk_on(":not(:required)", N_FOR(CSS_NODE_STATE_REQUIRED),
			"i:not(:required){width:12px}", -1);
	chk_on(":not(:required)", N_FOR(CSS_NODE_STATE_VALID),
			"i:not(:required){width:13px}", 13);
	chk_on(":is(:valid,.zz)", N_FOR(CSS_NODE_STATE_VALID),
			":is(:valid,.zz){width:14px}", 14);

	printf("--- :dir() takes ltr or rtl and nothing else ---\n");
	chk_on(":dir(auto) is not a match", N_FOR(CSS_NODE_STATE_DIR_LTR),
			":dir(auto){width:20px}", -1);
	chk_on(":dir() is invalid", N_FOR(CSS_NODE_STATE_DIR_LTR),
			":dir(){width:21px}", -1);

	printf("--- :any-link and :scope need no callback ---\n");
	chk_on(":any-link on a link", N_LINK, ":any-link{width:30px}", 30);
	chk_on(":any-link on a visited link", N_VIS,
			":any-link{width:31px}", 31);
	chk_on(":any-link on a non-link", N_FOR(CSS_NODE_STATE_VALID),
			":any-link{width:32px}", -1);
	chk_on(":scope on the root", N_ROOT, ":scope{width:33px}", 33);
	chk_on(":scope on a child", N_FOR(CSS_NODE_STATE_VALID),
			":scope{width:34px}", -1);

	printf("--- a client on handler version 4 never matches ---\n");
	handler_v4 = handler;
	handler_v4.handler_version = CSS_SELECT_HANDLER_VERSION_4;
	handler_v4.node_is_state = NULL;
	{
		int got = selected_width(":required{width:40px}",
				N_FOR(CSS_NODE_STATE_REQUIRED), &handler_v4);

		printf("%-30s on .%-5s width=%-5d (want %d)%s\n",
			"handler v4 never matches", "s3", got, -1,
			got == -1 ? "" : "   <-- FAIL");
		if (got != -1)
			fails++;
	}
	/* ...but :any-link and :scope still do, since they ask nothing new. */
	{
		int got = selected_width(":any-link{width:41px}", N_LINK,
				&handler_v4);

		printf("%-30s on .%-5s width=%-5d (want %d)%s\n",
			":any-link still works on v4", "lnk", got, 41,
			got == 41 ? "" : "   <-- FAIL");
		if (got != 41)
			fails++;
	}

	printf("\n%s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL", fails,
			fails == 1 ? "" : "s");

	return fails != 0;
}
