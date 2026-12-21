/* Host harness: CSS cascade layers -- does `@layer` rank below unlayered CSS?
 *
 * The element under test is `div#w.widget-area` with a `body.flexi-page`
 * ancestor (tag + id + classes are configurable, and there is one ancestor
 * node, so a descendant selector can be exercised). Each case reports the
 * computed margin-top, which says which rule won.
 *
 * Build & run:
 *   ./build-layertest.sh && ./layertest.exe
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

/* --- the element under test ---------------------------------------------- */

#define MAX_CLS 8
#define MAX_ATR 8

static const char *e_tag = "aside";
static const char *e_cls[MAX_CLS];
static int e_ncls;
static struct { const char *name, *val; } e_atr[MAX_ATR];
static int e_natr;

static void elem(const char *tag)
{
	e_tag = tag;
	e_ncls = 0;
	e_natr = 0;
}
static void cls(const char *c) { e_cls[e_ncls++] = c; }
static void atr(const char *n, const char *v)
{
	e_atr[e_natr].name = n;
	e_atr[e_natr].val = v;
	e_natr++;
}

/* The class attribute as one string, which is what an [class*=] test reads. */
static const char *class_attr(void)
{
	static char buf[256];
	int i;

	buf[0] = '\0';
	for (i = 0; i < e_ncls; i++) {
		if (i != 0)
			strcat(buf, " ");
		strcat(buf, e_cls[i]);
	}
	return buf;
}

static const char *attr_lookup(const css_qname *qname)
{
	const char *n = lwc_string_data(qname->name);
	size_t nlen = lwc_string_length(qname->name);
	int i;

	if (nlen == 5 && strncasecmp(n, "class", 5) == 0)
		return e_ncls != 0 ? class_attr() : NULL;

	for (i = 0; i < e_natr; i++) {
		if (strlen(e_atr[i].name) == nlen &&
		    strncasecmp(e_atr[i].name, n, nlen) == 0)
			return e_atr[i].val;
	}
	return NULL;
}

/* --- select handler ------------------------------------------------------- */

static const char *anc_tag;
static const char *anc_cls;

static css_error parent_style(void *pw, void *n,
		const css_computed_style **style)
{
	(void) pw; (void) n; *style = NULL; return CSS_OK;
}
/* Node 2 is the ancestor: libcss builds a parent's ancestor filter from
 * these three, so they must describe it, not the element. */
static css_error node_name(void *pw, void *n, css_qname *qname)
{
	const char *tag = (n == (void *) 2) ? anc_tag : e_tag;
	(void) pw;
	qname->ns = NULL;
	lwc_intern_string(tag, strlen(tag), &qname->name);
	return CSS_OK;
}
static css_error node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	lwc_string **c;
	int i;
	(void) pw;

	if (n == (void *) 2) {
		*classes = NULL;
		*n_classes = 0;
		if (anc_cls != NULL) {
			c = malloc(sizeof(*c));
			lwc_intern_string(anc_cls, strlen(anc_cls), &c[0]);
			*classes = c;
			*n_classes = 1;
		}
		return CSS_OK;
	}
	if (e_ncls == 0) {
		*classes = NULL;
		*n_classes = 0;
		return CSS_OK;
	}
	c = malloc(sizeof(*c) * e_ncls);
	for (i = 0; i < e_ncls; i++)
		lwc_intern_string(e_cls[i], strlen(e_cls[i]), &c[i]);
	*classes = c;
	*n_classes = e_ncls;
	return CSS_OK;
}
static css_error node_id(void *pw, void *n, lwc_string **id)
{
	const char *v;
	css_qname q;
	(void) pw;

	if (n == (void *) 2) {
		*id = NULL;
		return CSS_OK;
	}
	lwc_intern_string("id", 2, &q.name);
	v = attr_lookup(&q);
	lwc_string_unref(q.name);
	if (v == NULL) {
		*id = NULL;
		return CSS_OK;
	}
	lwc_intern_string(v, strlen(v), id);
	return CSS_OK;
}
static css_error named_ancestor_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	(void) pw;
	*parent = NULL;
	if (n == (void *) 1 &&
	    lwc_string_length(qname->name) == strlen(anc_tag) &&
	    strncasecmp(lwc_string_data(qname->name), anc_tag,
			strlen(anc_tag)) == 0)
		*parent = (void *) 2;
	return CSS_OK;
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
	*parent = (n == (void *) 1) ? (void *) 2 : NULL;
	return CSS_OK;
}
static css_error sibling_node(void *pw, void *n, void **sibling)
{
	(void) pw; (void) n; *sibling = NULL; return CSS_OK;
}
static css_error node_has_name(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	const char *tag = (n == (void *) 2) ? anc_tag : e_tag;
	(void) pw;
	*match = (lwc_string_length(qname->name) == strlen(tag) &&
		  strncasecmp(lwc_string_data(qname->name), tag,
			      strlen(tag)) == 0);
	return CSS_OK;
}

