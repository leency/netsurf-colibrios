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

int main(int argc, char **argv)
{
	ua_text = slurp(argc > 1 ? argv[1] :
			"../netsurf-all-3.11/netsurf/frontends/kolibrios/res/adblock.css");

	/* --- the rule in isolation: does libcss parse/match it at all? ----- */
	elem("aside"); cls("ad-slot-container"); cls("dcr-174zwgl");
	chk("isolated [class*=\"ad-slot\"]",
		"[class*=\"ad-slot\"]{display:none !important}", 1);
	chk("isolated, unquoted",
		"[class*=ad-slot]{display:none !important}", 1);
	chk("isolated [class*=\"container\"]",
		"[class*=\"container\"]{display:none !important}", 1);
	chk("isolated [class*=\"zzz\"] misses",
		"[class*=\"zzz\"]{display:none !important}", 0);
	chk("isolated .ad-slot-container",
		".ad-slot-container{display:none !important}", 1);
	chk("the port's whole last block",
		"[data-component=\"ad-slot\"],\n"
		"[data-testid=\"ad-unit\"],\n"
		".dotcom-ad,\n"
		"#dotcom-interstitial,\n"
		"div[id^=\"dotcom-\"],\n"
		".adsbygoogle,\n"
		"ins.adsbygoogle,\n"
		"[id^=\"google_ads_\"],\n"
		"[class*=\"AdSlot\"],\n"
		"[class*=\"ad-slot\"],\n"
		"[class*=\"advertisement-slot\"],\n"
		".ad-banner, .ad-container, .ad-wrapper, .ad-placeholder {\n"
		"\tdisplay: none !important;\n"
		"}\n", 1);

	/* --- the shipped sheet, whole ------------------------------------- */
	elem("aside"); cls("ad-slot-container"); cls("dcr-174zwgl");
	atr("data-ad-slot", "true");
	chk_ua("guardian  aside.ad-slot-container", 1);

	elem("div"); cls("js-ad-slot"); cls("ad-slot"); cls("ad-slot--mostpop");
	atr("id", "dfp-ad--mostpop");
	chk_ua("guardian  div.ad-slot#dfp-ad--mostpop", 1);

	elem("div"); atr("data-component", "ad-slot");
	chk_ua("bbc      div[data-component=ad-slot]", 1);

	elem("div"); cls("dotcom-ad");
	chk_ua("bbc      div.dotcom-ad", 1);

	elem("ins"); cls("adsbygoogle");
	chk_ua("adsense  ins.adsbygoogle", 1);

	/* Must NOT be hidden: an ordinary element. */
	elem("div"); cls("content-footer"); cls("dcr-1lnbocu");
	chk_ua("plain    div.content-footer stays visible", 0);

	/* --- the classic block, after the 2026 rewrite --------------------
	 *
	 * That pass moved every `*[src*=...]` / `*[href*=...]` rule out of
	 * libcss's universal chain (walked for EVERY element of every page)
	 * into the element chains for the tags that can actually carry the
	 * attribute and draw a box. 102 universal selectors became 2. These
	 * cases exist so the move stays a MOVE: the patterns must still hide
	 * what they hid on the tags they were re-filed under. */
	elem("img"); atr("src", "/i/ads/leaderboard.gif");
	chk_ua("classic  img[src=/i/ads/...]", 1);

	elem("img"); atr("src", "https://cdn.example.com/x/advert-300x250.png");
	chk_ua("classic  img[src=...advert...]", 1);

	elem("img"); atr("src", "/publicidad/lateral.gif");
	chk_ua("classic  img[src=/publicidad/...]", 1);

	elem("img"); atr("alt", "Sponsored Links");
	chk_ua("classic  img[alt=Sponsored Links]", 1);

	elem("iframe"); atr("src", "/adframe/top.html");
	chk_ua("classic  iframe[src=/adframe/...]", 1);

	elem("a"); atr("href", "/out.cgi?banner=17");
	chk_ua("classic  a[href=...?banner...]", 1);

	elem("div"); atr("id", "sponsored-advert-rail");
	chk_ua("classic  div[id*=advert]", 1);

	elem("div"); atr("id", "adstrip");
	chk_ua("classic  div#adstrip (was div[id=\"adstrip\"])", 1);

	elem("td"); cls("cnnNavAd");
	chk_ua("classic  td.cnnNavAd (was td[class=\"cnnNavAd\"])", 1);

	elem("span"); cls("ad");
	chk_ua("classic  .ad (was *[class=\"ad\"])", 1);

	/* Ordinary page furniture the classic list used to eat. `.ad` is a
	 * whole-class match, not a substring, and `img[src*=".ad"]` -- which
	 * matched header.adaptive.svg as readily as an ad, and needed a
	 * `display:inline` whitelist block to paper over -- is gone. */
	elem("img"); atr("src", "/static/header.adaptive.svg");
	chk_ua("plain    img[src=header.adaptive.svg] stays visible", 0);

	elem("img"); atr("src", "/img/gradient.png");
	chk_ua("plain    img[src=/img/gradient.png] stays visible", 0);

	elem("div"); cls("addendum");
	chk_ua("plain    div.addendum stays visible", 0);

	elem("a"); atr("href", "/products/adapters");
	chk_ua("plain    a[href=/products/adapters] stays visible", 0);

	elem("p"); cls("lead");
	chk_ua("plain    bare <p> touches no universal rule", 0);

	/* --- the browser's real context ----------------------------------- */
	{
		char *base = slurp("../netsurf-all-3.11/netsurf/frontends/"
				   "kolibrios/res/default.css");
		char *user = slurp("../netsurf-all-3.11/netsurf/frontends/"
				   "kolibrios/res/user.css");
		/* What the guardian's emotion sheet says about the slot. */
		static const char *author =
			".dcr-174zwgl{padding-bottom:20px;position:relative;"
			"margin:0 auto;text-align:left;display:block;"
			"min-width:300px;max-width:300px;min-height:274px;}";
		const char *texts[4];
		css_origin origins[4];
		int got;

		texts[0] = base;   origins[0] = CSS_ORIGIN_UA;
		texts[1] = ua_text; origins[1] = CSS_ORIGIN_UA;
		texts[2] = user;   origins[2] = CSS_ORIGIN_USER;
		texts[3] = author; origins[3] = CSS_ORIGIN_AUTHOR;

		elem("aside"); cls("ad-slot-container"); cls("dcr-174zwgl");
		atr("data-ad-slot", "true");

		got = display_is_none_ctx(texts, origins, 4);
		printf("%-52s display:none=%-3d (want 1)%s\n",
			"full ctx  base+adblock+user+author", got,
			got == 1 ? "" : "   <-- FAIL");
		if (got != 1)
			fails++;

		/* Same, minus the adblock sheet: the slot must survive, or
		 * the check above proves nothing. */
		texts[1] = "/* no adblock */";
		got = display_is_none_ctx(texts, origins, 4);
		printf("%-52s display:none=%-3d (want 0)%s\n",
			"full ctx  without adblock.css", got,
			got == 0 ? "" : "   <-- FAIL");
		if (got != 0)
			fails++;
	}

	/* --- tomshardware.com's blank strip above TRENDING ----------------
	 *
	 * A GPT (DoubleClick for Publishers) reservation: 100px of nothing
	 * between the masthead and the first content band. */
	elem("div"); cls("dfp-leaderboard-container");
	chk("tomshw  div.dfp-leaderboard-container", ua_text, 1);

	elem("div"); cls("ad-unit"); atr("id", "top-leaderboard");
	chk("tomshw  div.ad-unit#top-leaderboard", ua_text, 1);

	/* A real leaderboard (sports/gaming standings) must survive: only the
	 * "dfp-" prefix is an ad name, "leaderboard" on its own is content. */
	elem("table"); cls("leaderboard");
	chk("plain   table.leaderboard stays visible", ua_text, 0);

	/* --- the whole origin/importance cascade table --------------------
	 *
	 * Two sheets, same selector, same specificity: the first sets
	 * display:none, the second display:inline. Which value survives says
	 * which declaration outranked the other. Expectations are CSS 2.1
	 * 6.4.1: UA - < user - < author - < author i < user i < UA i.
	 */
	{
		static const struct { css_origin o; int imp; const char *n; }
		rank[] = {
			{ CSS_ORIGIN_UA,     0, "UA -" },
			{ CSS_ORIGIN_USER,   0, "USER -" },
			{ CSS_ORIGIN_AUTHOR, 0, "AUTHOR -" },
			{ CSS_ORIGIN_AUTHOR, 1, "AUTHOR i" },
			{ CSS_ORIGIN_USER,   1, "USER i" },
			{ CSS_ORIGIN_UA,     1, "UA i" },
		};
		int a, b, bad = 0;

		elem("aside"); cls("ad-slot-container");

		for (a = 0; a < 6; a++) {
			for (b = 0; b < 6; b++) {
				char first[96], second[96];
				const char *t[2];
				css_origin o[2];
				int got, want_second;

				sprintf(first, ".ad-slot-container"
					"{display:none%s}",
					rank[a].imp ? " !important" : "");
				sprintf(second, ".ad-slot-container"
					"{display:inline%s}",
					rank[b].imp ? " !important" : "");
				t[0] = first;  o[0] = rank[a].o;
				t[1] = second; o[1] = rank[b].o;

				/* got: 1 = display:none survived (first won) */
				got = display_is_none_ctx(t, o, 2);
				/* Equal rank -> later declaration wins. */
				want_second = (b >= a);

				if (got != (want_second ? 0 : 1)) {
					printf("  cascade FAIL existing=%-9s "
					       "new=%-9s -> %s won\n",
						rank[a].n, rank[b].n,
						got ? "existing" : "new");
					bad++;
				}
			}
		}
		printf("%-52s %d/36 pairs%s\n", "cascade table (CSS 2.1 6.4.1)",
			36 - bad, bad == 0 ? "" : "   <-- FAIL");
		fails += bad;
	}

	printf("\n%s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL", fails,
			fails == 1 ? "" : "s");
	return fails != 0;
}
