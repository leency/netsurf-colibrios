/*
 * Host harness for CSS Logical Properties 1 -- the select side.
 *
 * A flow-relative declaration has no computed value of its own; it lands on
 * a physical property chosen by the element's writing-mode and direction
 * (select/properties/logical.c). That mapping, and the cascade between the
 * logical and physical spellings of one side, is what this checks: it
 * selects a style for one fake element under a sheet and reads the PHYSICAL
 * properties back.
 *
 * Also covers fit-content(<length>) on the size properties (size.c), and the
 * `!important` bytecode skip for corner radii (parse/important.c), which was
 * missing and corrupted every declaration after a `border-radius ...
 * !important`.
 *
 * Build & run: ./build-logtest.sh && ./logtest.exe
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <libcss/libcss.h>
#include "stylesheet.h"

#include "selharness.h"

static int fails;

/* One selection's results, kept until the next probe so a parent style can
 * be handed to a child's selection. */
struct probe {
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
};

static void probe_free(struct probe *p)
{
	if (p->res != NULL)
		css_select_results_destroy(p->res);
	if (p->ctx != NULL)
		css_select_ctx_destroy(p->ctx);
	if (p->sheet != NULL)
		css_stylesheet_destroy(p->sheet);
	memset(p, 0, sizeof(*p));
}

