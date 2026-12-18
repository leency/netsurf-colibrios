/* Host harness: compute a real element's style out of a real stylesheet, with
 * a real parent, so custom properties inherit the way they do in the browser.
 *
 * olx.ua's masthead lost its background and its full-bleed width after the
 * custom-property work moved into libcss. The bar is
 *
 *   <html>                       <- :root, where the theme tokens are defined
 *     <header class="app-header fixed top-0 bg-background-inverse
 *                    right-0 left-0 z-1030 ...">
 *
 * so every interesting declaration on the header is a var() reference that
 * only resolves against what it inherits from <html>.
 *
 * Build & run:
 *   ./build-olxtest.sh && ./olxtest.exe ../tests/olx_main.css \
 *       header "app-header fixed top-0 bg-background-inverse right-0 left-0"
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

/* --- two-node tree: (void *) 2 is <html>, (void *) 1 the element ---------- */

static lwc_string *s_tag, *s_html;
static lwc_string *g_cls[32];
static int g_ncls;

static bool g_has_parent;
static const css_computed_style *g_parent_style;

static css_error node_name(void *pw, void *n, css_qname *qname)
{
	(void) pw;
	qname->ns = NULL;
	qname->name = lwc_string_ref(n == (void *) 2 ? s_html : s_tag);
	return CSS_OK;
}
static css_error node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	lwc_string **c; int i;
	(void) pw;
	if (n == (void *) 2 || g_ncls == 0) {
		*classes = NULL; *n_classes = 0; return CSS_OK;
	}
	c = malloc(sizeof(*c) * g_ncls);
	for (i = 0; i < g_ncls; i++)
		c[i] = lwc_string_ref(g_cls[i]);
	*classes = c;
	*n_classes = g_ncls;
	return CSS_OK;
}
static css_error node_id(void *pw, void *n, lwc_string **id)
{
	(void) pw; (void) n; *id = NULL; return CSS_OK;
}
static css_error named_ancestor_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	bool m = false;
	(void) pw;
	if (n == (void *) 1 && g_has_parent)
		lwc_string_caseless_isequal(qname->name, s_html, &m);
	*parent = m ? (void *) 2 : NULL;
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
	*parent = (g_has_parent && n == (void *) 1) ? (void *) 2 : NULL;
	return CSS_OK;
}
static css_error parent_style_cb(void *pw, void *n,
		const css_computed_style **style)
{
	(void) pw; (void) n;
	*style = g_parent_style;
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
	return lwc_string_caseless_isequal(qname->name,
			n == (void *) 2 ? s_html : s_tag, match) ==
			lwc_error_ok ? CSS_OK : CSS_NOMEM;
}
static css_error node_has_class(void *pw, void *n,
		lwc_string *name, bool *match)
{
	int i;
	(void) pw;
	*match = false;
	if (n == (void *) 2)
		return CSS_OK;
	for (i = 0; i < g_ncls; i++) {
		bool m = false;
		lwc_string_caseless_isequal(name, g_cls[i], &m);
		if (m) { *match = true; break; }
	}
	return CSS_OK;
}
static css_error node_has_id(void *pw, void *n, lwc_string *name, bool *match)
{
	(void) pw; (void) n; (void) name; *match = false; return CSS_OK;
}
/* Attribute-presence selectors: the element carries whatever names are listed
 * in $OLXTEST_ATTRS (space separated). habr scopes its component CSS with
 * `.readmore[data-v-2f5dd140]`, so without this the rule never matches here. */
static css_error node_has_attribute(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	const char *list = getenv("OLXTEST_ATTRS");
	const char *name = lwc_string_data(qname->name);
	size_t nlen = lwc_string_length(qname->name);
	const char *p;

	(void) pw;
	*match = false;
	if (list == NULL || n != (void *) 1)
		return CSS_OK;

	for (p = strstr(list, name); p != NULL; p = strstr(p + 1, name)) {
		char after = p[nlen];

		if ((p == list || p[-1] == ' ') &&
				(after == '\0' || after == ' ')) {
			*match = true;
			break;
		}
	}

	return CSS_OK;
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
	*match = (n == (void *) 2) || !g_has_parent;
	return CSS_OK;
}
static css_error node_count_siblings(void *pw, void *n,
		bool same_name, bool after, int32_t *count)
{
	(void) pw; (void) n; (void) same_name; (void) after;
	*count = 0; return CSS_OK;
}
static css_error node_is_empty(void *pw, void *n, bool *match)
{
	(void) pw; (void) n; *match = false; return CSS_OK;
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
	parent_style_cb,
};

static char *readall(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	char *b; long sz;
	if (f == NULL) return NULL;
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1);
	*n = fread(b, 1, sz, f);
	b[*n] = 0; fclose(f);
	return b;
}

/* Every length property shares the same value encoding: 0 inherit, 1 set,
 * anything else the property's own keyword (auto / none / normal). */
static void show_len(const char *label, uint8_t type, css_fixed len,
		css_unit unit, const char *kw)
{
	printf("  %-18s ", label);
	if (type == 0)
		printf("inherit\n");
	else if (type == 1)
		printf("set %d (unit %d)\n", FIXTOINT(len), (int) unit);
	else
		printf("%s\n", kw != NULL ? kw : "keyword");
}

