/* Host harness: does an inline style leak onto a sibling that has none?
 *
 * www.airbnb.com renders with 233 <div>s carrying `width: 1rem; height: 1rem`
 * that no sheet and no style attribute in the page ever sets -- the values
 * come from the SSR skeleton's inline styles
 * (`display:inline-block;height:1rem;width:75%`), which belong to a handful
 * of <span>s. The suspicion is style sharing handing a candidate's style to a
 * node that should have cascaded its own, so this builds the shape that
 * produces it: a run of same-named siblings where the FIRST carries an inline
 * style and the rest carry nothing.
 *
 * Unlike sharetest.c this composes each node's partial style with its
 * parent's composed style, exactly as nscss_get_style() does -- an inline
 * value that survives into a sibling only shows up after that.
 *
 *   ./build-wleak.sh && ./wleak.exe [sheet.css ...]
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <libcss/libcss.h>
#include "stylesheet.h"

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

#define MAX_CLASSES 32

struct tnode {
	const char *tag;
	const char *id;
	const char *attr;
	const char *inline_css;	/* style="" text, or NULL */
	int parent;
	int first_child;
	int next_sibling;
	lwc_string *i_tag;
	lwc_string *i_id;
	lwc_string *i_cls[MAX_CLASSES];
	uint32_t n_cls;
	void *node_data;
	css_stylesheet *inline_sheet;
};

#define SK "display:inline-block;height:1rem;width:75%;border-radius:8px"

static struct tnode tree[] = {
 { NULL,   NULL,    NULL, NULL, 0, 0,  0, NULL, NULL, { NULL }, 0, NULL, NULL },
 { "html", NULL,    NULL, NULL, 0, 2,  0, NULL, NULL, { NULL }, 0, NULL, NULL },
 { "body", NULL,    NULL, NULL, 1, 3,  0, NULL, NULL, { NULL }, 0, NULL, NULL },
 { "div",  "wrap",  NULL, NULL, 2, 4,  0, NULL, NULL, { NULL }, 0, NULL, NULL },
 /* the run: div with an inline style, then divs with none */
 { "div",  NULL,    NULL, SK,   3, 0,  5, NULL, NULL, { NULL }, 0, NULL, NULL },
 { "div",  NULL,    NULL, NULL, 3, 0,  6, NULL, NULL, { NULL }, 0, NULL, NULL },
 { "div",  NULL,    NULL, NULL, 3, 0,  7, NULL, NULL, { NULL }, 0, NULL, NULL },
 /* the same with spans, which is the shape the page actually ships */
 { "span", NULL,    NULL, SK,   3, 0,  8, NULL, NULL, { NULL }, 0, NULL, NULL },
 { "span", NULL,    NULL, NULL, 3, 0,  9, NULL, NULL, { NULL }, 0, NULL, NULL },
 /* a div AFTER the inline span: the airbnb order */
 { "div",  NULL,    NULL, NULL, 3, 0,  0, NULL, NULL, { NULL }, 0, NULL, NULL },
};
#define N_NODES ((int) (sizeof(tree) / sizeof(tree[0])))

#define NODE(i)  ((void *) (size_t) (i))
#define INDEX(n) ((int) (size_t) (n))

static int prev_sibling(int i)
{
	int p = tree[i].parent, c;

	if (p == 0)
		return 0;
	for (c = tree[p].first_child; c != 0; c = tree[c].next_sibling) {
		if (tree[c].next_sibling == i)
			return c;
	}
	return 0;
}

static css_error node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	struct tnode *t = &tree[INDEX(n)];
	lwc_string **c;
	uint32_t i;

	(void) pw;
	*classes = NULL;
	*n_classes = 0;
	if (t->n_cls == 0)
		return CSS_OK;

	c = malloc(t->n_cls * sizeof(*c));
	for (i = 0; i < t->n_cls; i++)
		c[i] = lwc_string_ref(t->i_cls[i]);
	*classes = c;
	*n_classes = t->n_cls;
	return CSS_OK;
}

