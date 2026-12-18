/* Host harness for the CSS Values 4 math functions -- sin(), pow(), round()
 * and the rest of what libcss/src/calc.c folds to a constant at parse time.
 *
 * Each case is a whole declaration, put through the real parser and the real
 * cascade, and read back off the computed style: that is the only place the
 * answer is worth checking, because a math function can fail in three ways
 * that all look alike from outside -- the declaration is rejected, it parses
 * to the wrong number, or it parses to a number in the wrong unit.
 *
 * The rejections matter as much as the values. A math function that libcss
 * cannot represent has to take the whole declaration down (Values 4 says so),
 * not quietly resolve to something plausible, and the cases at the bottom of
 * each table pin that down -- including the length forms of round(), mod()
 * and rem(), which are deliberately still unimplemented.
 *
 * Build & run:
 *   ./build-mathfntest.sh && ./mathfntest.exe
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libcss/libcss.h>
#include <libcss/unit.h>

#define VIEWPORT_W 1000
#define VIEWPORT_H 768
#define FONT_SIZE  16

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

/* --- running one declaration --------------------------------------------- */

/**
 * Cascade one declaration onto the test element and hand back its style.
 *
 * The caller owns the results and must destroy them; the sheet and context
 * are leaked deliberately, since the computed style points into them and the
 * process is about to exit anyway.
 */
static css_computed_style *style_for(const char *decl)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	char text[512];

	snprintf(text, sizeof(text), ".x{%s}", decl);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return NULL;
	if (css_stylesheet_append_data(sheet, (const uint8_t *) text,
			strlen(text)) == CSS_NOMEM)
		return NULL;
	if (css_stylesheet_data_done(sheet) != CSS_OK)
		return NULL;

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return NULL;
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(VIEWPORT_W);
	media.height = INTTOFIX(VIEWPORT_H);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(VIEWPORT_W);
	unit_ctx.viewport_height = INTTOFIX(VIEWPORT_H);
	unit_ctx.font_size_default = INTTOFIX(FONT_SIZE);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.root_style = NULL;

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return NULL;

	return res->styles[CSS_PSEUDO_ELEMENT_NONE];
}

static int fails, count;

/** The value a declaration is expected NOT to produce. */
#define REJECTED (-987654.0)

/* How far a computed length may sit from the expected one.
 *
 * A folded constant becomes a css_fixed, whose 10 fractional bits put it
 * within 1/2048 of the real number -- and that error is then multiplied by
 * whatever length it scales. Nothing below scales by more than 100, so this
 * is the whole of the slack: a case that misses by more has a real fault in
 * it rather than a rounding one. */
#define TOL 0.06

/* The value the sentinel declaration leaves behind. Nothing below folds to
 * it, so a computed margin still holding it says the declaration under test
 * was thrown out. */
#define SENTINEL (-777.0)

/**
 * Check `margin-left: <expr>`.
 *
 * `margin-left` rather than `width` because half of these are negative,
 * which a width may not be. Its initial value is a perfectly ordinary 0px
 * though, so a rejected declaration would be indistinguishable from one that
 * computed to zero -- hence the sentinel declaration in front of it, which a
 * valid one overrides and a rejected one leaves standing.
 *
 * \param want  the margin in CSS pixels, or REJECTED if the declaration must
 *              be thrown out whole
 */
static void chk_len(const char *expr, double want)
{
	char decl[512];
	css_computed_style *style;
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type;
	double got;
	bool ok;

	snprintf(decl, sizeof(decl), "margin-left:%gpx;margin-left:%s",
			SENTINEL, expr);
	count++;

	style = style_for(decl);
	if (style == NULL) {
		printf("  %-44s  ERROR (no style)\n", expr);
		fails++;
		return;
	}

	type = css_computed_margin_left(style, &len, &unit);

	if (type != CSS_MARGIN_SET) {
		printf("FAIL  %-44s  -> not a length (type %d)\n", expr,
				(int) type);
		fails++;
		return;
	}

	got = FIXTOFLT(len);

	if (unit == CSS_UNIT_PX && got == SENTINEL) {
		ok = (want == REJECTED);
		printf("%s %-44s  -> declaration dropped\n",
				ok ? "  ok  " : "FAIL  ", expr);
		if (!ok)
			printf("      %-44s     want %gpx\n", "", want);
		fails += !ok;
		return;
	}

	/* Anything that did not collapse to plain pixels is a failure of its
	 * own: a folded constant leaves no unit to resolve later. */
	if (unit != CSS_UNIT_PX) {
		printf("FAIL  %-44s  -> %g in unit %d\n", expr, got,
				(int) unit);
		fails++;
		return;
	}

	ok = (want != REJECTED) && (got - want < TOL) && (want - got < TOL);
	printf("%s %-44s  -> %gpx\n", ok ? "  ok  " : "FAIL  ", expr, got);
	if (!ok) {
		if (want == REJECTED)
			printf("      %-44s     want the declaration dropped\n",
					"");
		else
			printf("      %-44s     want %gpx\n", "", want);
	}
	fails += !ok;
}

