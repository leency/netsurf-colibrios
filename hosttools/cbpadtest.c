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

/* --- driver ---------------------------------------------------------------
 *
 * Does the port's UA `input[type=checkbox]{padding:0 !important}` actually beat
 * tomshardware.com's `padding:0 0 10px 25px`?  The drawn square is the content
 * box, so an author padding that exceeds the declared border-box width leaves
 * zero content and html_redraw_checkbox() paints nothing at all.
 *
 * Reports the computed padding and what the used content box works out at.
 */
static int fails;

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

struct boxmodel {
	int pad[4];		/* TOP RIGHT BOTTOM LEFT, px */
	int width, height;	/* declared, px (-1 = auto) */
	int border_box;		/* box-sizing: border-box */
};

static int len_px(const css_unit_ctx *uc, const css_computed_style *s,
		css_fixed v, css_unit u)
{
	return FIXTOINT(css_unit_len2device_px(s, uc, v, u));
}

static int probe(const char **texts, const css_origin *origins, int n,
		struct boxmodel *out)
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
	int i;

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

	s = res->styles[CSS_PSEUDO_ELEMENT_NONE];

	css_computed_padding_top(s, &v, &u);
	out->pad[0] = len_px(&unit_ctx, s, v, u);
	css_computed_padding_right(s, &v, &u);
	out->pad[1] = len_px(&unit_ctx, s, v, u);
	css_computed_padding_bottom(s, &v, &u);
	out->pad[2] = len_px(&unit_ctx, s, v, u);
	css_computed_padding_left(s, &v, &u);
	out->pad[3] = len_px(&unit_ctx, s, v, u);

	out->width = (css_computed_width(s, &v, &u) == CSS_WIDTH_SET) ?
			len_px(&unit_ctx, s, v, u) : -1;
	out->height = (css_computed_height(s, &v, &u) == CSS_HEIGHT_SET) ?
			len_px(&unit_ctx, s, v, u) : -1;
	out->border_box = css_computed_box_sizing(s) ==
			CSS_BOX_SIZING_BORDER_BOX;

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	for (i = 0; i < n; i++)
		css_stylesheet_destroy(sheets[i]);
	return 0;
}

/* What layout.c ends up drawing into: the content box. */
static void content_box(const struct boxmodel *b, int *w, int *h)
{
	*w = b->width;
	*h = b->height;
	if (b->border_box) {
		if (*w >= 0) {
			*w -= b->pad[1] + b->pad[3];
			if (*w < 0)
				*w = 0;
		}
		if (*h >= 0) {
			*h -= b->pad[0] + b->pad[2];
			if (*h < 0)
				*h = 0;
		}
	}
}

/* The rule tomshardware.com's newsletter widget ships inline. */
static const char *author_th =
	".newsletter-form__form input[type=checkbox]{"
	"display:inline;flex:0 0 auto;height:13px;margin:0 8px 0 0;"
	"padding:0 0 10px 25px;position:relative;top:2px;width:13px}";

static void run(const char *what, const char *ua, const char *author,
		int want_w, int want_h)
{
	const char *texts[2];
	css_origin origins[2];
	struct boxmodel b;
	int w, h, rc;

	texts[0] = ua;      origins[0] = CSS_ORIGIN_UA;
	texts[1] = author;  origins[1] = CSS_ORIGIN_AUTHOR;

	memset(&b, 0, sizeof(b));
	rc = probe(texts, origins, author != NULL ? 2 : 1, &b);
	if (rc != 0) {
		printf("%-34s select failed rc=%d   <-- FAIL\n", what, rc);
		fails++;
		return;
	}

	content_box(&b, &w, &h);
	printf("%-34s pad=%d/%d/%d/%d bsz=%s decl=%dx%d -> drawn %dx%d "
		"(want %dx%d)%s\n",
		what, b.pad[0], b.pad[1], b.pad[2], b.pad[3],
		b.border_box ? "border" : "content",
		b.width, b.height, w, h, want_w, want_h,
		(w == want_w && h == want_h) ? "" : "   <-- FAIL");
	if (w != want_w || h != want_h)
		fails++;
}

int main(int argc, char **argv)
{
	const char *ua_path = (argc > 1) ? argv[1] :
		"../netsurf-all-3.11/netsurf/frontends/kolibrios/res/default.css";
	char *ua = slurp(ua_path);

	elem("input");
	atr("type", "checkbox");
	anc_tag = "div";
	anc_cls = "newsletter-form__form";

	printf("UA sheet: %s\n\n", ua_path);

	/* No author sheet: the UA's own geometry must survive. */
	run("UA only (auto size)", ua, NULL, -1, -1);

	/* The bug: 25px of author padding-left over a 13px border-box width. */
	run("tomshardware newsletter opt-in", ua, author_th, 13, 13);

	/* A page that sizes the control but adds no padding is unaffected. */
	run("plain 16px checkbox", ua,
		"input[type=checkbox]{width:16px;height:16px}", 16, 16);

	/* Radio buttons take the same path. */
	elem("input");
	atr("type", "radio");
	run("radio, same author padding", ua,
		"input[type=radio]{width:13px;height:13px;"
		"padding:0 0 10px 25px}", 13, 13);

	printf("\n%s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL", fails,
		fails == 1 ? "" : "s");
	free(ua);
	return fails != 0;
}
