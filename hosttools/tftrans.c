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



/* Select `.x{<decl>}` and print the computed transform function list as
 * "<fn>:<a>[,<b>]" per item, or "none". */
static void chk_tf(const char *decl, const char *want)
{
	css_stylesheet *sheet;
	css_stylesheet_params params;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	const css_computed_style *st;
	const css_computed_transform_item *items = NULL;
	char sheet_text[4096];
	char got[256];
	size_t used = 0;
	int i;

	snprintf(sheet_text, sizeof(sheet_text), ".x{%s}", decl);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_21;
	params.charset = "UTF-8";
	params.url = "test:";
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

	if (css_computed_transform(st, &items) != CSS_TRANSFORM_SET ||
			items == NULL ||
			items[0].type == CSS_TRANSFORM_FN_END) {
		snprintf(got, sizeof(got), "none");
	} else {
		got[0] = '\0';
		for (i = 0; items[i].type != CSS_TRANSFORM_FN_END; i++) {
			used += snprintf(got + used, sizeof(got) - used,
					"%s%d:%g,%g", i ? " " : "",
					(int) items[i].type,
					FIXTOFLT(items[i].args[0]),
					items[i].n_args > 1 ?
						FIXTOFLT(items[i].args[1]) : 0);
			if (used >= sizeof(got))
				break;
		}
	}

	printf("%-64s -> %-18s %s\n", decl, got,
		strcmp(got, want) ? "<-- FAIL" : "");
	if (strcmp(got, want)) {
		printf("%-64s    want %s\n", "", want);
		fails++;
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	printf("-- plain numbers still parse (fn 3 = scale, 2 = translate) --\n");
	chk_tf("transform: scale(.35)",            "3:0.349609,0.349609");  /* fixed point */
	chk_tf("transform: scale(2, 3)",           "3:2,3");
	chk_tf("transform: scaleX(.5)",            "3:0.5,1");
	chk_tf("transform: none",                  "none");
	chk_tf("transform: banana(1)",             "none");
	chk_tf("transform: translate(10px, 20px)", "2:10,20");

	printf("
-- 3D spellings: parsed so the 2D ones beside them survive --
");
	/* shopify.com's card stack fans its side cards out with
	 * `perspective(50px) translate3d(-50%,0,-10px)`. perspective() used to
	 * be an unknown function, which made the WHOLE declaration invalid --
	 * so the translate went with it and all three cards sat exactly on top
	 * of one another, showing only the front one. Nothing acts on the
	 * projection; it just has to parse. */
	chk_tf("transform: perspective(50px)", "6:50,0");
	chk_tf("transform: translate3d(-50%, 0, -10px)", "2:-50,0");
	chk_tf("transform: perspective(50px) translate3d(-50%, 0, -10px)",
						   "6:50,0 2:-50,0");
	chk_tf("transform: perspective(50px) translate(0)", "6:50,0 2:0,0");
	/* and an unknown one still takes the list down with it */
	chk_tf("transform: perspective(50px) banana(1)", "none");

	printf("\n-- calc() as a scale factor --\n");
	chk_tf("transform: scale(calc(0.7 / 2))",  "3:0.349609,0.349609");  /* fixed point */
	chk_tf("transform: scale(calc(1 - 0.65))", "3:0.349609,0.349609");  /* fixed point */
	/* paypal.com's phone frame, with the scroll progress at its resting 0 */
	chk_tf("transform: scale(calc(0 * (1 - .35) + .35))",
						   "3:0.349609,0.349609");  /* fixed point */
	chk_tf("transform: scale(calc(1 / 2), calc(1 / 4))",
						   "3:0.5,0.25");
	chk_tf("transform: scale(calc(1 / 2), 3)", "3:0.5,3");
	chk_tf("transform: scale(2, calc(3 * 1))", "3:2,3");

	printf("\n-- a calc() that is not a plain number is still invalid --\n");
	chk_tf("transform: scale(calc(10px + 1px))", "none");
	chk_tf("transform: scale(calc(50%))",        "none");

	printf("\n-- the declaration above is NOT a fallback --\n");
	/* Both are parsed; the later one wins outright when it is valid, and
	 * when it is not the whole property is dropped, taking the first with
	 * it. This is what put paypal.com's phone frame at full size. */
	chk_tf("transform: scale(.77); transform: scale(calc(.35))",
						   "3:0.349609,0.349609");  /* fixed point */


	printf("
-- guaranteed-invalid custom property falls back --
");
	/* --f's own value is an unresolvable var(): guaranteed-invalid, so
	 * var(--f, 0) must use ITS fallback (css-variables-1 3.1). This is
	 * paypal.com's phone frame verbatim. */
	chk_tf("--f: var(--nope); transform: scale(calc(var(--f, 0) * (1 - .35) + .35))",
						   "3:0.349609,0.349609");
	chk_tf("--f: var(--nope); transform: scale(calc(var(--f, 1)))",
						   "3:1,1");
	/* no fallback anywhere: still invalid */
	chk_tf("--f: var(--nope); transform: scale(calc(var(--f)))",
						   "none");
	/* a healthy definition still wins over the fallback */
	chk_tf("--f: 2; transform: scale(calc(var(--f, 0)))",
						   "3:2,2");


	printf("\n-- paypal rule 1, full declaration list --\n");
	chk_tf("--initial-phone-from-scale: .77;--phone-frame-scale-progress-factor: var(--phone-frame-scale-progress);max-width:100vw;position:sticky;top:0;right:0;bottom:0;left:0;background-color:#fff;background-color:var(--component-hp-hero-featured-stack-color-device-frame, #fff);box-shadow:0 calc(-.625rem * calc(1 / .77)) 0 calc(.625rem * calc(1 / .77)) #fff;box-shadow:0 calc(-.625rem * calc(1 / calc(var(--phone-frame-scale-progress-factor, 0) * (1 - var(--initial-phone-from-scale, .77)) + var(--initial-phone-from-scale, .77)))) 0 calc(.625rem * calc(1 / calc(var(--phone-frame-scale-progress-factor, 0) * (1 - var(--initial-phone-from-scale, .77)) + var(--initial-phone-from-scale, .77)))) var(--component-hp-hero-featured-stack-color-device-frame, #fff);transform:scale(.77);transform:scale(calc(var(--phone-frame-scale-progress-factor, 0) * (1 - var(--initial-phone-from-scale, .77)) + var(--initial-phone-from-scale, .77)));transform-origin:50% 325%",
						   "3:0.769531,0.769531");

	printf("\n-- rotate, in every spelling a page uses --\n");
	/* fn 4 = rotate, 7 = rotateX, 8 = rotateY */
	chk_tf("transform: rotate(180deg)",  "4:180,0");
	chk_tf("transform: rotateZ(180deg)", "4:180,0");
	chk_tf("transform: rotateX(180deg)", "7:180,0");
	chk_tf("transform: rotateY(180deg)", "8:180,0");
	chk_tf("transform: rotate(.5turn)",  "4:0.5,0");
	chk_tf("transform: rotateZ(200grad)", "4:200,0");
	/* the point of the exercise: an unknown rotateZ used to take the
	 * translate beside it down as well, so the box did not even land in
	 * the right place */
	chk_tf("transform: translateX(-50%) rotateZ(45deg)", "2:-50,0 4:45,0");
	chk_tf("transform: translate(-50%, -50%) rotate(180deg)",
						   "2:-50,-50 4:180,0");

	printf("\n-- rotate3d folds onto whichever axis it turns about --\n");
	chk_tf("transform: rotate3d(0, 0, 1, 90deg)",  "4:90,0");
	chk_tf("transform: rotate3d(0, 0, -1, 90deg)", "4:-90,0");
	chk_tf("transform: rotate3d(1, 0, 0, 180deg)", "7:180,0");
	chk_tf("transform: rotate3d(0, 1, 0, 180deg)", "8:180,0");
	chk_tf("transform: rotate3d(0, -1, 0, 30deg)", "8:-30,0");
	/* an oblique axis is dropped -- the ITEM, not the declaration */
	chk_tf("transform: rotate3d(1, 1, 0, 20deg)",  "none");
	chk_tf("transform: rotate3d(0, 0, 0, 45deg)",  "none");
	chk_tf("transform: rotate3d(1, 1, 0, 20deg) translateY(-8px)",
						   "2:0,-8");
	chk_tf("transform: perspective(800px) rotate3d(1, 1, 0, 20deg) translateY(-8px)",
						   "6:800,0 2:0,-8");
	/* wrong argument count is still a parse failure */
	chk_tf("transform: rotate3d(0, 0, 1)", "none");

	printf("\n-- the 3D scale spellings keep their plane part --\n");
	chk_tf("transform: scale3d(2, 3, 4)", "3:2,3");
	chk_tf("transform: scaleZ(5)",        "3:1,1");

	printf("\n-- matrix() is decomposed into the functions it is made of --\n");
	chk_tf("transform: matrix(1, 0, 0, 1, 10, 20)",  "2:10,20 3:1,1");
	chk_tf("transform: matrix(2, 0, 0, 2, 5, 6)",    "2:5,6 3:2,2");
	/* the half turn every animation library writes for rotate(180deg) */
	chk_tf("transform: matrix(-1, 0, 0, -1, 0, 0)",  "2:0,0 3:-1,-1");
	/* a horizontal mirror, i.e. scaleX(-1) */
	chk_tf("transform: matrix(-1, 0, 0, 1, 0, 0)",   "2:0,0 3:-1,1");
	/* quarter turns */
	chk_tf("transform: matrix(0, 1, -1, 0, 0, 0)",   "2:0,0 4:90,0");
	chk_tf("transform: matrix(0, -1, 1, 0, 0, 0)",   "2:0,0 4:270,0");
	chk_tf("transform: matrix(0, 2, -2, 0, 4, 8)",   "2:4,8 4:90,0 3:2,2");
	/* rotation at an angle we cannot paint: the uniform scale survives,
	 * the turn does not (3-4-5, so the scale is exact in fixed point) */
	chk_tf("transform: matrix(3, 4, -4, 3, 0, 0)",   "2:0,0 3:5,5");
	/* a shear has no name here; only the translation is kept */
	chk_tf("transform: matrix(1, 2, 3, 4, 5, 6)",    "2:5,6");
	chk_tf("transform: matrix(1, 0, 0, 1)",          "none");

	printf("\n-- matrix3d() folds onto matrix() when it is flat --\n");
	chk_tf("transform: matrix3d(1,0,0,0, 0,1,0,0, 0,0,1,0, 10,20,0,1)",
						   "2:10,20 3:1,1");
	chk_tf("transform: matrix3d(-1,0,0,0, 0,-1,0,0, 0,0,1,0, 0,0,0,1)",
						   "2:0,0 3:-1,-1");
	/* real depth in it: dropped, and its neighbours survive */
	chk_tf("transform: matrix3d(1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,50,1)",
						   "none");
	chk_tf("transform: matrix3d(1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,50,1) scale(2)",
						   "3:2,2");
	chk_tf("transform: matrix3d(1,0,0,0, 0,1,0,0, 0,0,1,0)", "none");

	printf("
-- a length calc() collapses its relative units --
");
	/* brave.com pulls its search widget back onto the card's left edge
	 * with `translateX(calc(var(--search-form-logo-gap) * -1))`, where the
	 * gap is 2rem. Every other property's calc() has its relative units
	 * folded at computed-value time; transform's did not, so the `rem`
	 * reached layout as a bare 2 and the box moved two pixels. */
	chk_tf("transform: translateX(calc(2rem * -1))",  "2:-32,0");
	chk_tf("transform: translateX(calc(2rem))",       "2:32,0");
	chk_tf("transform: translate(calc(1rem + 4px), calc(2rem / 2))",
						   "2:20,16");
	chk_tf("transform: translateY(calc(-1rem))",      "2:0,-16");
	/* an em is the element's own font size */
	chk_tf("font-size: 10px; transform: translateX(calc(2em * -1))",
						   "2:-20,0");
	/* no relative unit in it: folded at parse time, as before */
	chk_tf("transform: translateX(calc(10px + 6px))", "2:16,0");

	printf("\n%d failure(s)\n", fails);
	return fails ? 1 : 0;
}
