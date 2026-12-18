/* Host harness: does libcss share a style between identical siblings, and is
 * it still right to when they carry ids?
 *
 * Upstream libcss refuses sharing outright for any element with an id, on the
 * grounds that an id rule might single it out. Scripts hand out ids as element
 * names -- a Game of Life grid ids every cell `cell_x_y` -- so on those pages
 * the refusal costs one full cascade per cell where one cascade and n shares
 * would do. select.c now asks the sheets whether an id-keyed rule could apply
 * before refusing, and this is the test of both halves of that: the cells with
 * unstyled ids must SHARE, the cell an `#id` rule names must NOT, and its
 * colour must come out of that rule.
 *
 * The tree is <html><body><table id=grid><tr>, with five <td id=cell_N>.
 * Selection is in tree order, as box construction does it, so each cell sees
 * the previous one as a sharing candidate.
 *
 *   ./build-sharetest.sh && ./sharetest.exe [sheet.css]
 *
 * libcss is compiled with -DDEBUG_STYLE_SHARING for this harness, so each
 * select prints SHARED! or SELECTED itself; the built-in expectations below
 * are checked against the computed colours regardless.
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

/* --- the tree -------------------------------------------------------------- */

#define MAX_CLASSES 32

struct tnode {
	const char *tag;
	const char *id;		/* NULL for none */
	const char *attr;	/* one bare attribute, or NULL */
	int parent;
	int first_child;
	int next_sibling;
	lwc_string *i_tag;
	lwc_string *i_id;
	lwc_string *i_cls[MAX_CLASSES];
	uint32_t n_cls;
	void *node_data;	/* libcss's, kept per node: sharing needs it */
};

/* <div id=render> is gameLive's own wrapper, so a sheet from that page can be
 * handed to this harness unchanged and its `#render table td` rule will match
 * the cells -- which is the case that matters, an id qualifying an ANCESTOR. */
static struct tnode tree[] = {
	{ NULL,    NULL,     NULL,     0, 0,  0, NULL, NULL, { NULL }, 0, NULL },
	{ "html",  NULL,     NULL,     0, 2,  0, NULL, NULL, { NULL }, 0, NULL },
	{ "body",  NULL,     NULL,     1, 3,  0, NULL, NULL, { NULL }, 0, NULL },
	{ "div",   "render", NULL,     2, 4,  0, NULL, NULL, { NULL }, 0, NULL },
	{ "table", "grid",   NULL,     3, 5,  0, NULL, NULL, { NULL }, 0, NULL },
	{ "tr",    NULL,     NULL,     4, 6,  0, NULL, NULL, { NULL }, 0, NULL },
	{ "td",    "cell_0", NULL,     5, 0,  7, NULL, NULL, { NULL }, 0, NULL },
	{ "td",    "cell_1", NULL,     5, 0,  8, NULL, NULL, { NULL }, 0, NULL },
	{ "td",    "cell_2", NULL,     5, 0,  9, NULL, NULL, { NULL }, 0, NULL },
	/* The one cell that answers the sheet's attribute test differently:
	 * nothing may share with it, and it may share with nothing. */
	{ "td",    "cell_3", "hidden", 5, 0, 10, NULL, NULL, { NULL }, 0, NULL },
	{ "td",    "cell_4", NULL,     5, 0,  0, NULL, NULL, { NULL }, 0, NULL },
};
#define N_NODES ((int) (sizeof(tree) / sizeof(tree[0])))
#define FIRST_CELL 6
#define N_CELLS 5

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
	/* Ids are case-sensitive in standards mode, which is the mode the
	 * sheets here are parsed in. */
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

/* --- driver ---------------------------------------------------------------- */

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

/* `td` colours every cell; `#cell_2` singles one out; `#grid td` proves an id
 * that only qualifies an ANCESTOR does not stop the cells sharing (the rule is
 * keyed by `td`, so no id-keyed entry exists for a cell). */
static const char builtin_sheet[] =
	"td { color: #ff0000; }\n"
	"#cell_2 { color: #0000ff; }\n"
	"#grid td { background-color: #00ff00; }\n"
	"@media print { #cell_3 { color: #00ffff; } }\n"
	/* Universal subject with an attribute test, exactly the shape of the
	 * UA sheet's `[hidden] { display: none }`: every cell answers it, one
	 * of them differently. */
	"[hidden] { color: #ffff00; }\n";