/**
 * Check `margin-left: <expr>` against a known percentage basis.
 *
 * A percentage cannot be finished at computed-value time -- what it is worth
 * is whatever layout ends up measuring it against -- so an expression holding
 * one arrives here in whichever of three shapes it could reduce to, and this
 * finishes all three the way layout would. That is the only way to see what
 * a node over a percentage actually computes.
 *
 * \param basis  The percentage basis, in CSS pixels
 * \param want   The result in CSS pixels, or REJECTED
 */
static void chk_basis(const char *expr, int basis, double want)
{
	char decl[512];
	css_computed_style *style;
	css_fixed len = 0, out = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type;
	double got;
	bool ok;

	snprintf(decl, sizeof(decl), "margin-left:%gpx;margin-left:%s",
			SENTINEL, expr);
	count++;

	style = style_for(decl);
	if (style == NULL) {
		printf("  %-44s  ERROR (no style)\n", expr);
		fails++;
		return;
	}

	type = css_computed_margin_left(style, &len, &unit);

	if (type != CSS_MARGIN_SET) {
		printf("FAIL  %-44s  -> not a length (type %d)\n", expr,
				(int) type);
		fails++;
		return;
	}

	if (unit == CSS_UNIT_PX && FIXTOFLT(len) == SENTINEL) {
		ok = (want == REJECTED);
		printf("%s %-44s  -> declaration dropped\n",
				ok ? "  ok  " : "FAIL  ", expr);
		if (!ok)
			printf("      %-44s     want %gpx\n", "", want);
		fails += !ok;
		return;
	}

	switch (unit) {
	case CSS_UNIT_PX:
		/* Collapsed all the way: no percentage survived. */
		out = len;
		break;
	case CSS_UNIT_PCT:
		/* A plain percentage, which layout finishes with a multiply. */
		out = FDIV(FMUL(len, INTTOFIX(basis)), INTTOFIX(100));
		break;
	case CSS_UNIT_CALC:
		/* A node whose answer the basis decides. */
		if (css_unit_calc_resolve(len, INTTOFIX(basis), &out) !=
				CSS_OK) {
			printf("FAIL  %-44s  -> calc %d will not resolve\n",
					expr, (int) len);
			fails++;
			return;
		}
		break;
	default:
		printf("FAIL  %-44s  -> unit %d\n", expr, (int) unit);
		fails++;
		return;
	}

	got = FIXTOFLT(out);
	ok = (want != REJECTED) && (got - want < TOL) && (want - got < TOL);

	printf("%s %-44s  -> %gpx  (basis %d, unit %d)\n",
			ok ? "  ok  " : "FAIL  ", expr, got, basis,
			(int) unit);
	if (!ok) {
		if (want == REJECTED)
			printf("      %-44s     want the declaration dropped\n",
					"");
		else
			printf("      %-44s     want %gpx\n", "", want);
	}
	fails += !ok;
}

/**
 * Check `z-index: <expr>`, which is the path a math function takes when it
 * stands on its own rather than inside a length: css__parse_calc_number().
 *
 * \param want  the integer, or (int) REJECTED for a dropped declaration
 */
