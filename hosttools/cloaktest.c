/* Host harness: does an attribute selector match an element that has no
 * attributes at all?
 *
 * discord.com paints every box transparent-black with scripting on. The only
 * declaration in its sheets that can produce that colour is Webflow's
 * pre-hydration cloak:
 *
 *   html[data-w-dynpage] [data-w-cloak]{color:#0000!important}
 *
 * An F4 probe in the guest showed the DOM carries NEITHER attribute --
 * querySelectorAll('[data-w-cloak]') finds 0 nodes and matches() answers
 * correctly -- yet the cascade applies the rule to <html>, <body>, and even a
 * freshly created <div> with no attributes. querySelectorAll goes through
 * libdom's selector engine; the cascade goes through libcss. So the two
 * disagree, and this reproduces the libcss side with nothing else in play:
 * every node_has_attribute* handler answers false, always.
 *
 * Tree: node 1 = <html> (root), node 2 = <div> child of it.
 *
 * Build & run:  ./build-cloaktest.sh && ./cloaktest.exe
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <libcss/libcss.h>
#include "stylesheet.h"

#define N_HTML ((void *) 1)
#define N_DIV  ((void *) 2)

static lwc_string *s_html, *s_div;

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

/* --- select handler: honest about a tree with no attributes -------------- */

static lwc_string *name_of(void *n)
{
	return n == N_HTML ? s_html : s_div;
}

static css_error node_name(void *pw, void *n, css_qname *qname)
{
	(void) pw;
	qname->ns = NULL;
	qname->name = lwc_string_ref(name_of(n));
	return CSS_OK;
}
static css_error node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	(void) pw; (void) n;
	*classes = NULL; *n_classes = 0; return CSS_OK;
}
static css_error node_id(void *pw, void *n, lwc_string **id)
{
	(void) pw; (void) n; *id = NULL; return CSS_OK;
}
static css_error named_ancestor_node(void *pw, void *n,
		const css_qname *qname, void **ancestor)
{
	bool m = false;
	(void) pw;
	*ancestor = NULL;
	/* <div>'s only ancestor is <html>; <html> has none. */
	if (n == N_DIV &&
	    lwc_string_caseless_isequal(qname->name, s_html, &m) ==
			lwc_error_ok && m)
		*ancestor = N_HTML;
	return CSS_OK;
}
static css_error named_parent_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	return named_ancestor_node(pw, n, qname, parent);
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
	(void) pw;
	*parent = (n == N_DIV) ? N_HTML : NULL;
	return CSS_OK;
}
static css_error sibling_node(void *pw, void *n, void **sibling)
{
	(void) pw; (void) n; *sibling = NULL; return CSS_OK;
}
static css_error node_has_name(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	(void) pw;
	return lwc_string_caseless_isequal(qname->name, name_of(n), match) ==
			lwc_error_ok ? CSS_OK : CSS_NOMEM;
}
static css_error node_has_class(void *pw, void *n,
		lwc_string *name, bool *match)
{
	(void) pw; (void) n; (void) name; *match = false; return CSS_OK;
}
static css_error node_has_id(void *pw, void *n, lwc_string *name, bool *match)
{
	(void) pw; (void) n; (void) name; *match = false; return CSS_OK;
}

