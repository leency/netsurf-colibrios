/* Host harness: `:hover` in libcss, and the selector-feature scan the
 * ColibriOS port uses to decide how much a change of hover state invalidates.
 *
 * Two things are checked, both new and both cheap to get wrong:
 *
 *  - matching. `:hover` reaches the client through node_is_hover(), which the
 *    port answers with "is this the element under the pointer, or an ancestor
 *    of it". The mock here answers the same way from a fixed hover node, so a
 *    rule on an ancestor, on the hovered element itself and on an unrelated
 *    sibling can each be checked. The sibling matters particularly: libcss
 *    shares computed styles between elements that look alike, and the hovered
 *    one must not be allowed to donate its style.
 *
 *  - the feature scan. css_stylesheet_scan_features() reports the
 *    pseudo-classes a sheet uses, and now says separately when one is NOT on
 *    a selector's subject -- `.card:hover .title` reaches descendants,
 *    `a:hover` does not, and the port restyles far less when it can tell them
 *    apart. Arguments of :is()/:not()/:has() are walked too, which they were
 *    not before.
 *
 * Build & run:
 *   ./build-hovertest.sh && ./hovertest.exe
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
 * and NULL has to mean "no such node".
 *
 *   1 html
 *     2 nav.bar
 *       3 a.one          <- the pointer is here
 *         4 span.label
 *       5 a.two          <- same tag and shape, not hovered
 *     6 div.other
 */
static struct tnode tree[] = {
	{ NULL,   NULL,    0, 0, 0, -1, 0, 0, NULL, NULL },
	{ "html", "root",  0, 2, 0, -1, 0, 0, NULL, NULL },
	{ "nav",  "bar",   1, 3, 6, -1, 0, 0, NULL, NULL },
	{ "a",    "one",   2, 4, 5, -1, 1, 0, NULL, NULL },
	{ "span", "label", 3, 0, 0, -1, 0, 0, NULL, NULL },
	{ "a",    "two",   2, 0, 0, -1, 1, 0, NULL, NULL },
	{ "div",  "other", 1, 0, 0, -1, 0, 0, NULL, NULL },
};

#define N_HTML  1
#define N_NAV   2
#define N_ONE   3
#define N_LABEL 4
#define N_TWO   5
#define N_OTHER 6

/* The element under the pointer. */
static int hover_node = N_ONE;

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
/* What content/handlers/css/select.c does, in miniature: the state applies to
 * the element under the pointer and to every one of its ancestors. */
