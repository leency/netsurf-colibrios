/* Host harness for CSS counters (CSS 2.1 12.4).
 *
 * Three layers, each of which was broken before this existed:
 *   1. css_format_counter_style() -- formats a value with an explicitly named
 *      list style and WITHOUT the marker suffix ("01", not "01.").
 *   2. box_counters.c -- the scope stack: nesting, shadowing, following
 *      siblings, the implicit reset on the root, counters() joining.
 *   3. the select path -- `content: counter(s, decimal-leading-zero)` has to
 *      survive parsing into a computed content item whose style is a public
 *      css_list_style_type_e, which is what made lahuel.neocities.org's
 *      "Correrlo" steps render without their 01/02/03.
 *
 * Build & run:
 *   ./build-cntrtest.sh && ./cntrtest.exe
 */
#include "cssselect_harness.h"

#include "html/box_counters.h"

static int failures;

static void check_str(const char *what, const char *got, const char *want)
{
	bool ok = (got != NULL) && strcmp(got, want) == 0;

	if (!ok)
		failures++;

	printf("%-4s %-46s got %-14s want %s\n", ok ? "ok" : "FAIL", what,
			got == NULL ? "(null)" : got, want);
}

static void check_int(const char *what, int got, int want)
{
	bool ok = got == want;

	if (!ok)
		failures++;

	printf("%-4s %-46s got %-14d want %d\n", ok ? "ok" : "FAIL", what,
			got, want);
}

static lwc_string *intern(const char *s)
{
	lwc_string *out = NULL;
	lwc_intern_string(s, strlen(s), &out);
	return out;
}


/* --- 1. the formatter ----------------------------------------------------- */

static void format_case(const char *what, uint8_t style, int value,
		const char *want)
{
	char buf[64];
	size_t len = 0;

	if (css_format_counter_style(style, value, buf, sizeof(buf),
			&len) != CSS_OK || len >= sizeof(buf)) {
		failures++;
		printf("FAIL %-46s formatter refused the value\n", what);
		return;
	}

	buf[len] = '\0';
	check_str(what, buf, want);
}

static void test_formatter(void)
{
	printf("-- css_format_counter_style --\n");
	format_case("decimal 3 (no marker suffix)",
			CSS_LIST_STYLE_TYPE_DECIMAL, 3, "3");
	format_case("decimal-leading-zero 1",
			CSS_LIST_STYLE_TYPE_DECIMAL_LEADING_ZERO, 1, "01");
	format_case("decimal-leading-zero 12",
			CSS_LIST_STYLE_TYPE_DECIMAL_LEADING_ZERO, 12, "12");
	format_case("upper-roman 4",
			CSS_LIST_STYLE_TYPE_UPPER_ROMAN, 4, "IV");
	format_case("lower-alpha 27",
			CSS_LIST_STYLE_TYPE_LOWER_ALPHA, 27, "aa");
	format_case("decimal 0",
			CSS_LIST_STYLE_TYPE_DECIMAL, 0, "0");
	format_case("decimal -5",
			CSS_LIST_STYLE_TYPE_DECIMAL, -5, "-5");
	format_case("none formats as nothing",
			CSS_LIST_STYLE_TYPE_NONE, 7, "");

	/* The marker path must keep its suffix. */
	printf("-- list markers keep the suffix --\n");
	{
		css_stylesheet_params params;
		css_stylesheet *sheet;
		css_select_ctx *ctx;
		css_select_results *res;
		css_media media;
		css_unit_ctx unit_ctx;
		char buf[64];
		size_t len = 0;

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

		css_stylesheet_create(&params, &sheet);
		css_stylesheet_append_data(sheet, (const uint8_t *)
				".x { list-style-type: decimal; }", 32);
		css_stylesheet_data_done(sheet);
		css_select_ctx_create(&ctx);
		css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);
		css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
				&handler, NULL, &res);

		css_computed_format_list_style(
				res->styles[CSS_PSEUDO_ELEMENT_NONE], 3,
				buf, sizeof(buf), &len);
		buf[len] = '\0';
		check_str("marker decimal 3", buf, "3.");

		css_select_results_destroy(res);
		css_select_ctx_destroy(ctx);
		css_stylesheet_destroy(sheet);
	}
}


/* --- 2. the scope stack --------------------------------------------------- */

static char *counter_of(struct box_counters *c, lwc_string *name)
{
	return box_counters_format(c, name, CSS_LIST_STYLE_TYPE_DECIMAL,
			NULL, 0);
}

static char *counters_of(struct box_counters *c, lwc_string *name)
{
	return box_counters_format(c, name, CSS_LIST_STYLE_TYPE_DECIMAL,
			".", 1);
}