static css_error node_has_name_unused(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	(void) pw; (void) n;
	*match = (lwc_string_length(qname->name) == strlen(e_tag) &&
		  strncasecmp(lwc_string_data(qname->name), e_tag,
			      strlen(e_tag)) == 0);
	return CSS_OK;
}
static css_error node_has_class(void *pw, void *n,
		lwc_string *name, bool *match)
{
	int i;
	(void) pw;

	*match = false;
	if (n == (void *) 2) {
		*match = (anc_cls != NULL &&
			  lwc_string_length(name) == strlen(anc_cls) &&
			  strncmp(lwc_string_data(name), anc_cls,
				  strlen(anc_cls)) == 0);
		return CSS_OK;
	}
	for (i = 0; i < e_ncls; i++) {
		if (lwc_string_length(name) == strlen(e_cls[i]) &&
		    strncasecmp(lwc_string_data(name), e_cls[i],
				strlen(e_cls[i])) == 0) {
			*match = true;
			break;
		}
	}
	return CSS_OK;
}
static css_error node_has_id(void *pw, void *n, lwc_string *name, bool *match)
{
	css_qname q;
	const char *v;
	(void) pw; (void) n;

	lwc_intern_string("id", 2, &q.name);
	v = attr_lookup(&q);
	lwc_string_unref(q.name);
	*match = (v != NULL && lwc_string_length(name) == strlen(v) &&
		  strncmp(lwc_string_data(name), v, strlen(v)) == 0);
	return CSS_OK;
}
static css_error node_has_attribute(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	(void) pw; (void) n;
	*match = attr_lookup(qname) != NULL;
	return CSS_OK;
}
static css_error node_has_attribute_equal(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	const char *v = attr_lookup(qname);
	(void) pw; (void) n;
	*match = (v != NULL && lwc_string_length(value) == strlen(v) &&
		  strncmp(lwc_string_data(value), v, strlen(v)) == 0);
	return CSS_OK;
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
	/* whitespace-separated word match, as [attr~=v] */
	const char *v = attr_lookup(qname);
	const char *p;
	size_t vlen = lwc_string_length(value);
	(void) pw; (void) n;

	*match = false;
	if (v == NULL || vlen == 0)
		return CSS_OK;
	for (p = v; *p != '\0'; ) {
		const char *e = p;
		while (*e != '\0' && *e != ' ')
			e++;
		if ((size_t) (e - p) == vlen &&
		    strncasecmp(p, lwc_string_data(value), vlen) == 0) {
			*match = true;
			break;
		}
		p = (*e == '\0') ? e : e + 1;
	}
	return CSS_OK;
}
static css_error node_has_attribute_prefix(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	const char *v = attr_lookup(qname);
	size_t vlen = lwc_string_length(value);
	(void) pw; (void) n;

	*match = (v != NULL && vlen != 0 && strlen(v) >= vlen &&
		  strncasecmp(v, lwc_string_data(value), vlen) == 0);
	return CSS_OK;
}
static css_error node_has_attribute_suffix(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	const char *v = attr_lookup(qname);
	size_t vlen = lwc_string_length(value);
	(void) pw; (void) n;

	*match = (v != NULL && vlen != 0 && strlen(v) >= vlen &&
		  strncasecmp(v + strlen(v) - vlen,
			      lwc_string_data(value), vlen) == 0);
	return CSS_OK;
}
static css_error node_has_attribute_substring(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	const char *v = attr_lookup(qname);
	const char *vd = lwc_string_data(value);
	size_t vlen = lwc_string_length(value);
	size_t i, len;
	(void) pw; (void) n;

	*match = false;
	if (v == NULL || vlen == 0)
		return CSS_OK;
	len = strlen(v);
	if (len < vlen)
		return CSS_OK;
	for (i = 0; i + vlen <= len; i++) {
		if (strncasecmp(v + i, vd, vlen) == 0) {
			*match = true;
			break;
		}
	}
	return CSS_OK;
}
static css_error node_is_root(void *pw, void *n, bool *match)
{
	(void) pw; (void) n; *match = true; return CSS_OK;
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
/* When set, the element carries a `margin-top` presentational hint of this
 * many px -- what `<svg width=..>` / `<td width=..>` become. A hint ranks below
 * every author declaration, layered or not. */
static int hint_margin_top_px = -1;

static css_error node_presentational_hint(void *pw, void *node,
		uint32_t *nhints, css_hint **hints)
{
	static css_hint h[1];
	(void) pw; (void) node;

	if (hint_margin_top_px < 0) {
		*nhints = 0;
		*hints = NULL;
		return CSS_OK;
	}

	memset(h, 0, sizeof(h));
	h[0].prop = CSS_PROP_MARGIN_TOP;
	h[0].status = CSS_MARGIN_SET;
	h[0].data.length.value = INTTOFIX(hint_margin_top_px);
	h[0].data.length.unit = CSS_UNIT_PX;
	*nhints = 1;
	*hints = h;
	return CSS_OK;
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

/* --- driver ---------------------------------------------------------------
 *
 * CSS cascade layers: does `@layer` actually rank below unlayered CSS?
 *
 * CSS Cascade 5 6.1 orders declarations of one origin by LAYER before
 * specificity, with unlayered declarations forming the last (highest) layer --
 * and reverses that order for `!important`. libcss used to flatten @layer into
 * plain source order, so a layered high-specificity rule beat an unlayered
 * `*{margin:0}`: tomshardware.com's Tailwind preflight lost to its own
 * `@layer legacy` widget margins and the page opened with a 60px blank strip
 * above the masthead.
 *
 * Each case selects `div#w.widget-area` (with a `body.flexi-page.responsive`
 * ancestor, so the real selector can be used) and reports margin-top.
 *
 *   ./build-layertest.sh && ./layertest.exe
 */
static int fails;

/* The node's style attribute for the next margin_top_px(), or NULL. */
static const char *inline_css;

static int margin_top_px(const char **texts, const css_origin *origins, int n)
{
	css_stylesheet_params params;
	css_stylesheet *sheets[8];
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	const css_computed_style *s;
	css_fixed v = 0;
	css_unit u = CSS_UNIT_PX;
	css_stylesheet *inl = NULL;
	int px, i;

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return -4;

	for (i = 0; i < n; i++) {
		memset(&params, 0, sizeof(params));
		params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
		params.level = CSS_LEVEL_DEFAULT;
		params.url = "http://test/";
		params.resolve = resolve_url;

		if (css_stylesheet_create(&params, &sheets[i]) != CSS_OK)
			return -2;
		css_stylesheet_append_data(sheets[i],
				(const uint8_t *) texts[i], strlen(texts[i]));
		if (css_stylesheet_data_done(sheets[i]) != CSS_OK)
			return -3;
		if (css_select_ctx_append_sheet_scoped(ctx, sheets[i],
				origins[i], "screen", 0) != CSS_OK)
			return -6;
	}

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

	if (inline_css != NULL) {
		memset(&params, 0, sizeof(params));
		params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
		params.level = CSS_LEVEL_DEFAULT;
		params.url = "http://test/";
		params.resolve = resolve_url;
		params.inline_style = true;

		if (css_stylesheet_create(&params, &inl) != CSS_OK)
			return -2;
		css_stylesheet_append_data(inl, (const uint8_t *) inline_css,
				strlen(inline_css));
		if (css_stylesheet_data_done(inl) != CSS_OK)
			return -3;
	}

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, inl,
			&handler, NULL, &res) != CSS_OK)
		return -5;

	s = res->styles[CSS_PSEUDO_ELEMENT_NONE];
	if (css_computed_margin_top(s, &v, &u) == CSS_MARGIN_SET)
		px = FIXTOINT(css_unit_len2device_px(s, &unit_ctx, v, u));
	else
		px = -2;			/* auto */

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	if (inl != NULL)
		css_stylesheet_destroy(inl);
	for (i = 0; i < n; i++)
		css_stylesheet_destroy(sheets[i]);
	return px;
}

