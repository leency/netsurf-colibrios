/* Host harness: the scopes a slotted node is styled from.
 *
 * Two things about `::slotted()` that a single `host_scope` field could not
 * express, both of them live on www.microsoft.com's front page:
 *
 *   1. A node can be a shadow HOST and a slotted child AT ONCE. The two
 *      admit different sheets -- its own tree's in full (`:host`), the
 *      enclosing tree's for its `::slotted()` rules alone -- and while they
 *      shared one field the host reading won and the second never applied.
 *
 *   2. A `<slot>` is itself slottable, so a light child can be rendered
 *      through a CHAIN of slots, and EVERY tree in that chain styles it with
 *      `::slotted()` (checked against Chrome). The rewritten `slot > x` must
 *      therefore find the slot belonging to the tree whose sheet is asking,
 *      not simply the first one.
 *
 * `<store-layout-column>` is both at once: a component (1), slotted into
 * `<store-carousel>`, whose shadow renders
 * `<store-layout><slot></slot></store-layout>` (2). The rule that gives the
 * columns their display, flex-basis and width lives in store-layout's sheet,
 * two slots away, and without both halves the hero carousel painted as an
 * empty band with its arrows stranded below.
 *
 * The mock tree. `[n]` is the slot a node is assigned to; the flat parent is
 * that slot, or the DOM parent when there is none:
 *
 *   <div class="page">                                 (1)  scope 0
 *     <x-layout class="outer">                         (2)  hosts 7
 *       #shadow  <div class="base">                    (3)  scope 7
 *                  <slot class="slot">                 (4)  scope 7
 *       <x-col class="col">              [4]           (5)  hosts 9, slot 7
 *         #shadow  <div class="inner">                 (6)  scope 9
 *       <span class="plain">             [4]           (7)  slot 7
 *     <x-carousel class="car">                         (8)  hosts 11
 *       #shadow  <div class="cbase">                   (9)  scope 11
 *                  <x-layout class="clayout">          (10) scope 11, hosts 7
 *          #shadow   <div class="base">                (11) scope 7
 *                      <slot class="islot">            (12) scope 7
 *                    <slot class="oslot">  [12]        (13) scope 11, slot 7
 *       <x-col2 class="col2">            [13]          (14) hosts 9, slots 11,7
 *
 * Each check names the element to select for and reports its computed
 * `width`, which the sheet sets only when the selector matched.
 *
 * Build & run:
 *   ./build-slottest.sh && ./slottest.exe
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
	int slot;		/* slot this node is assigned to, 0 = none */
	int host;		/* shadow host, 0 = not in a shadow tree */
	int parent;		/* DOM (light) parent */
	int first_child;
	int next_sibling;
	int hover;
	lwc_string *i_tag;
	lwc_string *i_cls;
};

/* Index 0 is unused: nodes are passed to libcss as (void *)(intptr_t) index,
 * and NULL has to mean "no such node". */
