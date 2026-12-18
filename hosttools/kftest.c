/* Host harness for CSS Animations: @keyframes parsing and the resting
 * keyframe select.c applies. See netsurf-all-3.11/libcss/src/select/select.c
 * (css__select_apply_animations) and src/parse/properties/animation.c.
 *
 *   ./build-kftest.sh && ./kftest.exe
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

/* Select for `<div class="x">` against a sheet and report the properties an
 * animation is expected to have moved. Nothing here animates -- what is
 * being checked is which keyframe the element comes to REST on, which is
 * the whole of what select.c does with @keyframes.
 *
 *   ./build-kftest.sh && ./kftest.exe
 */
static void chk(const char *sheet_text, const char *want)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	css_computed_style *st;
	const css_computed_animation_list *anim;
	char got[512];
	css_fixed a = 0, b = 0;
	css_unit ua = 0, ub = 0;
	css_color col = 0;
	int n = 0;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) {
		printf("FAIL (sheet create) %s\n", sheet_text);
		fails++;
		return;
	}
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
			&handler, NULL, &res) != CSS_OK) {
		printf("FAIL (select) %s\n", sheet_text);
		fails++;
		return;
	}
	st = res->styles[CSS_PSEUDO_ELEMENT_NONE];

	n += snprintf(got + n, sizeof(got) - n, "op=%d",
			FIXTOINT(FMUL(css_computed_opacity(st, &a) ==
				CSS_OPACITY_SET ? a : INTTOFIX(1),
				INTTOFIX(100))));

	css_computed_background_color(st, &col);
	n += snprintf(got + n, sizeof(got) - n, " bg=%08x", (unsigned) col);

	if (css_computed_width(st, &a, &ua) == CSS_WIDTH_SET)
		n += snprintf(got + n, sizeof(got) - n, " w=%d",
				FIXTOINT(a));
	else
		n += snprintf(got + n, sizeof(got) - n, " w=auto");

	(void) b; (void) ub;

	/* The animation list itself, so a cascade bug shows up as more than
	 * a missing keyframe. */
	anim = css_computed_animations(st);
	if (anim != NULL) {
		uint32_t i, cnt = css_computed_animation_count(anim);

		for (i = 0; i < cnt; i++) {
			lwc_string *nm =
				css_computed_animation_name_at(anim, i);

			n += snprintf(got + n, sizeof(got) - n,
				" [%s d%d f%d p%d i%d]",
				nm ? lwc_string_data(nm) : "none",
				css_computed_animation_direction_at(anim, i),
				css_computed_animation_fill_mode_at(anim, i),
				css_computed_animation_play_state_at(anim, i),
				FIXTOINT(
				  css_computed_animation_iteration_count_at(
					anim, i)));
		}
	}

	if (strcmp(got, want) != 0) {
		fails++;
		printf("FAIL %s\n  got  %s\n  want %s\n", sheet_text, got,
				want);
	} else {
		printf("ok   %s\n", got);
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

#define KF "@keyframes fadeIn{from{opacity:0;width:10px}" \
	   "to{opacity:1;width:90px}}"
#define KFH "@keyframes half{0%{opacity:0}50%{opacity:0.5}100%{opacity:1}}"

int main(void)
{
	lwc_intern_string("div", 3, &s_div);
	lwc_intern_string("x", 1, &s_x);

	/* The case the whole feature exists for: content that starts
	 * invisible and is faded in. Without the fill the element is left at
	 * its own opacity:0 and the page looks empty. */
	chk(KF ".x{opacity:0;animation:fadeIn 1s forwards}",
		"op=100 bg=00000000 w=90 [fadeIn d0 f1 p0 i1]");
	chk(KF ".x{opacity:0;animation:fadeIn 1s both}",
		"op=100 bg=00000000 w=90 [fadeIn d0 f3 p0 i1]");

	/* No fill: the animation's end value does not survive it, so the
	 * element goes back to what it cascaded. That is what a browser
	 * shows too. */
	chk(KF ".x{opacity:0;animation:fadeIn 1s}",
		"op=0 bg=00000000 w=auto [fadeIn d0 f0 p0 i1]");

	/* Reverse ends where it started: the `from` block. */
	chk(KF ".x{opacity:0.25;animation:fadeIn 1s reverse forwards}",
		"op=0 bg=00000000 w=10 [fadeIn d1 f1 p0 i1]");

	/* alternate over an even number of iterations ends back at `from`;
	 * over an odd number it ends at `to`. */
	chk(KF ".x{animation:fadeIn 1s alternate forwards 2}",
		"op=0 bg=00000000 w=10 [fadeIn d2 f1 p0 i2]");
	chk(KF ".x{animation:fadeIn 1s alternate forwards 3}",
		"op=100 bg=00000000 w=90 [fadeIn d2 f1 p0 i3]");

	/* Infinite never ends, so the element sits at the start. */
	chk(KF ".x{animation:fadeIn 1s infinite}",
		"op=0 bg=00000000 w=10 [fadeIn d0 f0 p0 i-1]");

	/* Paused has not advanced either, whatever the fill says. */
	chk(KF ".x{animation:fadeIn 1s forwards paused}",
		"op=0 bg=00000000 w=10 [fadeIn d0 f1 p1 i1]");

	/* An animation-name with no @keyframes to match applies nothing. */
	chk(KF ".x{opacity:0;animation:nosuch 1s forwards}",
		"op=0 bg=00000000 w=auto [nosuch d0 f1 p0 i1]");

	/* Animations beat every normal declaration, including an inline-rank
	 * one, and lose to !important. */
	chk(KF ".x{animation:fadeIn 1s forwards;opacity:0.5}",
		"op=100 bg=00000000 w=90 [fadeIn d0 f1 p0 i1]");
	chk(KF ".x{animation:fadeIn 1s forwards;opacity:0.5!important}",
		"op=50 bg=00000000 w=90 [fadeIn d0 f1 p0 i1]");

	/* !important INSIDE a keyframe is ignored, so it must not beat the
	 * important author rule. */
	chk("@keyframes k{to{opacity:1!important}}"
	    ".x{animation:k 1s forwards;opacity:0.5!important}",
		"op=50 bg=00000000 w=auto [k d0 f1 p0 i1]");

	/* A half-way stop is not the resting state; only 0%/100% are. */
	chk(KFH ".x{opacity:0;animation:half 1s forwards}",
		"op=100 bg=00000000 w=auto [half d0 f1 p0 i1]");

	/* Longhands cascade separately from the shorthand. */
	chk(KF ".x{opacity:0;animation-name:fadeIn;animation-fill-mode:forwards}",
		"op=100 bg=00000000 w=90 [fadeIn d0 f1 p0 i1]");
	chk(KF ".x{opacity:0;animation-name:fadeIn;"
		"animation-fill-mode:forwards;animation-direction:reverse}",
		"op=0 bg=00000000 w=10 [fadeIn d1 f1 p0 i1]");

	/* A later shorthand resets the longhands an earlier one set. */
	chk(KF ".x{opacity:0;animation:fadeIn 1s forwards;animation:fadeIn 1s}",
		"op=0 bg=00000000 w=auto [fadeIn d0 f0 p0 i1]");

	/* Two animations at once; the shorter longhand list repeats. */
	chk(KF "@keyframes grow{to{width:400px}}"
		".x{opacity:0;animation:fadeIn 1s,grow 1s;"
		"animation-fill-mode:forwards}",
		"op=100 bg=00000000 w=400 [fadeIn d0 f1 p0 i1]"
		" [grow d0 f1 p0 i1]");

	/* The prefixed spelling builds the same rule. */
	chk("@-webkit-keyframes fadeIn{to{opacity:1}}"
		".x{opacity:0;animation:fadeIn 1s forwards}",
		"op=100 bg=00000000 w=auto [fadeIn d0 f1 p0 i1]");

	/* @keyframes inside a matching @media, and inside one that does not
	 * match. */
	chk("@media (min-width:500px){" KF "}"
		".x{opacity:0;animation:fadeIn 1s forwards}",
		"op=100 bg=00000000 w=90 [fadeIn d0 f1 p0 i1]");
	chk("@media (min-width:5000px){" KF "}"
		".x{opacity:0;animation:fadeIn 1s forwards}",
		"op=0 bg=00000000 w=auto [fadeIn d0 f1 p0 i1]");

	/* A later @keyframes of the same name replaces the earlier one. */
	chk("@keyframes k{to{width:11px}}@keyframes k{to{width:22px}}"
		".x{animation:k 1s forwards}",
		"op=100 bg=00000000 w=22 [k d0 f1 p0 i1]");

	/* Two blocks naming the same offset: the later wins what they share
	 * and both contribute what they do not. */
	chk("@keyframes k{to{width:11px;opacity:0}to{width:22px}}"
		".x{animation:k 1s forwards}",
		"op=0 bg=00000000 w=22 [k d0 f1 p0 i1]");

	/* `0%, 100%` in one block applies at both ends. */
	chk("@keyframes k{0%,100%{width:33px}}"
		".x{animation:k 1s forwards}",
		"op=100 bg=00000000 w=33 [k d0 f1 p0 i1]");

	/* The animation longhands are ignored inside a keyframe block. */
	chk("@keyframes k{to{width:44px;animation-name:other}}"
		".x{animation:k 1s forwards}",
		"op=100 bg=00000000 w=44 [k d0 f1 p0 i1]");

	/* A shorthand naming a timing function still finds its name. */
	chk(KF ".x{opacity:0;animation:2s cubic-bezier(.4,0,.2,1) .5s forwards fadeIn}",
		"op=100 bg=00000000 w=90 [fadeIn d0 f1 p0 i1]");
	chk(KF ".x{opacity:0;animation:fadeIn 2s ease-in-out 0s 1 normal forwards running}",
		"op=100 bg=00000000 w=90 [fadeIn d0 f1 p0 i1]");

	/* `steps()` too, and the name last. */
	chk(KF ".x{opacity:0;animation:1s steps(4, end) forwards fadeIn}",
		"op=100 bg=00000000 w=90 [fadeIn d0 f1 p0 i1]");

	/* An element with no animation carries no list at all. */
	chk(KF ".x{opacity:0}", "op=0 bg=00000000 w=auto");

	/* `animation: none` turns one off. */
	chk(KF ".x{opacity:0;animation:fadeIn 1s forwards;animation:none}",
		"op=0 bg=00000000 w=auto");

	printf("\n%s (%d failure%s)\n", fails ? "FAILED" : "all OK",
		fails, fails == 1 ? "" : "s");
	return fails != 0;
}
