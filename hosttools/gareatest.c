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
static lwc_string *s_parentclass;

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
	c[0] = lwc_string_ref((n == (void *) 1) ? s_parentclass : s_x);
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
	*parent = (n == (void *) 2) ? (void *) 1 : NULL;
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
			(n == (void *) 1) ? s_parentclass : s_x, match) ==
			lwc_error_ok ? CSS_OK : CSS_NOMEM;
}
static css_error node_has_id(void *pw, void *n, lwc_string *name, bool *match)
{
	(void) pw; (void) n; (void) name; *match = false; return CSS_OK;
}
static css_error node_has_attribute(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	(void) pw; (void) n; (void) qname; *match = true; return CSS_OK;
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
	(void) pw; *match = (n == (void *) 1); return CSS_OK;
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





/* --- the probe -----------------------------------------------------------
 *
 * hotels.com's search form is an Expedia "uitk" grid: the container carries
 *   grid-template-areas: var(--uitk-layoutgrid-areas, initial)
 * and every item places itself with the IMPLICIT lines that the area names
 * create --
 *   grid-column-start: var(--uitk-layoutgrid-column-start, initial)
 * whose custom property holds `EGDSSearchFormLocationField-start`.
 *
 * Two things have to work for that: the var() substitution has to survive
 * into a computed grid-template-areas, and the item's <custom-ident> has to
 * be kept as a line name.  This prints both.
 */
static void probe(const char *label, const char *sheet_text, int which)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	const css_computed_style *st;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) return;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	css_stylesheet_data_done(sheet);
	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(600);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = media.width;
	unit_ctx.viewport_height = media.height;
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);

	if (css_select_style(ctx, (void *) (long) which, &unit_ctx, &media,
			NULL, &handler, NULL, &res) != CSS_OK) {
		printf("%-24s SELECT FAILED\n", label);
		return;
	}
	st = res->styles[CSS_PSEUDO_ELEMENT_NONE];

	printf("%-24s disp=%d\n", label, css_computed_display_static(st));

	{
		const css_computed_grid_areas *a = NULL;
		uint8_t t = css_computed_grid_template_areas(st, &a);
		printf("    grid-template-areas: type=%d", t);
		if (a != NULL) {
			uint32_t r, c;
			printf(" %ux%u [", a->n_rows, a->n_cols);
			for (r = 0; r < a->n_rows; r++)
				for (c = 0; c < a->n_cols; c++) {
					lwc_string *s =
						a->names[r * a->n_cols + c];
					printf("%s%.*s", (r || c) ? " " : "",
						s ? (int) lwc_string_length(s) : 1,
						s ? lwc_string_data(s) : ".");
				}
			printf("]");
		}
		printf("\n");
	}
	{
		static const char *side[4] = {
			"column-start", "column-end",
			"row-start", "row-end" };
		int k;
		int32_t v = 0;
		printf("    line names:");
		for (k = 0; k < 4; k++) {
			lwc_string *s = css_computed_grid_line_name(st, k);
			printf(" %s=%.*s", side[k],
				s ? (int) lwc_string_length(s) : 4,
				s ? lwc_string_data(s) : "(--)");
		}
		printf("\n    numeric: col-start type=%d v=%d  row-start type=%d v=%d\n",
			css_computed_grid_column_start(st, &v), FIXTOINT(v),
			css_computed_grid_row_start(st, &v), FIXTOINT(v));
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}