static struct tnode tree[] = {
	{ NULL,        NULL,      NULL, 0,  0, 0,  0,  0,  0,  0, 0, NULL, NULL },
	{ "div",       "page",    NULL, 0,  0, 0,  0,  0,  2,  0, 0, NULL, NULL },
	{ "x-layout",  "outer",   NULL, 0,  7, 0,  0,  1,  3,  8, 0, NULL, NULL },
	{ "div",       "base",    NULL, 7,  0, 0,  2,  2,  4,  0, 0, NULL, NULL },
	{ "slot",      "slot",    NULL, 7,  0, 0,  2,  3,  0,  5, 0, NULL, NULL },
	{ "x-col",     "col",     NULL, 0,  9, 4,  0,  2,  6,  7, 0, NULL, NULL },
	{ "div",       "inner",   NULL, 9,  0, 0,  5,  5,  0,  0, 0, NULL, NULL },
	{ "span",      "plain",   NULL, 0,  0, 4,  0,  2,  0,  0, 0, NULL, NULL },
	{ "x-carousel","car",     NULL, 0, 11, 0,  0,  1,  9,  0, 0, NULL, NULL },
	{ "div",       "cbase",   NULL, 11, 0, 0,  8,  8, 10,  0, 0, NULL, NULL },
	{ "x-layout",  "clayout", NULL, 11, 7, 0,  8,  9, 11, 13, 0, NULL, NULL },
	{ "div",       "base",    NULL, 7,  0, 0, 10, 10, 12,  0, 0, NULL, NULL },
	{ "slot",      "islot",   NULL, 7,  0, 0, 10, 11,  0,  0, 0, NULL, NULL },
	{ "slot",      "oslot",   NULL, 11, 0, 12, 8, 10,  0,  0, 0, NULL, NULL },
	{ "x-col2",    "col2",    NULL, 0,  9, 13, 0,  8,  0,  0, 0, NULL, NULL },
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


/* The ancestor walk a client owes libcss, and the whole reason slot scopes
 * are a list: which chain answers depends on WHICH SHEET is asking.
 *
 * A document sheet sees the light tree (the node is written under the host);
 * a shadow tree's own sheet sees the flat one, where the node's parent is the
 * slot that renders it -- and where slots forward to slots, the one belonging
 * to the tree currently being matched. This mirrors flat_parent_element() in
 * netsurf's content/handlers/css/select.c. */
static int flat_parent(int i)
{
	int slot = tree[i].slot;

	if (slot == 0)
		return tree[i].parent;

	if (css_select_active_scope == 0)
		return tree[i].parent;

	for (; slot != 0; slot = tree[slot].slot) {
		if (tree[slot].scope == css_select_active_scope)
			return slot;
	}

	return tree[i].slot;
}

static css_error named_ancestor_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	int i = flat_parent(INDEX(n));

	*parent = NULL;
	for (; i != 0; i = flat_parent(i)) {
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
	int i = flat_parent(INDEX(n));
	bool m = false;

	*parent = NULL;
	if (i != 0) {
		node_has_name(pw, NODE(i), qname, &m);
		if (m)
			*parent = NODE(i);
	}
	return CSS_OK;
}
static css_error parent_node(void *pw, void *n, void **parent)
{
	int i = flat_parent(INDEX(n));
	(void) pw;
	*parent = i != 0 ? NODE(i) : NULL;
	return CSS_OK;
}
static css_error node_scope(void *pw, void *n, uint32_t *scope,
		uint32_t *host_scope, uint32_t *slot_scopes,
		uint32_t *n_slot_scopes)
{
	int slot = tree[INDEX(n)].slot;

	(void) pw;
	*scope = tree[INDEX(n)].scope;
	*host_scope = tree[INDEX(n)].host_scope;
	*n_slot_scopes = 0;

	/* Every tree in the slot chain, nearest slot first. */
	for (; slot != 0 && *n_slot_scopes < CSS_MAX_SLOT_SCOPES;
			slot = tree[slot].slot) {
		slot_scopes[(*n_slot_scopes)++] = tree[slot].scope;
	}

	return CSS_OK;
}

static css_error node_host_scope(void *pw, void *n, uint32_t *host_scope)
{
	(void) pw;
	*host_scope = tree[INDEX(n)].host_scope;
	return CSS_OK;
}

static css_select_handler handler = {
	CSS_SELECT_HANDLER_VERSION_6,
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
	NULL,			/* node_is_state */
	node_host_scope,
};

static int fails;

/* Tree scope the sheet under test is bound to. */
static uint32_t g_sheet_scope;

/* Select for node \a subject with the given sheet and report its computed
 * `width` in px (-1 = auto). */
static int selected_width(const char *sheet_text, int subject)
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
			&handler, NULL, &res) != CSS_OK)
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

/* Select for \a subject with TWO scoped sheets, so the tree-context step
 * of the cascade can be exercised on a host NESTED in another component's
 * tree: the enclosing tree's sheet is the node's outer context and must
 * beat the node's own tree's sheet for normal declarations (Cascade 5
 * 6.2), even though the own sheet is appended later. */
