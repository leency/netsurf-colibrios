/* Host harness: does res/adblock.css actually hide the ad-slot placeholders?
 *
 * The port ships adblock.css as a UA-origin sheet whose last block collapses
 * javascript-filled ad reservations (`[class*="ad-slot"] { display:none
 * !important }` and friends). theguardian.com still lays out eight 298px
 * blank bands plus a 300px right rail beside "Most popular", all of them
 * <aside class="ad-slot-container dcr-...>, so either the rule is not being
 * parsed or it is not matching.
 *
 * The element under test is configurable (tag + class + attributes), so the
 * same harness covers the sites the sheet was written for (bbc's
 * data-component="ad-slot") and the guardian's class form.
 *
 * Build & run:
 *   ./build-adcsstest.sh && ./adcsstest.exe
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

static css_error parent_style(void *pw, void *n,
		const css_computed_style **style)
{
	(void) pw; (void) n; *style = NULL; return CSS_OK;
}
static css_error node_name(void *pw, void *n, css_qname *qname)
{
	(void) pw; (void) n;
	qname->ns = NULL;
	lwc_intern_string(e_tag, strlen(e_tag), &qname->name);
	return CSS_OK;
}
static css_error node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	lwc_string **c;
	int i;
	(void) pw; (void) n;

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
	(void) pw; (void) n;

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
	(void) pw; (void) n; *parent = NULL; return CSS_OK;
}
static css_error sibling_node(void *pw, void *n, void **sibling)
{
	(void) pw; (void) n; *sibling = NULL; return CSS_OK;
}
static css_error node_has_name(void *pw, void *n,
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
	(void) pw; (void) n;

	*match = false;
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

/* --- driver --------------------------------------------------------------- */

static int fails;
static char *ua_text;		/* res/adblock.css, read once */

static char *slurp(const char *path)
{
	FILE *f = fopen(path, "rb");
	long n;
	char *buf;

	if (f == NULL) {
		fprintf(stderr, "cannot open %s\n", path);
		exit(2);
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc(n + 1);
	if (fread(buf, 1, n, f) != (size_t) n) {
		fprintf(stderr, "short read %s\n", path);
		exit(2);
	}
	buf[n] = '\0';
	fclose(f);
	return buf;
}

/* Select the element against \a sheet_text at UA origin; 1 if the computed
 * display is none. */
static int display_is_none(const char *sheet_text)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	int none;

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
	unit_ctx.root_style = NULL;

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return -5;

	none = css_computed_display_static(
			res->styles[CSS_PSEUDO_ELEMENT_NONE]) ==
			CSS_DISPLAY_NONE;

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
	return none;
}

/* The browser's real context: default.css + adblock.css at UA, user.css at
 * USER, then the author sheets -- all appended through the scoped API with
 * media "screen", exactly as html_css_create_select_ctx() does. */
static int display_is_none_ctx(const char **texts, const css_origin *origins,
		int n)
{
	css_stylesheet_params params;
	css_stylesheet *sheets[8];
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	int none, i;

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

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return -5;

	none = css_computed_display_static(
			res->styles[CSS_PSEUDO_ELEMENT_NONE]) ==
			CSS_DISPLAY_NONE;

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	for (i = 0; i < n; i++)
		css_stylesheet_destroy(sheets[i]);
	return none;
}

static void chk(const char *what, const char *sheet, int expect)
{
	int got = display_is_none(sheet);

	printf("%-52s display:none=%-3d (want %d)%s\n", what, got, expect,
		got == expect ? "" : "   <-- FAIL");
	if (got != expect)
		fails++;
}

/* The same check against the real res/adblock.css. */
static void chk_ua(const char *what, int expect)
{
	chk(what, ua_text, expect);
}

/* --- empty-@media harness -------------------------------------------------
 * Does an @media rule with NO prelude (`@media{...}`, which stitches emits for
 * every component rule) match?  washingtonpost.com's whole design system lives
 * inside one, and every wpds-c-* box came out unstyled.
 */
static const char *disp_name(uint8_t d)
{
	switch (d) {
	case CSS_DISPLAY_INLINE: return "inline";
	case CSS_DISPLAY_BLOCK: return "block";
	case CSS_DISPLAY_LIST_ITEM: return "list-item";
	case CSS_DISPLAY_FLEX: return "flex";
	case CSS_DISPLAY_INLINE_FLEX: return "inline-flex";
	case CSS_DISPLAY_GRID: return "grid";
	case CSS_DISPLAY_NONE: return "none";
	case CSS_DISPLAY_INLINE_BLOCK: return "inline-block";
	}
	return "other";
}

static void probe(const char *what, const char *sheet_text)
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

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) return;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	if (css_stylesheet_data_done(sheet) != CSS_OK) {
		printf("%-34s data_done FAILED\n", what);
		return;
	}
	if (css_select_ctx_create(&ctx) != CSS_OK) return;
	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(768);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(997);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.root_style = NULL;

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) {
		printf("%-34s select FAILED\n", what);
		return;
	}
	printf("%-34s display: %s\n", what,
		disp_name(css_computed_display_static(
			res->styles[CSS_PSEUDO_ELEMENT_NONE])));
	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

int main(int argc, char **argv)
{
	elem("ul"); cls("wpds-c-HSxXB");

	probe("plain rule",              ".wpds-c-HSxXB{display:flex}");
	probe("@media screen",           "@media screen{.wpds-c-HSxXB{display:flex}}");
	probe("@media (min-width:900px)","@media (min-width:900px){.wpds-c-HSxXB{display:flex}}");
	probe("@media all",              "@media all{.wpds-c-HSxXB{display:flex}}");
	probe("@media{} EMPTY PRELUDE",  "@media{.wpds-c-HSxXB{display:flex}}");
	probe("@media print MUST NOT match",
		"@media print{.wpds-c-HSxXB{display:flex}}");
	probe("@media print olx shape",
		"@media print{*,:after,:before{background:0 0!important}"
		".wpds-c-HSxXB{display:flex}}");
	probe("stitches shape",
		"--sxs{--sxs:0 t-x}@media{.wpds-c-HSxXB{display:none}}"
		"--sxs{--sxs:2 t-y}@media{.wpds-c-HSxXB{display:flex}}");

	if (argc > 1) {
		char *t = slurp(argv[1]);
		probe(argv[1], t);
		free(t);
	}
	return 0;
}