static const css_computed_style *probe(struct probe *p, const char *sheet_text,
		const css_computed_style *parent, css_pseudo_element pe)
{
	css_stylesheet_params params;
	css_media media;
	css_unit_ctx unit_ctx;

	probe_free(p);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &p->sheet) != CSS_OK)
		return NULL;
	css_stylesheet_append_data(p->sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	if (css_stylesheet_data_done(p->sheet) != CSS_OK)
		return NULL;

	if (css_select_ctx_create(&p->ctx) != CSS_OK)
		return NULL;
	css_select_ctx_append_sheet(p->ctx, p->sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(768);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(997);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.root_style = NULL;

	g_parent_style = parent;

	if (css_select_style(p->ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &p->res) != CSS_OK)
		return NULL;

	return p->res->styles[pe];
}

/* ---- readers: a length in whole px, or a marker ------------------------- */

#define AUTO	-1
#define INHERIT	-2
#define UNSET	-3

static int len_of(uint8_t type, uint8_t set_type, uint8_t auto_type,
		css_fixed len, css_unit unit)
{
	if (type == set_type) {
		if (unit == CSS_UNIT_PCT)
			return 1000 + FIXTOINT(len);	/* 10% -> 1010 */
		return FIXTOINT(len);
	}
	if (type == auto_type)
		return AUTO;
	if (type == 0)
		return INHERIT;
	return UNSET;
}

#define SIDE_READER(name, getter, SET, AUTO_)				\
static int name(const css_computed_style *s)				\
{									\
	css_fixed len = 0;						\
	css_unit unit = CSS_UNIT_PX;					\
	uint8_t t = getter(s, &len, &unit);				\
	return len_of(t, SET, AUTO_, len, unit);			\
}

SIDE_READER(margin_top, css_computed_margin_top, CSS_MARGIN_SET, CSS_MARGIN_AUTO)
SIDE_READER(margin_right, css_computed_margin_right, CSS_MARGIN_SET, CSS_MARGIN_AUTO)
SIDE_READER(margin_bottom, css_computed_margin_bottom, CSS_MARGIN_SET, CSS_MARGIN_AUTO)
SIDE_READER(margin_left, css_computed_margin_left, CSS_MARGIN_SET, CSS_MARGIN_AUTO)
SIDE_READER(padding_left, css_computed_padding_left, CSS_PADDING_SET, 0xff)
SIDE_READER(padding_right, css_computed_padding_right, CSS_PADDING_SET, 0xff)
SIDE_READER(top, css_computed_top, CSS_TOP_SET, CSS_TOP_AUTO)
SIDE_READER(right, css_computed_right, CSS_RIGHT_SET, CSS_RIGHT_AUTO)
SIDE_READER(bottom, css_computed_bottom, CSS_BOTTOM_SET, CSS_BOTTOM_AUTO)
SIDE_READER(left, css_computed_left, CSS_LEFT_SET, CSS_LEFT_AUTO)
SIDE_READER(width, css_computed_width, CSS_WIDTH_SET, CSS_WIDTH_AUTO)
SIDE_READER(height, css_computed_height, CSS_HEIGHT_SET, CSS_HEIGHT_AUTO)
SIDE_READER(bw_top, css_computed_border_top_width, CSS_BORDER_WIDTH_WIDTH, 0xff)
SIDE_READER(bw_right, css_computed_border_right_width, CSS_BORDER_WIDTH_WIDTH, 0xff)
SIDE_READER(bw_bottom, css_computed_border_bottom_width, CSS_BORDER_WIDTH_WIDTH, 0xff)
SIDE_READER(bw_left, css_computed_border_left_width, CSS_BORDER_WIDTH_WIDTH, 0xff)

static int scroll_margin(const css_computed_style *s, int side)
{
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t t = css_computed_scroll_margin(s, side, &len, &unit);

	return len_of(t, CSS_SCROLL_MARGIN_SET, 0xff, len, unit);
}

static int scroll_padding(const css_computed_style *s, int side)
{
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t t = css_computed_scroll_padding(s, side, &len, &unit);

	return len_of(t, CSS_SCROLL_PADDING_SET, CSS_SCROLL_PADDING_AUTO, len,
			unit);
}

static int fit_content_arg(const css_computed_style *s,
		uint8_t (*getter)(const css_computed_style *, css_fixed *,
				css_unit *), uint8_t want_type)
{
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t t = getter(s, &len, &unit);

	if (t != want_type)
		return -100 - t;
	if (unit == CSS_UNIT_PCT)
		return 1000 + FIXTOINT(len);
	return FIXTOINT(len);
}

static int radius_h(const css_computed_style *s, int corner)
{
	css_fixed h = 0, v = 0;
	css_unit hu = CSS_UNIT_PX, vu = CSS_UNIT_PX;
	uint8_t t;

	switch (corner) {
	case 0: t = css_computed_border_top_left_radius(s, &h, &hu, &v, &vu); break;
	case 1: t = css_computed_border_top_right_radius(s, &h, &hu, &v, &vu); break;
	case 2: t = css_computed_border_bottom_right_radius(s, &h, &hu, &v, &vu); break;
	default: t = css_computed_border_bottom_left_radius(s, &h, &hu, &v, &vu); break;
	}
	(void) t;
	return FIXTOINT(h) * 100 + FIXTOINT(v);	/* 1px 2px -> 102 */
}

static uint32_t color_of(const css_computed_style *s, int side)
{
	css_color c = 0;

	switch (side) {
	case 0: css_computed_border_top_color(s, &c); break;
	case 1: css_computed_border_right_color(s, &c); break;
	case 2: css_computed_border_bottom_color(s, &c); break;
	default: css_computed_border_left_color(s, &c); break;
	}
	return c;
}

static uint8_t style_of(const css_computed_style *s, int side)
{
	switch (side) {
	case 0: return css_computed_border_top_style(s);
	case 1: return css_computed_border_right_style(s);
	case 2: return css_computed_border_bottom_style(s);
	default: return css_computed_border_left_style(s);
	}
}

/* ---- checks ------------------------------------------------------------- */

static void check(const char *label, int got, int want)
{
	printf("  %-52s %6d", label, got);
	if (got != want) {
		printf("   <-- FAIL (want %d)", want);
		fails++;
	}
	printf("\n");
}

static void checkx(const char *label, uint32_t got, uint32_t want)
{
	printf("  %-52s %08x", label, (unsigned) got);
	if (got != want) {
		printf("   <-- FAIL (want %08x)", (unsigned) want);
		fails++;
	}
	printf("\n");
}

#define RED	0xffff0000u
#define BLUE	0xff0000ffu

int main(void)
{
	struct probe p, pp;
	const css_computed_style *s, *par;

	memset(&p, 0, sizeof(p));
	memset(&pp, 0, sizeof(pp));

	elem("div");
	cls("x");

	printf("horizontal-tb, ltr:\n");
	s = probe(&p, ".x { margin-inline-start: 5px; margin-block-end: 7px }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("margin-inline-start -> left", margin_left(s), 5);
	check("margin-block-end -> bottom", margin_bottom(s), 7);
	check("top untouched", margin_top(s), 0);
	check("right untouched", margin_right(s), 0);

	printf("direction: rtl on the element, before and after:\n");
	s = probe(&p, ".x { direction: rtl; margin-inline-start: 5px }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("rtl first: -> right", margin_right(s), 5);
	check("rtl first: left untouched", margin_left(s), 0);
	s = probe(&p, ".x { margin-inline-start: 5px; direction: rtl }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("rtl after: -> right", margin_right(s), 5);
	s = probe(&p, ".x { margin-inline-start: 5px }"
			".x { direction: rtl }", NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("rtl in a later rule: -> right", margin_right(s), 5);

	printf("direction inherited from the parent:\n");
	par = probe(&pp, "div { direction: rtl; margin-left: 11px }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	s = probe(&p, ".x { position: relative; margin-inline-start: 5px;"
			" inset-inline-end: 2px }", par, CSS_PSEUDO_ELEMENT_NONE);
	check("inherited rtl: margin -> right", margin_right(s), 5);
	check("inherited rtl: inset-inline-end -> left", left(s), 2);
	/* Relative positioning is over-constrained by a left alone, so
	 * the computed right is -left (CSS 2.1 9.4.3; css_computed_right). */
	check("inherited rtl: right = -left", right(s), -2);
	s = probe(&p, ".x { direction: ltr; margin-inline-start: 5px }",
			par, CSS_PSEUDO_ELEMENT_NONE);
	check("own ltr overrides parent rtl", margin_left(s), 5);
	s = probe(&p, ".x { margin-inline-start: inherit }", par,
			CSS_PSEUDO_ELEMENT_NONE);
	check("`inherit` lands on the physical side", margin_right(s), INHERIT);
	check("...and not on the other one", margin_left(s), 0);

	printf("vertical writing modes:\n");
	s = probe(&p, ".x { writing-mode: vertical-rl; margin-block-start: 5px;"
			" margin-inline-start: 6px; inline-size: 100px;"
			" block-size: 50px }", NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("vertical-rl: block-start -> right", margin_right(s), 5);
	check("vertical-rl: inline-start -> top", margin_top(s), 6);
	check("vertical-rl: inline-size -> height", height(s), 100);
	check("vertical-rl: block-size -> width", width(s), 50);
	s = probe(&p, ".x { writing-mode: vertical-lr; direction: rtl;"
			" position: relative;"
			" inset-inline-start: 3px; border-block-end-style: dotted;"
			" border-block-start-width: 4px }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	check("vertical-lr rtl: inline-start -> bottom", bottom(s), 3);
	check("vertical-lr: block-end -> right (style)", style_of(s, 1),
			CSS_BORDER_STYLE_DOTTED);
	check("vertical-lr: block-start -> left (width)", bw_left(s), 4);

	printf("cascade between the two spellings:\n");
	s = probe(&p, ".x { margin-left: 1px; margin-inline-start: 2px }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("logical later wins", margin_left(s), 2);
	s = probe(&p, ".x { margin-inline-start: 2px; margin-left: 1px }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("physical later wins", margin_left(s), 1);
	s = probe(&p, ".x { margin-inline-start: 2px } div { margin-left: 9px }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("specificity beats order", margin_left(s), 2);
	s = probe(&p, "div { margin-inline-start: 2px } .x { margin-left: 9px }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("...both ways", margin_left(s), 9);
	cls("y");
	s = probe(&p, ".x { margin-inline-start: 2px !important }"
			".x.y { margin-left: 1px }", NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("!important logical beats more specific physical",
			margin_left(s), 2);
	s = probe(&p, ".x { margin-left: 2px !important }"
			".x.y { margin-inline-start: 1px }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	check("!important physical beats more specific logical",
			margin_left(s), 2);
	elem("div");
	cls("x");

	printf("shorthands:\n");
	s = probe(&p, ".x { position: relative;"
			" margin-block: 1px 2px; padding-inline: 3px;"
			" inset-inline: 4px auto; border-block: 2px solid red;"
			" border-inline-width: thin thick; border-block-color: blue }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("margin-block: top", margin_top(s), 1);
	check("margin-block: bottom", margin_bottom(s), 2);
	check("padding-inline: left", padding_left(s), 3);
	check("padding-inline: right", padding_right(s), 3);
	check("inset-inline: left", left(s), 4);
	check("inset-inline: right auto -> -left (relpos)", right(s), -4);
	check("border-block: top width", bw_top(s), 2);
	check("border-block: bottom width", bw_bottom(s), 2);
	check("border-block: bottom style", style_of(s, 2),
			CSS_BORDER_STYLE_SOLID);
	checkx("border-block-color later: top blue", color_of(s, 0), BLUE);
	checkx("border-block-color later: bottom blue", color_of(s, 2), BLUE);
	/* Keyword widths are made absolute after the cascade: thin = 1px,
	 * thick = 4px (css__compute_absolute_values). */
	check("border-inline-width: left thin (1px)", bw_left(s), 1);
	check("border-inline-width: right thick (4px)", bw_right(s), 4);
	s = probe(&p, ".x { margin-block: 1px 2px 3px; margin-left: 4px }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("three values invalid, block untouched", margin_top(s), 0);
	check("...but the rest of the block survives", margin_left(s), 4);
	s = probe(&p, ".x { border-inline-start: 3px dashed; direction: rtl }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("border-inline-start rtl -> right width", bw_right(s), 3);
	check("border-inline-start rtl -> right style", style_of(s, 1),
			CSS_BORDER_STYLE_DASHED);
	check("...left untouched", style_of(s, 3), CSS_BORDER_STYLE_NONE);

	printf("corner radii:\n");
	s = probe(&p, ".x { border-start-start-radius: 1px 2px;"
			" border-end-end-radius: 3px }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	check("ltr: start-start -> top-left", radius_h(s, 0), 102);
	check("ltr: end-end -> bottom-right", radius_h(s, 2), 303);
	check("ltr: top-right untouched", radius_h(s, 1), 0);
	s = probe(&p, ".x { direction: rtl; border-start-start-radius: 1px 2px;"
			" border-end-start-radius: 3px }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	check("rtl: start-start -> top-right", radius_h(s, 1), 102);
	check("rtl: end-start -> bottom-right", radius_h(s, 2), 303);
	s = probe(&p, ".x { writing-mode: vertical-rl;"
			" border-start-start-radius: 1px }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	check("vertical-rl: start-start -> top-right", radius_h(s, 1), 101);

	printf("var() and pseudo-elements:\n");
	s = probe(&p, ".x { --m: 8px; margin-inline-end: var(--m) }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	check("var() in a logical property", margin_right(s), 8);
	s = probe(&p, ".x { --m: 8px; margin-inline-end: var(--m);"
			" margin-right: 1px }", NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("var() logical still loses to a later physical",
			margin_right(s), 1);
	s = probe(&p, ".x::before { content: \"a\"; margin-inline-start: 5px }"
			".x { direction: rtl }", NULL, CSS_PSEUDO_ELEMENT_BEFORE);
	check("::before takes the element's direction", margin_right(s), 5);

	printf("fit-content(<length>):\n");
	s = probe(&p, ".x { width: fit-content(200px);"
			" inline-size: fit-content(10%) }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	check("inline-size later wins, 10%", fit_content_arg(s,
			css_computed_width, CSS_WIDTH_FIT_CONTENT_LEN), 1010);
	s = probe(&p, ".x { max-height: fit-content(30px); min-width: fit-content(4em) }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("max-height fit-content(30px)", fit_content_arg(s,
			css_computed_max_height, CSS_MAX_HEIGHT_FIT_CONTENT_LEN),
			30);
	check("min-width fit-content(4em) keeps its unit",
			fit_content_arg(s, css_computed_min_width,
				CSS_MIN_WIDTH_FIT_CONTENT_LEN), 4);
	s = probe(&p, ".x { width: fit-content(200px); width: min-content }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("keyword after the function", css_computed_width(s,
			&(css_fixed){0}, &(css_unit){0}), CSS_WIDTH_MIN_CONTENT);
	/* Every other function is a <length-percentage>: the size parser
	 * once rejected calc()/clamp() outright (tests/cqunits.html). */
	s = probe(&p, ".x { width: calc(100px - 20px); height: clamp(1px, 5px, 9px) }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("calc() width is a length", css_computed_width(s,
			&(css_fixed){0}, &(css_unit){0}), CSS_WIDTH_SET);
	check("clamp() height is a length", css_computed_height(s,
			&(css_fixed){0}, &(css_unit){0}), CSS_HEIGHT_SET);

	printf("scroll-margin / scroll-padding (rare block):\n");
	s = probe(&p, ".x { scroll-margin: 1px 2px 3px 4px; scroll-padding: 5px auto }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("scroll-margin top", scroll_margin(s, 0), 1);
	check("scroll-margin right", scroll_margin(s, 1), 2);
	check("scroll-margin bottom", scroll_margin(s, 2), 3);
	check("scroll-margin left", scroll_margin(s, 3), 4);
	check("scroll-padding top", scroll_padding(s, 0), 5);
	check("scroll-padding right auto", scroll_padding(s, 1), AUTO);
	check("scroll-padding bottom (2-value)", scroll_padding(s, 2), 5);
	check("scroll-padding left auto", scroll_padding(s, 3), AUTO);
	s = probe(&p, ".x { scroll-margin-inline: -6px; scroll-padding-block-end: 10%;"
			" direction: rtl }", NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("scroll-margin-inline negative -> left", scroll_margin(s, 3), -6);
	check("scroll-margin-inline negative -> right", scroll_margin(s, 1), -6);
	check("scroll-padding-block-end 10% -> bottom", scroll_padding(s, 2), 1010);
	check("scroll-margin top untouched (no block needed)",
			scroll_margin(s, 0), 0);
	s = probe(&p, ".x { scroll-margin-top: 5% }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	check("scroll-margin rejects percentages", scroll_margin(s, 0), 0);
	s = probe(&p, ".x { scroll-padding-left: -1px; scroll-padding-top: 7px }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("scroll-padding rejects negatives", scroll_padding(s, 3), AUTO);
	check("...the block survives", scroll_padding(s, 0), 7);
	s = probe(&p, ".x { scroll-margin-top: 3px !important; scroll-margin-top: 9px;"
			" scroll-padding-top: 2px !important; margin-left: 8px }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	check("scroll-margin !important", scroll_margin(s, 0), 3);
	check("scroll-padding !important", scroll_padding(s, 0), 2);
	check("declaration after them intact", margin_left(s), 8);
	par = probe(&pp, "div { scroll-margin-top: 12px; scroll-padding-top: 13px }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	s = probe(&p, ".x { scroll-margin-top: inherit; scroll-padding-top: inherit }",
			par, CSS_PSEUDO_ELEMENT_NONE);
	check("scroll-margin: inherit -> INHERIT until compose",
			scroll_margin(s, 0), INHERIT);
	check("scroll-padding: inherit -> INHERIT until compose",
			scroll_padding(s, 0), INHERIT);
	{
		css_unit_ctx uc;
		css_computed_style *composed = NULL;

		memset(&uc, 0, sizeof(uc));
		uc.viewport_width = INTTOFIX(997);
		uc.viewport_height = INTTOFIX(768);
		uc.font_size_default = INTTOFIX(16);
		uc.font_size_minimum = INTTOFIX(6);
		uc.device_dpi = INTTOFIX(96);
		if (css_computed_style_compose(par, s, &uc, &composed) == CSS_OK) {
			check("composed scroll-margin from parent",
					scroll_margin(composed, 0), 12);
			check("composed scroll-padding from parent",
					scroll_padding(composed, 0), 13);
			css_computed_style_destroy(composed);
		} else {
			check("compose failed", 1, 0);
		}
	}

	printf("CSS Masking 1 (mask-* lists, clip-path):\n");
	s = probe(&p, ".x { mask-image: linear-gradient(black, transparent),"
			" url(a.png); mask-mode: luminance;"
			" mask-repeat: no-repeat, repeat-x;"
			" mask-position: 10px 20px; mask-size: cover;"
			" mask-clip: content-box; mask-origin: padding-box;"
			" mask-composite: subtract }", NULL, CSS_PSEUDO_ELEMENT_NONE);
	{
		const css_computed_mask *m = css_computed_mask_get(s);
		lwc_string *legacy = NULL;

		check("mask present", m != NULL, 1);
		if (m != NULL) {
			check("two image layers", m->n_image, 2);
			check("layer 0 is a gradient", m->image[0].gradient != 0, 1);
			check("layer 1 is a url", m->image[1].type,
					CSS_BACKGROUND_IMAGE_IMAGE);
			check("mask-mode luminance", m->n_mode == 1 ?
					m->mode[0] : -1, CSS_MASK_MODE_LUMINANCE);
			check("mask-repeat list of two", m->n_repeat, 2);
			check("mask-repeat[1] repeat-x", m->n_repeat == 2 ?
					m->repeat[1] : -1,
					CSS_BACKGROUND_REPEAT_REPEAT_X);
			check("mask-position 10px", m->n_position == 1 ?
					FIXTOINT(m->position[0].a) : -1, 10);
			check("mask-position 20px", m->n_position == 1 ?
					FIXTOINT(m->position[0].b) : -1, 20);
			check("mask-size cover", m->n_size == 1 ?
					m->size[0].type : -1,
					CSS_BACKGROUND_SIZE_COVER);
			check("mask-clip content-box", m->n_clip == 1 ?
					m->clip[0] : -1, CSS_MASK_BOX_CONTENT);
			check("mask-origin padding-box", m->n_origin == 1 ?
					m->origin[0] : -1, CSS_MASK_BOX_PADDING);
			check("mask-composite subtract", m->n_composite == 1 ?
					m->composite[0] : -1,
					CSS_MASK_COMPOSITE_SUBTRACT);
		}
		check("legacy mask-image is the first url",
				css_computed_mask_image(s, &legacy),
				CSS_MASK_IMAGE_IMAGE);
	}
	s = probe(&p, ".x { mask: url(m.svg) center / 10px 20px no-repeat"
			" padding-box border-box exclude alpha,"
			" linear-gradient(red, blue) }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	{
		const css_computed_mask *m = css_computed_mask_get(s);

		check("shorthand: two layers", m != NULL ? m->n_image : -1, 2);
		if (m != NULL && m->n_image == 2) {
			check("shorthand: position center = 50%",
					m->position[0].ua == CSS_UNIT_PCT ?
					FIXTOINT(m->position[0].a) : -1, 50);
			check("shorthand: size 10px 20px", m->size[0].type ==
					CSS_BACKGROUND_SIZE_DIMS ?
					FIXTOINT(m->size[0].b) : -1, 20);
			check("shorthand: repeat no-repeat", m->repeat[0],
					CSS_BACKGROUND_REPEAT_NO_REPEAT);
			check("shorthand: origin padding-box", m->origin[0],
					CSS_MASK_BOX_PADDING);
			check("shorthand: clip border-box", m->clip[0],
					CSS_MASK_BOX_BORDER);
			check("shorthand: composite exclude", m->composite[0],
					CSS_MASK_COMPOSITE_EXCLUDE);
			check("shorthand: mode alpha", m->mode[0],
					CSS_MASK_MODE_ALPHA);
			check("shorthand: layer 1 repeat initial", m->repeat[1],
					CSS_BACKGROUND_REPEAT_REPEAT);
			check("shorthand: layer 1 composite initial",
					m->composite[1], CSS_MASK_COMPOSITE_ADD);
			check("shorthand: layer 1 mode initial", m->mode[1],
					CSS_MASK_MODE_MATCH_SOURCE);
		}
	}
	s = probe(&p, ".x { clip-path: inset(10px 20px round 5px) }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	{
		const css_computed_clip_path *cp = css_computed_clip_path_get(s);

		check("inset(): type", cp != NULL ? cp->type : -1,
				CSS_CLIP_PATH_INSET);
		if (cp != NULL && cp->type == CSS_CLIP_PATH_INSET) {
			check("inset(): 12 pairs", cp->n, 12);
			check("inset(): top 10", FIXTOINT(cp->v[0]), 10);
			check("inset(): right 20", FIXTOINT(cp->v[1]), 20);
			check("inset(): bottom 10", FIXTOINT(cp->v[2]), 10);
			check("inset(): left 20", FIXTOINT(cp->v[3]), 20);
			check("inset(): round tl h 5", FIXTOINT(cp->v[4]), 5);
			check("inset(): round bl v 5", FIXTOINT(cp->v[11]), 5);
		}
	}
	s = probe(&p, ".x { clip-path: circle(30% at 10px 20px) content-box }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	{
		const css_computed_clip_path *cp = css_computed_clip_path_get(s);

		check("circle(): type", cp != NULL ? cp->type : -1,
				CSS_CLIP_PATH_CIRCLE);
		if (cp != NULL && cp->type == CSS_CLIP_PATH_CIRCLE) {
			check("circle(): radius is a length", cp->radius_kind[0],
					CSS_CLIP_RADIUS_LENGTH);
			check("circle(): 30%", cp->u[0] == CSS_UNIT_PCT ?
					FIXTOINT(cp->v[0]) : -1, 30);
			check("circle(): at x 10", FIXTOINT(cp->v[1]), 10);
			check("circle(): at y 20", FIXTOINT(cp->v[2]), 20);
			check("circle(): content-box", cp->box,
					CSS_MASK_BOX_CONTENT);
		}
	}
	s = probe(&p, ".x { clip-path: polygon(evenodd, 0 0, 100% 0, 50% 100%) }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	{
		const css_computed_clip_path *cp = css_computed_clip_path_get(s);

		check("polygon(): type", cp != NULL ? cp->type : -1,
				CSS_CLIP_PATH_POLYGON);
		if (cp != NULL && cp->type == CSS_CLIP_PATH_POLYGON) {
			check("polygon(): evenodd", cp->fill_rule,
					CSS_CLIP_FILL_EVENODD);
			check("polygon(): 3 points = 6 values", cp->n, 6);
			check("polygon(): last y 100%", cp->u[5] == CSS_UNIT_PCT ?
					FIXTOINT(cp->v[5]) : -1, 100);
		}
	}
	s = probe(&p, ".x { clip-path: path(\"M0 0h10v10z\") }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	{
		const css_computed_clip_path *cp = css_computed_clip_path_get(s);

		check("path(): type", cp != NULL ? cp->type : -1,
				CSS_CLIP_PATH_PATH);
		check("path(): data kept", cp != NULL && cp->uri != NULL &&
				strcmp(lwc_string_data(cp->uri), "M0 0h10v10z") == 0,
				1);
	}
	s = probe(&p, ".x { clip-path: margin-box }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	{
		const css_computed_clip_path *cp = css_computed_clip_path_get(s);

		check("geometry box alone", cp != NULL ? cp->type : -1,
				CSS_CLIP_PATH_BOX);
		check("...margin-box", cp != NULL ? cp->box : -1,
				CSS_MASK_BOX_MARGIN);
	}
	s = probe(&p, ".x { clip-path: circle(); clip-path: none }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	check("clip-path: none reads as absent",
			css_computed_clip_path_get(s) == NULL, 1);

	printf("CSS Fonts 3/4:\n");
	s = probe(&p, ".x { font-variant: small-caps discretionary-ligatures"
			" lining-nums jis78 swash(flowing) historical-forms }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("font-variant: legacy small-caps", css_computed_font_variant(s),
			CSS_FONT_VARIANT_SMALL_CAPS);
	check("font-variant: ligatures", css_computed_font_variant_ligatures(s),
			CSS_FONT_VARIANT_LIGATURES_DISCRETIONARY);
	check("font-variant: numeric", css_computed_font_variant_numeric(s),
			CSS_FONT_VARIANT_NUMERIC_LINING);
	check("font-variant: east-asian", css_computed_font_variant_east_asian(s),
			CSS_FONT_VARIANT_EAST_ASIAN_JIS78);
	{
		const css_font_alternates *a =
				css_computed_font_variant_alternates(s);

		check("font-variant: alternates present", a != NULL, 1);
		if (a != NULL) {
			check("...historical-forms", a->historical_forms, 1);
			check("...one function", a->n, 1);
			check("...swash", a->n == 1 ? a->e[0].kind : -1,
					CSS_FONT_ALTERNATE_SWASH);
			check("...flowing", a->n == 1 && a->e[0].n == 1 &&
					strcmp(lwc_string_data(a->e[0].idents[0]),
						"flowing") == 0, 1);
		}
	}
	s = probe(&p, ".x { font-variant: small-caps; font-variant: normal }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("font-variant: normal resets", css_computed_font_variant(s),
			CSS_FONT_VARIANT_NORMAL);
	s = probe(&p, ".x { font-feature-settings: \"liga\" 0, \"smcp\";"
			" font-variation-settings: \"wght\" 400.5 }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	{
		const css_font_settings *f = css_computed_font_feature_settings(s);
		const css_font_settings *v = css_computed_font_variation_settings(s);

		check("feature-settings: two", f != NULL ? (int) f->n : -1, 2);
		check("feature-settings: liga off", f != NULL && f->n == 2 ?
				FIXTOINT(f->e[0].value) : -1, 0);
		check("feature-settings: smcp on by default",
				f != NULL && f->n == 2 ? FIXTOINT(f->e[1].value) : -1,
				1);
		check("feature-settings: tag packed", f != NULL && f->n == 2 &&
				f->e[0].tag == 0x6c696761u, 1);
		check("variation-settings: wght 400.5 (x10)",
				v != NULL && v->n == 1 ?
				FIXTOINT(FMUL(v->e[0].value, INTTOFIX(10))) : -1,
				4005);
	}
	s = probe(&p, ".x { font-size-adjust: cap-height 0.5;"
			" font-language-override: \"TRK\"; font-palette: --p }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	{
		uint8_t metric = 0;
		bool from_font = false;
		css_fixed value = 0;
		lwc_string *name = NULL;

		check("font-size-adjust: set", css_computed_font_size_adjust(s,
				&metric, &from_font, &value),
				CSS_FONT_SIZE_ADJUST_SET);
		check("font-size-adjust: cap-height", metric,
				CSS_FONT_SIZE_ADJUST_CAP_HEIGHT);
		check("font-size-adjust: 0.5 (x10)",
				FIXTOINT(FMUL(value, INTTOFIX(10))), 5);
		check("font-language-override: TRK",
				css_computed_font_language_override(s) != NULL &&
				strcmp(lwc_string_data(
					css_computed_font_language_override(s)),
					"TRK") == 0, 1);
		check("font-palette: named", css_computed_font_palette(s, &name),
				CSS_FONT_PALETTE_NAMED);
		check("font-palette: --p", name != NULL &&
				strcmp(lwc_string_data(name), "--p") == 0, 1);
	}
	par = probe(&pp, "div { font-variant-numeric: tabular-nums;"
			" font-variant-ligatures: none }", NULL,
			CSS_PSEUDO_ELEMENT_NONE);
	s = probe(&p, ".x { font-variant-ligatures: normal }", par,
			CSS_PSEUDO_ELEMENT_NONE);
	{
		css_unit_ctx uc;
		css_computed_style *composed = NULL;

		memset(&uc, 0, sizeof(uc));
		uc.viewport_width = INTTOFIX(997);
		uc.viewport_height = INTTOFIX(768);
		uc.font_size_default = INTTOFIX(16);
		uc.font_size_minimum = INTTOFIX(6);
		uc.device_dpi = INTTOFIX(96);
		if (css_computed_style_compose(par, s, &uc, &composed) == CSS_OK) {
			check("inherited font-variant-numeric",
					css_computed_font_variant_numeric(composed),
					CSS_FONT_VARIANT_NUMERIC_TABULAR);
			check("own font-variant-ligatures: normal wins",
					css_computed_font_variant_ligatures(composed),
					CSS_FONT_VARIANT_LIGATURES_NORMAL);
			css_computed_style_destroy(composed);
		} else {
			check("compose failed", 1, 0);
		}
	}

	printf("CSS UI / Text / Containment / Images (rare block):\n");
	{
		uint8_t start = 0, end = 0;
		lwc_string *strs[2];
		css_fixed lens[2];
		css_unit uns[2];
		css_color col = 0;
		css_fixed v[3], axis[3], ang = 0;
		css_unit un[3], u1 = 0;
		lwc_string **idents = NULL;
		const css_computed_counter *cnt = NULL;
		const css_computed_border_image *bi;
		const css_computed_transitions *tr;
		const css_computed_transform_item *items = NULL;
		const css_computed_animation_list *al;

		s = probe(&p, ".x { text-overflow: ellipsis }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		css_computed_text_overflow(s, &start, &end, strs, lens, uns);
		check("text-overflow: ellipsis at the end", end,
				CSS_TEXT_OVERFLOW_END_ELLIPSIS);
		check("text-overflow: clip at the start", start,
				CSS_TEXT_OVERFLOW_END_CLIP);
		s = probe(&p, ".x { text-overflow: 'ab' fade(10px) }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		css_computed_text_overflow(s, &start, &end, strs, lens, uns);
		check("text-overflow: string start", start,
				CSS_TEXT_OVERFLOW_END_STRING);
		check("text-overflow: the string", strs[0] != NULL &&
				lwc_string_length(strs[0]) == 2, 1);
		check("text-overflow: fade(10px) end", end,
				CSS_TEXT_OVERFLOW_END_FADE_LENGTH);
		check("text-overflow: fade length", FIXTOINT(lens[1]), 10);

		s = probe(&p, ".x { outline-offset: -3px }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		css_computed_outline_offset(s, &v[0], &un[0]);
		check("outline-offset -3px", FIXTOINT(v[0]), -3);
		s = probe(&p, ".x { outline-offset: 3 }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		css_computed_outline_offset(s, &v[0], &un[0]);
		check("outline-offset: a bare number is invalid", FIXTOINT(v[0]), 0);

		s = probe(&p, ".x { caret-color: rgb(1, 2, 3) }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("caret-color colour", css_computed_caret_color(s, &col),
				CSS_CARET_COLOR_COLOR);
		check("caret-color value (blue byte)", (int) (col & 0xff), 3);
		{
			/* Inheritance is the client's composition step, as
			 * the other rare-block checks below do it. */
			const css_computed_style *parent = s;
			css_computed_style *composed = NULL;
			css_unit_ctx uc;
			struct probe p2;

			memset(&uc, 0, sizeof(uc));
			uc.viewport_width = INTTOFIX(997);
			uc.viewport_height = INTTOFIX(768);
			uc.font_size_default = INTTOFIX(16);
			uc.font_size_minimum = INTTOFIX(6);
			uc.device_dpi = INTTOFIX(96);
			memset(&p2, 0, sizeof(p2));
			s = probe(&p2, ".x { color: red }", parent,
					CSS_PSEUDO_ELEMENT_NONE);
			if (css_computed_style_compose(parent, s, &uc,
					&composed) == CSS_OK) {
				check("caret-color inherits",
						css_computed_caret_color(composed,
							&col),
						CSS_CARET_COLOR_COLOR);
				css_computed_style_destroy(composed);
			} else {
				check("compose failed", 1, 0);
			}
			s = probe(&p2, ".x { caret-color: initial }", parent,
					CSS_PSEUDO_ELEMENT_NONE);
			if (css_computed_style_compose(parent, s, &uc,
					&composed) == CSS_OK) {
				check("caret-color: initial beats inheritance",
						css_computed_caret_color(composed,
							&col),
						CSS_CARET_COLOR_AUTO);
				css_computed_style_destroy(composed);
			} else {
				check("compose failed", 1, 0);
			}
			probe_free(&p2);
		}

		s = probe(&p, ".x { will-change: transform, opacity }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("will-change set", css_computed_will_change(s, &idents),
				CSS_WILL_CHANGE_SET);
		check("will-change two idents", idents != NULL && idents[0] != NULL &&
				idents[1] != NULL && idents[2] == NULL, 1);

		s = probe(&p, ".x { contain: strict }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("contain: strict", css_computed_contain(s),
				CSS_CONTAIN_SIZE | CSS_CONTAIN_LAYOUT |
				CSS_CONTAIN_STYLE | CSS_CONTAIN_PAINT);
		s = probe(&p, ".x { contain: size inline-size }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("contain: size + inline-size is invalid",
				css_computed_contain(s), CSS_CONTAIN_NONE);
		s = probe(&p, ".x { content-visibility: hidden }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("content-visibility: hidden",
				css_computed_content_visibility(s),
				CSS_CONTENT_VISIBILITY_HIDDEN);

		s = probe(&p, ".x { tab-size: 4 }", NULL, CSS_PSEUDO_ELEMENT_NONE);
		check("tab-size: 4 is a number", css_computed_tab_size(s, &v[0],
				&un[0]), CSS_TAB_SIZE_NUMBER);
		check("tab-size: 4", FIXTOINT(v[0]), 4);
		s = probe(&p, ".x { tab-size: 2em }", NULL, CSS_PSEUDO_ELEMENT_NONE);
		check("tab-size: 2em is a length", css_computed_tab_size(s, &v[0],
				&un[0]), CSS_TAB_SIZE_LENGTH);

		s = probe(&p, ".x { image-orientation: 90deg flip }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("image-orientation: 90deg flip",
				css_computed_image_orientation(s, &v[0], &un[0]),
				CSS_IMAGE_ORIENTATION_ANGLE_FLIP);
		check("image-orientation angle", FIXTOINT(v[0]), 90);

		s = probe(&p, ".x { font-style: oblique 15deg }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("font-style: oblique 15deg is oblique",
				css_computed_font_style(s), CSS_FONT_STYLE_OBLIQUE);
		check("font-style angle", FIXTOINT(css_computed_font_style_angle(s)),
				15);
		s = probe(&p, ".x { font-style: oblique 0.25turn }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("font-style angle in turns -> degrees",
				FIXTOINT(css_computed_font_style_angle(s)), 90);

		s = probe(&p, ".x { counter-set: item 5 other 2 }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("counter-set named", css_computed_counter_set(s, &cnt),
				CSS_COUNTER_SET_NAMED);
		check("counter-set first value", cnt != NULL ?
				FIXTOINT(cnt[0].value) : -1, 5);
		check("counter-set second name", cnt != NULL && cnt[1].name != NULL
				&& cnt[2].name == NULL, 1);

		s = probe(&p, ".x { border-image: url(a.png) 10 20% fill / 2 auto / 1px 2 round space }",
				NULL, CSS_PSEUDO_ELEMENT_NONE);
		bi = css_computed_border_image_get(s);
		check("border-image: source is a url", bi != NULL ?
				bi->source_type : -1, CSS_BORDER_IMAGE_SOURCE_URI);
		check("border-image: slice right is 20%", bi != NULL ?
				(bi->slice_pct >> 1) & 1 : -1, 1);
		check("border-image: slice fill", bi != NULL ? bi->fill : -1, 1);
		check("border-image: width right auto", bi != NULL ?
				bi->width_kind[1] : -1, CSS_BORDER_IMAGE_WIDTH_AUTO);
		check("border-image: outset right is a number 2", bi != NULL ?
				FIXTOINT(bi->outset[1]) : -1, 2);
		check("border-image: repeat round space", bi != NULL ?
				bi->repeat[0] * 10 + bi->repeat[1] : -1,
				CSS_BORDER_IMAGE_REPEAT_ROUND * 10 +
				CSS_BORDER_IMAGE_REPEAT_SPACE);
		s = probe(&p, ".x { border-image-slice: 30 }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		bi = css_computed_border_image_get(s);
		check("border-image-slice: 30 on all sides", bi != NULL ?
				FIXTOINT(bi->slice[3]) : -1, 30);

		s = probe(&p, ".x { transition: width 0.5s ease-in-out 1s, opacity 200ms }",
				NULL, CSS_PSEUDO_ELEMENT_NONE);
		tr = css_computed_transitions_get(s);
		check("transition: two properties", tr != NULL ? tr->n_property : -1,
				2);
		check("transition: ease-in-out", tr != NULL && tr->n_timing == 2 ?
				tr->timing[0].type : -1, CSS_TIMING_EASE_IN_OUT);
		check("transition: 1s delay", tr != NULL && tr->n_delay == 2 ?
				FIXTOINT(tr->delay_ms[0]) : -1, 1000);
		css_computed_transition_duration(s, &v[0]);
		check("transition: first duration, delay apart", FIXTOINT(v[0]), 500);
		s = probe(&p, ".x { transition-timing-function: steps(3, jump-both) }",
				NULL, CSS_PSEUDO_ELEMENT_NONE);
		tr = css_computed_transitions_get(s);
		check("steps(3, jump-both)", tr != NULL && tr->n_timing == 1 ?
				tr->timing[0].steps * 10 + tr->timing[0].step_position
				: -1, 30 + CSS_STEP_JUMP_BOTH);

		s = probe(&p, ".x { animation: 2s ease-in 3 spin; animation-delay: -1s }",
				NULL, CSS_PSEUDO_ELEMENT_NONE);
		al = css_computed_animations(s);
		check("animation: 2s duration", al != NULL ?
				FIXTOINT(css_computed_animation_duration_at(al, 0)) : -1,
				2000);
		check("animation: -1s delay", al != NULL ?
				FIXTOINT(css_computed_animation_delay_at(al, 0)) : -1,
				-1000);
		check("animation: ease-in", al != NULL ?
				css_computed_animation_timing_at(al, 0)->type : -1,
				CSS_TIMING_EASE_IN);

		s = probe(&p, ".x { translate: 30px 10px; rotate: 90deg; scale: 2; transform: translateX(5px) }",
				NULL, CSS_PSEUDO_ELEMENT_NONE);
		check("translate computed", css_computed_translate(s, v, un),
				CSS_TRANSLATE_SET);
		check("translate x", FIXTOINT(v[0]), 30);
		check("rotate computed", css_computed_rotate(s, axis, &ang, &u1),
				CSS_ROTATE_SET);
		check("rotate angle", FIXTOINT(ang), 90);
		check("scale computed", css_computed_scale(s, v), CSS_SCALE_SET);
		check("scale y follows x", FIXTOINT(v[1]), 2);
		check("composed onto transform", css_computed_transform(s, &items),
				CSS_TRANSFORM_SET);
		check("transform list: translate first", items != NULL ?
				items[0].type : -1, CSS_TRANSFORM_FN_TRANSLATE);
		check("transform list: then rotate", items != NULL ?
				items[1].type : -1, CSS_TRANSFORM_FN_ROTATE);
		check("transform list: then scale", items != NULL ?
				items[2].type : -1, CSS_TRANSFORM_FN_SCALE);
		check("transform list: the author's last", items != NULL ?
				items[3].type : -1, CSS_TRANSFORM_FN_TRANSLATE);
		check("transform list: end", items != NULL ? items[4].type : -1,
				CSS_TRANSFORM_FN_END);
		s = probe(&p, ".x { scale: 2 } .y { rotate: 45deg }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("only the matching rule's property", css_computed_rotate(s,
				axis, &ang, &u1), CSS_ROTATE_NONE);

		s = probe(&p, ".x { perspective: 600px; perspective-origin: left 20px }",
				NULL, CSS_PSEUDO_ELEMENT_NONE);
		check("perspective 600px", css_computed_perspective(s, &v[0], &un[0])
				== CSS_PERSPECTIVE_SET ? FIXTOINT(v[0]) : -1, 600);
		css_computed_perspective_origin(s, &v[0], &un[0], &v[1], &un[1]);
		check("perspective-origin left", FIXTOINT(v[0]), 0);
		check("perspective-origin 20px", FIXTOINT(v[1]), 20);

		s = probe(&p, ".x { cursor: url(a.png) 2 2, zoom-in }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("cursor with a hotspot then zoom-in",
				css_computed_cursor(s, &idents), CSS_CURSOR_ZOOM_IN);
		s = probe(&p, ".x { word-wrap: anywhere }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("word-wrap aliases overflow-wrap",
				css_computed_overflow_wrap(s), CSS_OVERFLOW_WRAP_ANYWHERE);
	}

	printf("Batch 3: repeat axes, display, flex-basis, logical, text-decor, scheme:\n");
	{
		uint8_t rx = 0, ry = 0, fill = 0, shape = 0, types[2];
		lwc_string *str = NULL;
		lwc_string **idents = NULL;
		css_color c1 = 0, c2 = 0;
		css_fixed len = 0;
		css_unit un = CSS_UNIT_PX;

		s = probe(&p, ".x { background-repeat: space round }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		css_background_repeat_axes(css_computed_background_repeat(s), &rx, &ry);
		check("background-repeat: space round, x", rx, CSS_BG_REPEAT_AXIS_SPACE);
		check("background-repeat: space round, y", ry, CSS_BG_REPEAT_AXIS_ROUND);
		s = probe(&p, ".x { background-repeat: repeat no-repeat }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("repeat no-repeat is repeat-x", css_computed_background_repeat(s),
				CSS_BACKGROUND_REPEAT_REPEAT_X);
		s = probe(&p, ".x { background-repeat: space }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		css_background_repeat_axes(css_computed_background_repeat(s), &rx, &ry);
		check("one value sets both axes", rx == CSS_BG_REPEAT_AXIS_SPACE &&
				ry == CSS_BG_REPEAT_AXIS_SPACE, 1);
		s = probe(&p, ".x { background: url(a.png) round no-repeat }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		css_background_repeat_axes(css_computed_background_repeat(s), &rx, &ry);
		check("shorthand carries the pair", rx == CSS_BG_REPEAT_AXIS_ROUND &&
				ry == CSS_BG_REPEAT_AXIS_NO_REPEAT, 1);

		s = probe(&p, ".x { display: inline flex }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("display: inline flex", css_computed_display(s, false),
				CSS_DISPLAY_INLINE_FLEX);
		s = probe(&p, ".x { display: flow-root block }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("display: flow-root block", css_computed_display(s, false),
				CSS_DISPLAY_FLOW_ROOT);
		s = probe(&p, ".x { display: block; display: run-in table }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("display: run-in table is refused", css_computed_display(s, false),
				CSS_DISPLAY_BLOCK);
		s = probe(&p, ".x { display: none }", NULL, CSS_PSEUDO_ELEMENT_NONE);
		check("display: none still parses", css_computed_display(s, false),
				CSS_DISPLAY_NONE);

		s = probe(&p, ".x { flex-basis: fit-content(10px) }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("flex-basis: fit-content(10px) type",
				css_computed_flex_basis(s, &len, &un),
				CSS_FLEX_BASIS_FIT_CONTENT_LEN);
		check("flex-basis: fit-content(10px) length", FIXTOINT(len), 10);
		s = probe(&p, ".x { flex: auto 1 0 }", NULL, CSS_PSEUDO_ELEMENT_NONE);
		check("flex: auto 1 0 -> basis auto", css_computed_flex_basis(s, &len, &un),
				CSS_FLEX_BASIS_AUTO);
		css_computed_flex_shrink(s, &len);
		check("flex: auto 1 0 -> shrink 0", FIXTOINT(len), 0);
		s = probe(&p, ".x { flex: 1 stretch }", NULL, CSS_PSEUDO_ELEMENT_NONE);
		check("flex: 1 stretch", css_computed_flex_basis(s, &len, &un),
				CSS_FLEX_BASIS_STRETCH);

		s = probe(&p, ".x { margin: logical 5px 10px 15px 20px }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("margin: logical -> top", margin_top(s), 5);
		check("margin: logical -> left (inline-start)", margin_left(s), 10);
		check("margin: logical -> bottom", margin_bottom(s), 15);
		check("margin: logical -> right (inline-end)", margin_right(s), 20);
		s = probe(&p, ".x { margin: logical 1px 2px }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("margin: logical two values, block", margin_bottom(s), 1);
		check("margin: logical two values, inline", margin_left(s), 2);
		s = probe(&p, ".x { margin: 3px; margin: logical }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("margin: logical alone is invalid", margin_top(s), 3);

		s = probe(&p, ".x { break-before: recto; break-inside: avoid-region }",
				NULL, CSS_PSEUDO_ELEMENT_NONE);
		check("break-before: recto", css_computed_break_before(s),
				CSS_BREAK_BEFORE_RECTO);
		check("break-inside: avoid-region", css_computed_break_inside(s),
				CSS_BREAK_INSIDE_AVOID_REGION);
		s = probe(&p, ".x { outline-style: auto }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("outline-style: auto", css_computed_outline_style(s),
				CSS_OUTLINE_STYLE_AUTO);
		s = probe(&p, ".x { white-space: break-spaces }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("white-space: break-spaces", css_computed_white_space(s),
				CSS_WHITE_SPACE_BREAK_SPACES);
		s = probe(&p, ".x { unicode-bidi: plaintext }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("unicode-bidi: plaintext", css_computed_unicode_bidi(s),
				CSS_UNICODE_BIDI_PLAINTEXT);

		s = probe(&p, ".x { touch-action: pan-y pinch-zoom }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("touch-action bits", css_computed_touch_action(s),
				CSS_TOUCH_ACTION_PAN_Y | CSS_TOUCH_ACTION_PINCH_ZOOM);
		s = probe(&p, ".x { touch-action: pan-x pan-left }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("touch-action: two of the x group is invalid",
				css_computed_touch_action(s), CSS_TOUCH_ACTION_AUTO);

		s = probe(&p, ".x { color-scheme: light purple only }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("color-scheme bits", css_computed_color_scheme(s, &idents),
				CSS_COLOR_SCHEME_LIGHT | CSS_COLOR_SCHEME_ONLY |
				CSS_COLOR_SCHEME_CUSTOM);
		check("color-scheme custom ident", idents != NULL && idents[0] != NULL &&
				idents[1] == NULL &&
				lwc_string_length(idents[0]) == 6, 1);
		s = probe(&p, ".x { color-scheme: only }", NULL, CSS_PSEUDO_ELEMENT_NONE);
		check("color-scheme: only alone is invalid",
				css_computed_color_scheme(s, &idents), CSS_COLOR_SCHEME_NORMAL);

		s = probe(&p, ".x { scrollbar-color: rgb(1, 2, 3) currentcolor }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("scrollbar-color set", css_computed_scrollbar_color(s, &c1, &c2, types),
				CSS_SCROLLBAR_COLOR_COLORS);
		check("scrollbar-color thumb blue byte", (int) (c1 & 0xff), 3);
		check("scrollbar-color track currentcolor", types[1],
				CSS_SCROLLBAR_COLOUR_CURRENT_COLOR);

		s = probe(&p, ".x { text-underline-position: left under }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("text-underline-position bits", css_computed_text_underline_position(s),
				CSS_TEXT_UNDERLINE_POSITION_UNDER | CSS_TEXT_UNDERLINE_POSITION_LEFT);
		s = probe(&p, ".x { text-emphasis: open dot rgb(4, 5, 6) }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		check("text-emphasis -> style keyword",
				css_computed_text_emphasis_style(s, &fill, &shape, &str),
				CSS_TEXT_EMPHASIS_STYLE_KEYWORD);
		check("text-emphasis -> open", fill, CSS_TEXT_EMPHASIS_OPEN);
		check("text-emphasis -> dot", shape, CSS_TEXT_EMPHASIS_SHAPE_DOT);
		check("text-emphasis -> colour", css_computed_text_emphasis_color(s, &c1),
				CSS_TEXT_EMPHASIS_COLOR_COLOR);
		check("text-emphasis -> colour blue byte", (int) (c1 & 0xff), 6);
		s = probe(&p, ".x { text-emphasis-style: filled }", NULL,
				CSS_PSEUDO_ELEMENT_NONE);
		css_computed_text_emphasis_style(s, &fill, &shape, &str);
		check("filled alone computes to circle", shape,
				CSS_TEXT_EMPHASIS_SHAPE_CIRCLE);
		s = probe(&p, ".x { text-emphasis-style: 'ab'; text-emphasis-position: under }",
				NULL, CSS_PSEUDO_ELEMENT_NONE);
		check("text-emphasis-style string",
				css_computed_text_emphasis_style(s, &fill, &shape, &str),
				CSS_TEXT_EMPHASIS_STYLE_STRING);
		check("the string", str != NULL && lwc_string_length(str) == 2, 1);
		check("text-emphasis-position: under", css_computed_text_emphasis_position(s),
				CSS_TEXT_EMPHASIS_POSITION_UNDER);
		{
			/* the string is a reference-counted pointer: composition
			 * (inheritance) must copy it, and an explicit `none` on
			 * the child must not take the parent's */
			const css_computed_style *parent = s;
			css_computed_style *composed = NULL;
			css_unit_ctx uc;
			struct probe p2;

			memset(&uc, 0, sizeof(uc));
			uc.viewport_width = INTTOFIX(997);
			uc.viewport_height = INTTOFIX(768);
			uc.font_size_default = INTTOFIX(16);
			uc.font_size_minimum = INTTOFIX(6);
			uc.device_dpi = INTTOFIX(96);
			memset(&p2, 0, sizeof(p2));
			s = probe(&p2, ".x { color: red }", parent,
					CSS_PSEUDO_ELEMENT_NONE);
			if (css_computed_style_compose(parent, s, &uc,
					&composed) == CSS_OK) {
				check("text-emphasis-style inherits the string",
						css_computed_text_emphasis_style(composed,
							&fill, &shape, &str) ==
						CSS_TEXT_EMPHASIS_STYLE_STRING &&
						str != NULL, 1);
				check("text-emphasis-position inherits",
						css_computed_text_emphasis_position(composed),
						CSS_TEXT_EMPHASIS_POSITION_UNDER);
				css_computed_style_destroy(composed);
			} else {
				check("compose failed", 1, 0);
			}
			s = probe(&p2, ".x { text-emphasis-style: none }", parent,
					CSS_PSEUDO_ELEMENT_NONE);
			if (css_computed_style_compose(parent, s, &uc,
					&composed) == CSS_OK) {
				check("text-emphasis-style: none beats inheritance",
						css_computed_text_emphasis_style(composed,
							&fill, &shape, &str),
						CSS_TEXT_EMPHASIS_STYLE_NONE);
				css_computed_style_destroy(composed);
			} else {
				check("compose failed", 1, 0);
			}
			probe_free(&p2);
		}
	}

	printf("!important bytecode skip:\n");
	s = probe(&p, ".x { border-top-left-radius: 4px 5px !important;"
			" margin-left: 6px; border-start-end-radius: 1px !important;"
			" margin-right: 7px }", NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("radius !important", radius_h(s, 0), 405);
	check("declaration after it intact", margin_left(s), 6);
	check("logical radius !important", radius_h(s, 1), 101);
	check("declaration after that intact", margin_right(s), 7);
	s = probe(&p, ".x { text-emphasis-style: 'ab' !important; margin-left: 6px;"
			" color-scheme: light dark purple !important; margin-right: 7px;"
			" scrollbar-color: red blue !important; margin-top: 8px }",
			NULL, CSS_PSEUDO_ELEMENT_NONE);
	check("after text-emphasis-style string !important", margin_left(s), 6);
	check("after color-scheme idents !important", margin_right(s), 7);
	check("after scrollbar-color !important", margin_top(s), 8);

	probe_free(&p);
	probe_free(&pp);

	printf("\n%s (%d failures)\n", fails ? "FAILED" : "ok", fails);

	return fails ? 1 : 0;
}
