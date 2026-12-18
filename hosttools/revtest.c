/* Host harness: does reusing per-select buffers change what selection says?
 *
 * Two allocations were made to live across selects rather than being made and
 * thrown away per element: the scratch token vectors that var() substitution
 * writes into (customprop.c), and the `revert` tracking buffer, of which only
 * the style pointers are now cleared (select.c). Together they took a
 * weather.com-shaped select from 33 allocations to 9.
 *
 * Both are cross-element state, so the failure they invite is contamination:
 * element N seeing something element N-1 left behind. That is what this
 * checks, and it checks it without having to enumerate what "correct" is --
 * the same elements are selected twice, once through ONE context (where the
 * buffers are reused) and once through a fresh context per element (where
 * they cannot be), and the two runs must agree property for property.
 *
 * The elements are chosen to make the buffers dirty in different ways:
 * `revert` against a UA/user rule that matches and one that does not, var()
 * chains of different depths and one that fails, and plain elements in
 * between.
 *
 * Build & run:
 *   ./build-revtest.sh && ./revtest.exe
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

/* Three origins, so a `revert` at author origin has a user value to go back
 * to and the origin-boundary snapshot (the one that fills the revert buffer)
 * actually happens. */
static const char *ua_css =
	"p { color: #ff0000; font-style: italic; width: 11px }\n"
	"div { color: #ff0000 }\n"
	"p::before { content: \"x\"; color: #ff0000 }\n";

static const char *user_css =
	"p { color: #00ff00; width: 22px }\n"
	"p::before { color: #00ff00 }\n";

static const char *author_css =
	":root { --c: #0000ff; --w: 33px; --deep: var(--w); "
	"        --loop: var(--missing) }\n"
	".rv    { color: revert }\n"
	".rvw   { width: revert }\n"
	".var   { color: var(--c); width: var(--w) }\n"
	".deep  { width: var(--deep) }\n"
	".bad   { width: var(--loop, 44px) }\n"
	".plain { font-style: normal }\n"
	/* The pseudo-element pair is the sharp end of the revert-buffer
	 * reuse. The origin-boundary snapshot only fills
	 * revert[origin].style[pseudo] for pseudos that ALREADY have a style
	 * -- and `p::before` has one from the UA sheet, while `div::before`
	 * gets its first style from the rule below, which runs after both
	 * boundaries have passed. So a div selected after a p finds the p's
	 * snapshot still in the slot, pointing at a style destroyed when the
	 * p's selection finalised. Clearing the style pointers on reuse is
	 * what stops that being read. */
	".pb::before { color: revert }\n";

/* The elements, in the order one context sees them. Interleaved on purpose:
 * a revert-taking element straight after a var()-heavy one, an element whose
 * tag the UA and user sheets do not match at all (so its revert must fall
 * back to the initial value, not to the previous element's snapshot), and
 * repeats of earlier elements at the end -- if the first `p.rv` and the last
 * one disagree, something was carried over. */
/* Expected width, as libcss reports it: type CSS_WIDTH_SET with the length in
 * 22.10 fixed point, or CSS_WIDTH_AUTO with nothing. */
#define W_AUTO	2, 0
#define W_PX(n)	1, ((n) * 1024)

static const struct testel {
	const char *tag;
	const char *cls;
	css_color color;	/**< expected computed colour */
	uint8_t width_type;	/**< expected css_computed_width() return */
	int width;		/**< expected width, in 22.10 fixed point */
	const char *why;
} elements[] = {
 { "p",   "rv",    0xff00ff00, W_PX(22), "author revert -> user green, user 22px" },
 { "div", "rv",    0xffff0000, W_AUTO,   "user has no div: revert falls to UA red" },
 { "p",   "var",   0xff0000ff, W_PX(33), "var(--c) blue, var(--w) 33px" },
 { "p",   "rvw",   0xff00ff00, W_PX(22), "width reverts to the user sheet's 22px" },
 { "div", "deep",  0xffff0000, W_PX(33), "var(--deep) -> var(--w) -> 33px" },
 { "p",   "bad",   0xff00ff00, W_PX(44), "var(--loop) is invalid: fallback 44px" },
 { "p",   "plain", 0xff00ff00, W_PX(22), "no var, no revert" },
 { "div", "rv",    0xffff0000, W_AUTO,   "again, after a var()-heavy element" },
 { "p",   "rv",    0xff00ff00, W_PX(22), "must match element 0" },
 { "p",   "var",   0xff0000ff, W_PX(33), "must match element 2" },
 { "p",   "rvw",   0xff00ff00, W_PX(22), "must match element 3" },
 /* The ::before pair: p has one from the UA sheet, div only gets one from
  * the author rule, i.e. after both origin boundaries have passed. */
 { "p",   "pb",    0xff00ff00, W_PX(22), "::before reverts to the user green" },
 { "div", "pb",    0xffff0000, W_AUTO,   "::before slot must not hold the p's" },
 { "p",   "pb",    0xff00ff00, W_PX(22), "and again" },
 { "div", "pb",    0xffff0000, W_AUTO,   "and again" },
};
#define N_ELEMENTS_TEST ((int) (sizeof(elements) / sizeof(elements[0])))

/** What we compare: enough of the computed style to catch a stale word. */
struct snapshot {
	uint8_t color_type;
	css_color color;
	uint8_t width_type;
	css_fixed width;
	css_unit width_unit;
	uint8_t font_style;
	uint8_t display;
	/* The ::before style, if the element has one: this is where a stale
	 * revert snapshot shows up. */
	uint8_t before_present;
	uint8_t before_color_type;
	css_color before_color;
};