/* The whole point: NOTHING here has any attribute. */
static int attr_calls;
static css_error node_has_attribute(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	(void) pw; (void) n; (void) qname;
	attr_calls++;
	*match = false; return CSS_OK;
}
static css_error node_has_attribute_equal(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	(void) pw; (void) n; (void) qname; (void) value;
	attr_calls++; *match = false; return CSS_OK;
}
static css_error node_has_attribute_dashmatch(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	(void) pw; (void) n; (void) qname; (void) value;
	attr_calls++; *match = false; return CSS_OK;
}
static css_error node_has_attribute_includes(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	(void) pw; (void) n; (void) qname; (void) value;
	attr_calls++; *match = false; return CSS_OK;
}
static css_error node_has_attribute_prefix(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	(void) pw; (void) n; (void) qname; (void) value;
	attr_calls++; *match = false; return CSS_OK;
}
static css_error node_has_attribute_suffix(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	(void) pw; (void) n; (void) qname; (void) value;
	attr_calls++; *match = false; return CSS_OK;
}
static css_error node_has_attribute_substring(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	(void) pw; (void) n; (void) qname; (void) value;
	attr_calls++; *match = false; return CSS_OK;
}
static css_error node_is_root(void *pw, void *n, bool *match)
{
	(void) pw; *match = (n == N_HTML); return CSS_OK;
}
static css_error node_count_siblings(void *pw, void *n,
		bool same_name, bool after, int32_t *count)
{
	(void) pw; (void) n; (void) same_name; (void) after;
	*count = 0; return CSS_OK;
}
static css_error node_is_empty(void *pw, void *n, bool *match)
{
	(void) pw; *match = (n == N_DIV); return CSS_OK;
}
#define STUB_FALSE(fn) \
static css_error fn(void *pw, void *n, bool *match) \
{ (void) pw; (void) n; *match = false; return CSS_OK; }
STUB_FALSE(node_is_link)
STUB_FALSE(node_is_visited)
STUB_FALSE(node_is_hover)
STUB_FALSE(node_is_active)
STUB_FALSE(node_is_focus)
STUB_FALSE(node_is_enabled)
STUB_FALSE(node_is_disabled)
STUB_FALSE(node_is_checked)
STUB_FALSE(node_is_target)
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
		/* Same value NetSurf's real handler uses, so an untouched
		 * colour is distinguishable from the cloak's #0000. */
		hint->data.color = 0xff000000;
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

/* --- the check ----------------------------------------------------------- */

static int fails;

static css_error select_one(css_select_ctx *ctx, void *node,
		const css_computed_style *parent, css_select_results **res)
{
	css_media media;
	css_unit_ctx unit_ctx;

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(600);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = media.width;
	unit_ctx.viewport_height = media.height;
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.font_size_default = INTTOFIX(16);

	(void) parent;
	return css_select_style(ctx, node, &unit_ctx, &media, NULL,
			&handler, NULL, res);
}

/* Apply `sheet_text` to <html> and to its <div> child, printing the colour
 * each ends up with. want_* are the correct answers. */
static void chk(const char *label, const char *sheet_text,
		uint32_t want_html, uint32_t want_div)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *rh = NULL, *rd = NULL;
	css_color ch = 0, cd = 0;
	int before = attr_calls;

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

	if (select_one(ctx, N_HTML, NULL, &rh) == CSS_OK)
		css_computed_color(rh->styles[CSS_PSEUDO_ELEMENT_NONE], &ch);

	/* The div's own result still says INHERIT for anything it did not
	 * declare, so it has to be composed against the parent exactly as
	 * NetSurf does -- reading css_computed_color() off the raw selection
	 * result returns the unset slot, which reads as #00000000 and looks
	 * exactly like the bug being hunted. */
	if (rh != NULL && select_one(ctx, N_DIV, NULL, &rd) == CSS_OK) {
		css_computed_style *composed = NULL;
		css_unit_ctx unit_ctx;

		memset(&unit_ctx, 0, sizeof(unit_ctx));
		unit_ctx.viewport_width = INTTOFIX(997);
		unit_ctx.viewport_height = INTTOFIX(600);
		unit_ctx.device_dpi = INTTOFIX(96);
		unit_ctx.font_size_default = INTTOFIX(16);

		if (css_computed_style_compose(
				rh->styles[CSS_PSEUDO_ELEMENT_NONE],
				rd->styles[CSS_PSEUDO_ELEMENT_NONE],
				&unit_ctx, &composed) == CSS_OK) {
			css_computed_color(composed, &cd);
			css_computed_style_destroy(composed);
		}
	}

	printf("%-46s html=#%08x div=#%08x  attr-calls=%d %s\n",
		label, (unsigned) ch, (unsigned) cd, attr_calls - before,
		(ch == want_html && cd == want_div) ? "" : "<-- FAIL");
	if (ch != want_html || cd != want_div)
		fails++;

	if (rh != NULL) css_select_results_destroy(rh);
	if (rd != NULL) css_select_results_destroy(rd);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

