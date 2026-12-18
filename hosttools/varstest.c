/* Host harness for CSS custom properties (var()) in libcss.
 *
 * Selects for a <div class="x"> -- optionally under a parent whose computed
 * style is fed back through the parent_style handler, so inheritance of the
 * custom property environment is exercised -- and reports the computed
 * colour, which every case here drives through var().
 *
 * Build & run (tcc, all of libcss compiled in):
 *   ./build-varstest.sh && ./varstest.exe
 */
#include "cssselect_harness.h"

/* --- test driver ---------------------------------------------------------- */

static int fails;

/**
 * Select for the test element and return its computed colour.
 *
 * \param sheet_text  Author sheet
 * \param parent_css  Sheet to compute a parent style from first, or NULL
 * \param style_attr  style="" for the element, or NULL
 */
static uint32_t selected_color(const char *sheet_text, const char *parent_css,
		const char *style_attr)
{
	css_stylesheet_params params;
	css_stylesheet *sheet, *inline_sheet = NULL, *psheet = NULL;
	css_select_ctx *ctx;
	css_select_results *res, *pres = NULL;
	css_media media;
	css_unit_ctx unit_ctx;
	css_color color = 0;
	uint32_t out;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(1024);
	media.height = INTTOFIX(768);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(1024);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return 0xdead0001;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	if (css_stylesheet_data_done(sheet) != CSS_OK)
		return 0xdead0002;

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return 0xdead0003;
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	g_has_parent = false;
	g_parent_style = NULL;

	if (parent_css != NULL) {
		/* Compute a style for the "parent" from its own sheet, and
		 * hand it back through the parent_style handler. */
		css_select_ctx *pctx;

		if (css_stylesheet_create(&params, &psheet) != CSS_OK)
			return 0xdead0004;
		css_stylesheet_append_data(psheet,
				(const uint8_t *) parent_css,
				strlen(parent_css));
		css_stylesheet_data_done(psheet);

		css_select_ctx_create(&pctx);
		css_select_ctx_append_sheet(pctx, psheet, CSS_ORIGIN_AUTHOR,
				NULL);

		if (css_select_style(pctx, (void *) 2, &unit_ctx, &media, NULL,
				&handler, NULL, &pres) != CSS_OK)
			return 0xdead0005;

		g_parent_style = pres->styles[CSS_PSEUDO_ELEMENT_NONE];
		g_has_parent = true;
		css_select_ctx_destroy(pctx);
	}

	if (style_attr != NULL) {
		params.inline_style = true;
		if (css_stylesheet_create(&params, &inline_sheet) != CSS_OK)
			return 0xdead0006;
		css_stylesheet_append_data(inline_sheet,
				(const uint8_t *) style_attr,
				strlen(style_attr));
		css_stylesheet_data_done(inline_sheet);
		params.inline_style = false;
	}

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, inline_sheet,
			&handler, NULL, &res) != CSS_OK)
		return 0xdead0007;

	css_computed_color(res->styles[CSS_PSEUDO_ELEMENT_NONE], &color);
	out = (uint32_t) color;

	css_select_results_destroy(res);
	if (pres != NULL)
		css_select_results_destroy(pres);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
	if (inline_sheet != NULL)
		css_stylesheet_destroy(inline_sheet);
	if (psheet != NULL)
		css_stylesheet_destroy(psheet);

	return out;
}

/**
 * As selected_color(), but reports the computed background-colour of the
 * :before pseudo element, with the custom property optionally defined on the
 * parent.  This is habr's notice bar: `.tm-notice:before{background:
 * var(--accent-positive-hover)}` where the definition lives on an ancestor.
 */
static bool g_want_content;

