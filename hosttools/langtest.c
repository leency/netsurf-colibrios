/* Host harness: does a real site's stylesheet actually reach a form control?
 *
 * Two-node DOM -- a wrapper <div class="..."> with one element child -- so
 * CHILD-combinator rules can be tested, which the single-node csstest.c
 * handler cannot do (its parent_node() always returns NULL).
 *
 * Exists because Gitea's sidebar code-search field would not grow to fill its
 * wrapper even though `.ui.input>input{flex:1 0 auto}` is in the sheet and
 * `flex:1 0 auto` parses correctly in isolation (csstest.c), and its <kbd>
 * hint sat in flow instead of being pinned by
 * `.global-shortcut-wrapper>kbd{position:absolute;right:6px}`.
 *
 * Build & run:
 *   ./build-flextest.sh && ./flextest.exe ../deploy/gitea_index.css
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <libcss/libcss.h>

/* libcss's customprop.c logs stale-blob diagnostics through the frontend's
 * nsk_log; on the host that is nobody, so swallow it. */
void nsk_log(const char *s)
{
	(void) s;
}

/* node 1 = the child element under test, node 2 = the wrapper div */
#define N_CHILD ((void *) 1)
#define N_PARENT ((void *) 2)

static lwc_string *s_child_name;		/* "input" or "kbd" */
static lwc_string *s_div;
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
	qname->name = lwc_string_ref(n == N_PARENT ? s_div : s_child_name);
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
			n == N_PARENT ? s_div : s_child_name, &m);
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

/* Render one <length|auto|percentage> computed value for printing. */
static const char *lenstr(uint8_t type, uint8_t auto_type, uint8_t set_type,
		css_fixed len, css_unit unit)
{
	static char buf[4][40];
	static int slot;
	char *b = buf[slot++ & 3];

	if (type == auto_type) {
		snprintf(b, 40, "auto");
	} else if (type == set_type) {
		snprintf(b, 40, "%g%s", FIXTOFLT(len),
				unit == CSS_UNIT_PX ? "px" :
				unit == CSS_UNIT_PCT ? "%" :
				unit == CSS_UNIT_EM ? "em" : "?");
	} else {
		snprintf(b, 40, "<%u>", type);
	}
	return b;
}

