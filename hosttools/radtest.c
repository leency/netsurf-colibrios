/* Host harness for border-radius in libcss.
 *
 * Selects a style for <div class="x"> from a one-rule sheet and prints the
 * four corners as "h,v" pairs, so the shorthand's expansion rules and the
 * `/` form can be checked without booting ColibriOS.
 *
 *   ./build-radtest.sh && ./radtest.exe
 *
 * Exists because netflix.com draws the divider under its hero with
 * `border-radius: 50% 50% 0 0 / 100% 100% 0 0`, and libcss had no notion of
 * the property at all -- the element painted as a full rectangle.
 */
#include "cssselect_harness.h"

static int fails;

struct corner {
	int h;			/* radius along the box's horizontal axis */
	int v;
	css_unit hu, vu;
	int set;
};

/* libcss folds only ex and calc at compute time (compute_absolute_length);
 * em/rem/% are handed to the client with their unit, exactly as for width and
 * border-spacing. Print the unit so the tests pin that down. */
static const char *unit_suffix(css_unit u)
{
	switch (u) {
	case CSS_UNIT_PX:  return "";
	case CSS_UNIT_PCT: return "%";
	case CSS_UNIT_EM:  return "em";
	case CSS_UNIT_REM: return "rem";
	case CSS_UNIT_EX:  return "ex";
	default:           return "?";
	}
}

/* Read the four corners of the style selected from `sheet`. Order matches the
 * shorthand: top-left, top-right, bottom-right, bottom-left. */
