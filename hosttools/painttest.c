/* Host harness: what does the cascade compute for `fill`/`stroke` on an
 * element inside an SVG icon?
 *
 * The one-element harnesses cannot answer that: every rule that paints an
 * icon is a DESCENDANT selector (`.bNHIgd path`, `.ovVjV .st0`), so the
 * document needs at least two nodes. This one models exactly that shape:
 *
 *     <a class="ANCESTOR"> <path class="CHILD"> </a>
 *
 * and prints the child's computed fill/stroke.
 *
 *   ./build-painttest.sh && ./painttest.exe <sheet.css> <ancestor-class>
 *                                           <child-element> <child-class>
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <libcss/libcss.h>
#include "stylesheet.h"

#define NODE_CHILD    ((void *) 1)
#define NODE_ANCESTOR ((void *) 2)

static lwc_string *s_anc_name, *s_anc_class, *s_child_name, *s_child_class;
static const css_computed_style *g_parent_style;

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

static lwc_string *name_of(void *n)
{
	return n == NODE_ANCESTOR ? s_anc_name : s_child_name;
}
static lwc_string *class_of(void *n)
{
	return n == NODE_ANCESTOR ? s_anc_class : s_child_class;
}

static css_error node_name(void *pw, void *n, css_qname *qname)
{
	(void) pw;
	qname->ns = NULL;
	qname->name = lwc_string_ref(name_of(n));
	return CSS_OK;
}
static css_error node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	lwc_string **c = malloc(sizeof(*c));
	(void) pw;
	c[0] = lwc_string_ref(class_of(n));
	*classes = c;
	*n_classes = 1;
	return CSS_OK;
}
static css_error node_id(void *pw, void *n, lwc_string **id)
{
	(void) pw; (void) n; *id = NULL; return CSS_OK;
}
static css_error named_ancestor_node(void *pw, void *n,
		const css_qname *qname, void **ancestor)
{
	bool match = false;
	(void) pw;

	*ancestor = NULL;
	if (n == NODE_CHILD &&
			lwc_string_caseless_isequal(qname->name, s_anc_name,
				&match) == lwc_error_ok && match)
		*ancestor = NODE_ANCESTOR;
	return CSS_OK;
}
static css_error named_parent_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	return named_ancestor_node(pw, n, qname, parent);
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
	*parent = (n == NODE_CHILD) ? NODE_ANCESTOR : NULL;
	return CSS_OK;
}
static css_error sibling_node(void *pw, void *n, void **sibling)
{
	(void) pw; (void) n; *sibling = NULL; return CSS_OK;
}
static css_error node_has_name(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	(void) pw;
	return lwc_string_caseless_isequal(qname->name, name_of(n), match) ==
			lwc_error_ok ? CSS_OK : CSS_NOMEM;
}
static css_error node_has_class(void *pw, void *n,
		lwc_string *name, bool *match)
{
	(void) pw;
	return lwc_string_caseless_isequal(name, class_of(n), match) ==
			lwc_error_ok ? CSS_OK : CSS_NOMEM;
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
	(void) pw; *match = (n == NODE_ANCESTOR); return CSS_OK;
}
static css_error node_count_siblings(void *pw, void *n,
		bool same_name, bool after, int32_t *count)
{
	(void) pw; (void) n; (void) same_name; (void) after;
	*count = 0; return CSS_OK;
}
static css_error node_is_empty(void *pw, void *n, bool *match)
{
	(void) pw; *match = (n == NODE_CHILD); return CSS_OK;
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
static css_error node_is_lang(void *pw, void *n, lwc_string *lang, bool *match)
{
	(void) pw; (void) n; (void) lang; *match = false; return CSS_OK;
}
/* The child's `fill` presentation attribute, if the run asked for one.
 *
 * SVG 1.1 6.4 gives it the weight of an author rule of specificity 0, which
 * is what NetSurf's css_hint_svg_paint() relies on: a descendant rule such as
 * vimeo.com's `.[&_path]:fill-current path{fill:currentColor}` must beat it,
 * and plain inheritance must not. Without a hint the harness behaves as it
 * always did. */
static css_hint g_child_hint;
static bool g_have_hint;

static css_error node_presentational_hint(void *pw, void *n,
		uint32_t *nhints, css_hint **hints)
{
	(void) pw;
	if (g_have_hint && n == NODE_CHILD) {
		*nhints = 1;
		*hints = &g_child_hint;
		return CSS_OK;
	}
	*nhints = 0; *hints = NULL; return CSS_OK;
}

