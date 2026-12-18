/* Host harness: CSS Color 4/5 corners browserscore.dev leans on.
 *
 * Three things are checked here, all of which decide what the site's badges
 * and progress rings come out as:
 *
 *   - `none` as a colour component. Colour 4 calls it a MISSING component;
 *     alone it acts as zero, but inside color-mix() the other colour's value
 *     is carried into it. browserscore builds every badge tint that way --
 *     `color-mix(in hsl, hsl(from var(--accent) h none none) 100%, ...)`
 *     takes the hue from one colour and the rest from another.
 *   - the relative form in a space other than sRGB/HSL: `oklch(from C
 *     calc(l + 0.4) 0 0)` is the progress ring's stroke.
 *   - text-decoration-thickness in em, which is the dotted underline under
 *     "Recognized".
 *
 * Build & run:  ./build-rcstest.sh && ./rcstest.exe
 */
#include <stdio.h>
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


/* --- checks -------------------------------------------------------------- */

static int fails;

/**
 * Select `.x{<decl>}` and print one computed property.
 *
 * \param what  Label for the line
 * \param prop  "bg", "fg", "stroke" or "thick"
 * \param decl  Declarations to put in the rule
 * \param want  Expected reading, or NULL to print without checking
 */
static void chk(const char *what, const char *prop, const char *decl,
		const char *want)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	char *sheet_text;
	char got[160];
	const css_computed_style *st;
	css_color col = 0;
	css_fixed tlen = 0;
	css_unit tunit = CSS_UNIT_PX;
	uint8_t type;

	sheet_text = malloc(strlen(decl) + 16);
	sprintf(sheet_text, ".x{%s}", decl);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return;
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
			&handler, NULL, &res) != CSS_OK)
		return;

	st = res->styles[CSS_PSEUDO_ELEMENT_NONE];

	if (strcmp(prop, "bg") == 0) {
		type = css_computed_background_color(st, &col);
		sprintf(got, "%d:%08x", type, (unsigned) col);
	} else if (strcmp(prop, "fg") == 0) {
		type = css_computed_color(st, &col);
		sprintf(got, "%d:%08x", type, (unsigned) col);
	} else if (strcmp(prop, "stroke") == 0) {
		type = css_computed_stroke(st, &col);
		sprintf(got, "%d:%08x", type, (unsigned) col);
	} else if (strcmp(prop, "ws") == 0) {
		sprintf(got, "%d", css_computed_white_space(st));
	} else if (strcmp(prop, "appear") == 0) {
		sprintf(got, "%d", css_computed_appearance(st));
	} else {
		type = css_computed_text_decoration_thickness(st, &tlen,
				&tunit);
		sprintf(got, "%d:%g", type, FIXTOFLT(tlen));
	}

	printf("%-24s %-9s %s\n", what, prop, got);
	if (want != NULL && strcmp(got, want) != 0) {
		printf("%-24s %-9s WANT %s   <-- FAIL\n", "", "", want);
		fails++;
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
	free(sheet_text);
}

