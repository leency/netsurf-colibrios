/* Host harness: select styles for a PARENT CHAIN of elements, composing each
 * onto its parent and handing the composed style back to libcss through the
 * parent_style callback -- the same shape as NetSurf's select.c, so custom
 * property (var()) inheritance actually runs, unlike the single-node
 * bravetest. Build like bravetest (tcc + obj-csstest objects).
 *
 * usage: chaintest <sheet.css> <tag[:cls cls..]> ...
 *        chaintest main.css html "body:home-page is-home" "main:site-main layout"
 */
#include "ct_head.inc"

/* ---- node chain -------------------------------------------------------- */
#define MAXN 8
#define MAXC 12
static struct {
	lwc_string *tag;
	lwc_string *cls[MAXC];
	int ncls;
	css_computed_style *composed;
} g_nodes[MAXN + 1];
static int g_nnodes;

#define NIDX(n) ((int)(uintptr_t)(n))

static css_error node_name(void *pw, void *n, css_qname *qname)
{
	(void) pw;
	qname->ns = NULL;
	qname->name = lwc_string_ref(g_nodes[NIDX(n)].tag);
	return CSS_OK;
}
static css_error node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	int i = NIDX(n), k;
	lwc_string **c;
	(void) pw;
	c = malloc(sizeof(*c) * (g_nodes[i].ncls ? g_nodes[i].ncls : 1));
	for (k = 0; k < g_nodes[i].ncls; k++)
		c[k] = lwc_string_ref(g_nodes[i].cls[k]);
	*classes = c;
	*n_classes = g_nodes[i].ncls;
	return CSS_OK;
}
static css_error node_id(void *pw, void *n, lwc_string **id)
{
	(void) pw; (void) n; *id = NULL; return CSS_OK;
}
static css_error named_ancestor_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	int i = NIDX(n) - 1;
	bool m = false;
	(void) pw;
	*parent = NULL;
	for (; i >= 1; i--) {
		if (lwc_string_caseless_isequal(qname->name,
				g_nodes[i].tag, &m) == lwc_error_ok && m) {
			*parent = (void *)(uintptr_t)i;
			break;
		}
	}
	return CSS_OK;
}
static css_error named_parent_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	int i = NIDX(n) - 1;
	bool m = false;
	(void) pw;
	*parent = NULL;
	if (i >= 1 && lwc_string_caseless_isequal(qname->name,
			g_nodes[i].tag, &m) == lwc_error_ok && m)
		*parent = (void *)(uintptr_t)i;
	return CSS_OK;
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
	int i = NIDX(n);
	(void) pw;
	*parent = (i > 1) ? (void *)(uintptr_t)(i - 1) : NULL;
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
	return lwc_string_caseless_isequal(qname->name,
			g_nodes[NIDX(n)].tag, match) == lwc_error_ok ?
			CSS_OK : CSS_NOMEM;
}
static css_error node_has_class(void *pw, void *n,
		lwc_string *name, bool *match)
{
	int i = NIDX(n), k;
	bool m = false;
	(void) pw;
	*match = false;
	for (k = 0; k < g_nodes[i].ncls; k++) {
		if (lwc_string_caseless_isequal(name, g_nodes[i].cls[k],
				&m) != lwc_error_ok)
			return CSS_NOMEM;
		if (m) { *match = true; break; }
	}
	return CSS_OK;
}
static css_error node_is_root(void *pw, void *n, bool *match)
{
	(void) pw; *match = (NIDX(n) == 1); return CSS_OK;
}
static css_error parent_style_cb(void *pw, void *n,
		const css_computed_style **style)
{
	int i = NIDX(n);
	(void) pw;
	*style = (i > 1) ? g_nodes[i - 1].composed : NULL;
	return CSS_OK;
}

#include "ct_mid.inc"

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
	parent_style_cb,
};

static char *readall(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	char *b; long sz;
	if (!f) return NULL;
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1);
	*n = fread(b, 1, sz, f);
	b[*n] = 0; fclose(f);
	return b;
}

int main(int argc, char **argv)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_media media;
	css_unit_ctx unit_ctx;
	char *css; size_t csslen = 0;
	int i;

	if (argc < 3) {
		printf("usage: chaintest <sheet.css> <tag[:cls cls..]> ...\n");
		return 1;
	}
	css = readall(argv[1], &csslen);
	if (css == NULL) { printf("cannot read %s\n", argv[1]); return 1; }

	for (i = 2; i < argc && g_nnodes < MAXN; i++) {
		char *spec = argv[i], *colon = strchr(spec, ':');
		int idx = ++g_nnodes;
		if (colon != NULL) *colon = 0;
		lwc_intern_string(spec, strlen(spec), &g_nodes[idx].tag);
		if (colon != NULL) {
			char *t = colon + 1;
			while (*t != 0 && g_nodes[idx].ncls < MAXC) {
				char *e = strchr(t, ' ');
				size_t l = (e != NULL) ?
					(size_t)(e - t) : strlen(t);
				if (l > 0)
					lwc_intern_string(t, l, &g_nodes[idx]
						.cls[g_nodes[idx].ncls++]);
				t += l;
				while (*t == ' ')
					t++;
			}
		}
	}

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "https://brave.com/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return 2;
	css_stylesheet_append_data(sheet, (const uint8_t *) css, csslen);
	if (css_stylesheet_data_done(sheet) != CSS_OK) {
		printf("data_done FAILED\n");
		return 3;
	}

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return 4;
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(644);
	/* html.c reports "light" (prefer_dark_mode defaults false) */
	lwc_intern_string("light", 5, &media.prefers_color_scheme);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(997);
	unit_ctx.viewport_height = INTTOFIX(644);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);

	for (i = 1; i <= g_nnodes; i++) {
		css_select_results *res;
		css_color col = 0;
		uint8_t t;
		int k;

		if (css_select_style(ctx, (void *)(uintptr_t)i, &unit_ctx,
				&media, NULL, &handler, NULL,
				&res) != CSS_OK) {
			printf("select failed at node %d\n", i);
			return 5;
		}
		if (i == 1) {
			css_computed_style_compose(
				res->styles[CSS_PSEUDO_ELEMENT_NONE],
				res->styles[CSS_PSEUDO_ELEMENT_NONE],
				&unit_ctx, &g_nodes[i].composed);
		} else {
			css_computed_style_compose(g_nodes[i - 1].composed,
				res->styles[CSS_PSEUDO_ELEMENT_NONE],
				&unit_ctx, &g_nodes[i].composed);
		}

		printf("<%s", lwc_string_data(g_nodes[i].tag));
		for (k = 0; k < g_nodes[i].ncls; k++)
			printf("%s%s", k ? " " : " class=\"",
				lwc_string_data(g_nodes[i].cls[k]));
		printf("%s>\n", g_nodes[i].ncls ? "\"" : "");

		t = css_computed_color(g_nodes[i].composed, &col);
		printf("   color = #%08x (type %d)\n",
			(unsigned) col, (int) t);
		col = 0;
		t = css_computed_background_color(g_nodes[i].composed, &col);
		printf("   bg    = #%08x (type %d)\n",
			(unsigned) col, (int) t);
	}

	return 0;
}