static uint32_t selected_before_bg(const char *sheet_text,
		const char *parent_css)
{
	css_stylesheet_params params;
	css_stylesheet *sheet, *psheet = NULL;
	css_select_ctx *ctx;
	css_select_results *res, *pres = NULL;
	css_media media;
	css_unit_ctx unit_ctx;
	css_color color = 0;
	uint32_t out;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(1024);
	media.height = INTTOFIX(768);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(1024);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return 0xdead0021;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	css_stylesheet_data_done(sheet);

	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	g_has_parent = false;
	g_parent_style = NULL;

	if (parent_css != NULL) {
		css_select_ctx *pctx;

		if (css_stylesheet_create(&params, &psheet) != CSS_OK)
			return 0xdead0022;
		css_stylesheet_append_data(psheet,
				(const uint8_t *) parent_css,
				strlen(parent_css));
		css_stylesheet_data_done(psheet);

		css_select_ctx_create(&pctx);
		css_select_ctx_append_sheet(pctx, psheet, CSS_ORIGIN_AUTHOR,
				NULL);

		if (css_select_style(pctx, (void *) 2, &unit_ctx, &media, NULL,
				&handler, NULL, &pres) != CSS_OK)
			return 0xdead0023;

		g_parent_style = pres->styles[CSS_PSEUDO_ELEMENT_NONE];
		g_has_parent = true;
		css_select_ctx_destroy(pctx);
	}

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return 0xdead0024;

	if (res->styles[CSS_PSEUDO_ELEMENT_BEFORE] == NULL) {
		out = 0xdead0025;
	} else if (g_want_content) {
		const css_computed_content_item *item = NULL;
		out = css_computed_content(
			res->styles[CSS_PSEUDO_ELEMENT_BEFORE], &item);
	} else {
		css_computed_background_color(
				res->styles[CSS_PSEUDO_ELEMENT_BEFORE],
				&color);
		out = (uint32_t) color;
	}

	css_select_results_destroy(res);
	if (pres != NULL)
		css_select_results_destroy(pres);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
	if (psheet != NULL)
		css_stylesheet_destroy(psheet);

	return out;
}

/**
 * As selected_color(), but reports the computed border-top-colour, for
 * checking that a shorthand carrying var() still expands to every longhand.
 */
static uint32_t selected_border(const char *sheet_text)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	css_color color = 0;
	uint32_t out;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(1024);
	media.height = INTTOFIX(768);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(1024);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);

	g_has_parent = false;
	g_parent_style = NULL;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return 0xdead0011;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	css_stylesheet_data_done(sheet);

	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return 0xdead0012;

	css_computed_border_top_color(res->styles[CSS_PSEUDO_ELEMENT_NONE],
			&color);
	out = (uint32_t) color;

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);

	return out;
}

#define RED   0xffff0000
#define GREEN 0xff008000
#define BLUE  0xff0000ff
#define NOCOLOR 0x00000000  /* the harness UA default */

static void chk(const char *what, uint32_t got, uint32_t want)
{
	if (got == want) {
		printf("  ok    %-52s %08x\n", what, got);
	} else {
		printf("  FAIL  %-52s got %08x want %08x\n", what, got, want);
		fails++;
	}
}

static void chk_sheet(const char *what, const char *sheet, uint32_t want)
{
	chk(what, selected_color(sheet, NULL, NULL), want);
}


/**
 * Select for the test element and return its computed width in CSS px,
 * or the sentinels below when it is not a plain length.
 */
#define W_UNSET   (-1000000)
#define PCT_BASIS 1000   /* containing block for the length-percentage cases */
#define W_PCT_BIT (-2000000)