static css_error node_has_class(void *pw, void *n,
		lwc_string *name, bool *match)
{
	struct tnode *t = &tree[INDEX(n)];
	uint32_t i;

	(void) pw;
	*match = false;
	for (i = 0; i < t->n_cls; i++) {
		bool m = false;

		if (lwc_string_caseless_isequal(name, t->i_cls[i], &m) !=
				lwc_error_ok)
			return CSS_NOMEM;
		if (m) {
			*match = true;
			break;
		}
	}
	return CSS_OK;
}

#define HARNESS_OWN_NODE_ID
static css_error node_id(void *pw, void *n, lwc_string **id)
{
	(void) pw;
	*id = (tree[INDEX(n)].i_id != NULL) ?
			lwc_string_ref(tree[INDEX(n)].i_id) : NULL;
	return CSS_OK;
}
static css_error node_has_id(void *pw, void *n, lwc_string *name, bool *match)
{
	lwc_string *id = tree[INDEX(n)].i_id;

	(void) pw;
	*match = false;
	if (id == NULL)
		return CSS_OK;
	return lwc_string_isequal(name, id, match) == lwc_error_ok ?
			CSS_OK : CSS_NOMEM;
}

#define HARNESS_OWN_ATTR
static css_error node_has_attribute(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	const char *attr = tree[INDEX(n)].attr;

	(void) pw;
	*match = (attr != NULL) &&
		 (lwc_string_length(qname->name) == strlen(attr)) &&
		 (memcmp(lwc_string_data(qname->name), attr,
			 strlen(attr)) == 0);
	return CSS_OK;
}

#define HARNESS_OWN_NODE_DATA
static css_error set_libcss_node_data(void *pw, void *n, void *data)
{
	(void) pw;
	tree[INDEX(n)].node_data = data;
	return CSS_OK;
}
static css_error get_libcss_node_data(void *pw, void *n, void **data)
{
	(void) pw;
	*data = tree[INDEX(n)].node_data;
	return CSS_OK;
}

#include "_xesel_handler.inc"

static char *readall(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	char *b;
	long sz;

	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1);
	*n = fread(b, 1, sz, f);
	b[*n] = 0;
	fclose(f);
	return b;
}

static const char builtin_sheet[] =
	"div { display: block; }\n"
	"span { display: inline; }\n";

/* An inline style is its own stylesheet, parsed with inline_style set --
 * nscss_create_inline_style()'s shape. */
static css_stylesheet *make_inline(const char *text)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.inline_style = true;
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return NULL;
	css_stylesheet_append_data(sheet, (const uint8_t *) text,
			strlen(text));
	if (css_stylesheet_data_done(sheet) != CSS_OK) {
		fprintf(stderr, "inline sheet parse failed\n");
		return NULL;
	}
	return sheet;
}

static const char *len_text(uint8_t type, css_fixed len, css_unit unit,
		char *buf, size_t buflen)
{
	static const char *units[] = {
		"px", "ex", "em", "in", "cm", "mm", "pt", "pc",
		"cap", "ch", "ic", "rem", "rex", "rch", "ric",
		"vw", "vh", "vi", "vb", "vmin", "vmax", "q", "%%",
	};
	const char *u = (unit < sizeof(units) / sizeof(units[0])) ?
			units[unit] : "?";

	if (type == CSS_WIDTH_AUTO)
		return "auto";
	if (type != CSS_WIDTH_SET)
		return "(inherit/unset)";
	snprintf(buf, buflen, "%g%s", FIXTOFLT(len), u);
	return buf;
}