static int selected_width2(uint32_t scope_a, const char *text_a,
		uint32_t scope_b, const char *text_b, int subject)
{
	css_stylesheet_params params;
	css_stylesheet *a = NULL, *b = NULL;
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

	if (css_stylesheet_create(&params, &a) != CSS_OK)
		return -2;
	css_stylesheet_append_data(a, (const uint8_t *) text_a,
			strlen(text_a));
	if (css_stylesheet_data_done(a) != CSS_OK)
		return -3;

	if (css_stylesheet_create(&params, &b) != CSS_OK)
		return -2;
	css_stylesheet_append_data(b, (const uint8_t *) text_b,
			strlen(text_b));
	if (css_stylesheet_data_done(b) != CSS_OK)
		return -3;

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return -4;
	/* The enclosing tree's sheet first: a component's own sheet arrives
	 * when its element is met, so it is always the later of the two and
	 * would win every tie on source order alone. */
	css_select_ctx_append_sheet_scoped(ctx, a, CSS_ORIGIN_AUTHOR, NULL,
			scope_a);
	css_select_ctx_append_sheet_scoped(ctx, b, CSS_ORIGIN_AUTHOR, NULL,
			scope_b);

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
	css_stylesheet_destroy(b);
	css_stylesheet_destroy(a);
	return out;
}

#define N_PAGE  1
#define N_OUTER 2
#define N_BASE  3
#define N_SLOT  4
#define N_COL   5
#define N_INNER 6
#define N_PLAIN 7
#define N_CAR   8
#define N_COL2  14

