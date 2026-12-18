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


static int fails;

static const char *unitname(css_unit u)
{
	switch (u) {
	case CSS_UNIT_PX:	return "px";
	case CSS_UNIT_PCT:	return "%";
	case CSS_UNIT_EM:	return "em";
	case CSS_UNIT_CALC:	return "calc";
	default:		break;
	}
	return "?";
}

/* Compute the background longhands for `.x{<decl>}` and compare them against
 * `want`, so the CSS3 `background` shorthand (comma layers, `/<bg-size>`,
 * edge offsets) can be checked without booting ColibriOS.
 *
 *   ./build-bgshtest.sh && ./bgshtest.exe
 *
 * Exists because redhat.com's language switcher lost its globe and caret:
 * `background:url(globe.svg) no-repeat center left 12px/21px 21px,url(...)`
 * hit three separate gaps at once and the whole declaration was dropped.
 */
static void chk_bg(const char *decl, const char *want)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	css_computed_style *st;
	char sheet_text[4096];
	char got[1024];
	lwc_string *url = NULL;
	css_fixed a = 0, b = 0;
	css_unit ua = 0, ub = 0;
	css_color col = 0;
	const css_computed_bg_layer *bgl = NULL;
	uint8_t t;
	int n = 0;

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

	t = css_computed_background_image(st, &url);
	n += snprintf(got + n, sizeof(got) - n, "img=%s",
		(t == CSS_BACKGROUND_IMAGE_IMAGE && url != NULL) ?
			lwc_string_data(url) : "none");

	n += snprintf(got + n, sizeof(got) - n, " rep=%d",
		css_computed_background_repeat(st));

	css_computed_background_position(st, &a, &ua, &b, &ub);
	n += snprintf(got + n, sizeof(got) - n, " pos=%d%s,%d%s",
		FIXTOINT(a), unitname(ua), FIXTOINT(b), unitname(ub));

	t = css_computed_background_size(st, &a, &ua, &b, &ub);
	if (t == CSS_BACKGROUND_SIZE_DIMS)
		n += snprintf(got + n, sizeof(got) - n, " sz=%d%s,%d%s",
			a < 0 ? -1 : FIXTOINT(a), unitname(ua),
			b < 0 ? -1 : FIXTOINT(b), unitname(ub));
	else
		n += snprintf(got + n, sizeof(got) - n, " sz=t%d", t);

	n += snprintf(got + n, sizeof(got) - n, " clip=%d",
		css_computed_background_clip(st));

	css_computed_background_color(st, &col);
	n += snprintf(got + n, sizeof(got) - n, " col=%08x", (unsigned) col);

	if (css_computed_background_layers(st, &bgl) ==
			CSS_BACKGROUND_LAYERS_SET) {
		const css_computed_bg_layer *l;

		for (l = bgl; l->set != 0; l++) {
			n += snprintf(got + n, sizeof(got) - n, " |L%x", l->set);
			if (l->set & CSS_BG_LAYER_IMAGE)
				n += snprintf(got + n, sizeof(got) - n,
					" img=%s", l->image != NULL ?
					lwc_string_data(l->image) : "none");
			if (l->set & CSS_BG_LAYER_REPEAT)
				n += snprintf(got + n, sizeof(got) - n,
					" rep=%d", l->repeat);
			if (l->set & CSS_BG_LAYER_POSITION)
				n += snprintf(got + n, sizeof(got) - n,
					" pos=%d%s,%d%s",
					FIXTOINT(l->position_a),
					unitname(l->position_unit_a),
					FIXTOINT(l->position_b),
					unitname(l->position_unit_b));
			if (l->set & CSS_BG_LAYER_SIZE) {
				if (l->size_type == CSS_BACKGROUND_SIZE_DIMS)
					n += snprintf(got + n,
						sizeof(got) - n, " sz=%d%s,%d%s",
						l->size_a < 0 ? -1 :
							FIXTOINT(l->size_a),
						unitname(l->size_unit_a),
						l->size_b < 0 ? -1 :
							FIXTOINT(l->size_b),
						unitname(l->size_unit_b));
				else
					n += snprintf(got + n,
						sizeof(got) - n, " sz=t%d",
						l->size_type);
			}
			if (l->set & CSS_BG_LAYER_CLIP)
				n += snprintf(got + n, sizeof(got) - n,
					" clip=%d", l->clip);
		}
	}

	if (want[0] != '\0' && strcmp(got, want) != 0) {
		fails++;
		printf("FAIL %s\n  got  %s\n  want %s\n", decl, got, want);
	} else {
		printf("ok   %s\n     %s\n", decl, got);
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

/* rep: 1=repeat-x 2=repeat-y 3=repeat 4=no-repeat (CSS_BACKGROUND_REPEAT_*).
 * clip: 1=border-box 2=padding-box 3=content-box. */
#define DEF_POS " pos=0%,0%"
#define DEF_SZ  " sz=t1"
#define DEF_CLIP " clip=1"

int main(int argc, char **argv)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	if (argc > 1) {
		chk_bg(argv[1], "");
		return 0;
	}

	/* CSS 2.1 forms: these must not have moved */
	chk_bg("background:none",
		"img=none rep=3" DEF_POS DEF_SZ DEF_CLIP " col=00000000");
	chk_bg("background:red",
		"img=none rep=3" DEF_POS DEF_SZ DEF_CLIP " col=ffff0000");
	chk_bg("background:url(a.png)",
		"img=a.png rep=3" DEF_POS DEF_SZ DEF_CLIP " col=00000000");
	chk_bg("background:url(a.png) no-repeat",
		"img=a.png rep=4" DEF_POS DEF_SZ DEF_CLIP " col=00000000");
	chk_bg("background:#151515 url(a.png) no-repeat left top",
		"img=a.png rep=4" DEF_POS DEF_SZ DEF_CLIP " col=ff151515");
	chk_bg("background:url(a.png) no-repeat 50% 50% fixed",
		"img=a.png rep=4 pos=50%,50%" DEF_SZ DEF_CLIP " col=00000000");
	chk_bg("background:url(a.png) no-repeat !important",
		"img=a.png rep=4" DEF_POS DEF_SZ DEF_CLIP " col=00000000");
	/* a component naming itself twice is still invalid */
	chk_bg("background:url(a.png) url(b.png)",
		"img=none rep=3" DEF_POS DEF_SZ DEF_CLIP " col=00000000");
	chk_bg("background:red inherit",
		"img=none rep=3" DEF_POS DEF_SZ DEF_CLIP " col=00000000");

	/* Backgrounds and Borders Level 3: `/ <bg-size>` */
	chk_bg("background:url(a.png) no-repeat center/contain",
		"img=a.png rep=4 pos=50%,50% sz=t3" DEF_CLIP " col=00000000");
	chk_bg("background:url(a.png) 0 0/100% auto no-repeat",
		"img=a.png rep=4 pos=0px,0px sz=100%,-1px" DEF_CLIP
		" col=00000000");

	/* ... the <box> keywords ... */
	chk_bg("background:url(a.png) no-repeat padding-box",
		"img=a.png rep=4" DEF_POS DEF_SZ " clip=2 col=00000000");
	chk_bg("background:url(a.png) no-repeat padding-box border-box",
		"img=a.png rep=4" DEF_POS DEF_SZ " clip=1 col=00000000");

	/* ... the three- and four-value edge offsets, in either order ... */
	chk_bg("background-position:center left 12px",
		"img=none rep=3 pos=12px,50%" DEF_SZ DEF_CLIP " col=00000000");
	chk_bg("background-position:left 12px top 20px",
		"img=none rep=3 pos=12px,20px" DEF_SZ DEF_CLIP " col=00000000");
	chk_bg("background-position:top 20px left 12px",
		"img=none rep=3 pos=12px,20px" DEF_SZ DEF_CLIP " col=00000000");
	chk_bg("background-position:left 12px left 20px",
		"img=none rep=3" DEF_POS DEF_SZ DEF_CLIP " col=00000000");

	/* ... and comma-separated layers, of which the first is painted */
	chk_bg("background:url(a.png),url(b.png)",
		"img=a.png rep=3" DEF_POS DEF_SZ DEF_CLIP " col=00000000"
		" |L3f img=b.png rep=3 pos=0%,0% sz=t1 clip=1");
	chk_bg("background:url(a.png) no-repeat,url(b.png) repeat-x #151515",
		"img=a.png rep=4" DEF_POS DEF_SZ DEF_CLIP " col=ff151515"
		" |L3f img=b.png rep=1 pos=0%,0% sz=t1 clip=1");
	chk_bg("background-image:url(a.png),url(b.png),url(c.png)",
		"img=a.png rep=3" DEF_POS DEF_SZ DEF_CLIP " col=00000000"
		" |L1 img=b.png |L1 img=c.png");
	chk_bg("background-image:url(a.png),url(b.png);background-image:url(c.png)",
		"img=c.png rep=3" DEF_POS DEF_SZ DEF_CLIP " col=00000000");
	chk_bg("background:url(a.png),url(b.png);background:url(c.png)",
		"img=c.png rep=3" DEF_POS DEF_SZ DEF_CLIP " col=00000000");
	chk_bg("background-image:url(a.png),url(b.png) !important",
		"img=a.png rep=3" DEF_POS DEF_SZ DEF_CLIP " col=00000000"
		" |L1 img=b.png");
	chk_bg("background:url(a.png),url(b.png) junk!",
		"img=none rep=3" DEF_POS DEF_SZ DEF_CLIP " col=00000000");

	/* !important walks the layer records in css__make_style_important();
	 * a miscount there silently corrupts every property after them, so
	 * this exercises one of each field width. */
	chk_bg("background:url(a.png) no-repeat center left 12px/21px 21px,"
		"url(b.png) repeat-x right 16px center fixed padding-box"
		" !important;color:red",
		"img=a.png rep=4 pos=12px,50% sz=21px,21px" DEF_CLIP
		" col=00000000"
		" |L3f img=b.png rep=1 pos=0calc,50% sz=t1 clip=2");
	/* the shorthand's own transparent wins: it is the !important one */
	chk_bg("background:url(a.png),url(b.png),url(c.png) !important;"
		"background-color:#151515",
		"img=a.png rep=3" DEF_POS DEF_SZ DEF_CLIP " col=00000000"
		" |L3f img=b.png rep=3 pos=0%,0% sz=t1 clip=1"
		" |L3f img=c.png rep=3 pos=0%,0% sz=t1 clip=1");

	/* The other longhands take a comma list too, one entry per layer, and
	 * each speaks only for its own field: `background-position` must not
	 * take the images `background-image` declared off the layers with it,
	 * whichever order the two are written in. */
	chk_bg("background-image:url(a.png),url(b.png);"
		"background-position:86% 90%,50%;"
		"background-repeat:no-repeat,no-repeat;"
		"background-size:118px,contain",
		"img=a.png rep=4 pos=86%,90% sz=118px,-1px" DEF_CLIP
		" col=00000000"
		" |Lf img=b.png rep=4 pos=50%,50% sz=t3");
	chk_bg("background-position:86% 90%,50%;"
		"background-image:url(a.png),url(b.png)",
		"img=a.png rep=3 pos=86%,90%" DEF_SZ DEF_CLIP " col=00000000"
		" |L3 img=b.png pos=50%,50%");
	/* a single-valued longhand leaves the layers alone, and they keep
	 * falling back to layer 0 -- which is the same value */
	chk_bg("background-image:url(a.png),url(b.png),url(c.png);"
		"background-position:10px 20px",
		"img=a.png rep=3 pos=10px,20px" DEF_SZ DEF_CLIP " col=00000000"
		" |L1 img=b.png |L1 img=c.png");
	/* the image list still fixes the layer count */
	chk_bg("background-position:1px 2px,3px 4px,5px 6px;"
		"background-image:url(a.png),url(b.png)",
		"img=a.png rep=3 pos=1px,2px" DEF_SZ DEF_CLIP " col=00000000"
		" |L3 img=b.png pos=3px,4px");

	/* the real-world case: the hero of discord.com, where the character
	 * meant to stand at the right of the phone was drawn centred over the
	 * monitor at `contain` size, because both lists were rejected */
	chk_bg("background-image:url(base.webp);background-position:50%;"
		"background-size:contain;"
		"background-image:url(boy.webp),url(scene.webp);"
		"background-position:86% 90%,50%;"
		"background-size:118px,contain",
		"img=boy.webp rep=3 pos=86%,90% sz=118px,-1px" DEF_CLIP
		" col=00000000"
		" |L7 img=scene.webp pos=50%,50% sz=t3");

	/* the real-world case: #lang-selection-footer on redhat.com */
	chk_bg("background:url(globe.svg) no-repeat center left 12px/21px 21px,"
		"url(caret.svg) no-repeat center right 16px",
		"img=globe.svg rep=4 pos=12px,50% sz=21px,21px" DEF_CLIP
		" col=00000000"
		" |L3f img=caret.svg rep=4 pos=0calc,50% sz=t1 clip=1");

	printf("\n%s (%d failure%s)\n", fails ? "FAILED" : "all OK",
		fails, fails == 1 ? "" : "s");
	return fails != 0;
}