static int select_radii(const char *sheet_txt, struct corner out[4])
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res = NULL;
	css_media media;
	css_unit_ctx unit_ctx;
	const css_computed_style *st;
	size_t len = strlen(sheet_txt);
	int i;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_21;
	params.charset = "UTF-8";
	params.url = "file:///t.css";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return -1;
	if (css_stylesheet_append_data(sheet, (const uint8_t *) sheet_txt,
			len) == CSS_INVALID)
		return -2;
	if (css_stylesheet_data_done(sheet) != CSS_OK)
		return -3;
	if (css_select_ctx_create(&ctx) != CSS_OK)
		return -4;
	if (css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR,
			NULL) != CSS_OK)
		return -5;

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(800);
	media.height = INTTOFIX(600);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(800);
	unit_ctx.viewport_height = INTTOFIX(600);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.root_style = NULL;

	if (css_select_style(ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK)
		return -6;

	st = res->styles[CSS_PSEUDO_ELEMENT_NONE];

	for (i = 0; i < 4; i++) {
		css_fixed h = 0, v = 0;
		css_unit hu = CSS_UNIT_PX, vu = CSS_UNIT_PX;
		uint8_t type;

		switch (i) {
		case 0:
			type = css_computed_border_top_left_radius(st,
					&h, &hu, &v, &vu);
			break;
		case 1:
			type = css_computed_border_top_right_radius(st,
					&h, &hu, &v, &vu);
			break;
		case 2:
			type = css_computed_border_bottom_right_radius(st,
					&h, &hu, &v, &vu);
			break;
		default:
			type = css_computed_border_bottom_left_radius(st,
					&h, &hu, &v, &vu);
			break;
		}

		out[i].set = (type == CSS_BORDER_TOP_LEFT_RADIUS_SET);
		out[i].h = FIXTOINT(h);
		out[i].v = FIXTOINT(v);
		out[i].hu = hu;
		out[i].vu = vu;
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
	return 0;
}

/* Format the four corners as "h[%],v[%] ..." */
static void fmt(const struct corner c[4], char *buf, size_t n)
{
	size_t used = 0;
	int i;

	for (i = 0; i < 4; i++) {
		int w = snprintf(buf + used, n - used, "%s%d%s,%d%s",
				i ? " " : "",
				c[i].h, unit_suffix(c[i].hu),
				c[i].v, unit_suffix(c[i].vu));
		if (w < 0 || (size_t) w >= n - used)
			return;
		used += w;
	}
}

static void chk(const char *what, const char *decl, const char *want)
{
	struct corner c[4];
	char sheet[512];
	char got[128] = "";

	snprintf(sheet, sizeof(sheet), ".x{%s}", decl);

	if (select_radii(sheet, c) != 0) {
		printf("%-46s ERROR selecting\n", what);
		fails++;
		return;
	}

	fmt(c, got, sizeof(got));
	printf("%-46s %-32s (want %s)%s\n", what, got, want,
			strcmp(got, want) == 0 ? "" : "   <-- FAIL");
	if (strcmp(got, want) != 0)
		fails++;
}

int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	printf("--- corners are top-left top-right bottom-right bottom-left,"
		" each \"h,v\" ---\n");

	printf("\n--- initial ---\n");
	chk("no declaration", "color:red", "0,0 0,0 0,0 0,0");

	printf("\n--- shorthand, 1-4 values ---\n");
	chk("border-radius:8px", "border-radius:8px",
			"8,8 8,8 8,8 8,8");
	chk("border-radius:1px 2px", "border-radius:1px 2px",
			"1,1 2,2 1,1 2,2");
	chk("border-radius:1px 2px 3px", "border-radius:1px 2px 3px",
			"1,1 2,2 3,3 2,2");
	chk("border-radius:1px 2px 3px 4px", "border-radius:1px 2px 3px 4px",
			"1,1 2,2 3,3 4,4");

	printf("\n--- the slash form ---\n");
	chk("border-radius:10px/20px", "border-radius:10px/20px",
			"10,20 10,20 10,20 10,20");
	chk("border-radius:1px 2px / 3px 4px",
			"border-radius:1px 2px / 3px 4px",
			"1,3 2,4 1,3 2,4");
	/* netflix.com's hero divider: an arc, not a rectangle. */
	chk("border-radius:50% 50% 0 0 / 100% 100% 0 0",
			"border-radius:50% 50% 0 0 / 100% 100% 0 0",
			"50%,100% 50%,100% 0,0 0,0");

	printf("\n--- longhands ---\n");
	chk("border-top-left-radius:5px", "border-top-left-radius:5px",
			"5,5 0,0 0,0 0,0");
	chk("border-top-left-radius:5px 9px",
			"border-top-left-radius:5px 9px",
			"5,9 0,0 0,0 0,0");
	chk("border-bottom-right-radius:50%",
			"border-bottom-right-radius:50%",
			"0,0 0,0 50%,50% 0,0");
	chk("longhand after shorthand wins",
			"border-radius:4px;border-top-left-radius:9px",
			"9,9 4,4 4,4 4,4");

	printf("\n--- units: handed to the client, as for width ---\n");
	chk("em", "font-size:20px;border-radius:2em",
			"2em,2em 2em,2em 2em,2em 2em,2em");
	chk("rem", "border-radius:1rem",
			"1rem,1rem 1rem,1rem 1rem,1rem 1rem,1rem");
	/* ex IS folded at compute time -- into the element's ex size, which
	 * libcss expresses in em (0.5em by default), not into px. */
	chk("ex folds to em", "border-radius:2ex",
			"1em,1em 1em,1em 1em,1em 1em,1em");

	printf("\n--- invalid input drops the whole declaration ---\n");
	/* One bad component invalidates the declaration; the good components
	 * do not apply on their own. */
	chk("negative", "border-radius:-5px", "0,0 0,0 0,0 0,0");
	chk("negative in list", "border-radius:1px -5px", "0,0 0,0 0,0 0,0");
	chk("angle unit", "border-radius:5deg", "0,0 0,0 0,0 0,0");
	chk("empty after slash", "border-radius:5px/", "0,0 0,0 0,0 0,0");
	chk("five values", "border-radius:1px 2px 3px 4px 5px",
			"0,0 0,0 0,0 0,0");
	chk("trailing junk", "border-radius:1px red", "0,0 0,0 0,0 0,0");
	/* ...but a later valid declaration in the same block still applies */
	chk("bad then good", "border-radius:1px red;border-radius:3px",
			"3,3 3,3 3,3 3,3");

	printf("\n--- !important still parses ---\n");
	chk("shorthand !important", "border-radius:7px !important",
			"7,7 7,7 7,7 7,7");
	chk("longhand !important", "border-top-left-radius:7px !important",
			"7,7 0,0 0,0 0,0");

	printf("\n%s (%d failure%s)\n", fails ? "FAILED" : "all passed",
			fails, fails == 1 ? "" : "s");
	return fails != 0;
}