static void chk_num(const char *expr, int want)
{
	char decl[512];
	css_computed_style *style;
	int32_t z = 0;
	uint8_t type;
	bool ok;

	snprintf(decl, sizeof(decl), "z-index:%s", expr);
	count++;

	style = style_for(decl);
	if (style == NULL) {
		printf("  %-44s  ERROR (no style)\n", expr);
		fails++;
		return;
	}

	type = css_computed_z_index(style, &z);

	if (type != CSS_Z_INDEX_SET) {
		ok = (want == (int) REJECTED);
		printf("%s %-44s  -> auto\n", ok ? "  ok  " : "FAIL  ", expr);
		if (!ok)
			printf("      %-44s     want %d\n", "", want);
		fails += !ok;
		return;
	}

	ok = (want != (int) REJECTED) && (z == want);
	printf("%s %-44s  -> %d\n", ok ? "  ok  " : "FAIL  ", expr, (int) z);
	if (!ok) {
		if (want == (int) REJECTED)
			printf("      %-44s     want the declaration dropped\n",
					"");
		else
			printf("      %-44s     want %d\n", "", want);
	}
	fails += !ok;
}

int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	printf("-- trigonometry ----------------------------------------\n");
	/* An angle argument in each of the units it can be written in, and
	 * a bare number, which the spec reads as radians. */
	chk_len("calc(1px * sin(45deg))", 0.707);
	chk_len("calc(1px * sin(50grad))", 0.707);
	chk_len("calc(1px * sin(.125turn))", 0.707);
	chk_len("calc(1px * sin(0.7853981rad))", 0.707);
	chk_len("calc(1px * sin(3.14159 / 4))", 0.707);
	chk_len("calc(100px * cos(0))", 100.0);
	chk_len("calc(100px * cos(60deg))", 50.0);
	chk_len("calc(100px * tan(45deg))", 100.0);
	/* The inverse functions give an angle back, so css3test wraps each
	 * in a sin() to get a number out again. */
	chk_len("calc(1px * sin(asin(1)))", 1.0);
	chk_len("calc(1px * sin(acos(-1)))", 0.0);
	chk_len("calc(1px * sin(atan(-1)))", -0.707);
	/* tan(90deg) is an infinity, and it has to survive as one all the way
	 * to the atan() that brings it back: 1.5708rad, whose sine is 1. */
	chk_len("calc(1px * sin(atan(tan(90deg))))", 1.0);
	/* atan2() over angles and over numbers is the same ratio, so these
	 * two are the same value: atan2(0.2618, 1.5708) = atan2(1, 6). */
	chk_len("calc(100px * sin(atan2(15deg, 90deg)))", 16.44);
	chk_len("calc(100px * sin(atan2(1, 6)))", 16.44);
	/* min(), max() and clamp() over angles, folded here rather than
	 * becoming comparison nodes. */
	chk_len("calc(100px * sin(min(30deg, 45deg)))", 50.0);
	chk_len("calc(100px * sin(max(15deg, 30deg)))", 50.0);
	chk_len("calc(100px * cos(clamp(0deg, 60deg, 90deg)))", 50.0);

	printf("-- exponents and constants -----------------------------\n");
	chk_len("calc(1px * pow(1.5, -1))", 0.667);
	chk_len("calc(100px * pow(2, 3))", 800.0);
	chk_len("calc(100px * sqrt(2))", 141.42);
	chk_len("calc(1px * hypot(2))", 2.0);
	chk_len("calc(1px * hypot(3, 4))", 5.0);
	chk_len("calc(100px * hypot(1, 2, 2))", 300.0);
	chk_len("calc(100px * log(2))", 69.31);
	chk_len("calc(100px * log(8, 2))", 300.0);
	chk_len("calc(100px * exp(2))", 738.9);
	chk_len("calc(1px * e)", 2.718);
	chk_len("calc(1px * pi)", 3.1416);
	chk_len("calc(1px * calc(pi))", 3.1416);
	/* css3test's own calc() case: the constants inside an ordinary sum,
	 * which is the main parser's arithmetic, not this one's. */
	chk_len("calc(16px * (pow(e, pi) - pi))", 320.0);

	printf("-- sign, abs, round, mod, rem --------------------------\n");
	chk_len("calc(1px * abs(-2))", 2.0);
	chk_len("calc(1px * abs(2))", 2.0);
	chk_len("calc(1px * sign(-5))", -1.0);
	chk_len("calc(1px * sign(5))", 1.0);
	chk_len("calc(1px * sign(0))", 0.0);
	chk_len("calc(10px * round(2.4))", 20.0);
	chk_len("calc(10px * round(2.5))", 30.0);
	chk_len("calc(10px * round(up, 2.1))", 30.0);
	chk_len("calc(10px * round(down, 2.9))", 20.0);
	chk_len("calc(10px * round(to-zero, -2.9))", -20.0);
	chk_len("calc(10px * round(down, -2.9))", -30.0);
	chk_len("calc(10px * round(nearest, 5.5, 5))", 50.0);
	chk_len("calc(10px * mod(18, 5))", 30.0);
	chk_len("calc(10px * mod(-18, 5))", 20.0);
	chk_len("calc(10px * rem(-18, 5))", -30.0);
	chk_len("calc(10px * rem(18, 5))", 30.0);
	/* mod() over angles: the result takes the divisor's sign, so this is
	 * -50deg and not the +40deg rem() would give. */
	chk_len("calc(1px * sin(mod(-140deg, -90deg)))", -0.766);

	printf("-- what has to be refused ------------------------------\n");
	/* An angle cannot come out of an expression a length is built from:
	 * nothing downstream carries one. */
	chk_len("calc(1px * atan(1))", REJECTED);
	chk_len("calc(1px + 45deg)", REJECTED);
	chk_len("calc(1px * asin(2))", REJECTED);
	/* Wrong arity, empty call, and a function that does not exist. */
	chk_len("calc(1px * pow(2))", REJECTED);
	chk_len("calc(1px * sin())", REJECTED);
	chk_len("calc(1px * sin(1, 2))", REJECTED);
	chk_len("calc(1px * nope(2))", REJECTED);
	/* Multiplying two angles is not defined, and neither is adding an
	 * angle to a number. */
	chk_len("calc(1px * sin(45deg * 2deg))", REJECTED);
	chk_len("calc(1px * sin(45deg + 1))", REJECTED);
	printf("-- not implemented: Chrome computes these ---------------\n");
	/* Values 4 says a NaN or an infinity is a value like any other,
	 * clamped to the representable range at computed-value time --
	 * Chrome gives 0px, -33554400px and 0px for these three. A css_fixed
	 * is 22.10, with nowhere to put either, so the declaration goes. */
	chk_len("calc(1px * sqrt(-1))", REJECTED);
	chk_len("calc(1px * log(0))", REJECTED);
	chk_len("calc(1px * mod(5, 0))", REJECTED);
	/* sign() of a sum has to give up. What it returns is a NUMBER, and a
	 * term carries either a unit or a node, never a unit multiplied by
	 * one -- so there is nowhere for `a length times this` to live. */
	chk_len("calc(1px * sign(100% - 20px))", REJECTED);
	chk_len("calc(1px * sign(calc(20px - 30px) + 1%))", REJECTED);

	printf("-- round/mod/rem/abs over lengths ----------------------\n");
	/* These keep their arguments' unit, so unlike the trigonometry they
	 * cannot fold while the sheet is parsed: an em is not worth anything
	 * until the cascade knows the font size. Each stays an atom of the
	 * combination -- the same machinery min() and max() use -- and is
	 * applied where the units come out. */
	chk_len("round(down, 5.5px, 5px)", 5.0);
	chk_len("round(up, 5.5px, 5px)", 10.0);
	chk_len("round(nearest, 5.5px, 5px)", 5.0);
	chk_len("round(to-zero, 5.5px, 5px)", 5.0);
	chk_len("round(5.5px, 5px)", 5.0);		/* nearest by default */
	chk_len("round(to-zero, -5.5px, 5px)", -5.0);
	chk_len("round(down, -5.5px, 5px)", -10.0);
	chk_len("round(up, -5.5px, 5px)", -5.0);
	/* Half rounds towards positive infinity, as the spec asks. */
	chk_len("round(nearest, -7.5px, 5px)", -5.0);
	chk_len("round(nearest, 7.5px, 5px)", 10.0);
	chk_len("mod(18px, 5px)", 3.0);
	chk_len("mod(-18px, 5px)", 2.0);
	chk_len("mod(18px, -5px)", -2.0);
	chk_len("rem(-18px, 5px)", -3.0);
	chk_len("rem(18px, -5px)", 3.0);
	chk_len("abs(-18px)", 18.0);
	chk_len("abs(18px)", 18.0);
	/* A sum that pruned down to one term folds without a node. */
	chk_len("abs(calc(2px - 20px))", 18.0);
	chk_len("calc(1px * sign(10%))", 1.0);
	chk_len("calc(10px * sign(-5px))", -10.0);
	chk_len("calc(10px * sign(0px))", 0.0);
	/* Relative units, which is the whole reason a node is needed: the
	 * font size and the viewport arrive at computed-value time, long
	 * after this was parsed. 1em is 16px here, 10vw is 100px. */
	chk_len("round(down, 3.5em, 1em)", 48.0);
	chk_len("mod(10vw, 30px)", 10.0);
	chk_len("abs(calc(2em - 40px))", 8.0);
	/* Nested, and used as an ordinary term of a sum or a product. */
	chk_len("round(down, min(300px, 100px), 30px)", 90.0);
	chk_len("calc(10px + round(down, 27px, 10px))", 30.0);
	chk_len("calc(2 * round(down, 27px, 10px))", 40.0);
	chk_len("min(round(up, 12px, 10px), 15px)", 15.0);
	/* css3test's own calc() cases, which is what all of this was for. */
	chk_len("calc(-18px - sign(5px)*round(down, -18px*sign(5px), 5px))",
			2.0);
	chk_len("calc(-18px - round(to-zero, -18px, 5px))", -3.0);
	/* Arguments have to agree on a type, as they do for min(). */
	chk_len("mod(18px, 5)", REJECTED);
	chk_len("round(down, 5.5px, 5deg)", REJECTED);
	/* B is required: the spec's default of 1 has no meaning for a length
	 * whose unit is not settled yet. */
	chk_len("round(5.5px)", REJECTED);
	chk_len("round(down, 5.5px)", REJECTED);
	chk_len("mod(18px)", REJECTED);
	chk_len("abs(18px, 2px)", REJECTED);

	printf("-- ...and over a percentage, resolved at layout --------\n");
	/* Every one of these commutes with a positive scale, so over
	 * percentages alone the answer is a percentage and the basis never
	 * comes into it. */
	chk_basis("mod(50%, 20%)", 200, 20.0);
	chk_basis("round(down, 55%, 10%)", 200, 100.0);
	chk_basis("abs(calc(0% - 30%))", 200, 60.0);
	/* Mixed with a length it is a different matter: which multiple of
	 * 50px `100% - 20px` falls into is not knowable until the basis is,
	 * so the whole expression has to reach layout intact. */
	chk_basis("round(down, calc(100% - 20px), 50px)", 200, 150.0);
	chk_basis("round(down, calc(100% - 20px), 50px)", 400, 350.0);
	chk_basis("round(nearest, 100%, 60px)", 200, 180.0);
	chk_basis("mod(100%, 30px)", 200, 20.0);
	chk_basis("abs(calc(20px - 100%))", 200, 180.0);
	chk_basis("round(down, 5.5px, 5%)", 200, 0.0);
	/* The comparisons this borrowed the machinery from, unchanged. */
	chk_basis("min(50%, 300px)", 200, 100.0);
	chk_basis("min(50%, 300px)", 800, 300.0);
	chk_basis("max(50%, 300px)", 200, 300.0);
	chk_basis("clamp(10px, 50%, 80px)", 200, 80.0);
	chk_basis("calc(100% - 20px)", 200, 180.0);

	printf("-- as a bare number (z-index) --------------------------\n");
	chk_num("round(2.6)", 3);
	chk_num("abs(-4)", 4);
	chk_num("sign(-3)", -1);
	chk_num("pow(2, 5)", 32);
	chk_num("sqrt(16)", 4);
	chk_num("calc(2 * hypot(3, 4))", 10);
	chk_num("round(down, 7, 2)", 6);
	chk_num("mod(18, 5)", 3);
	/* Rounded to the nearest integer, as z-index has always been. */
	chk_num("exp(1)", 3);
	/* An angle is not a number. */
	chk_num("atan(1)", (int) REJECTED);
	chk_num("sin(45deg, 2)", (int) REJECTED);

	printf("\n%s -- %d of %d cases passed\n", fails ? "FAILED" : "ok",
			count - fails, count);

	return fails != 0;
}