static char *readall(const char *p, size_t *len)
{
	FILE *f = fopen(p, "rb");
	long sz; char *b;
	if (!f) return NULL;
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1); sz = fread(b, 1, sz, f); b[sz] = 0; fclose(f);
	*len = sz;
	return b;
}

/* Select <html> against real sheets given on the command line, in the order
 * given, and report the colour it ends up with. The guest logs
 * `ROOTSTYLE <HTML> color=#00000000` once discord's sheets are in the
 * context, while an early document with only the UA sheet gives #ff000000 --
 * so the question is whether some author sheet is what stops libcss
 * defaulting the root's inherited properties. */
static void chk_files(int n, char **paths)
{
	css_stylesheet_params params;
	css_select_ctx *ctx;
	css_select_results *rh = NULL;
	css_color ch = 0;
	int i;

	css_select_ctx_create(&ctx);

	for (i = 0; i < n; i++) {
		css_stylesheet *sheet;
		size_t len = 0;
		char *src = readall(paths[i], &len);

		if (src == NULL) {
			printf("cannot read %s\n", paths[i]);
			continue;
		}

		memset(&params, 0, sizeof(params));
		params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
		params.level = CSS_LEVEL_DEFAULT;
		params.url = "http://test/";
		params.resolve = resolve_url;

		if (css_stylesheet_create(&params, &sheet) != CSS_OK) {
			free(src);
			continue;
		}
		css_stylesheet_append_data(sheet, (const uint8_t *) src, len);
		css_stylesheet_data_done(sheet);
		css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR,
				NULL);
		printf("  + %-40s %u bytes\n", paths[i], (unsigned) len);
		free(src);
	}

	if (select_one(ctx, N_HTML, NULL, &rh) == CSS_OK) {
		css_computed_color(rh->styles[CSS_PSEUDO_ELEMENT_NONE], &ch);
		css_select_results_destroy(rh);
	}

	printf("\n<html> color = #%08x   (#ff000000 = UA default, "
		"#00000000 = unset slot)\n", (unsigned) ch);

	css_select_ctx_destroy(ctx);
}

int main(int argc, char **argv)
{
	lwc_intern_string("html", 4, &s_html);
	lwc_intern_string("div", 3, &s_div);

	if (argc > 1) {
		chk_files(argc - 1, argv + 1);
		return 0;
	}

	printf("no element has any attribute; UA default colour is #ff000000\n\n");

	/* The real thing. Neither element has data-w-dynpage or
	 * data-w-cloak, so nothing may change colour. */
	chk("html[data-w-dynpage] [data-w-cloak]",
	    "html[data-w-dynpage] [data-w-cloak]{color:#0000!important}",
	    0xff000000, 0xff000000);

	/* Narrow it down: subject-only attribute selector, no combinator. */
	chk("[data-w-cloak] alone",
	    "[data-w-cloak]{color:#0000!important}",
	    0xff000000, 0xff000000);

	/* Same, but with a type selector in front of the attribute. */
	chk("div[data-w-cloak]",
	    "div[data-w-cloak]{color:#0000!important}",
	    0xff000000, 0xff000000);

	/* Bare attribute selector as the subject of a descendant combinator. */
	chk("html [data-w-cloak]",
	    "html [data-w-cloak]{color:#0000!important}",
	    0xff000000, 0xff000000);

	/* Attribute on the ancestor only. */
	chk("html[data-w-dynpage] div",
	    "html[data-w-dynpage] div{color:#0000!important}",
	    0xff000000, 0xff000000);

	/* Control: a plain descendant selector with no attributes must apply
	 * to the div (and only the div), proving the tree is wired up. */
	chk("html div  (control, div SHOULD go transparent)",
	    "html div{color:#0000!important}",
	    0xff000000, 0x00000000);

	printf("\n%d failure(s)\n", fails);
	return fails != 0;
}
