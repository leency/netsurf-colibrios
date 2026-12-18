/* Host harness (mask): does `.icon{font-size:14px;line-height:1}` reach the
 * FontAwesome <i> and its ::before generated content?
 *
 * board.kolibrios.org regression: with generated-content support the header
 * search bar grew ~13px.  In Chrome the icon line is 14px because prosilver's
 * `.icon, blockquote cite:before, .uncited:before { font-size:14px;
 * line-height:1 }` applies to the <i>, and the ::before inherits that.
 * Check whether libcss agrees after selection + pseudo composition.
 *
 * Build & run:
 *   ./build-icontest.sh && ./icontest.exe <sheet.css>...
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <libcss/libcss.h>

#define N_CHILD ((void *) 1)
#define N_PARENT ((void *) 2)

static lwc_string *s_child_name;
static lwc_string *s_parent_name;
static lwc_string **s_parent_classes;
static uint32_t n_parent_classes;
static lwc_string **s_child_classes;
static uint32_t n_child_classes;

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

static css_error node_name(void *pw, void *n, css_qname *qname)
{
	(void) pw;
	qname->ns = NULL;
	qname->name = lwc_string_ref(n == N_PARENT ?
			s_parent_name : s_child_name);
	return CSS_OK;
}
static css_error node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	lwc_string **set = (n == N_PARENT) ? s_parent_classes : s_child_classes;
	uint32_t count = (n == N_PARENT) ? n_parent_classes : n_child_classes;

	(void) pw;
	if (count == 0) {
		*classes = NULL;
		*n_classes = 0;
		return CSS_OK;
	}
	{
		lwc_string **c = malloc(count * sizeof(*c));
		uint32_t i;
		for (i = 0; i < count; i++)
			c[i] = lwc_string_ref(set[i]);
		*classes = c;
		*n_classes = count;
	}
	return CSS_OK;
}
static css_error node_id(void *pw, void *n, lwc_string **id)
{
	(void) pw; (void) n; *id = NULL; return CSS_OK;
}
static bool name_matches(void *n, const css_qname *qname)
{
	bool m = false;
	lwc_string_caseless_isequal(qname->name,
			n == N_PARENT ? s_parent_name : s_child_name, &m);
	return m;
}
static css_error named_ancestor_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	(void) pw;
	*parent = (n == N_CHILD && name_matches(N_PARENT, qname)) ?
			N_PARENT : NULL;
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
	*parent = (n == N_CHILD) ? N_PARENT : NULL;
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
	*match = name_matches(n, qname);
	return CSS_OK;
}
static css_error node_has_class(void *pw, void *n,
		lwc_string *name, bool *match)
{
	lwc_string **set = (n == N_PARENT) ? s_parent_classes : s_child_classes;
	uint32_t count = (n == N_PARENT) ? n_parent_classes : n_child_classes;
	uint32_t i;
	(void) pw;
	*match = false;
	for (i = 0; i < count; i++) {
		bool m = false;
		lwc_string_caseless_isequal(name, set[i], &m);
		if (m) {
			*match = true;
			break;
		}
	}
	return CSS_OK;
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
	(void) pw; *match = (n == N_PARENT); return CSS_OK;
}
static css_error node_count_siblings(void *pw, void *n,
		bool same_name, bool after, int32_t *count)
{
	(void) pw; (void) n; (void) same_name; (void) after;
	*count = 0; return CSS_OK;
}
static css_error node_is_empty(void *pw, void *n, bool *match)
{
	(void) pw; *match = (n == N_CHILD); return CSS_OK;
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

static char *readall(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	char *b;
	long sz;
	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1);
	*n = fread(b, 1, sz, f);
	b[*n] = 0;
	fclose(f);
	return b;
}

static void set_classes(const char *list, lwc_string ***out, uint32_t *n_out)
{
	lwc_string **store = calloc(8, sizeof(*store));
	char buf[160];
	char *p;
	uint32_t n = 0;

	snprintf(buf, sizeof(buf), "%s", list);
	for (p = strtok(buf, " "); p != NULL && n < 8; p = strtok(NULL, " ")) {
		lwc_intern_string(p, strlen(p), &store[n]);
		n++;
	}
	*out = store;
	*n_out = n;
}

static void show(const char *tag, const css_computed_style *s)
{
	lwc_string *url = NULL;
	uint8_t t = css_computed_mask_image(s, &url);
	lwc_string *burl = NULL;
	uint8_t bt = css_computed_background_image(s, &burl);

	printf("%-14s mask-image type=%u url=%s | background-image type=%u "
			"url=%s
", tag, t,
			url ? lwc_string_data(url) : "(null)",
			bt, burl ? lwc_string_data(burl) : "(null)");
}

int main(int argc, char **argv)
{
	css_stylesheet_params params;
	css_select_ctx *ctx;
	css_stylesheet *inline_sheet = NULL;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	int i;

	lwc_intern_string("i", 1, &s_child_name);
	lwc_intern_string("span", 4, &s_parent_name);
	set_classes("input-group-text", &s_parent_classes, &n_parent_classes);
	set_classes("icon fa-search fa-fw", &s_child_classes,
			&n_child_classes);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	css_select_ctx_create(&ctx);

	for (i = 1; i < argc; i++) {
		size_t n = 0;
		char *data = readall(argv[i], &n);
		css_stylesheet *sheet;

		if (data == NULL) {
			printf("cannot read %s\n", argv[i]);
			return 1;
		}
		if (css_stylesheet_create(&params, &sheet) != CSS_OK)
			return 1;
		css_stylesheet_append_data(sheet, (const uint8_t *) data, n);
		css_stylesheet_data_done(sheet);
		css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR,
				NULL);
	}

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

	/* Netflix keeps every --hcw--icon--mask-* on the elements style
	 * attribute, so the inline style has to be part of the test. */
	{
		size_t ilen = 0;
		char *idata = readall("maskvar.inline", &ilen);
		css_stylesheet_params ip = params;
		printf("inline: idata=%p len=%u\n", (void *) idata,
				(unsigned) ilen);
		ip.inline_style = true;
		if (idata != NULL &&
				css_stylesheet_create(&ip, &inline_sheet) == CSS_OK) {
			css_stylesheet_append_data(inline_sheet,
					(const uint8_t *) idata, ilen);
			printf("inline: done err=%d\n", (int)
					css_stylesheet_data_done(inline_sheet));
		}
	}

	if (css_select_style(ctx, N_CHILD, &unit_ctx, &media, inline_sheet,
			&handler, NULL, &res) != CSS_OK) {
		printf("SELECT FAILED\n");
		return 1;
	}

	show("i (element)", res->styles[CSS_PSEUDO_ELEMENT_NONE]);

	if (res->styles[CSS_PSEUDO_ELEMENT_BEFORE] == NULL) {
		printf("::before      no style selected\n");
	} else {
		css_computed_style *composed;

		show("::before raw", res->styles[CSS_PSEUDO_ELEMENT_BEFORE]);

		/* what nscss_get_style does: compose pseudo with element */
		css_error cerr = css_computed_style_compose(
				res->styles[CSS_PSEUDO_ELEMENT_NONE],
				res->styles[CSS_PSEUDO_ELEMENT_BEFORE],
				&unit_ctx, &composed);
		printf("compose err=%d
", (int) cerr);
		if (cerr == CSS_OK)
			show("::before comp", composed);
	}

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	return 0;
}