static css_error node_is_hover(void *pw, void *n, bool *match)
{
	int i;

	(void) pw;
	*match = false;
	for (i = hover_node; i != 0; i = tree[i].parent) {
		if (i == INDEX(n)) {
			*match = true;
			break;
		}
	}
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


/* --- matching ------------------------------------------------------------ */

static void chk(const char *what, int subject, const char *sheet, int expect)
{
	int got = selected_width(sheet, subject, &handler);

	printf("%-38s .%-6s width=%-5d (want %d)%s\n", what,
		tree[subject].cls, got, expect,
		got == expect ? "" : "   <-- FAIL");
	if (got != expect)
		fails++;
}

static void test_matching(void)
{
	printf("-- matching (pointer over a.one) --\n");

	/* The hovered element itself. */
	chk("a:hover", N_ONE, "a:hover{width:10px}", 10);

	/* Its unhovered twin. Same tag, same shape, no id, no inline style:
	 * exactly the pair libcss would like to share a computed style
	 * between, and the pseudo-class flags are what stop it. */
	chk("a:hover", N_TWO, "a:hover{width:10px}", -1);

	/* Ancestors hover too (CSS 2.1 5.11.3). */
	chk("nav:hover", N_NAV, "nav:hover{width:10px}", 10);
	chk("html:hover", N_HTML, "html:hover{width:10px}", 10);

	/* A descendant of the hovered element does not. */
	chk("span:hover", N_LABEL, "span:hover{width:10px}", -1);

	/* ...and neither does an unrelated branch. */
	chk("div:hover", N_OTHER, "div:hover{width:10px}", -1);

	/* Reaching past the subject: this is the shape that forces the port
	 * to re-select a whole subtree. */
	chk("nav:hover a", N_ONE, "nav:hover a{width:10px}", 10);
	chk("nav:hover a", N_TWO, "nav:hover a{width:10px}", 10);
	chk("a:hover span", N_LABEL, "a:hover span{width:10px}", 10);

	/* The sibling combinator: .one is hovered, .two follows it. */
	chk("a:hover + a", N_TWO, "a:hover+a{width:10px}", 10);

	/* Inside functional pseudo-classes. */
	chk(":is(a:hover)", N_ONE, ":is(a:hover){width:10px}", 10);
	chk(":is(a:hover)", N_TWO, ":is(a:hover){width:10px}", -1);
	chk("a:not(:hover)", N_TWO, "a:not(:hover){width:10px}", 10);
	chk("a:not(:hover)", N_ONE, "a:not(:hover){width:10px}", -1);
	chk("nav:has(a:hover)", N_NAV, "nav:has(a:hover){width:10px}", 10);

	/* With the pointer elsewhere, nothing in the nav is hovered. */
	hover_node = N_OTHER;
	chk("a:hover (pointer moved away)", N_ONE, "a:hover{width:10px}", -1);
	chk("nav:hover (pointer moved away)", N_NAV, "nav:hover{width:10px}",
			-1);
	hover_node = N_ONE;
}

/* --- the feature scan ---------------------------------------------------- */

struct feat {
	bool hover;		/* :hover / :active used at all */
	bool reach;		/* ...somewhere off the subject */
	bool sibling;
	bool saw_class_title;	/* .title named anywhere, nested included */
	/* Names reported as qualifying the LEFT operand of a + or ~, joined
	 * with commas in report order. This is what tells the port that a
	 * class change can move a LATER SIBLING's match; everything else
	 * keeps the invalidation inside the mutated element's subtree. */
	char sib[160];
};

static void feat_note_sib(struct feat *f, char sigil, lwc_string *name)
{
	size_t used = strlen(f->sib);
	size_t len = name != NULL ? lwc_string_length(name) : 0;

	if (name == NULL || used + len + 3 >= sizeof(f->sib))
		return;
	if (used > 0)
		f->sib[used++] = ',';
	f->sib[used++] = sigil;
	memcpy(f->sib + used, lwc_string_data(name), len);
	f->sib[used + len] = '\0';
}

static css_error feature_cb(void *pw, css_selector_feature feature,
		lwc_string *name)
{
	struct feat *f = pw;
	const char *s = name != NULL ? lwc_string_data(name) : NULL;
	size_t len = name != NULL ? lwc_string_length(name) : 0;

	switch (feature) {
	case CSS_SELECTOR_FEATURE_CLASS:
		if (len == 5 && strncmp(s, "title", 5) == 0)
			f->saw_class_title = true;
		break;
	case CSS_SELECTOR_FEATURE_SIBLING:
		f->sibling = true;
		break;
	case CSS_SELECTOR_FEATURE_CLASS_SIBLING:
		feat_note_sib(f, '.', name);
		break;
	case CSS_SELECTOR_FEATURE_ID_SIBLING:
		feat_note_sib(f, '#', name);
		break;
	case CSS_SELECTOR_FEATURE_ATTRIBUTE_SIBLING:
		feat_note_sib(f, '[', name);
		break;
	case CSS_SELECTOR_FEATURE_PSEUDO_CLASS:
		if ((len == 5 && strncmp(s, "hover", 5) == 0) ||
		    (len == 6 && strncmp(s, "active", 6) == 0))
			f->hover = true;
		break;
	case CSS_SELECTOR_FEATURE_PSEUDO_CLASS_NON_SUBJECT:
		if ((len == 5 && strncmp(s, "hover", 5) == 0) ||
		    (len == 6 && strncmp(s, "active", 6) == 0))
			f->reach = true;
		break;
	default:
		break;
	}

	return CSS_OK;
}

static bool scan(const char *sheet_text, struct feat *f)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;

	memset(f, 0, sizeof(*f));
	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return false;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	if (css_stylesheet_data_done(sheet) != CSS_OK)
		return false;

	css_stylesheet_scan_features(sheet, feature_cb, f);
	css_stylesheet_destroy(sheet);
	return true;
}

static void chk_feat(const char *sheet_text, bool hover, bool reach)
{
	struct feat f;

	if (!scan(sheet_text, &f)) {
		printf("%-42s SCAN FAILED   <-- FAIL\n", sheet_text);
		fails++;
		return;
	}

	printf("%-42s hover=%d reach=%d (want %d %d)%s\n", sheet_text,
		f.hover, f.reach, hover, reach,
		(f.hover == hover && f.reach == reach) ? "" : "   <-- FAIL");
	if (f.hover != hover || f.reach != reach)
		fails++;
}