int main(int argc, char **argv)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res[N_NODES];
	css_media media;
	css_unit_ctx unit_ctx;
	char *sheet_text = (char *) builtin_sheet;
	size_t slen = sizeof(builtin_sheet) - 1;
	int i, fails = 0, arg;
	/* Only the built-in sheet has known-good expectations; a sheet from a
	 * real page is here for its SHARED!/no-share trace. */
	bool check = (argc < 2);

	for (i = 1; i < N_NODES; i++) {
		lwc_intern_string(tree[i].tag, strlen(tree[i].tag),
				&tree[i].i_tag);
		if (tree[i].id != NULL)
			lwc_intern_string(tree[i].id, strlen(tree[i].id),
					&tree[i].i_id);
	}

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return 2;

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	/* Sheets in command-line order, each appended as its own sheet the way
	 * the browser does -- a file called default.css goes in at UA origin,
	 * so the port's own default.css can be handed over as-is. */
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
			fprintf(stderr, "sheet parse failed: %s\n",
				argc > 1 ? argv[arg] : "(built-in)");
			return 2;
		}
		css_select_ctx_append_sheet(ctx, sheet, origin, NULL);

		if (argc < 2)
			break;
	}

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(1024);
	media.height = INTTOFIX(743);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = media.width;
	unit_ctx.viewport_height = media.height;
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);

	/* Tree order, each node selected against its parent's result, so the
	 * ancestor chain and the sharing candidates are what a real box
	 * construction would present. */
	for (i = 1; i < N_NODES; i++) {
		int p = tree[i].parent;

		g_parent_style = (p != 0 && res[p] != NULL) ?
			res[p]->styles[CSS_PSEUDO_ELEMENT_NONE] : NULL;

		if (css_select_style(ctx, NODE(i), &unit_ctx, &media, NULL,
				&handler, NULL, &res[i]) != CSS_OK) {
			fprintf(stderr, "select failed for node %d\n", i);
			return 2;
		}
	}

	/* The game-loop shape, with a real sheet only (`-l`): a class lands
	 * on two non-adjacent cells and each is re-selected on its own, in
	 * order -- the second must share with the first, or every recoloured
	 * cell of a Game of Life pays a full cascade. */
	if (check == false) {
		int cells[2] = { FIRST_CELL + 1, FIRST_CELL + 4 };
		int k;

		printf("--- re-select two cells with class -c-live ---\n");
		for (k = 0; k < 2; k++) {
			int n = cells[k];
			int p = tree[n].parent;
			css_select_results *again = NULL;

			lwc_intern_string("-c-live", 7, &tree[n].i_cls[0]);
			tree[n].n_cls = 1;
			g_parent_style = res[p]->styles[CSS_PSEUDO_ELEMENT_NONE];
			if (css_select_style(ctx, NODE(n), &unit_ctx, &media,
					NULL, &handler, NULL, &again) != CSS_OK) {
				fprintf(stderr, "re-select failed\n");
				return 2;
			}
			css_select_results_destroy(res[n]);
			res[n] = again;
		}
	}

	for (i = FIRST_CELL; i < FIRST_CELL + N_CELLS; i++) {
		css_computed_style *st = res[i]->styles[CSS_PSEUDO_ELEMENT_NONE];
		css_color fg = 0, bg = 0;
		css_color want_fg = (i == FIRST_CELL + 2) ? 0xff0000ff :
				    (i == FIRST_CELL + 3) ? 0xffffff00 :
							    0xffff0000;
		bool ok;

		css_computed_color(st, &fg);
		css_computed_background_color(st, &bg);

		if (check == false) {
			printf("%-8s color=%08x background=%08x\n",
				tree[i].id, (unsigned) fg, (unsigned) bg);
			continue;
		}

		ok = (fg == want_fg) && (bg == 0xff00ff00);
		if (!ok)
			fails++;

		printf("%-8s color=%08x (want %08x) background=%08x %s\n",
			tree[i].id, (unsigned) fg, (unsigned) want_fg,
			(unsigned) bg, ok ? "ok" : "WRONG");
	}

	/* Cells that share must end up with the same computed style POINTER as
	 * the cell they shared with -- but so do cells that were selected
	 * separately, since libcss interns computed styles. So this is a
	 * consistency check, not a sharing detector: read the SHARED!/SELECTED
	 * lines above for that. */
	if (check) {
		css_computed_style *a =
			res[FIRST_CELL]->styles[CSS_PSEUDO_ELEMENT_NONE];
		css_computed_style *b =
			res[FIRST_CELL + 1]->styles[CSS_PSEUDO_ELEMENT_NONE];
		css_computed_style *c =
			res[FIRST_CELL + 2]->styles[CSS_PSEUDO_ELEMENT_NONE];

		css_computed_style *d =
			res[FIRST_CELL + 3]->styles[CSS_PSEUDO_ELEMENT_NONE];
		css_computed_style *e =
			res[FIRST_CELL + 4]->styles[CSS_PSEUDO_ELEMENT_NONE];

		printf("identical cells same style: %s\n",
			a == b ? "yes" : "NO");
		printf("#cell_2 distinct:           %s\n",
			a != c ? "yes" : "NO");
		printf("[hidden] cell distinct:     %s\n",
			a != d ? "yes" : "NO");
		/* cell_4 follows the [hidden] one: it must not take its style,
		 * and must still end up with the plain cells'. */
		printf("cell after it plain again:  %s\n",
			e == a ? "yes" : "NO");
		if (a != b || a == c || a == d || e != a)
			fails++;
	}

	printf("%s\n", fails == 0 ? "PASS" : "FAIL");

	return fails == 0 ? 0 : 1;
}