static int selected_width(const char *sheet_text)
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
	int out;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(1000);
	media.height = INTTOFIX(500);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(1000);
	unit_ctx.viewport_height = INTTOFIX(500);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);

	g_has_parent = false;
	g_parent_style = NULL;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return W_UNSET;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	css_stylesheet_data_done(sheet);

	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return W_UNSET;

	type = css_computed_width(res->styles[CSS_PSEUDO_ELEMENT_NONE],
			&len, &unit);

	if (type != CSS_WIDTH_SET) {
		out = W_UNSET;
	} else if (unit == CSS_UNIT_PCT) {
		out = W_PCT_BIT + FIXTOINT(len);
	} else if (unit == CSS_UNIT_CALC) {
		/* A length plus a percentage: what layout does with it, with
		 * a containing block of PCT_BASIS px. */
		css_fixed px = 0, pct = 0, resolved = 0;

		(void) px; (void) pct;

		if (css_unit_calc_resolve(len, INTTOFIX(PCT_BASIS),
				&resolved) != CSS_OK) {
			out = W_UNSET;
		} else {
			out = FIXTOINT(css_unit_len2css_px(
					res->styles[CSS_PSEUDO_ELEMENT_NONE],
					&unit_ctx, resolved, CSS_UNIT_PX));
		}
	} else {
		out = FIXTOINT(css_unit_len2css_px(
				res->styles[CSS_PSEUDO_ELEMENT_NONE],
				&unit_ctx, len, unit));
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);

	return out;
}

static void chk_calc(const char *decl, int want)
{
	char sheet[256];
	int got;

	snprintf(sheet, sizeof(sheet), ".x{font-size:20px;%s}", decl);
	got = selected_width(sheet);

	if (got == want) {
		printf("  ok    %-52s %d\n", decl, got);
	} else {
		printf("  FAIL  %-52s got %d want %d\n", decl, got, want);
		fails++;
	}
}

