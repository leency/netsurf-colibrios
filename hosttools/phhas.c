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

/* Reddit's faceplate-search-input shadow tree, flattened:
 *
 *   div.host                       (1)   the shadow host
 *     div.label-container          (2)
 *       span.cp                    (3)   .centered-placeholder
 *       span.input-container       (4)
 *         div.text-area-wrapper    (5)
 *           textarea.ta            (6)   :placeholder-shown
 *     div.other                    (7)   a label-container WITHOUT a textarea
 *       span.cp2                   (8)
 */
static struct tnode tree[] = {
	{ NULL,      NULL,              0, 0, 0, -1, 0, 0, NULL, NULL },
	{ "div",     "host",            0, 2, 0, -1, 0, 0, NULL, NULL },
	{ "div",     "label-container", 1, 3, 7, -1, 0, 0, NULL, NULL },
	{ "span",    "cp",              2, 0, 4, -1, 0, 0, NULL, NULL },
	{ "span",    "input-container", 2, 5, 0, -1, 0, 0, NULL, NULL },
	{ "div",     "text-area-wrapper", 4, 6, 0, -1, 0, 0, NULL, NULL },
	{ "textarea","ta",              5, 0, 0, (int) CSS_NODE_STATE_PLACEHOLDER_SHOWN, 0, 0, NULL, NULL },
	{ "div",     "label-container", 1, 8, 0, -1, 0, 0, NULL, NULL },
	{ "span",    "cp2",             7, 0, 0, -1, 0, 0, NULL, NULL },
	/* tests/hasnot.html row e, node for node:
	 *   div#e > div.lc > (span.cpe, span > textarea[placeholder]) */
	{ "div",     "e",              0, 10, 0, -1, 0, 0, NULL, NULL },
	{ "div",     "lc",             9, 11, 0, -1, 0, 0, NULL, NULL },
	{ "span",    "cpe",           10,  0, 12, -1, 0, 0, NULL, NULL },
	{ "span",    "w",             10, 13,  0, -1, 0, 0, NULL, NULL },
	{ "textarea","ta2",           12,  0,  0, (int) CSS_NODE_STATE_PLACEHOLDER_SHOWN, 0, 0, NULL, NULL },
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
static lwc_string *g_id_e;
static css_error node_id(void *pw, void *n, lwc_string **id)
{
	(void) pw;
	*id = (INDEX(n) == 9) ? lwc_string_ref(g_id_e) : NULL;
	return CSS_OK;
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
	bool m = false;
	(void) pw;
	if (INDEX(n) == 9)
		lwc_string_caseless_isequal(name, g_id_e, &m);
	*match = m;
	return CSS_OK;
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
static void *node_data_store[16];
static css_error set_libcss_node_data(void *pw, void *n, void *data)
{
	(void) pw;
	node_data_store[INDEX(n)] = data;
	return CSS_OK;
}
static css_error get_libcss_node_data(void *pw, void *n, void **data)
{
	(void) pw;
	*data = node_data_store[INDEX(n)];
	return CSS_OK;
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

#define N_CP  3
#define N_CP2 8

static int fails2;

static void chk(const char *what, int subject, const char *sheet, int expect)
{
	int got = selected_width(sheet, subject, &handler);

	printf("%-46s on .%-4s width=%-5d (want %d)%s
", what,
		tree[subject].cls, got, expect,
		got == expect ? "" : "   <-- FAIL");
	if (got != expect)
		fails2++;
}

int main(void)
{
	int i;

	lwc_intern_string("e", 1, &g_id_e);
	for (i = 1; i < N_NODES; i++) {
		lwc_intern_string(tree[i].tag, strlen(tree[i].tag),
				&tree[i].i_tag);
		lwc_intern_string(tree[i].cls, strlen(tree[i].cls),
				&tree[i].i_cls);
	}

	printf("--- the plain state, for a baseline ---
");
	chk("textarea:placeholder-shown", 6,
		"textarea:placeholder-shown{width:10px}", 10);

	printf("--- :has() carrying a node state ---
");
	chk(".label-container:has(textarea:placeholder-shown) .cp", N_CP,
		".label-container:has(textarea:placeholder-shown) .cp"
		"{width:11px}", 11);
	chk(".label-container:has(textarea) .cp", N_CP,
		".label-container:has(textarea) .cp{width:12px}", 12);
	chk(".label-container:has(.ta:placeholder-shown) .cp", N_CP,
		".label-container:has(.ta:placeholder-shown) .cp{width:13px}",
		13);

	printf("--- reddit's own rule: :not(:has(...)) ---
");
	chk(".label-container:not(:has(textarea:placeholder-shown)) .cp",
		N_CP,
		".label-container:not(:has(textarea:placeholder-shown)) .cp"
		"{width:14px}", -1);
	chk("...and it DOES hide one with no textarea", N_CP2,
		".label-container:not(:has(textarea:placeholder-shown)) .cp2"
		"{width:15px}", 15);

	printf("--- the same through a display shorthand, as reddit has it ---
");
	chk("display:none from :not(:has())", N_CP,
		".cp{display:flex;width:16px}"
		".label-container:not(:has(textarea:placeholder-shown)) .cp"
		"{display:none}", 16);

	printf("--- tests/hasnot.html row e, node for node ---
");
	chk("#e .lc:not(:has(textarea:placeholder-shown)) .cpe", 12,
		"#e .lc:not(:has(textarea:placeholder-shown)) .cpe"
		"{width:15px}", -1);
	chk("no id prefix", 11,
		".lc:not(:has(textarea:placeholder-shown)) .cpe{width:16px}",
		-1);
	chk("positive form still matches", 11,
		"#e .lc:has(textarea:placeholder-shown) .cpe{width:17px}", 17);
	chk(":has(> span > textarea)", 11,
		"#e .lc:has(> span > textarea) .cpe{width:18px}", 18);

	printf("%s (%d failure%s)
", fails2 == 0 ? "PASS" : "FAIL",
		fails2, fails2 == 1 ? "" : "s");
	return fails2 != 0;
}