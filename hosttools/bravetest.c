/* Host harness: does libcss actually APPLY a Media Queries level 4 range
 * condition? Builds a tiny sheet, selects for a <div class="x"> at a given
 * viewport width and prints the resulting `width` property.
 *
 * Build & run (tcc, all of libcss + libparserutils + libwapcaplet compiled in;
 * see build-csstest.sh):
 *   ./build-csstest.sh && ./csstest.exe
 *
 * Exists because `@media (width>=960px)` parsed fine yet never matched: the
 * range parser stored the FEATURE NAME as the value (see parse/mq.c).
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

#include <libcss/libcss.h>
#include "stylesheet.h"

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

/* --- select handler: one element, <div class="x"> ------------------------- */

static lwc_string *s_div;
static lwc_string *g_cls[24];
static int g_ncls;

static css_error node_name(void *pw, void *n, css_qname *qname)
{
	(void) pw; (void) n;
	qname->ns = NULL;
	qname->name = lwc_string_ref(s_div);
	return CSS_OK;
}
static css_error node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	lwc_string **c; int i;
	(void) pw; (void) n;
	c = malloc(sizeof(*c) * (g_ncls ? g_ncls : 1));
	for (i = 0; i < g_ncls; i++) c[i] = lwc_string_ref(g_cls[i]);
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
	return lwc_string_caseless_isequal(qname->name, s_div, match) ==
			lwc_error_ok ? CSS_OK : CSS_NOMEM;
}
static css_error node_has_class(void *pw, void *n,
		lwc_string *name, bool *match)
{
	int i; bool m = false;
	(void) pw; (void) n;
	*match = false;
	for (i = 0; i < g_ncls; i++) {
		if (lwc_string_caseless_isequal(name, g_cls[i], &m) !=
				lwc_error_ok) return CSS_NOMEM;
		if (m) { *match = true; break; }
	}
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
};

static int fails;

/* ---- brave.com repro -----------------------------------------------------
 * Load a real stylesheet, select for an element with a given tag+classes and
 * print width / max-width.  Answers: does `.w-full{width:100%}` reach the
 * <img class="w-full ..."> inside brave.com's c-compare card?
 */
static char *readall(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	char *b; long sz;
	if (!f) return NULL;
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1);
	*n = fread(b, 1, sz, f);
	b[*n] = 0; fclose(f);
	return b;
}

static const char *wname(uint8_t t)
{
	switch (t) {
	case CSS_WIDTH_INHERIT: return "inherit";
	case CSS_WIDTH_AUTO:    return "auto";
	case CSS_WIDTH_SET:     return "set";
	}
	return "?";
}

int main(int argc, char **argv)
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
	char *css; size_t csslen = 0;
	const char *tag = argc > 2 ? argv[2] : "img";
	int i;

	if (argc < 2) { printf("usage: bravetest <sheet.css> [tag] [cls...]\n"); return 1; }
	css = readall(argv[1], &csslen);
	if (css == NULL) { printf("cannot read %s\n", argv[1]); return 1; }

	lwc_intern_string(tag, strlen(tag), &s_div);
	for (i = 3; i < argc && g_ncls < 24; i++)
		lwc_intern_string(argv[i], strlen(argv[i]), &g_cls[g_ncls++]);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "https://brave.com/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) return 2;
	css_stylesheet_append_data(sheet, (const uint8_t *) css, csslen);
	if (css_stylesheet_data_done(sheet) != CSS_OK) {
		printf("data_done FAILED\n"); return 3;
	}
	{ size_t ssz = 0; css_stylesheet_size(sheet, &ssz);
	  printf("sheet: src=%u kept=%u\n", (unsigned) csslen, (unsigned) ssz); }

	if (css_select_ctx_create(&ctx) != CSS_OK) return 4;
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(644);
	/* Mirror the browser: nsoption prefer_dark_mode defaults to false, so
	 * html.c reports "light" (see html_create_html_data). */
	lwc_intern_string("light", 5, &media.prefers_color_scheme);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(997);
	unit_ctx.viewport_height = INTTOFIX(644);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) return 5;

	/* Reproduce nscss_get_blank_style(): default style composed onto the
	 * parent. This is what box_normalise.c gives every ANONYMOUS table box
	 * it invents for the grid->table mapping, and the box dump shows those
	 * boxes with color #00000000 while their parent has a real colour. */
	{
		css_computed_style *partial = NULL, *composed = NULL;
		css_color pc = 0, cc = 0;
		const css_computed_style *parent =
			res->styles[CSS_PSEUDO_ELEMENT_NONE];

		css_computed_color(parent, &pc);
		if (css_select_default_style(ctx, &handler, NULL,
				&partial) == CSS_OK) {
			css_color dc = 0;
			uint8_t dt = css_computed_color(partial, &dc);
			printf("  [blank] default-style color = #%08x (type %d)
",
				(unsigned) dc, (int) dt);
			if (css_computed_style_compose(parent, partial,
					&unit_ctx, &composed) == CSS_OK) {
				uint8_t t2 = css_computed_color(composed, &cc);
				printf("  [blank] parent  color = #%08x
",
					(unsigned) pc);
				printf("  [blank] COMPOSED color = #%08x (type %d)%s
",
					(unsigned) cc, (int) t2,
					cc == pc ? "  <- inherited OK" :
						"  <- LOST");
				css_computed_style_destroy(composed);
			}
			css_computed_style_destroy(partial);
		}
	}

	printf("element: <%s class=\"", tag);
	for (i = 0; i < g_ncls; i++)
		printf("%s%s", i ? " " : "", lwc_string_data(g_cls[i]));
	printf("\">\n");

	{
		css_color col = 0;
		uint8_t ct = css_computed_color(
			res->styles[CSS_PSEUDO_ELEMENT_NONE], &col);
		printf("  color     = #%08x (type %d)
", (unsigned) col,
			(int) ct);
		col = 0;
		ct = css_computed_background_color(
			res->styles[CSS_PSEUDO_ELEMENT_NONE], &col);
		printf("  bg-color  = #%08x (type %d)
", (unsigned) col,
			(int) ct);
	}

	type = css_computed_width(res->styles[CSS_PSEUDO_ELEMENT_NONE],
			&len, &unit);
	printf("  width     = %s", wname(type));
	if (type == CSS_WIDTH_SET)
		printf(" %d unit=%d%s", FIXTOINT(len), (int) unit,
			unit == CSS_UNIT_PCT ? " (PCT)" : "");
	printf("\n");

	printf("  display   = %d%s
",
		(int) css_computed_display_static(
			res->styles[CSS_PSEUDO_ELEMENT_NONE]),
		css_computed_display_static(
			res->styles[CSS_PSEUDO_ELEMENT_NONE]) ==
			CSS_DISPLAY_NONE ? "  (NONE)" : "");

	len = 0; unit = CSS_UNIT_PX;
	type = css_computed_max_width(res->styles[CSS_PSEUDO_ELEMENT_NONE],
			&len, &unit);
	printf("  max-width = %d", (int) type);
	if (type == CSS_MAX_WIDTH_SET)
		printf(" %d unit=%d%s", FIXTOINT(len), (int) unit,
			unit == CSS_UNIT_PCT ? " (PCT)" : "");
	printf("\n");

	return 0;
}