static void run(const char *what, const char *author, int want)
{
	const char *texts[1];
	css_origin origins[1];
	int got;

	texts[0] = author;  origins[0] = CSS_ORIGIN_AUTHOR;

	got = margin_top_px(texts, origins, 1);
	printf("%-46s margin-top=%-4d (want %d)%s\n", what, got, want,
		got == want ? "" : "   <-- FAIL");
	if (got != want)
		fails++;
}

static void run2(const char *what, const char *a, const char *b, int want)
{
	const char *texts[2];
	css_origin origins[2];
	int got;

	texts[0] = a;  origins[0] = CSS_ORIGIN_AUTHOR;
	texts[1] = b;  origins[1] = CSS_ORIGIN_AUTHOR;

	got = margin_top_px(texts, origins, 2);
	printf("%-46s margin-top=%-4d (want %d)%s\n", what, got, want,
		got == want ? "" : "   <-- FAIL");
	if (got != want)
		fails++;
}

/* The shape tomshardware.com ships: Tailwind preflight unlayered, the site's
 * legacy sheet inside @layer, and the legacy selector far more specific. */
#define TH_LEGACY \
	"body.flexi-page div#w.widget-area:not(.zzz)" \
	"{margin-top:30px;margin-bottom:30px}"

int main(void)
{
	elem("div");
	atr("id", "w");
	cls("widget-area");
	anc_tag = "body";
	anc_cls = "flexi-page";

	/* Sanity: without @layer the specific rule wins, as it always did. */
	run("no layer: specific rule wins",
		"*{margin:0}" TH_LEGACY, 30);

	/* The fix: unlayered beats layered whatever the specificity. */
	run("unlayered * beats a layered id+class rule",
		"*{margin:0}@layer legacy{" TH_LEGACY "}", 0);

	/* Order within the sheet must not matter. */
	run("...and with the layer written first",
		"@layer legacy{" TH_LEGACY "}*{margin:0}", 0);

	/* Across sheets too: layers are per-origin, not per-sheet. */
	run2("unlayered sheet beats a layered sheet",
		"@layer legacy{" TH_LEGACY "}", "*{margin:0}", 0);
	run2("...and in the other sheet order",
		"*{margin:0}", "@layer legacy{" TH_LEGACY "}", 0);

	/* Two layered rules still cascade among themselves by specificity. */
	run("inside one layer, specificity still decides",
		"@layer a{*{margin:0}" TH_LEGACY "}", 30);
	run("...regardless of the order they appear in",
		"@layer a{" TH_LEGACY "*{margin:0}}", 30);

	/* Nested layers are layers. */
	run("nested @layer is still layered",
		"*{margin:0}@layer a{@layer b{" TH_LEGACY "}}", 0);

	/* @media inside a layer keeps both properties. */
	run("@media inside @layer: matched, still layered",
		"*{margin:0}@layer a{@media screen{" TH_LEGACY "}}", 0);
	run("@media inside @layer: unmatched stays out",
		"@layer a{@media print{" TH_LEGACY "}}", 0);

	/* !important reverses the layer order: layered important wins. */
	run("important: layered beats unlayered",
		"*{margin:0 !important}"
		"@layer a{div{margin-top:30px !important}}", 30);
	run("important still beats normal in the same layer",
		"@layer a{div{margin-top:30px !important}}"
		".widget-area{margin-top:5px}", 30);

	/* The statement form only declares an order and must be inert. */
	run("@layer a,b; statement is inert",
		"@layer a,b;" TH_LEGACY, 30);

	/* A layer whose rules are the only ones still applies. */
	run("layered rule with no rival applies",
		"@layer a{" TH_LEGACY "}", 30);

	/* Ordering BETWEEN named layers: a later layer wins whatever the
	 * specificities, which is the whole point of a design system's layer
	 * list. www.firefox.com puts `a:link{color:...}` in `@layer defaults`
	 * and `.fl-button{color:...}` in `@layer components` -- specificity
	 * says defaults, the layer order says components, and the "Get
	 * Firefox" button is only white if the layer order wins. */
	run("a later layer beats an earlier, more specific one",
		"@layer early{" TH_LEGACY "}@layer late{*{margin:0}}", 0);
	run("...and source order is what names the earlier layer",
		"@layer f2{*{margin:0}}@layer s2{" TH_LEGACY "}", 30);
	run("@layer a,b; declares the order the blocks then use",
		"@layer l3,e3;"
		"@layer e3{" TH_LEGACY "}@layer l3{*{margin:0}}", 30);

	/* The registry that orders layer names is process-wide and is never
	 * reset -- see css__layer_ordinal(). It has to be: the compiled-sheet
	 * cache hands a parsed sheet, ordinals and all, to a LATER page, so
	 * renumbering underneath it would misrank every rule in it.
	 *
	 * The cost is that the FIRST document to mention a pair of names fixes
	 * their order for the process. A later page that declares the opposite
	 * order for the same two names keeps the first one's -- which is what
	 * this asserts, so the day it stops being true is a deliberate change
	 * and not a surprise. `early`/`late` were ordered early-then-late by
	 * the cases above. */
	run("a later page cannot reorder names already seen",
		"@layer late,early;"
		"@layer early{" TH_LEGACY "}@layer late{*{margin:0}}", 0);
	run("an unnamed @layer is its own layer, ordered in place",
		"@layer{" TH_LEGACY "}@layer{*{margin:0}}", 0);
	run("a nested layer sorts inside its parent's band",
		"@layer outer{@layer in{" TH_LEGACY "}}@layer after{*{margin:0}}",
		0);
	/* Reversed for !important (CSS Cascade 5 6.1). */
	run("important: the EARLIER layer wins",
		"@layer early{body.flexi-page div#w.widget-area"
		"{margin-top:30px!important}}"
		"@layer late{*{margin-top:0!important}}", 30);

	/* A presentational hint (`<svg width=32>`, `<td width=..>`) ranks below
	 * EVERY author declaration, so a layered rule must still beat it --
	 * tomshardware.com's locale caret is `<svg width="32px" height="32px">`
	 * under `@layer tw-utilities{.size-1\.5{width:6px;height:6px}}`, and a
	 * hint left in the highest layer drew it 32px. */
	hint_margin_top_px = 99;
	run("hint loses to an unlayered rule", "div{margin-top:7px}", 7);
	run("hint loses to a LAYERED rule too",
		"@layer a{div{margin-top:7px}}", 7);
	run("hint loses to a layered universal rule",
		"@layer a{*{margin-top:7px}}", 7);
	run("hint applies when no rule sets it", "div{color:red}", 99);
	hint_margin_top_px = -1;

	/* The style attribute (CSS Cascade 5 6.1): element-attached styles are
	 * compared after origin/importance and context, BEFORE layers and
	 * specificity. `style="...!important"` lost to any sheet's
	 * `!important` -- the inline block ran in the outer tree context,
	 * which wins only for normal declarations. */
	inline_css = "margin-top:5px";
	run("inline beats a sheet rule", "div#w{margin-top:7px}", 5);
	run("inline loses to a sheet !important",
		"div{margin-top:7px!important}", 7);
	inline_css = "margin-top:5px!important";
	run("inline !important beats a sheet !important",
		"body.flexi-page div#w.widget-area{margin-top:7px!important}", 5);
	run("inline !important beats a LAYERED !important",
		"@layer a{div{margin-top:7px!important}}", 5);
	inline_css = "margin-top:5px";
	run("inline beats a layered rule", "@layer a{div#w{margin-top:7px}}", 5);
	inline_css = NULL;

	printf("\n%s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL", fails,
		fails == 1 ? "" : "s");
	return fails != 0;
}