int main(int argc, char **argv)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res, *pres;
	css_media media;
	css_unit_ctx unit_ctx;
	css_computed_style *style;
	css_color color = 0;
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type;
	char *css; size_t csslen = 0;
	const char *tag = argc > 2 ? argv[2] : "header";
	char *clsarg = argc > 3 ? argv[3] : (char *) "";
	char *p;
	int i;

	if (argc < 2) {
		printf("usage: olxtest <sheet.css> [tag] [\"cls cls ...\"]\n");
		return 1;
	}
	css = readall(argv[1], &csslen);
	if (css == NULL) { printf("cannot read %s\n", argv[1]); return 1; }

	lwc_intern_string(tag, strlen(tag), &s_tag);
	lwc_intern_string("html", 4, &s_html);
	clsarg = strdup(clsarg);
	for (p = strtok(clsarg, " "); p != NULL && g_ncls < 32;
			p = strtok(NULL, " "))
		lwc_intern_string(p, strlen(p), &g_cls[g_ncls++]);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "https://www.olx.ua/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) return 2;
	css_stylesheet_append_data(sheet, (const uint8_t *) css, csslen);
	if (css_stylesheet_data_done(sheet) != CSS_OK) {
		printf("data_done FAILED\n"); return 3;
	}

	if (css_select_ctx_create(&ctx) != CSS_OK) return 4;
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(1000);
	media.height = INTTOFIX(700);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(1000);
	unit_ctx.viewport_height = INTTOFIX(700);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);

	/* <html>: the theme tokens live here and are inherited downwards. */
	g_has_parent = false;
	g_parent_style = NULL;
	if (css_select_style(ctx, (void *) 2, &unit_ctx, &media, NULL,
			&handler, NULL, &pres) != CSS_OK) return 5;
	g_parent_style = pres->styles[CSS_PSEUDO_ELEMENT_NONE];
	g_has_parent = true;

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) return 6;
	style = res->styles[CSS_PSEUDO_ELEMENT_NONE];

	printf("<%s class=\"", tag);
	for (i = 0; i < g_ncls; i++)
		printf("%s%s", i ? " " : "", lwc_string_data(g_cls[i]));
	printf("\">\n");

	type = css_computed_background_color(style, &color);
	printf("  %-18s type=%d colour=%08x%s\n", "background-color",
			(int) type, (unsigned) color,
			(type != CSS_BACKGROUND_COLOR_COLOR ||
			 (color >> 24) == 0) ? "   <-- TRANSPARENT" : "");

	printf("  %-18s %d\n", "position",
			(int) css_computed_position(style));
	printf("  %-18s %d\n", "display",
			(int) css_computed_display_static(style));

	len = 0; unit = CSS_UNIT_PX;
	type = css_computed_left(style, &len, &unit);
	show_len("left", type, len, unit, "auto");
	len = 0; unit = CSS_UNIT_PX;
	type = css_computed_right(style, &len, &unit);
	show_len("right", type, len, unit, "auto");
	len = 0; unit = CSS_UNIT_PX;
	type = css_computed_top(style, &len, &unit);
	show_len("top", type, len, unit, "auto");

	len = 0; unit = CSS_UNIT_PX;
	type = css_computed_width(style, &len, &unit);
	show_len("width", type, len, unit, "auto");
	len = 0; unit = CSS_UNIT_PX;
	type = css_computed_max_width(style, &len, &unit);
	show_len("max-width", type, len, unit, "none");
	len = 0; unit = CSS_UNIT_PX;
	type = css_computed_height(style, &len, &unit);
	show_len("height", type, len, unit, "auto");

	printf("  %-18s %d\n", "justify-content",
			(int) css_computed_justify_content(style));
	printf("  %-18s %d\n", "align-items",
			(int) css_computed_align_items(style));

	len = 0; unit = CSS_UNIT_PX;
	type = css_computed_column_gap(style, &len, &unit);
	show_len("column-gap", type, len, unit, "normal");
	len = 0; unit = CSS_UNIT_PX;
	type = css_computed_padding_left(style, &len, &unit);
	show_len("padding-left", type, len, unit, NULL);
	len = 0; unit = CSS_UNIT_PX;
	type = css_computed_margin_left(style, &len, &unit);
	show_len("margin-left", type, len, unit, "auto");

	printf("  %-18s %d\n", "overflow-x",
			(int) css_computed_overflow_x(style));
	printf("  %-18s %d\n", "overflow-y",
			(int) css_computed_overflow_y(style));

	type = css_computed_color(style, &color);
	printf("  %-18s type=%d colour=%08x\n", "color", (int) type,
			(unsigned) color);

	printf("  %-18s %d\n", "border-top-style",
			(int) css_computed_border_top_style(style));
	len = 0; unit = CSS_UNIT_PX;
	type = css_computed_border_top_width(style, &len, &unit);
	show_len("border-top-width", type, len, unit, NULL);
	css_computed_border_top_color(style, &color);
	printf("  %-18s colour=%08x\n", "border-top-color",
			(unsigned) color);

	return 0;
}