static void chk(const char *what, uint32_t sheet_scope, int subject,
		const char *sheet, int expect)
{
	int got;

	g_sheet_scope = sheet_scope;
	got = selected_width(sheet, subject);

	printf("%-52s on .%-6s width=%-5d (want %d)%s\n", what,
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

	printf("--- the enclosing tree styles its slotted children ---\n");
	/* The subject is a shadow host as well, which used to cost it the
	 * slot admission entirely. */
	chk("::slotted() reaches a slotted HOST", 7, N_COL,
			".base slot > x-col:-ns-slotted{width:11px}", 11);
	chk("::slotted() reaches a plain slotted child", 7, N_PLAIN,
			".base slot > span:-ns-slotted{width:12px}", 12);
	chk("bare ::slotted() form", 7, N_COL,
			"slot > x-col:-ns-slotted{width:13px}", 13);

	printf("--- and only through ::slotted() ---\n");
	/* Everything else in a component's sheet styles ITS OWN tree, and a
	 * slotted node is not in it. */
	chk("unmarked rule on a slotted host", 7, N_COL,
			".base x-col{width:20px}", -1);
	chk("unmarked rule on a plain slotted child", 7, N_PLAIN,
			".base span{width:21px}", -1);
	chk("unmarked rule still styles shadow content", 7, N_BASE,
			".base{width:22px}", 22);

	printf("--- the node's OWN tree reaches it as the host, but only\n"
	       "    through `:host` ---\n");
	/* A component's ordinary rules describe the inside of its shadow
	 * tree; the host is outside it, and Chrome does not match them there.
	 * Admitting the whole sheet for the host was a known gap (it needed
	 * per-rule scoping, which the `:-ns-host` marker now provides), and
	 * an expensive one: a Carbon host on ibm.com carries the very classes
	 * its own 626KB sheet is keyed on and cost 5381 selection callbacks
	 * against ~70 for a plain element. */
	chk("own sheet's plain rule does NOT style its host", 9, N_COL,
			"x-col{width:30px}", -1);
	chk("...but its `:host(x-col)` form does", 9, N_COL,
			"x-col:-ns-host{width:30px}", 30);
	chk("own sheet styles its own content", 9, N_INNER,
			".inner{width:31px}", 31);
	/* The marker only fires where the sheet was admitted THROUGH a slot:
	 * this sheet is the node's own, so its ::slotted() rules are about
	 * whatever is slotted into IT, not about the host itself. */
	chk("own sheet's ::slotted() does not hit the host", 9, N_COL,
			".base slot > x-col:-ns-slotted{width:32px}", -1);

	printf("--- `:host` is the :-ns-host marker, resolved per sheet ---\n");
	/* The client's rewrite turns `:host` into `:-ns-host` and leaves the
	 * tree unnamed, so one compiled sheet serves every tree that ships
	 * the same component CSS. The marker asks whether the node hosts the
	 * tree THIS sheet is bound to. */
	chk("own sheet's :host reaches its host", 9, N_COL,
			":-ns-host{width:33px}", 33);
	chk(":host(type) puts the type first", 9, N_COL,
			"x-col:-ns-host{width:34px}", 34);
	chk(":host descendant reaches shadow content", 9, N_INNER,
			":-ns-host .inner{width:35px}", 35);
	/* The marker is not "any shadow host": x-col hosts tree 9 and sits
	 * inside tree 7, whose sheet must not reach it with `:host`. This is
	 * the case a scope-free `[data-ns-shadow]` stand-in got wrong. */
	chk("an enclosing tree's :host misses a nested host", 7, N_COL,
			":-ns-host{width:36px}", -1);
	chk("an enclosing tree's :host descendant misses too", 7, N_COL,
			":-ns-host x-col{width:37px}", -1);
	/* ...but the enclosing tree's own host is still reached by it. */
	chk("the enclosing tree's :host reaches ITS host", 7, N_OUTER,
			":-ns-host{width:38px}", 38);
	chk("a document sheet's :host reaches nothing", 0, N_OUTER,
			":-ns-host{width:39px}", -1);

	printf("--- the document sheet keeps the light walk ---\n");
	chk("document rule through the light parent", 0, N_COL,
			".page x-col{width:40px}", 40);
	chk("document rule cannot walk into the shadow", 0, N_COL,
			".base x-col{width:41px}", -1);
	chk("document rule on a plain slotted child", 0, N_PLAIN,
			".page span{width:42px}", 42);

	printf("--- a slot inside a slot: every tree in the chain ---\n");
	/* The far tree: two slots away, and the one that sizes microsoft's
	 * carousel columns. Its `.base` is the parent of ITS slot, so this
	 * also pins that the walk picks the slot of the tree that is asking
	 * rather than the nearest one. */
	chk("far tree's ::slotted() reaches through the chain", 7, N_COL2,
			".base slot > x-col2:-ns-slotted{width:50px}", 50);
	chk("far tree's bare ::slotted()", 7, N_COL2,
			"slot > x-col2:-ns-slotted{width:51px}", 51);
	/* The near tree -- the one the node is directly assigned to -- styles
	 * it as well; Chrome applies both. */
	chk("near tree's ::slotted() reaches it too", 11, N_COL2,
			".cbase x-layout slot > x-col2:-ns-slotted{width:52px}",
			52);
	chk("near tree's unmarked rule does not", 11, N_COL2,
			".cbase x-layout x-col2{width:53px}", -1);
	chk("far tree's unmarked rule does not", 7, N_COL2,
			".base x-col2{width:54px}", -1);
	chk("own sheet's plain rule does not reach the forwarded host",
			9, N_COL2, "x-col2{width:55px}", -1);
	chk("own sheet's :host still styles the forwarded host", 9, N_COL2,
			"x-col2:-ns-host{width:55px}", 55);
	chk("document rule through the light parent", 0, N_COL2,
			".page x-col2{width:56px}", 56);

	printf("--- tree context, for a host NESTED in a shadow tree ---\n");
	/* Node 10 (.clayout) lives in the carousel's tree (scope 11) and
	 * hosts tree 7. The enclosing tree's rule is its outer context and
	 * beats its own tree's later-appended rule; !important reverses it.
	 * With current_scoped judged against the document instead of the
	 * node, both sheets read as "inner", source order decided, and
	 * store-container's own `:host{position:static}` beat the carousel's
	 * `.carousel__indicators-container{position:var(...absolute)}`. */
	{
		int got = selected_width2(11, ".clayout{width:60px}",
				7, "x-layout:-ns-host{width:61px}", 10);
		printf("%-52s on .%-6s width=%-5d (want %d)%s\n",
			"enclosing tree beats own :host, nested", "clayo",
			got, 60, got == 60 ? "" : "   <-- FAIL");
		if (got != 60)
			fails++;

		got = selected_width2(11, ".clayout{width:62px!important}",
				7, "x-layout:-ns-host{width:63px!important}",
				10);
		printf("%-52s on .%-6s width=%-5d (want %d)%s\n",
			"important reverses it, nested", "clayo",
			got, 63, got == 63 ? "" : "   <-- FAIL");
		if (got != 63)
			fails++;
	}

	printf("\n%s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL", fails,
			fails == 1 ? "" : "s");

	return fails != 0;
}