static void probe_inset(const char *label, const char *sheet_text, int which)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	const css_computed_style *st;
	css_fixed v = 0; css_unit u = CSS_UNIT_PX;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) return;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	css_stylesheet_data_done(sheet);
	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(600);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = media.width;
	unit_ctx.viewport_height = media.height;
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);

	if (css_select_style(ctx, (void *) (long) which, &unit_ctx, &media,
			NULL, &handler, NULL, &res) != CSS_OK) {
		printf("%-24s SELECT FAILED\n", label); return;
	}
	st = res->styles[CSS_PSEUDO_ELEMENT_NONE];

	printf("%-24s pos=%d\n", label, css_computed_position(st));
	printf("    top    type=%d v=%d (want 5)\n",
		css_computed_top(st, &v, &u), FIXTOINT(v));
	printf("    left   type=%d v=%d (want 7)\n",
		css_computed_left(st, &v, &u), FIXTOINT(v));
	printf("    bottom type=%d v=%d (want 9)\n",
		css_computed_bottom(st, &v, &u), FIXTOINT(v));
	printf("    right  type=%d v=%d (want 11)\n",
		css_computed_right(st, &v, &u), FIXTOINT(v));
	printf("    max-height type=%d v=%d (want 13)\n",
		css_computed_max_height(st, &v, &u), FIXTOINT(v));
	{
		int32_t n = 0, d = 0;
		uint8_t t = css_computed_aspect_ratio(st, &n, &d);
		printf("    aspect-ratio type=%d %d/%d (want 2/1)\n",
			t, (int) n, (int) d);
	}
	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

/* The container is node 1 (class held in s_parentclass), the item node 2
 * (class held in s_x). */
int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("item", 4, &s_x);
	lwc_intern_string("cont", 4, &s_parentclass);

	/* 1. the plain, literal form -- no var() anywhere */
	{
		static const char *s =
		    ".cont{display:grid;"
		    "grid-template-areas:\"A B C D\";"
		    "grid-template-columns:repeat(3,1fr) max-content}"
		    ".item{grid-column-start:A-start;grid-column-end:A-end;"
		    "grid-row-start:A-start;grid-row-end:A-end}";
		printf("== literal areas + implicit -start/-end lines\n");
		probe("container", s, 1);
		probe("item", s, 2);
	}

	/* 2. hotels.com's actual form: everything through var() */
	{
		static const char *s =
		    ".cont{--uitk-layoutgrid-areas:\"EGDSSearchFormLocationField "
		        "EGDSSearchFormDatePickerField EGDSSearchFormTravelersField "
		        "EGDSSearchFormButton\";"
		    "display:grid;"
		    "grid-template-areas:var(--uitk-layoutgrid-areas,initial);"
		    "grid-template-columns:repeat(3,1fr) max-content}"
		    ".item{--uitk-layoutgrid-column-start:EGDSSearchFormLocationField-start;"
		    "--uitk-layoutgrid-column-end:EGDSSearchFormLocationField-end;"
		    "--uitk-layoutgrid-row-start:EGDSSearchFormLocationField-start;"
		    "--uitk-layoutgrid-row-end:EGDSSearchFormLocationField-end;"
		    "grid-column-start:var(--uitk-layoutgrid-column-start,initial);"
		    "grid-column-end:var(--uitk-layoutgrid-column-end,initial);"
		    "grid-row-start:var(--uitk-layoutgrid-row-start,initial);"
		    "grid-row-end:var(--uitk-layoutgrid-row-end,initial)}";
		printf("\n== hotels.com form: areas and lines through var()\n");
		probe("container", s, 1);
		probe("item", s, 2);
	}

	/* 3. the bare area name, which layout_grid.c already resolves */
	{
		static const char *s =
		    ".cont{display:grid;grid-template-areas:\"A B\"}"
		    ".item{grid-area:A}";
		printf("\n== bare `grid-area: A`\n");
		probe("item", s, 2);
	}


	/* 4. logical insets alias onto top/bottom/left/right, and the
	 * properties either side of them in the propstrings table still
	 * parse (the enum, the string map and the handler table are three
	 * position-matched lists). */
	{
		static const char *s =
		    ".item{position:absolute;"
		    "inset-block-start:5px;inset-inline-start:7px;"
		    "inset-block-end:9px;inset-inline-end:11px;"
		    "max-block-size:13px;aspect-ratio:2/1;fill:#ff0000}";
		printf("\n== logical insets\n");
		probe_inset("item", s, 2);
	}

	return 0;
}