/* The names a + or ~ makes "sibling-reaching", in report order. */
static void chk_sib(const char *sheet_text, const char *want)
{
	struct feat f;

	if (!scan(sheet_text, &f)) {
		printf("%-42s SCAN FAILED   <-- FAIL\n", sheet_text);
		fails++;
		return;
	}

	printf("%-42s sib=[%s] (want [%s])%s\n", sheet_text, f.sib, want,
		strcmp(f.sib, want) == 0 ? "" : "   <-- FAIL");
	if (strcmp(f.sib, want) != 0)
		fails++;
}

static void test_sibling_lhs(void)
{
	printf("\n-- sibling left-hand names --\n");

	/* Nothing to report without a sibling combinator: a descendant
	 * combinator reaches DOWN, and the mutated element's own subtree
	 * covers that. This is the case that used to cost the document. */
	chk_sib(".a .b{width:1px}", "");
	chk_sib(".a>.b{width:1px}", "");
	chk_sib(".a{width:1px}", "");

	/* Both sibling combinators, and only the LEFT operand counts. */
	chk_sib(".a+.b{width:1px}", ".a");
	chk_sib(".a~.b{width:1px}", ".a");

	/* Right side off the subject: still the left operand that reaches. */
	chk_sib(".a+.b .c{width:1px}", ".a");

	/* An ancestor of the left operand is NOT reported: whatever it can
	 * move is inside its own subtree, which is invalidated anyway. */
	chk_sib(".z .a+.b{width:1px}", ".a");

	/* Every name on the left compound qualifies it. */
	chk_sib(".a.b+.c{width:1px}", ".a,.b");
	chk_sib("#x+.b{width:1px}", "#x");
	chk_sib("[data-open]+.b{width:1px}", "[data-open");

	/* Functional arguments on the left are taken whole. */
	chk_sib(":is(.a,.b)+.c{width:1px}", ".a,.b");

	/* A tag-only left operand names nothing, so no class is widened by
	 * it -- the sheet still reports FEATURE_SIBLING, and the port's
	 * gate is the per-name answer, not that flag. */
	chk_sib("li+li{width:1px}", "");

	/* bbc.com's shape: the toggled class is a subject-side utility, the
	 * sheet uses + elsewhere. Before the per-name report, that sheet-wide
	 * "uses siblings" answer dropped every following sibling's subtree. */
	chk_sib(".nav-open .panel{width:1px}li+li{width:2px}", "");
}

static void test_features(void)
{
	struct feat f;

	printf("\n-- feature scan --\n");

	chk_feat("a{width:1px}", false, false);
	chk_feat("a:hover{width:1px}", true, false);
	chk_feat("a:active{width:1px}", true, false);
	chk_feat("a:focus{width:1px}", false, false);

	/* Off the subject: the state change reaches other elements. */
	chk_feat(".card:hover .title{width:1px}", true, true);
	chk_feat("li:hover>ul{width:1px}", true, true);
	chk_feat("a:hover+b{width:1px}", true, true);

	/* On the subject, with an ancestor part that has no state. */
	chk_feat(".card .title:hover{width:1px}", true, false);

	/* An argument selector is never the subject. */
	chk_feat("nav:has(a:hover){width:1px}", true, true);

	/* Both shapes in one sheet: reach wins. */
	chk_feat("a:hover{width:1px}.c:hover .d{width:2px}", true, true);

	/* Inside a media block, and behind an unmatched one -- the scan is
	 * about what the sheet could ever select, not what it does today. */
	chk_feat("@media screen{a:hover{width:1px}}", true, false);

	/* Names inside a functional pseudo-class used to be invisible to the
	 * scan, which made the port skip invalidation it needed. */
	if (scan(":is(.title) a{width:1px}", &f)) {
		printf("%-42s class .title seen=%d (want 1)%s\n",
			":is(.title) a", f.saw_class_title,
			f.saw_class_title ? "" : "   <-- FAIL");
		if (!f.saw_class_title)
			fails++;
	}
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

	test_matching();
	test_features();
	test_sibling_lhs();

	printf("\n%s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL", fails,
			fails == 1 ? "" : "s");
	return fails != 0;
}