static void report(const char *what, const char *sheet_text, size_t sheet_len,
		const char *child, const char *parent_classes,
		const char *child_classes)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	css_fixed grow = 0, shrink = 0, blen = 0;
	css_unit bunit = CSS_UNIT_PX;
	uint8_t btype, pos, disp;
	int32_t gcs = 0, gce = 0, grs = 0, gre = 0;
	uint8_t tcs, tce, trs, tre;

	lwc_intern_string(child, strlen(child), &s_child_name);
	set_classes(parent_classes, &s_parent_classes, &n_parent_classes);
	set_classes(child_classes, &s_child_classes, &n_child_classes);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
			sheet_len);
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

	if (css_select_style(ctx, N_CHILD, &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) {
		printf("%-16s SELECT FAILED\n", what);
		return;
	}

	{
		const css_computed_style *s = res->styles[CSS_PSEUDO_ELEMENT_NONE];
		css_fixed h = 0, mnh = 0, mxh = 0, pt = 0, pb = 0;
		css_fixed mt = 0, mb = 0, lh = 0;
		css_unit hu = CSS_UNIT_PX, mnhu = CSS_UNIT_PX, mxhu = CSS_UNIT_PX;
		css_unit ptu = CSS_UNIT_PX, pbu = CSS_UNIT_PX;
		css_unit mtu = CSS_UNIT_PX, mbu = CSS_UNIT_PX, lhu = CSS_UNIT_PX;
		uint8_t th = css_computed_height(s, &h, &hu);
		uint8_t tmnh = css_computed_min_height(s, &mnh, &mnhu);
		uint8_t tmxh = css_computed_max_height(s, &mxh, &mxhu);
		uint8_t tpt = css_computed_padding_top(s, &pt, &ptu);
		uint8_t tpb = css_computed_padding_bottom(s, &pb, &pbu);
		uint8_t tmt = css_computed_margin_top(s, &mt, &mtu);
		uint8_t tmb = css_computed_margin_bottom(s, &mb, &mbu);
		uint8_t tlh = css_computed_line_height(s, &lh, &lhu);

		printf("%-22s height=%s min-h=%s max-h=%s\n", what,
			lenstr(th, CSS_HEIGHT_AUTO, CSS_HEIGHT_SET, h, hu),
			lenstr(tmnh, CSS_MIN_HEIGHT_SET + 99,
					CSS_MIN_HEIGHT_SET, mnh, mnhu),
			lenstr(tmxh, CSS_MAX_HEIGHT_NONE,
					CSS_MAX_HEIGHT_SET, mxh, mxhu));
		printf("%-22s pad t/b=%s/%s  margin t/b=%s/%s  line-height=%s\n", "",
			lenstr(tpt, 255, CSS_PADDING_SET, pt, ptu),
			lenstr(tpb, 255, CSS_PADDING_SET, pb, pbu),
			lenstr(tmt, CSS_MARGIN_AUTO, CSS_MARGIN_SET, mt, mtu),
			lenstr(tmb, CSS_MARGIN_AUTO, CSS_MARGIN_SET, mb, mbu),
			lenstr(tlh, CSS_LINE_HEIGHT_NORMAL,
					CSS_LINE_HEIGHT_DIMENSION, lh, lhu));
		printf("%-22s align-items=%d align-self=%d flex-wrap=%d "
				"box-sizing=%d\n", "",
			(int) css_computed_align_items(s),
			(int) css_computed_align_self(s),
			(int) css_computed_flex_wrap(s),
			(int) css_computed_box_sizing(s));
	}

	css_computed_flex_grow(res->styles[CSS_PSEUDO_ELEMENT_NONE], &grow);
	css_computed_flex_shrink(res->styles[CSS_PSEUDO_ELEMENT_NONE], &shrink);
	btype = css_computed_flex_basis(res->styles[CSS_PSEUDO_ELEMENT_NONE],
			&blen, &bunit);
	pos = css_computed_position(res->styles[CSS_PSEUDO_ELEMENT_NONE]);
	disp = css_computed_display_static(res->styles[CSS_PSEUDO_ELEMENT_NONE]);
	tcs = css_computed_grid_column_start(res->styles[CSS_PSEUDO_ELEMENT_NONE], &gcs);
	tce = css_computed_grid_column_end(res->styles[CSS_PSEUDO_ELEMENT_NONE], &gce);
	trs = css_computed_grid_row_start(res->styles[CSS_PSEUDO_ELEMENT_NONE], &grs);
	tre = css_computed_grid_row_end(res->styles[CSS_PSEUDO_ELEMENT_NONE], &gre);

	printf("%-16s grow=%d shrink=%d basis=%s position=%d display=%d\n",
		what, FIXTOINT(grow), FIXTOINT(shrink),
		btype == CSS_FLEX_BASIS_AUTO ? "auto" :
		btype == CSS_FLEX_BASIS_SET ? "set" : "?",
		(int) pos, (int) disp);

	printf("%-16s grid col %d/%d row %d/%d  (type c %d/%d r %d/%d)\n",
		"", FIXTOINT(gcs), FIXTOINT(gce), FIXTOINT(grs), FIXTOINT(gre),
		(int) tcs, (int) tce, (int) trs, (int) tre);

	css_select_results_destroy(res);
	css_select_ctx_destroy(ctx);
	css_stylesheet_destroy(sheet);
}

/* git.kolibrios.org language legend: a wrap-flex list of fixed-height items.
 * Rows render with no vertical gap in NetSurf, so check first whether the
 * 30px item height even survives selection against the full Gitea sheet. */
static void langs(const char *sheet, size_t n, const char *tag)
{
	printf("\n--- language legend (%s) ---\n", tag);
	report("details (container)", sheet, n, "div",
			"repo-home-sidebar-bottom flex-relaxed-list",
			"language-stats-details");
	report(".item", sheet, n, "div",
			"language-stats-details", "item");
	report(".color-icon", sheet, n, "i",
			"language-stats-details item", "color-icon");
}

int main(int argc, char **argv)
{
	static const char mini[] =
		".ui.input>input{flex:1 0 auto}"
		".global-shortcut-wrapper>kbd{position:absolute;right:6px}";
	static const char wrapcls[] =
		"ui input tw-flex tw-flex-1 global-shortcut-wrapper";
	size_t n = 0;
	char *data;

	static const char langmini[] =
		".language-stats-details{display:flex;flex-wrap:wrap}"
		".language-stats-details .item{height:30px;display:flex;"
			"align-items:center;justify-content:center;"
			"gap:.25em;padding:0 .5em;text-decoration:none}";

	(void) mini; (void) wrapcls;
	lwc_intern_string("div", 3, &s_div);

	langs(langmini, sizeof(langmini) - 1, "minimal sheet");

	if (argc < 2)
		return 0;

	data = readall(argv[1], &n);
	if (data == NULL) {
		printf("cannot read %s\n", argv[1]);
		return 1;
	}
	langs(data, n, argv[1]);
	free(data);
	return 0;
}
