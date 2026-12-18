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

static lwc_string *s_div, *s_x;

/* Optional parent element, so inherited custom properties can be tested:
 * node (void *) 1 is the element under test, (void *) 2 its parent, present
 * only while s_parent_cls is set. */
#define N_SELF   ((void *) 1)
#define N_PARENT ((void *) 2)
static lwc_string *s_parent_cls;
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
	(void) pw; (void) n;
	qname->ns = NULL;
	qname->name = lwc_string_ref(s_div);
	return CSS_OK;
}
static css_error node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	lwc_string **c;
	(void) pw;
	c = malloc(sizeof(*c));
	c[0] = lwc_string_ref(n == N_PARENT ? s_parent_cls : s_x);
	*classes = c;
	*n_classes = 1;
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
	(void) pw;
	*parent = (s_parent_cls != NULL && n != N_PARENT) ? N_PARENT : NULL;
	return CSS_OK;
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
	(void) pw;
	return lwc_string_caseless_isequal(name,
			n == N_PARENT ? s_parent_cls : s_x, match) ==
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
	(void) pw;
	*match = (s_parent_cls == NULL || n == N_PARENT);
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

/* Host harness: at what font_size_default does libcss put the viewport in
 * which `rem` media-query bucket?
 *   ./fstest.exe <sheet.css> <class> <vw> <font_size_default_px> [parent-class]
 * Prints the computed FONT-SIZE, to settle whether a later, equal-specificity
 * `font-size` longhand beats an earlier `font` SHORTHAND.  hellomagazine's
 * section headings are `.blTi .blTiHe{font:600 2.375rem/1 ...}` followed by
 * `@media(min-width:48rem){.blTi .blTiHe{font-size:70px}}` and NetSurf keeps
 * the shorthand's 2.375rem.
 */
int main(int argc, char **argv)
{
	const char *path = (argc > 1) ? argv[1] : "sheet.css";
	const char *cls  = (argc > 2) ? argv[2] : "x";
	int vw = (argc > 3) ? atoi(argv[3]) : 997;
	double fsd = (argc > 4) ? atof(argv[4]) : 16.0;
	const char *pcls = (argc > 5) ? argv[5] : NULL;
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	FILE *f;
	char *src;
	long sz;
	size_t n;
	uint8_t disp;
	int32_t order = 0;

	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string(cls, strlen(cls), &s_x);
	if (pcls != NULL)
		lwc_intern_string(pcls, strlen(pcls), &s_parent_cls);

	f = fopen(path, "rb");
	if (f == NULL) { perror(path); return 2; }
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	src = malloc(sz + 1);
	n = fread(src, 1, sz, f);
	src[n] = 0;
	fclose(f);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) return 2;
	css_stylesheet_append_data(sheet, (const uint8_t *) src, n);
	css_stylesheet_data_done(sheet);

	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(vw);
	media.height = INTTOFIX(711);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(vw);
	unit_ctx.viewport_height = INTTOFIX(711);
	unit_ctx.font_size_default = FLTTOFIX(fsd);
	unit_ctx.font_size_minimum = FLTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) {
		printf("select failed\n");
		return 2;
	}

	disp = css_computed_display_static(res->styles[CSS_PSEUDO_ELEMENT_NONE]);
	css_computed_order(res->styles[CSS_PSEUDO_ELEMENT_NONE], &order);
	{
		css_fixed fs = 0;
		css_unit fu = CSS_UNIT_PX;
		uint8_t t = css_computed_font_size(
			res->styles[CSS_PSEUDO_ELEMENT_NONE], &fs, &fu);
		printf(".%-30s vw=%-5d 1rem=%.3fpx  font-size=%.3f unit=%u type=%u
",
			cls, vw, fsd, FIXTOFLT(fs), (unsigned) fu, (unsigned) t);
	}

	printf(".%-42s vw=%-5d 1rem=%.3fpx  display=%2u (%s)  order=%d\n",
		cls, vw, fsd, (unsigned) disp,
		disp == CSS_DISPLAY_NONE ? "none" :
		disp == CSS_DISPLAY_INLINE ? "inline" :
		disp == CSS_DISPLAY_BLOCK ? "block" :
		disp == CSS_DISPLAY_FLEX ? "flex" :
		disp == CSS_DISPLAY_GRID ? "grid" : "other",
		(int) order);

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
	free(src);
	return 0;
}