/* `none` | `currentColor` | `transparent` | `#rrggbb` -> a CSS_PROP_FILL hint */
static bool set_fill_hint(const char *v)
{
	unsigned int r, g, b;

	g_child_hint.prop = CSS_PROP_FILL;
	g_child_hint.data.color = 0;

	if (strcmp(v, "none") == 0) {
		g_child_hint.status = CSS_FILL_NONE;
	} else if (strcmp(v, "currentColor") == 0) {
		g_child_hint.status = CSS_FILL_CURRENT_COLOR;
	} else if (strcmp(v, "transparent") == 0) {
		g_child_hint.status = CSS_FILL_COLOR;
	} else if (v[0] == '#' && strlen(v) == 7 &&
			sscanf(v + 1, "%2x%2x%2x", &r, &g, &b) == 3) {
		g_child_hint.status = CSS_FILL_COLOR;
		g_child_hint.data.color = 0xff000000 | (r << 16) |
				(g << 8) | b;
	} else {
		return false;
	}

	g_have_hint = true;
	return true;
}
static css_error ua_default_for_property(void *pw, uint32_t property,
		css_hint *hint)
{
	(void) pw;
	if (property == CSS_PROP_COLOR) {
		hint->data.color = 0xff000000;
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
static css_error parent_style_cb(void *pw, void *n,
		const css_computed_style **style)
{
	(void) pw; (void) n; *style = g_parent_style; return CSS_OK;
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
};

static char *readall(const char *p)
{
	FILE *f = fopen(p, "rb");
	long sz;
	char *b;

	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1);
	sz = fread(b, 1, sz, f);
	b[sz] = '\0';
	fclose(f);
	return b;
}

static const char *paint_name(uint8_t t)
{
	switch (t) {
	case CSS_FILL_INHERIT:		return "inherit";
	case CSS_FILL_UNSET:		return "UNSET";
	case CSS_FILL_NONE:		return "none";
	case CSS_FILL_CURRENT_COLOR:	return "currentColor";
	case CSS_FILL_COLOR:		return "colour";
	}
	return "?";
}

static void report(const char *what, const css_computed_style *st)
{
	css_color c = 0;
	uint8_t t = css_computed_fill(st, &c);
	css_color c2 = 0;
	uint8_t t2 = css_computed_stroke(st, &c2);

	printf("  %-8s fill: %-12s %08x    stroke: %-12s %08x\n",
		what, paint_name(t), (unsigned) c,
		paint_name(t2), (unsigned) c2);
}

int main(int argc, char **argv)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *anc = NULL, *child = NULL;
	css_media media;
	css_unit_ctx unit_ctx;
	char *text;
	int w = argc > 5 ? atoi(argv[5]) : 998;

	if (argc < 5) {
		printf("usage: painttest <sheet.css> <ancestor-class> "
			"<child-element> <child-class> [width] "
			"[child-fill-attr]\n");
		return 1;
	}

	if (argc > 6 && set_fill_hint(argv[6]) == false) {
		printf("bad child-fill-attr %s\n", argv[6]);
		return 1;
	}

	text = readall(argv[1]);
	if (text == NULL) {
		printf("cannot read %s\n", argv[1]);
		return 1;
	}

	lwc_intern_string("a", 1, &s_anc_name);
	lwc_intern_string(argv[2], strlen(argv[2]), &s_anc_class);
	lwc_intern_string(argv[3], strlen(argv[3]), &s_child_name);
	lwc_intern_string(argv[4], strlen(argv[4]), &s_child_class);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return 1;
	css_stylesheet_append_data(sheet, (const uint8_t *) text,
			strlen(text));
	css_stylesheet_data_done(sheet);
	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(w);
	media.height = INTTOFIX(600);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = media.width;
	unit_ctx.viewport_height = media.height;
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);

	printf("<a class=\"%s\"> <%s class=\"%s\"%s%s> at %dpx\n",
		argv[2], argv[3], argv[4],
		g_have_hint ? " fill=" : "", g_have_hint ? argv[6] : "", w);

	g_parent_style = NULL;
	if (css_select_style(ctx, NODE_ANCESTOR, &unit_ctx, &media, NULL,
			&handler, NULL, &anc) != CSS_OK) {
		printf("  ancestor SELECT FAILED\n");
		return 1;
	}
	report("<a>", anc->styles[CSS_PSEUDO_ELEMENT_NONE]);

	g_parent_style = anc->styles[CSS_PSEUDO_ELEMENT_NONE];
	if (css_select_style(ctx, NODE_CHILD, &unit_ctx, &media, NULL,
			&handler, NULL, &child) != CSS_OK) {
		printf("  child SELECT FAILED\n");
		return 1;
	}
	report(argv[3], child->styles[CSS_PSEUDO_ELEMENT_NONE]);

	css_select_results_destroy(child);
	css_select_results_destroy(anc);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
	return 0;
}