static void test_scope(void)
{
	struct box_counters *c;
	lwc_string *s = intern("s");
	lwc_string *t = intern("t");
	char *got;

	printf("-- scope stack --\n");

	/* <ol reset s> <li inc s> <li inc s> <li inc s> -- the fgraph case. */
	c = box_counters_create();
	box_counters_reset(c, s, 0, 1);		/* <ol> at depth 1 */
	box_counters_increment(c, s, 1, 2);	/* <li> at depth 2 */
	got = counter_of(c, s);
	check_str("first li", got, "1");
	free(got);
	box_counters_leave(c, 2);
	box_counters_increment(c, s, 1, 2);
	box_counters_increment(c, s, 1, 2);
	got = counter_of(c, s);
	check_str("third li", got, "3");
	free(got);
	box_counters_destroy(c);

	/* A counter that was never reset behaves as if reset to 0 on the
	 * root, so the first increment shows 1 and not nothing. */
	c = box_counters_create();
	got = counter_of(c, s);
	check_str("never touched reads 0", got, "0");
	free(got);
	box_counters_increment(c, s, 1, 4);
	got = counter_of(c, s);
	check_str("implicit root reset then increment", got, "1");
	free(got);
	/* ... and being on the root it survives leaving that element. */
	box_counters_leave(c, 0);
	got = counter_of(c, s);
	check_str("implicit instance outlives its element", got, "1");
	free(got);
	box_counters_destroy(c);

	/* Nesting: an inner reset shadows the outer instance, and the outer
	 * one comes back untouched once the inner element is left. */
	c = box_counters_create();
	box_counters_reset(c, s, 0, 1);
	box_counters_increment(c, s, 5, 1);
	box_counters_reset(c, s, 0, 3);		/* nested list */
	box_counters_increment(c, s, 1, 4);
	got = counter_of(c, s);
	check_str("inner counter shadows outer", got, "1");
	free(got);
	got = counters_of(c, s);
	check_str("counters() is outermost first", got, "5.1");
	free(got);
	box_counters_leave(c, 4);
	box_counters_leave(c, 3);
	box_counters_leave(c, 2);		/* leave the inner list */
	got = counter_of(c, s);
	check_str("outer counter survives the nested list", got, "5");
	free(got);
	got = counters_of(c, s);
	check_str("counters() back to one level", got, "5");
	free(got);
	box_counters_destroy(c);

	/* Scope reaches FOLLOWING SIBLINGS of the element that reset it: the
	 * instance created on a child at depth 2 is still readable from the
	 * next child at depth 2, and only dies with their parent. */
	c = box_counters_create();
	box_counters_reset(c, s, 0, 2);
	box_counters_increment(c, s, 1, 2);
	box_counters_leave(c, 2);		/* leave that child */
	box_counters_increment(c, s, 1, 2);	/* its next sibling */
	got = counter_of(c, s);
	check_str("scope covers following siblings", got, "2");
	free(got);
	box_counters_leave(c, 1);		/* leave the parent */
	got = counter_of(c, s);
	check_str("scope ends with the parent", got, "0");
	free(got);
	box_counters_destroy(c);

	/* Two resets of one name on the SAME element re-seed a single
	 * instance rather than nesting two. */
	c = box_counters_create();
	box_counters_reset(c, s, 1, 1);
	box_counters_reset(c, s, 5, 1);
	got = counters_of(c, s);
	check_str("same-element reset does not nest", got, "5");
	free(got);
	box_counters_destroy(c);

	/* Counters are independent by name. */
	c = box_counters_create();
	box_counters_reset(c, s, 0, 1);
	box_counters_increment(c, s, 2, 2);
	box_counters_increment(c, t, 7, 2);
	got = counter_of(c, s);
	check_str("counter s", got, "2");
	free(got);
	got = counter_of(c, t);
	check_str("counter t", got, "7");
	free(got);
	box_counters_destroy(c);

	/* Three levels deep, formatted the way a legal-style outline is. */
	c = box_counters_create();
	box_counters_reset(c, s, 0, 1);
	box_counters_increment(c, s, 1, 2);
	box_counters_reset(c, s, 0, 3);
	box_counters_increment(c, s, 2, 4);
	box_counters_reset(c, s, 0, 5);
	box_counters_increment(c, s, 3, 6);
	got = counters_of(c, s);
	check_str("three nested levels", got, "1.2.3");
	free(got);
	box_counters_destroy(c);

	lwc_string_unref(s);
	lwc_string_unref(t);
}


/* --- 3. content: counter() through the select path ------------------------ */

/**
 * Select `.x::before` from \a sheet_text and resolve its content against a
 * counter state holding s=1 nested in s=7.
 */