static void snapshot_take_one(const css_computed_style *s,
		struct snapshot *out)
{
	out->color_type = (uint8_t) css_computed_color(s, &out->color);
	out->width_type = (uint8_t) css_computed_width(s, &out->width,
			&out->width_unit);
	out->font_style = (uint8_t) css_computed_font_style(s);
	out->display = (uint8_t) css_computed_display(s, false);
}

static void snapshot_take(const css_select_results *res, struct snapshot *out)
{
	const css_computed_style *b;

	memset(out, 0, sizeof(*out));
	snapshot_take_one(res->styles[CSS_PSEUDO_ELEMENT_NONE], out);

	b = res->styles[CSS_PSEUDO_ELEMENT_BEFORE];
	if (b != NULL) {
		out->before_present = 1;
		out->before_color_type =
			(uint8_t) css_computed_color(b, &out->before_color);
	}
}

/** One line describing a snapshot, for the report. */
static const char *describe(const struct snapshot *s)
{
	static char buf[2][128];
	static int slot;
	char *b = buf[slot ^= 1];

	snprintf(b, sizeof(buf[0]),
		 "color=%08x width=%d/%d style=%d display=%d before=%s%08x",
		 (unsigned) s->color, s->width_type, (int) s->width,
		 s->font_style, s->display,
		 s->before_present ? "" : "none/", (unsigned) s->before_color);
	return b;
}

static css_stylesheet *parse(const char *text)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		exit(2);
	css_stylesheet_append_data(sheet, (const uint8_t *) text,
			strlen(text));
	if (css_stylesheet_data_done(sheet) != CSS_OK)
		exit(2);
	return sheet;
}

static css_select_ctx *make_ctx(css_stylesheet *ua, css_stylesheet *user,
		css_stylesheet *author)
{
	css_select_ctx *ctx;

	if (css_select_ctx_create(&ctx) != CSS_OK)
		exit(2);
	css_select_ctx_append_sheet(ctx, ua, CSS_ORIGIN_UA, NULL);
	css_select_ctx_append_sheet(ctx, user, CSS_ORIGIN_USER, NULL);
	css_select_ctx_append_sheet(ctx, author, CSS_ORIGIN_AUTHOR, NULL);
	return ctx;
}

static void select_one(css_select_ctx *ctx, const struct testel *e,
		struct snapshot *out)
{
	css_select_results *res = NULL;
	css_media media;
	css_unit_ctx unit_ctx;

	elem(e->tag);
	cls(e->cls);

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

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) {
		fprintf(stderr, "select failed for %s.%s\n", e->tag, e->cls);
		exit(2);
	}

	snapshot_take(res, out);
	css_select_results_destroy(res);
}

int main(void)
{
	css_stylesheet *ua, *user, *author;
	struct snapshot shared[N_ELEMENTS_TEST], fresh[N_ELEMENTS_TEST];
	css_select_ctx *ctx;
	int i;

	ua = parse(ua_css);
	user = parse(user_css);
	author = parse(author_css);

	/* One context for everything: the buffers are reused across all
	 * eleven selects, in this order. */
	ctx = make_ctx(ua, user, author);
	for (i = 0; i < N_ELEMENTS_TEST; i++)
		select_one(ctx, &elements[i], &shared[i]);
	css_select_ctx_destroy(ctx);

	/* A context per element: nothing can be carried over, because there is
	 * nothing to carry it. This is the reference. */
	for (i = 0; i < N_ELEMENTS_TEST; i++) {
		ctx = make_ctx(ua, user, author);
		select_one(ctx, &elements[i], &fresh[i]);
		css_select_ctx_destroy(ctx);
	}

	for (i = 0; i < N_ELEMENTS_TEST; i++) {
		char name[32];

		snprintf(name, sizeof(name), "%s.%s",
			 elements[i].tag, elements[i].cls);

		/* Two independent checks. The expected values catch a buffer
		 * whose contents leak forward -- including the var()
		 * substitution vectors, which are a file-static pool and so
		 * are NOT isolated by using a separate context. The
		 * shared-vs-fresh comparison catches anything the expectations
		 * do not name. */
		if (shared[i].color != elements[i].color ||
		    shared[i].width_type != elements[i].width_type ||
		    (int) shared[i].width != elements[i].width) {
			fails++;
			printf("%-12s FAIL %s\n", name, describe(&shared[i]));
			printf("%-12s      want color=%08x width=%d/%d  (%s)\n",
			       "", (unsigned) elements[i].color,
			       elements[i].width_type, elements[i].width,
			       elements[i].why);
			continue;
		}

		if (memcmp(&shared[i], &fresh[i], sizeof(shared[i])) != 0) {
			fails++;
			printf("%-12s FAIL one context %s\n", name,
			       describe(&shared[i]));
			printf("%-12s      per-element  %s\n", "",
			       describe(&fresh[i]));
			continue;
		}

		printf("%-12s ok   %s\n", name, describe(&shared[i]));
	}

	/* The two runs agreeing on nothing but initial values would also
	 * "pass", so insist the sheets actually reached the elements: the
	 * first element reverts author colour to the user sheet's green. */
	if (shared[0].color != 0xff00ff00) {
		printf("SETUP  FAIL p.rv colour is %08x, expected ff00ff00 "
		       "(revert to the user sheet)\n",
		       (unsigned) shared[0].color);
		fails++;
	}

	printf("\n%s (%d failures)\n", fails == 0 ? "PASS" : "FAILED", fails);
	return fails != 0;
}