int main(int argc, char **argv)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	if (argc > 2) {
		int i;

		for (i = 2; i < argc; i++)
			chk("cli", argv[1], argv[i], NULL);
		return 0;
	}

	printf("-- the relative form, in every space --\n");
	/* Each of these asks for the base colour back unchanged, so the whole
	 * round trip through the space has to be exact. */
	chk("rgb(from)", "bg",
		"background-color: rgb(from #005a9c r g b)", "1:ff005a9c");
	chk("hsl(from)", "bg",
		"background-color: hsl(from #005a9c h s l)", "1:ff005a9c");
	chk("hwb(from)", "bg",
		"background-color: hwb(from #005a9c h w b)", "1:ff005a9c");
	chk("lab(from)", "bg",
		"background-color: lab(from #005a9c l a b)", "1:ff005a9c");
	chk("lch(from)", "bg",
		"background-color: lch(from #005a9c l c h)", "1:ff005a9c");
	chk("oklab(from)", "bg",
		"background-color: oklab(from #005a9c l a b)", "1:ff005a9c");
	chk("oklch(from)", "bg",
		"background-color: oklch(from #005a9c l c h)", "1:ff005a9c");
	chk("color(from srgb)", "bg",
		"background-color: color(from #005a9c srgb r g b)",
		"1:ff005a9c");
	chk("color(from xyz)", "bg",
		"background-color: color(from #005a9c xyz x y z)",
		"1:ff005a9c");

	printf("\n-- arithmetic over the channels --\n");
	/* browserscore's progress ring: lighten the bar's own colour and drop
	 * its chroma. #4c9a00 is L=0.6 in OKLab, so +0.4 saturates to white. */
	chk("calc(l + 0.4)", "stroke",
		"stroke: oklch(from #4c9a00 calc(l + 0.4) 0 0)", "4:ffffffff");
	chk("calc(l * 0.85)", "bg",
		"background-color: oklch(from #4c9a00 calc(l * 0.85) c h)",
		"1:ff2f7e00");
	chk("calc over alpha", "bg",
		"background-color: rgb(from #4c9a00 r g b / calc(alpha / 2))",
		"1:804c9a00");
	/* `/` outside calc() introduces the alpha and is never a division:
	 * read as one, the blue channel came out as 163/127.5 = 1. */
	chk("slash is alpha", "bg",
		"background-color: rgb(from #6667a3 r g b / 50%)",
		"1:806667a3");

	printf("\n-- `none` is missing, not zero --\n");
	/* On its own a missing component still acts as zero ... */
	chk("h none none alone", "bg",
		"background-color: hsl(from #005a9c h none none)",
		"1:ff000000");
	/* ... but color-mix() takes the other colour's value for it. */
	chk("hue only", "bg",
		"background-color: color-mix(in hsl,"
		" hsl(from #005a9c h none none) 100%, #808080)",
		"1:ff808080");
	chk("saturation only", "bg",
		"background-color: color-mix(in hsl,"
		" hsl(from #005a9c none s none) 100%, #808080)",
		"1:ffff0101");
	/* Missing on both sides stays missing, so it is zero in the result. */
	chk("missing both sides", "bg",
		"background-color: color-mix(in hsl,"
		" hsl(from #005a9c h none none) 50%,"
		" hsl(from #9c5a00 h none none) 50%)",
		"1:ff000000");

	printf("\n-- the badge tints browserscore builds --\n");
	/* hue from the accent, saturation 60% of the way to it, lightness from
	 * the badge background: a pale tint of the organisation's colour. */
	chk("w3c badge", "bg",
		"background-color: color-mix(in hsl,"
		" hsl(from #005a9c h none none) 100%, color-mix(in hsl,"
		"  hsl(from #005a9c none s none) 60%, color-mix(in hsl,"
		"   hsl(from #005a9c none none l) 0%, #e2e5e6)))",
		"1:ffd3e7f5");
	chk("whatwg badge", "bg",
		"background-color: color-mix(in hsl,"
		" hsl(from #3c790a h none none) 100%, color-mix(in hsl,"
		"  hsl(from #3c790a none s none) 60%, color-mix(in hsl,"
		"   hsl(from #3c790a none none l) 0%, #e2e5e6)))",
		"1:ffe3f3d5");
	chk("w3c badge text", "fg",
		"color: color-mix(in hsl,"
		" hsl(from #005a9c h none none) 100%, color-mix(in hsl,"
		"  hsl(from #005a9c none s none) 80%, color-mix(in hsl,"
		"   hsl(from #005a9c none none l) 0%, #45494b)))",
		"1:ff0e5182");

	printf("\n-- what must still be rejected --\n");
	/* currentColor cannot be decomposed at parse time, and a channel
	 * keyword that is not this space's is not a colour at all. */
	chk("from currentColor", "bg",
		"background-color: hsl(from currentColor h s l)",
		"1:00000000");
	chk("wrong channel name", "bg",
		"background-color: oklch(from #005a9c r g b)", "1:00000000");
	chk("percentage on a hue", "bg",
		"background-color: hsl(from #005a9c 50% s l)", "1:00000000");

	printf("\n-- the dotted underline under \"Recognized\" --\n");
	chk("thickness .13em", "thick",
		"text-decoration-thickness: .13em", "3:0.129883");

	printf("\n-- appearance, which decides if a control is native --\n");
	/* 2 = AUTO, the initial value; 1 = NONE; 10 = CHECKBOX. */
	chk("unset", "appear", "color: red", "2");
	chk("none", "appear", "appearance: none", "1");
	chk("auto", "appear", "appearance: auto", "2");
	chk("initial", "appear", "appearance: initial", "2");
	chk("through var()", "appear", "--a: none; appearance: var(--a)", "1");
	chk("checkbox keyword", "appear", "appearance: checkbox", "10");
	chk("junk keeps initial", "appear", "appearance: banana", "2");

	printf("\n%d failure(s)\n", fails);
	return fails != 0;
}