int main(int argc, char **argv)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res[N_NODES];
	css_computed_style *comp[N_NODES];
	css_media media;
	css_unit_ctx unit_ctx;
	char *sheet_text = (char *) builtin_sheet;
	size_t slen = sizeof(builtin_sheet) - 1;
	int i, arg;

	memset(res, 0, sizeof(res));
	memset(comp, 0, sizeof(comp));

	for (i = 1; i < N_NODES; i++) {
		lwc_intern_string(tree[i].tag, strlen(tree[i].tag),
				&tree[i].i_tag);
		if (tree[i].id != NULL)
			lwc_intern_string(tree[i].id, strlen(tree[i].id),
					&tree[i].i_id);
	}

	/* WLEAK_CLS puts a real class list on the last div, so a page's own
	 * element can be asked for its width/height directly. */
	{
		char *cls = getenv("WLEAK_CLS");
		int subj = N_NODES - 1;

		while (cls != NULL && *cls != '\0' &&
				tree[subj].n_cls < MAX_CLASSES) {
			char *e;

			while (*cls == ' ')
				cls++;
			if (*cls == '\0')
				break;
			e = cls;
			while (*e != '\0' && *e != ' ')
				e++;
			lwc_intern_string(cls, (size_t) (e - cls),
				&tree[subj].i_cls[tree[subj].n_cls++]);
			cls = e;
		}
	}

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return 2;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	for (arg = 1; arg == 1 || arg < argc; arg++) {
		css_origin origin = CSS_ORIGIN_AUTHOR;

		if (argc > 1) {
			sheet_text = readall(argv[arg], &slen);
			if (sheet_text == NULL) {
				fprintf(stderr, "cannot read %s\n", argv[arg]);
				return 1;
			}
			if (strstr(argv[arg], "default.css") != NULL)
				origin = CSS_ORIGIN_UA;
		}

		if (css_stylesheet_create(&params, &sheet) != CSS_OK)
			return 2;
		css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text,
				slen);
		if (css_stylesheet_data_done(sheet) != CSS_OK) {
			fprintf(stderr, "sheet parse failed\n");
			return 2;
		}
		css_select_ctx_append_sheet(ctx, sheet, origin, NULL);

		if (argc < 2)
			break;
	}

	for (i = 1; i < N_NODES; i++) {
		if (tree[i].inline_css != NULL)
			tree[i].inline_sheet = make_inline(tree[i].inline_css);
	}

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(637);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = media.width;
	unit_ctx.viewport_height = media.height;
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);

	/* Tree order, composing with the parent's COMPOSED style, which is
	 * what box construction hands the next level down. */
	for (i = 1; i < N_NODES; i++) {
		int p = tree[i].parent;

		g_parent_style = (p != 0) ? comp[p] : NULL;

		if (css_select_style(ctx, NODE(i), &unit_ctx, &media,
				tree[i].inline_sheet, &handler, NULL,
				&res[i]) != CSS_OK) {
			fprintf(stderr, "select failed for node %d\n", i);
			return 2;
		}

		comp[i] = res[i]->styles[CSS_PSEUDO_ELEMENT_NONE];
		if (g_parent_style != NULL) {
			css_computed_style *composed = NULL;

			if (css_computed_style_compose(g_parent_style,
					comp[i], &unit_ctx,
					&composed) == CSS_OK &&
					composed != NULL)
				comp[i] = composed;
			else
				fprintf(stderr, "compose failed at %d\n", i);
		}
	}

	printf("node  tag   inline  width            height\n");
	for (i = 1; i < N_NODES; i++) {
		css_fixed len = 0, len2 = 0;
		css_unit unit = CSS_UNIT_PX, unit2 = CSS_UNIT_PX;
		uint8_t tw, th;
		char b1[32], b2[32];

		tw = css_computed_width(comp[i], &len, &unit);
		th = css_computed_height(comp[i], &len2, &unit2);

		printf("%-5d %-5s %-7s %-16s %s\n", i, tree[i].tag,
			tree[i].inline_css ? "yes" : "-",
			len_text(tw, len, unit, b1, sizeof(b1)),
			len_text(th, len2, unit2, b2, sizeof(b2)));
	}

	return 0;
}
