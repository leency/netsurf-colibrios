/* Host harness: libcss text-decoration, end to end -- parse, cascade,
 * computed. Selects for <div class="x"> against .x{<decl>} and prints the
 * three longhands the CSS3 shorthand expands to.
 *
 * Build & run:  ./build-tdtest.sh && ./tdtest.exe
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
	(void) pw; (void) n;
	return lwc_string_caseless_isequal(name, s_x, match) ==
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

/* --- aspect-ratio checks --------------------------------------------------- */

static int fails;


/* Select `.x{<decl>}` and print the three text-decoration longhands. */
static void chk(const char *decl, const char *want)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	char sheet_text[512], got[128], lines[32];
	const css_computed_style *st;
	css_color col = 0;
	uint8_t deco;
	size_t used = 0;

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

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) return;

	st = res->styles[CSS_PSEUDO_ELEMENT_NONE];

	deco = css_computed_text_decoration(st);
	if (deco == CSS_TEXT_DECORATION_NONE || deco == 0) {
		snprintf(lines, sizeof(lines), "none");
	} else {
		if (deco & CSS_TEXT_DECORATION_UNDERLINE)
			lines[used++] = 'u';
		if (deco & CSS_TEXT_DECORATION_OVERLINE)
			lines[used++] = 'o';
		if (deco & CSS_TEXT_DECORATION_LINE_THROUGH)
			lines[used++] = 'l';
		if (deco & CSS_TEXT_DECORATION_BLINK)
			lines[used++] = 'b';
		lines[used] = '\0';
	}

	css_computed_text_decoration_color(st, &col);

	snprintf(got, sizeof(got), "%s/%d/%06x", lines,
			css_computed_text_decoration_style(st),
			(unsigned) (col & 0xffffff));

	printf("%-58s -> %-16s %s\n", decl, got,
		strcmp(got, want) ? "<-- FAIL" : "");
	if (strcmp(got, want)) {
		printf("%-58s    want %s\n", "", want);
		fails++;
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

/* Select `.x{<decl>}` and print text-decoration-thickness as
 * "<type>:<value><unit>" (type 1 auto, 2 from-font, 3 set). */
static void chk_thick(const char *decl, const char *want)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	char sheet_text[512], got[64];
	const css_computed_style *st;
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type;
	const char *uname;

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

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) return;

	st = res->styles[CSS_PSEUDO_ELEMENT_NONE];
	type = css_computed_text_decoration_thickness(st, &len, &unit);

	if (type == CSS_TEXT_DECORATION_THICKNESS_SET) {
		switch (unit) {
		case CSS_UNIT_PX:  uname = "px";  break;
		case CSS_UNIT_EM:  uname = "em";  break;
		case CSS_UNIT_EX:  uname = "ex";  break;
		case CSS_UNIT_PT:  uname = "pt";  break;
		case CSS_UNIT_REM: uname = "rem"; break;
		case CSS_UNIT_PCT: uname = "%";   break;
		default:           uname = "?";   break;
		}
		snprintf(got, sizeof(got), "%d:%g%s", type, FIXTOFLT(len),
				uname);
	} else {
		snprintf(got, sizeof(got), "%d", type);
	}

	printf("%-58s -> %-16s %s\n", decl, got,
		strcmp(got, want) ? "<-- FAIL" : "");
	if (strcmp(got, want)) {
		printf("%-58s    want %s\n", "", want);
		fails++;
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

/* style codes: 1 solid, 2 double, 3 dotted, 4 dashed, 5 wavy */
int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	printf("-- CSS2.1 forms still parse --\n");
	chk("text-decoration: none",			"none/1/000000");
	chk("text-decoration: underline",		"u/1/000000");
	chk("text-decoration: underline overline",	"uo/1/000000");
	chk("text-decoration: line-through",		"l/1/000000");
	chk("text-decoration: underline underline",	"none/1/000000");
	chk("text-decoration: banana",			"none/1/000000");
	/* inherit/initial were rejected outright before */
	chk("text-decoration: initial",			"none/1/000000");

	printf("\n-- CSS3 shorthand: line || style || color --\n");
	chk("text-decoration: underline dotted",	"u/3/000000");
	chk("text-decoration: underline dashed",	"u/4/000000");
	chk("text-decoration: underline wavy",		"u/5/000000");
	chk("text-decoration: underline double",	"u/2/000000");
	chk("text-decoration: underline solid",		"u/1/000000");
	/* any order */
	chk("text-decoration: dashed underline",	"u/4/000000");
	chk("text-decoration: red dashed underline",	"u/4/ff0000");
	chk("text-decoration: underline dotted red",	"u/3/ff0000");
	chk("text-decoration: line-through #00ff00 wavy", "l/5/00ff00");
	chk("text-decoration: underline overline dashed", "uo/4/000000");
	/* style or colour on their own are a valid shorthand */
	chk("text-decoration: dashed",			"none/4/000000");
	chk("text-decoration: red",			"none/1/ff0000");
	/* junk anywhere still kills the whole declaration */
	chk("text-decoration: underline banana",	"none/1/000000");
	chk("text-decoration: underline dotted dashed",	"none/1/000000");

	printf("\n-- longhands --\n");
	chk("text-decoration-line: underline",		"u/1/000000");
	chk("text-decoration-line: none",		"none/1/000000");
	chk("text-decoration-style: dashed",		"none/4/000000");
	chk("text-decoration-color: rgb(0,0,255)",	"none/1/0000ff");
	/* the longhand takes no style keyword */
	chk("text-decoration-line: underline dotted",	"none/1/000000");
	chk("text-decoration-line: underline overline",	"uo/1/000000");

	printf("\n-- shorthand/longhand interaction --\n");
	/* the shorthand resets the longhands it omits ... */
	chk("text-decoration-style: dashed; text-decoration: underline",
							"u/1/000000");
	/* ... and the longhand after it wins */
	chk("text-decoration: underline; text-decoration-style: dashed",
							"u/4/000000");
	/* the -line longhand must NOT reset style/colour */
	chk("text-decoration: overline wavy red; text-decoration-line: underline",
							"u/5/ff0000");

	printf("\n-- colour resolution --\n");
	chk("color: red; text-decoration: underline",	"u/1/ff0000");
	chk("color: red; text-decoration: underline currentColor",
							"u/1/ff0000");
	chk("color: red; text-decoration: underline lime",
							"u/1/00ff00");
	chk("color: red; text-decoration-color: transparent; text-decoration-line: underline",
							"u/1/000000");

	printf("\n-- !important must not desync the bytecode walker --\n");
	chk("text-decoration: underline dotted red !important; color: lime",
							"u/3/ff0000");
	chk("text-decoration-color: red !important; text-decoration-line: underline",
							"u/1/ff0000");
	chk("color:lime; text-decoration: underline !important",
							"u/1/00ff00");

	printf("\n-- CSS Text Decoration 4: thickness in the shorthand --\n");
	/* redhat.com's footer rule, after var() substitution:
	 * `text-decoration: underline var(--rh-border-width-sm,1px) dashed`.
	 * A Level 3 shorthand rejects the whole declaration, so it never
	 * resets the colour an earlier rule set. */
	chk("text-decoration-color:#a3a3a3; text-decoration: underline 1px dashed",
							"u/4/000000");
	chk("text-decoration: underline dashed 1px",	"u/4/000000");
	chk("text-decoration: underline 1px",		"u/1/000000");

	printf("\n-- text-decoration-thickness (1 auto, 2 from-font, 3 set) --\n");
	chk_thick("color: red",					"1");
	chk_thick("text-decoration-thickness: auto",		"1");
	chk_thick("text-decoration-thickness: from-font",	"2");
	chk_thick("text-decoration-thickness: 3px",		"3:3px");
	chk_thick("text-decoration-thickness: 0.125em",		"3:0.125em");
	chk_thick("text-decoration-thickness: 10%",		"3:10%");
	chk_thick("text-decoration-thickness: -1px",		"1");
	chk_thick("text-decoration-thickness: banana",		"1");
	/* through the shorthand, in any order */
	chk_thick("text-decoration: underline 1px dashed",	"3:1px");
	chk_thick("text-decoration: underline dashed 2px red",	"3:2px");
	chk_thick("text-decoration: 0.125em underline",		"3:0.125em");
	chk_thick("text-decoration: underline from-font",	"2");
	/* the shorthand resets it, the -line longhand does not */
	chk_thick("text-decoration-thickness: 4px; text-decoration: underline",
								"1");
	chk_thick("text-decoration-thickness: 4px; text-decoration-line: underline",
								"3:4px");
	/* !important with the two appended bytecode words */
	chk_thick("text-decoration-thickness: 5px !important; color: lime",
								"3:5px");

	printf("\n-- invalid at computed-value time keeps the cascade slot --\n");
	/* CSS Variables 1 s3: a declaration whose var() cannot be substituted
	 * still WINS the cascade, and its value becomes `unset`. redhat.com's
	 * footer: an !important decoration colour built from two undefined
	 * custom properties must not let an earlier grey show through. */
	chk("text-decoration-color:#a3a3a3; text-decoration-color:var(--nope) !important; text-decoration-line:underline",
							"u/1/000000");
	chk("color:red; text-decoration-color:#a3a3a3; text-decoration-color:light-dark(var(--nope),var(--nope2)) !important; text-decoration-line:underline",
							"u/1/ff0000");
	/* a fallback still resolves normally */
	chk("text-decoration-color:#a3a3a3; text-decoration-color:var(--nope,lime); text-decoration-line:underline",
							"u/1/00ff00");
	/* the shorthand form unsets every longhand it covers */
	chk("color:blue; text-decoration:overline wavy red; text-decoration:var(--nope)",
							"none/1/0000ff");

	printf("%d failure(s)\n", fails);
	return fails != 0;
}