static char *generated_text(const char *sheet_text)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	const css_computed_style *style;
	const css_computed_content_item *item;
	struct box_counters *c;
	lwc_string *s = intern("s");
	char *out = NULL;
	size_t len = 0;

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

	css_stylesheet_create(&params, &sheet);
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	css_stylesheet_data_done(sheet);
	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return NULL;

	style = res->styles[CSS_PSEUDO_ELEMENT_BEFORE];

	c = box_counters_create();
	box_counters_reset(c, s, 7, 1);
	box_counters_reset(c, s, 0, 2);
	box_counters_increment(c, s, 1, 3);

	if (css_computed_content(style, &item) == CSS_CONTENT_SET) {
		for (; item != NULL &&
				item->type != CSS_COMPUTED_CONTENT_NONE;
				item++) {
			char *add = NULL;
			const char *bytes = NULL;
			size_t add_len = 0;

			switch (item->type) {
			case CSS_COMPUTED_CONTENT_STRING:
				bytes = lwc_string_data(item->data.string);
				add_len = lwc_string_length(item->data.string);
				break;
			case CSS_COMPUTED_CONTENT_COUNTER:
				add = box_counters_format(c,
						item->data.counter.name,
						item->data.counter.style,
						NULL, 0);
				bytes = add;
				add_len = add ? strlen(add) : 0;
				break;
			case CSS_COMPUTED_CONTENT_COUNTERS:
				add = box_counters_format(c,
						item->data.counters.name,
						item->data.counters.style,
						lwc_string_data(
							item->data.counters.sep),
						lwc_string_length(
							item->data.counters.sep));
				bytes = add;
				add_len = add ? strlen(add) : 0;
				break;
			default:
				break;
			}

			if (add_len > 0) {
				out = realloc(out, len + add_len + 1);
				memcpy(out + len, bytes, add_len);
				len += add_len;
				out[len] = '\0';
			}
			free(add);
		}
	}

	box_counters_destroy(c);
	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
	lwc_string_unref(s);

	if (out == NULL)
		out = strdup("");

	return out;
}

/**
 * Select `.x` from \a sheet_text, run box_counters_apply() on the result and
 * return what counter `s` then reads as.
 *
 * This is the step between "the sheet parsed" and "the pseudo element had
 * text": counter-increment/counter-reset have to survive the cascade as
 * CSS_COUNTER_*_NAMED. Upstream libcss left them typed INHERIT, so every
 * counter on the device read 0 while the content items themselves were fine.
 */
static int applied_value(const char *sheet_text)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	const css_computed_style *style;
	const css_computed_counter *dummy;
	struct box_counters *c;
	lwc_string *s = intern("s");
	char *got;
	int value;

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

	css_stylesheet_create(&params, &sheet);
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	css_stylesheet_data_done(sheet);
	css_select_ctx_create(&ctx);
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return -1000;

	style = res->styles[CSS_PSEUDO_ELEMENT_NONE];

	/* A named counter list must not come back typed INHERIT. */
	if (css_computed_counter_reset(style, &dummy) != CSS_COUNTER_RESET_NAMED &&
	    css_computed_counter_increment(style, &dummy) !=
			CSS_COUNTER_INCREMENT_NAMED)
		return -2000;

	c = box_counters_create();
	box_counters_apply(c, style, 1);
	got = counter_of(c, s);
	value = (got == NULL) ? -3000 : atoi(got);
	free(got);

	box_counters_destroy(c);
	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
	lwc_string_unref(s);

	return value;
}

static void test_apply(void)
{
	printf("-- counter-reset / counter-increment through select --\n");
	check_int("counter-reset: s 3",
		applied_value(".x { counter-reset: s 3; }"), 3);
	check_int("counter-increment: s 2",
		applied_value(".x { counter-increment: s 2; }"), 2);
	check_int("reset runs before increment",
		applied_value(".x { counter-reset: s 3; counter-increment: s 2; }"),
		5);
	check_int("bare counter-increment defaults to 1",
		applied_value(".x { counter-increment: s; }"), 1);
	check_int("bare counter-reset defaults to 0",
		applied_value(".x { counter-reset: s 9; counter-reset: s; }"), 0);
}


static void content_case(const char *what, const char *sheet, const char *want)
{
	char *got = generated_text(sheet);

	check_str(what, got, want);
	free(got);
}

static void test_content(void)
{
	printf("-- content: counter() --\n");
	content_case("bare counter()",
		".x::before { content: counter(s); }", "1");
	content_case("decimal-leading-zero (the fgraph case)",
		".x::before { content: counter(s, decimal-leading-zero); }",
		"01");
	content_case("upper-roman",
		".x::before { content: counter(s, upper-roman); }", "I");
	content_case("counters() with a separator",
		".x::before { content: counters(s, \".\"); }", "7.1");
	content_case("counters() with a style",
		".x::before { content: counters(s, \"-\", "
			"decimal-leading-zero); }", "07-01");
	content_case("mixed with literals",
		".x::before { content: \"[\" counter(s) \"]\"; }", "[1]");
	content_case("unknown counter name reads 0",
		".x::before { content: counter(nope); }", "0");

	/* The style argument travels as an enum through the bytecode; a
	 * one-off renumbering there shows up here as the wrong style. */
	content_case("style argument is not off by one",
		".x::before { content: counter(s, lower-alpha); }", "a");
}


int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	test_formatter();
	test_scope();
	test_apply();
	test_content();

	printf("\n%s (%d failure%s)\n", failures == 0 ? "PASS" : "FAIL",
			failures, failures == 1 ? "" : "s");

	return failures == 0 ? 0 : 1;
}
