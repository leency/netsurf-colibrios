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
	(void) pw; (void) n;
	c = malloc(sizeof(*c));
	c[0] = lwc_string_ref(s_x);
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
static lwc_string *s_parentclass;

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



static int fails;
static int g_chunk;

/* Compute flex-direction + position for `.x{<decl>}`. Checks that an unknown
 * (vendor-prefixed) declaration only drops ITSELF, not the whole rule. */
static void chk(const char *decl, const char *want)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	char sheet_text[512], got[80];
	const css_computed_style *st;

	snprintf(sheet_text, sizeof(sheet_text), ".x{%s}", decl);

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

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) return;

	st = res->styles[CSS_PSEUDO_ELEMENT_NONE];
	snprintf(got, sizeof(got), "dir=%d pos=%d disp=%d",
		css_computed_flex_direction(st),
		css_computed_position(st),
		css_computed_display_static(st));

	printf("%-58s -> %-22s%s\n", decl, got,
		strcmp(got, want) ? "  <-- FAIL" : "");
	if (strcmp(got, want)) {
		printf("%-58s    want %s\n", "", want);
		fails++;
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}


/* Select for div.<g_class>[any-attr] against a whole sheet at width w. */
static void chk_sheet(const char *label, const char *sheet_text, int w)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	const css_computed_style *st;
	css_fixed mh = 0; css_unit mhu = CSS_UNIT_PX;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) return;
	if (g_chunk > 0) {	/* feed in fixed-size pieces, as the fetcher does */
		size_t off = 0, len = strlen(sheet_text);
		while (off < len) {
			size_t n = len - off < (size_t) g_chunk ?
					len - off : (size_t) g_chunk;
			css_stylesheet_append_data(sheet,
					(const uint8_t *) sheet_text + off, n);
			off += n;
		}
	} else {
		css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
				strlen(sheet_text));
	}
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

	if (css_select_style(ctx, (void *) 2, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) {
		printf("%-34s SELECT FAILED\n", label); return;
	}
	st = res->styles[CSS_PSEUDO_ELEMENT_NONE];
	css_computed_min_height(st, &mh, &mhu);
	printf("%-34s w=%4d dir=%d pos=%d disp=%d min-height=%d\n",
		label, w, css_computed_flex_direction(st),
		css_computed_position(st), css_computed_display_static(st),
		FIXTOINT(mh));
	printf("  justify-items: %d  justify-self: %d
",
		css_computed_justify_items(st), css_computed_justify_self(st));
	{
		const css_computed_transform_item *ti = NULL;
		uint8_t tt = css_computed_transform(st, &ti);
		printf("  transform: type=%d", tt);
		if (tt == CSS_TRANSFORM_SET && ti != NULL) {
			int k;
			for (k = 0; ti[k].type != CSS_TRANSFORM_FN_END; k++)
				printf(" [fn%d %d u%d , %d u%d]",
					ti[k].type,
					FIXTOINT(ti[k].args[0]), ti[k].units[0],
					FIXTOINT(ti[k].args[1]), ti[k].units[1]);
		}
		printf("
");
	}
	{
		const css_computed_grid_track *t = NULL;
		uint8_t gt = css_computed_grid_template_columns(st, &t);
		printf("  grid-template-columns: type=%d", gt);
		if (gt == CSS_GRID_TEMPLATE_SET && t != NULL) {
			for (; ; t++) {
				if (t->name != NULL)
					printf(" <%.*s>",
						(int) lwc_string_length(t->name),
						lwc_string_data(t->name));
				if (t->min_type == CSS_GRID_TRACK_END)
					break;
				printf(" [min t%d %d u%d / max t%d %d u%d rep%d]",
					t->min_type, FIXTOINT(t->min_value),
					t->min_unit,
					t->max_type, FIXTOINT(t->max_value),
					t->max_unit,
					t->repeat);
			}
		}
		printf("\n");
	}
	{
		css_fixed g = 0; css_unit gu = CSS_UNIT_PX;
		uint8_t ct = css_computed_column_gap(st, &g, &gu);
		printf("  column-gap: type=%d %d u%d", ct, FIXTOINT(g), gu);
		g = 0; gu = CSS_UNIT_PX;
		ct = css_computed_row_gap(st, &g, &gu);
		printf("   row-gap: type=%d %d u%d
", ct, FIXTOINT(g), gu);
	}
	{
		const css_computed_grid_track *t = NULL;
		uint8_t gt = css_computed_grid_template_rows(st, &t);
		printf("  grid-template-rows: type=%d", gt);
		if (gt == CSS_GRID_TEMPLATE_SET && t != NULL) {
			for (; ; t++) {
				if (t->name != NULL)
					printf(" <%.*s>",
						(int) lwc_string_length(t->name),
						lwc_string_data(t->name));
				if (t->min_type == CSS_GRID_TRACK_END)
					break;
				printf(" [min t%d %d u%d / max t%d %d u%d]",
					t->min_type, FIXTOINT(t->min_value),
					t->min_unit, t->max_type,
					FIXTOINT(t->max_value), t->max_unit);
			}
		}
		printf("\n");
	}
	{
		/* The longhands the `grid` shorthand writes, so a shorthand
		 * that silently parsed to nothing is visible here. */
		const css_computed_grid_track *t = NULL;
		uint8_t gt = css_computed_grid_auto_rows(st, &t);

		printf("  grid-auto-rows: type=%d", gt);
		if (t != NULL) {
			for (; t->min_type != CSS_GRID_TRACK_END; t++)
				printf(" [min t%d %d u%d / max t%d %d u%d]",
					t->min_type, FIXTOINT(t->min_value),
					t->min_unit, t->max_type,
					FIXTOINT(t->max_value), t->max_unit);
		}
		printf("\n  grid-auto-flow: %d\n",
				css_computed_grid_auto_flow(st));
	}
	{
		/* the four <grid-line> longhands, in `grid-area` order */
		static const char *const name[4] = {
			"row-start", "column-start", "row-end", "column-end"
		};
		static const char *const kind[4] = {
			"inherit", "auto", "", "span "
		};
		int32_t line[4] = { 0, 0, 0, 0 };
		uint8_t t[4];
		int i;

		t[0] = css_computed_grid_row_start(st, &line[0]);
		t[1] = css_computed_grid_column_start(st, &line[1]);
		t[2] = css_computed_grid_row_end(st, &line[2]);
		t[3] = css_computed_grid_column_end(st, &line[3]);

		printf("  grid-area:");
		for (i = 0; i < 4; i++) {
			printf(" %s=%s", name[i], kind[t[i] & 3]);
			/* the line number is stored as css_fixed, the way
			 * layout_grid.c reads it back */
			if ((t[i] & 3) == CSS_GRID_ROW_START_SET ||
					(t[i] & 3) == CSS_GRID_ROW_START_SPAN)
				printf("%d", FIXTOINT(line[i]));
			{
				static const int side[4] = {
					CSS_GRID_LINE_ROW_START,
					CSS_GRID_LINE_COLUMN_START,
					CSS_GRID_LINE_ROW_END,
					CSS_GRID_LINE_COLUMN_END
				};
				lwc_string *nm = css_computed_grid_line_name(
						st, side[i]);

				if (nm != NULL)
					printf("(%.*s)",
						(int) lwc_string_length(nm),
						lwc_string_data(nm));
			}
		}
		printf("\n");
	}
	{
		css_color fc = 0, sc = 0;
		uint8_t ft = css_computed_fill(st, &fc);
		uint8_t sst = css_computed_stroke(st, &sc);

		printf("  fill: type=%d %08x   stroke: type=%d %08x
",
			ft, (unsigned) fc, sst, (unsigned) sc);
	}
	{
		const css_computed_grid_areas *a = NULL;
		uint8_t ta = css_computed_grid_template_areas(st, &a);

		printf("  grid-template-areas: type=%d", ta);
		if (ta == CSS_GRID_TEMPLATE_AREAS_SET && a != NULL) {
			uint32_t r, c;

			printf(" %ux%u", a->n_rows, a->n_cols);
			for (r = 0; r < a->n_rows; r++) {
				printf(" '");
				for (c = 0; c < a->n_cols; c++) {
					lwc_string *nm =
						a->names[r * a->n_cols + c];

					printf("%s%.*s", c ? " " : "",
						nm ? (int)
						lwc_string_length(nm) : 1,
						nm ? lwc_string_data(nm) : ".");
				}
				printf("'");
			}
		}
		printf("\n");
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

/* hotline.ua's two rules for .app-banner-content, verbatim. */
static const char *SHEET_CONTENT =
".app-banner-content[data-v-51e8b082]{background-color:#6f9fec;color:#222;"
"border-radius:4px;padding:40px 230px 40px 40px;display:-webkit-box;"
"display:-moz-box;display:flex;position:relative;min-height:242px}"
"@media(max-width:1024.98px){.app-banner-content[data-v-51e8b082]{"
"-webkit-box-orient:vertical;-webkit-box-direction:normal;"
"-moz-box-orient:vertical;-moz-box-direction:normal;flex-direction:column;"
"-webkit-box-align:center;-moz-box-align:center;align-items:center;"
"padding:30px 10px 0;min-height:550px}}";

/* Same but with the vendor-prefixed declarations removed. */
static const char *SHEET_CLEAN =
".app-banner-content[data-v-51e8b082]{background-color:#6f9fec;"
"padding:40px 230px 40px 40px;display:flex;position:relative;"
"min-height:242px}"
"@media(max-width:1024.98px){.app-banner-content[data-v-51e8b082]{"
"flex-direction:column;align-items:center;padding:30px 10px 0;"
"min-height:550px}}";

static char *readall(const char *p)
{
	FILE *f = fopen(p, "rb");
	long sz; char *b;
	if (!f) return NULL;
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1); sz = fread(b, 1, sz, f); b[sz] = 0; fclose(f);
	return b;
}

int main(int argc, char **argv)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("app-banner-content", 18, &s_x);
	lwc_intern_string("he-footer", 9, &s_parentclass);

	if (argc > 2) {			/* <sheet.css> <class> [width] */
		char *txt = readall(argv[1]);
		int w = argc > 3 ? atoi(argv[3]) : 985;
		g_chunk = argc > 4 ? atoi(argv[4]) : 0;
		lwc_intern_string(argv[2], strlen(argv[2]), &s_x);
		if (txt == NULL) { printf("cannot read %s
", argv[1]); return 1; }
		chk_sheet(argv[2], txt, w);
		return 0;
	}

	if (argc > 1 && strcmp(argv[1], "area") == 0) {
		/* CSS Grid 1 8.4 omission rules, cross-checked against Chrome
		 * 138 (see the table in each label). bbc.com's front-page lead
		 * block places two of its three items with the 4-value form,
		 * which libcss used to drop entirely. */
		static const struct { const char *decl, *chrome; } t[] = {
		{ "grid-area:1 / 1 / span 1 / span 6",
		  "rs1 cs1 re-span1 ce-span6  (bbc headline column)" },
		{ "grid-area:1 / 19 / span 1 / span 6",
		  "rs1 cs19 re-span1 ce-span6 (bbc right column)" },
		{ "grid-area:2",		"rs2, rest auto" },
		{ "grid-area:2 / 3",		"rs2 cs3, ends auto" },
		{ "grid-area:2 / 3 / 4",	"rs2 cs3 re4, ce auto" },
		{ "grid-area:span 2",		"rs-span2, rest auto" },
		{ "grid-area:span 2 / 5",	"rs-span2 cs5, ends auto" },
		{ "grid-area:-1 / -2",		"rs-1 cs-2, ends auto" },
		{ "grid-area:auto / 4",		"rs-auto cs4, ends auto" },
		{ "grid-area:1 / 2 / 3 / 4 / 5","REJECTED (too many)" },
		{ "grid-area:0 / 1",		"REJECTED (line 0)" },
		{ "grid-area:span 0",		"REJECTED (span 0)" },
		{ "grid-area:main / side",	"rs=main cs=side, ends copy" },
		{ "grid-area:heading",		"all four = heading (bbc)" },
		{ "grid-template-areas:'heading cta' 'promos promos'",
		  "2x2 areas (bbc GridWrapper)" },
		{ "grid-template-areas:'a . b'",	"1x3, middle null" },
		{ "grid-template-areas:'a b' 'c'", "REJECTED (ragged)" },
		{ "grid-template:\"top-banner top-banner top-banner\""
		  "\"global-nav global-nav global-nav\""
		  "\"left-sidebar main-view right-sidebar\"1fr"
		  "\"now-playing-bar now-playing-bar now-playing-bar\""
		  "/auto 1fr",
		  "4x3 areas, rows auto auto 1fr auto, cols auto 1fr "
		  "(open.spotify.com, minified)" },
		{ "grid-template:[top] 'a a' 40px [mid] [x] 'b c' / 1fr 2fr",
		  "2x2 areas, rows <top>40px <mid>auto, cols 1fr 2fr" },
		{ "grid-template:'a' 'b'",	"2x1 areas, rows auto auto, cols none" },
		{ "grid-template:[a] 100px / auto",
		  "track-list form: rows <a>100px, cols auto, no areas" },
		{ "grid:'h h' 50px 'm s' 1fr / 200px 1fr",
		  "grid shorthand, areas form" },
		{ "grid-column:promos",		"cs=promos ce=promos" },
		{ "grid-column:7 / span 12",
		  "cs7 ce-span12 (bbc image column, longhand path)" },
		};
		char buf[256];
		size_t i;

		for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
			snprintf(buf, sizeof(buf),
				".app-banner-content{%s}", t[i].decl);
			printf("%s\n  chrome: %s\n", t[i].decl, t[i].chrome);
			chk_sheet("", buf, 1015);
		}
		return 0;
	}

	printf("-- hotline rules verbatim --\n");
	chk_sheet("content (mobile MQ should hit)", SHEET_CONTENT, 985);
	chk_sheet("content (desktop)", SHEET_CONTENT, 1400);
	printf("-- same rules, no vendor decls --\n");
	chk_sheet("clean (mobile MQ should hit)", SHEET_CLEAN, 985);
	chk_sheet("clean (desktop)", SHEET_CLEAN, 1400);
	return 0;
}