int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	printf("custom properties (var()):\n");

	chk_sheet("plain use",
		".x{--c:#ff0000;color:var(--c)}", RED);
	chk_sheet("later definition wins",
		".x{--c:#ff0000}.x{--c:#008000}.x{color:var(--c)}", GREEN);
	chk_sheet("definition after use in source order",
		".x{color:var(--c)}.x{--c:#008000}", GREEN);
	chk_sheet("more specific definition wins",
		"div.x{--c:#008000}.x{--c:#ff0000}.x{color:var(--c)}", GREEN);
	chk_sheet("important definition wins",
		".x{--c:#008000!important}div.x{--c:#ff0000}"
		".x{color:var(--c)}", GREEN);
	chk_sheet("fallback used when undefined",
		".x{color:var(--nope,#008000)}", GREEN);
	chk_sheet("fallback ignored when defined",
		".x{--c:#008000}.x{color:var(--nope2,#ff0000)}"
		".x{color:var(--c)}", GREEN);
	chk_sheet("nested var in definition",
		".x{--a:#008000;--b:var(--a);color:var(--b)}", GREEN);
	chk_sheet("var in fallback",
		".x{--a:#008000;color:var(--nope,var(--a))}", GREEN);
	chk_sheet("cycle is invalid, colour untouched",
		".x{--a:var(--b);--b:var(--a);color:var(--a)}", NOCOLOR);
	/* An undefined var() with no fallback makes the declaration invalid at
	 * COMPUTED-VALUE time, not at parse time: the property becomes unset
	 * (inherit for colour), it does not fall back to the earlier
	 * declaration. Chrome agrees; so does the substitution pass, which
	 * emits the keyword rather than an empty value. */
	chk_sheet("undefined without fallback unsets the property",
		".x{color:#008000}.x{color:var(--nope)}", NOCOLOR);
	chk_sheet("substituted value that does not parse unsets it",
		".x{--c:notacolour}.x{color:#008000}.x{color:var(--c)}",
		NOCOLOR);
	chk("shorthand expands to every longhand",
		selected_border(".x{--w:2px;--s:solid;--c:#008000;"
			"border-top:var(--w) var(--s) var(--c)}"), GREEN);
	/* habr's "Читать далее" button: `border:1px solid var(--accent-primary)`
	 * against an hsl() definition. The four-side `border` shorthand and an
	 * hsl() colour arriving by substitution are both on this path. */
	chk("four-side border shorthand expands",
		selected_border(".x{--c:#008000;border:1px solid var(--c)}"),
		GREEN);
	chk("hsl() colour survives substitution",
		selected_border(".x{--c:hsl(120, 100%, 25%);"
			"border:1px solid var(--c)}"),
		selected_border(".x{border:1px solid hsl(120, 100%, 25%)}"));
	/* css3test's palette: a colour built from TWO substitutions inside one
	 * hsl(), where the first supplies hue AND saturation as one token pair
	 * ("24 20%") and the second the lightness. Every heading on that page
	 * inherits it, and they all came out red -- the value the modern
	 * space-separated hsl() grammar produces when it is read as the legacy
	 * comma one and the arguments land in the wrong slots. */
	chk("hsl() split across two substitutions",
		selected_color(".x{--hs:24 20%;--l:5%;"
			"--fg:hsl(var(--hs) var(--l));color:var(--fg)}",
			NULL, NULL),
		selected_color(".x{color:hsl(24 20% 5%)}", NULL, NULL));
	chk("hsl() split across two substitutions is not red",
		selected_color(".x{--hs:24 20%;--l:5%;"
			"--fg:hsl(var(--hs) var(--l));color:var(--fg)}",
			NULL, NULL) == 0xffff0000,
		0);
	chk("modern hsl() with no substitution",
		selected_color(".x{color:hsl(24 20% 5%)}", NULL, NULL),
		selected_color(".x{color:hsl(24, 20%, 5%)}", NULL, NULL));

	chk("shorthand with an undefined var unsets the longhands",
		selected_border(".x{border-top:2px solid #008000}"
			".x{border-top:var(--w) solid #ff0000}"), NOCOLOR);
	/* habr's comment notice: the green bar is a `:before` whose colour
	 * arrives through var(), with the definition on an ancestor. */
	chk("var() in a pseudo element's own sheet",
		selected_before_bg(".x{--c:#008000}"
			".x:before{content:\"\";background:var(--c)}", NULL),
		GREEN);
	chk("var() in a pseudo element, defined on the parent",
		selected_before_bg(
			".x:before{content:\"\";background:var(--c)}",
			".x{--c:#008000}"),
		GREEN);
	chk("pseudo element overrides an inherited definition",
		selected_before_bg(".x{--c:#008000}"
			".x:before{content:\"\";background:var(--c)}",
			".x{--c:#ff0000}"),
		GREEN);
	g_want_content = true;
	chk("content:\"\" is CSS_CONTENT_SET(1), not NORMAL(0)",
		selected_before_bg(".x:before{content:\"\";background:red}",
			NULL), CSS_CONTENT_SET);
	chk("content:none",
		selected_before_bg(".x:before{content:none;background:red}",
			NULL), CSS_CONTENT_NONE);
	g_want_content = false;
	chk_sheet("later plain declaration beats earlier var one",
		".x{color:var(--c)}.x{--c:#ff0000}.x{color:#008000}", GREEN);
	chk_sheet("later var declaration beats earlier plain one",
		".x{color:#ff0000}.x{--c:#008000}.x{color:var(--c)}", GREEN);
	chk_sheet("more specific plain beats less specific var",
		"div.x{color:#008000}.x{--c:#ff0000}.x{color:var(--c)}",
		GREEN);
	chk_sheet("!important var beats plain",
		".x{--c:#008000}.x{color:var(--c)!important}"
		"div.x{color:#ff0000}", GREEN);

	chk_sheet("guaranteed-invalid definition takes the fallback",
		".x{--c:initial}.x{color:var(--c,#008000)}", GREEN);
	chk_sheet("guaranteed-invalid without fallback unsets the property",
		".x{color:#008000}.x{--c:initial}.x{color:var(--c)}", NOCOLOR);

	printf("inheritance:\n");
	chk("inherited definition",
		selected_color(".x{color:var(--c)}", ".x{--c:#008000}", NULL),
		GREEN);
	chk("own definition overrides inherited",
		selected_color(".x{--c:#008000;color:var(--c)}",
			".x{--c:#ff0000}", NULL),
		GREEN);
	chk("inherited definition, own fallback ignored",
		selected_color(".x{color:var(--c,#ff0000)}",
			".x{--c:#008000}", NULL),
		GREEN);

	printf("inline style:\n");
	chk("definition from style attribute",
		selected_color(".x{color:var(--c)}", NULL, "--c:#008000"),
		GREEN);
	chk("use from style attribute",
		selected_color(".x{--c:#008000}", NULL, "color:var(--c)"),
		GREEN);
	chk("style attribute beats sheet definition",
		selected_color(".x{--c:#ff0000;color:var(--c)}", NULL,
			"--c:#008000"),
		GREEN);

	printf("calc():\n");

	chk_calc("width:calc(100px)", 100);
	chk_calc("width:calc(60px + 40px)", 100);
	chk_calc("width:calc(120px - 20px)", 100);
	chk_calc("width:calc(25px * 4)", 100);
	chk_calc("width:calc(4 * 25px)", 100);
	chk_calc("width:calc(400px / 4)", 100);
	chk_calc("width:calc((10px + 15px) * 4)", 100);
	chk_calc("width:calc(2 * (30px + 20px))", 100);
	chk_calc("width:calc(50%)", W_PCT_BIT + 50);
	chk_calc("width:calc(100% / 4)", W_PCT_BIT + 25);
	chk_calc("width:calc(5em)", 100);	  /* font-size is 20px */
	chk_calc("width:calc(4em + 20px)", 100);
	chk_calc("width:calc(10vw)", 100);	  /* viewport is 1000px */
	chk_calc("width:calc(5vw + 50px)", 100);
	chk_calc("width:calc(1in - 0.5in)", 48);
	chk_calc("width:calc(-webkit-calc(50px) * 2)", 100);
	chk_calc("width:calc(100px + calc(50px - 50px))", 100);

	printf("calc() rejection (earlier declaration must survive):\n");

	chk_calc("width:70px;width:calc(50% * 2px)", 70);
	chk_calc("width:70px;width:calc(10px * 10px)", 70);
	chk_calc("width:70px;width:calc(10px / 2px)", 70);
	chk_calc("width:70px;width:calc(10px + 5)", 70);
	chk_calc("width:70px;width:calc(10px + )", 70);
	chk_calc("width:70px;width:calc(1px+2px)", 70);
	chk_calc("width:70px;width:calc(5px / 0)", 70);
	chk_calc("width:70px;width:calc(45deg * 2)", 70);

	printf("min() / max() / clamp():\n");

	chk_calc("width:min(100px, 200px)", 100);
	chk_calc("width:min(200px, 100px)", 100);
	chk_calc("width:max(100px, 50px)", 100);
	chk_calc("width:min(300px, 200px, 100px, 400px)", 100);
	chk_calc("width:max(10px, 60px, 100px, 20px)", 100);
	chk_calc("width:min(5em, 200px)", 100);	  /* 5em is 100px */
	chk_calc("width:max(2em, 100px)", 100);
	chk_calc("width:min(10vw, 500px)", 100);
	chk_calc("width:clamp(50px, 100px, 200px)", 100);
	chk_calc("width:clamp(50px, 10px, 200px)", 50);	  /* below the floor */
	chk_calc("width:clamp(50px, 900px, 100px)", 100); /* above the ceiling */
	chk_calc("width:clamp(1em, 3em, 10em)", 60);
	chk_calc("width:min(50%, 25%)", W_PCT_BIT + 25);
	chk_calc("width:max(10%, 40%)", W_PCT_BIT + 40);

	printf("math functions composed:\n");

	chk_calc("width:calc(min(40px, 60px) + 60px)", 100);
	chk_calc("width:calc(2 * min(40px, 50px))", 80);
	chk_calc("width:calc(min(40px, 60px) + max(30px, 60px))", 100);
	chk_calc("width:min(calc(50px + 50px), 200px)", 100);
	chk_calc("width:max(min(20px, 10px), 100px)", 100);
	chk_calc("width:min(100px, calc(4em + 20px))", 100);
	chk_calc("width:clamp(0px, calc(10px * 10), 300px)", 100);
	chk_calc("width:calc(300px - min(100px, 200px) * 2)", 100);

	printf("math function rejection:\n");

	chk_calc("width:70px;width:max(10px, 5)", 70);
	chk_calc("width:70px;width:min(100px)", 70);
	chk_calc("width:70px;width:clamp(10px, 20px)", 70);
	chk_calc("width:70px;width:clamp(1px, 2px, 3px, 4px)", 70);
	chk_calc("width:70px;width:min(10px, 20px", 70);

	printf("length-percentage (basis 1000px):\n");

	chk_calc("width:calc(100% - 20px)", 980);
	chk_calc("width:calc(50% + 30px)", 530);
	chk_calc("width:calc(20px - 100%)", -980);
	chk_calc("width:calc(100% - 2em)", 960);	  /* font-size 20px */
	chk_calc("width:calc(100% - 5vw)", 950);	  /* viewport 1000px */
	chk_calc("width:calc(2 * (25% + 10px))", 520);
	chk_calc("width:calc((100% - 40px) / 2)", 480);
	chk_calc("width:calc(100% - calc(2 * 10px))", 980);
	chk_calc("--g:20px;width:calc(100% - var(--g))", 980);
	chk_calc("width:calc(100% + 0px)", W_PCT_BIT + 100);
	chk_calc("width:calc(100% - 100%)", 0);

	printf("comparisons against the basis (1000px):\n");

	chk_calc("width:min(50%, 300px)", 300);
	chk_calc("width:min(20%, 300px)", 200);
	chk_calc("width:max(50%, 300px)", 500);
	chk_calc("width:max(20%, 300px)", 300);
	chk_calc("width:clamp(200px, 50%, 400px)", 400);
	chk_calc("width:clamp(200px, 10%, 400px)", 200);
	chk_calc("width:clamp(200px, 30%, 400px)", 300);
	chk_calc("width:min(calc(100% - 200px), 900px)", 800);
	chk_calc("width:max(calc(50% + 100px), 300px)", 600);
	chk_calc("width:calc(min(50%, 300px) + 100px)", 400);
	chk_calc("width:calc(2 * min(30%, 400px))", 600);
	chk_calc("width:min(50%, 30em)", 500);	  /* 30em is 600px */
	chk_calc("width:min(40%, 50vw)", 400);	  /* viewport 1000px */
	chk_calc("--m:250px;width:min(50%, var(--m))", 250);
	chk_calc("width:min(max(10%, 250px), 400px)", 250);

	printf("font-size with math (default 16px, viewport 1000px):\n");

	/* the em width only comes out right if font-size resolved */
	chk_calc("font-size:calc(1vw + 10px);width:10em", 200);
	chk_calc("font-size:calc(50% + 5px);width:10em", 130);
	chk_calc("font-size:calc(2 * 12px);width:10em", 240);
	chk_calc("font-size:min(1vw, 30px);width:10em", 100);
	chk_calc("font-size:clamp(10px, 50%, 12px);width:10em", 100);

	printf("math functions with var():\n");

	chk_calc("--a:120px;width:min(var(--a), 100px)", 100);
	chk_calc("--lo:50px;--hi:100px;width:clamp(var(--lo), 500px, var(--hi))",
		100);

	printf("calc() with var():\n");

	chk_calc("--w:25px;width:calc(var(--w) * 4)", 100);
	chk_calc("--w:60px;--h:40px;width:calc(var(--w) + var(--h))", 100);
	chk_calc("--f:2;width:calc(50px * var(--f))", 100);

	printf("\n%s (%d failures)\n", fails == 0 ? "PASS" : "FAIL", fails);
	return fails != 0;
}
