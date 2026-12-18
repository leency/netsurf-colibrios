/* Host harness: WHERE do CSS selection's allocations come from?
 *
 * Grown from hasperf.c, which asks what `:has()` costs in time; this one asks
 * what a select costs the ALLOCATOR, because that is what the ColibriOS
 * profile blames. One weather.com scroll: 2706 selects, 87568 allocations,
 * 88 MB asked but 415 MB of pages touched -- a malloc on ColibriOS takes a
 * 4 KiB kernel page whatever you asked for, so the count matters more than
 * the size. libcss is compiled with `-include salloc.h`, which routes every
 * allocation through a callsite tally (salloc.c).
 *
 * Two passes over the tree. The first is unarmed: it builds the node data
 * (ancestor blooms, the style sharing cache) that a loaded page already has.
 * The second is the one measured, because that is the re-box case -- selecting
 * again for elements whose style-cache entry a DOM mutation dropped.
 *
 * Build & run:
 *   ./build-selalloc.sh && ./selalloc.exe -p fusion-classes.txt \
 *       fusion-c3282b54.css
 *
 * The original description follows.
 *
 * Host harness: what does `:has()` cost over a real-shaped document?
 *
 * hastest.c proves `:has()` matches correctly on a six-node tree; this one
 * asks the other question -- how long selection takes when a sheet full of
 * `div:has(...)` rules meets a page that nests divs twenty deep with a
 * handful of hashed class names on each. That is abcnews.com, where CSS
 * selection took 431 seconds of a 439 second load.
 *
 * The tree is generated rather than captured: a fanout-F, depth-D tree of
 * <div>s carrying NCLS class names drawn from a pool, with a <span> and an
 * <a> under some leaves so `:has(span)` and `:has(a)` sometimes hit and
 * sometimes miss. What matters for the measurement is the shape -- depth,
 * class count and subtree size -- not the exact markup.
 *
 * Selection is run for every node, which is what box construction does.
 * Node data (and therefore the ancestor bloom filter and the style sharing
 * cache) is stored for real, so the numbers include libcss's own defences.
 *
 * Build & run:
 *   ./build-hasperf.sh && ./hasperf.exe fusion-c3282b54.css
 *   ./hasperf.exe -d 20 -f 3 -c 6 sheet.css...
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

#include <libcss/libcss.h>
#include "stylesheet.h"

/* This file is compiled WITH the shim, like libcss: node_classes() hands
 * libcss a buffer that libcss frees, so the two must agree on what a block
 * looks like. The tree allocations happen before salloc_arm() and so are
 * charged to nobody. */
void salloc_arm(void);
void salloc_disarm(void);
void salloc_report(const char *title, unsigned long per);

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

/* --- the generated tree -------------------------------------------------- */

#define MAX_CLASSES 12

struct tnode {
	const char *tag;
	int parent;
	int first_child;
	int next_sibling;
	int n_cls;
	lwc_string *i_tag;
	lwc_string *i_cls[MAX_CLASSES];
	void *node_data;
};

static struct tnode *tree;		/* index 0 unused: NULL means "none" */
static int n_nodes;
#define N_NODES n_nodes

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

/* The class pool, read from a file with -p (one name per line, generated from
 * the sheet under test).
 *
 * Getting this wrong makes the harness lie: with invented names no selector
 * ever matches, the ancestor bloom rejects every chain, and `:has()` looks
 * free. The pool has to be the sheet's OWN class names -- that is what a page
 * built against that sheet carries, and it is why the rule's ancestor class
 * is plausibly present somewhere above and the bloom cannot dismiss it. */
#define N_POOL_MAX 4096
static lwc_string *pool[N_POOL_MAX];
static int n_pool;
static lwc_string *i_div, *i_span, *i_a;

/* --- callbacks, shared verbatim with hastest.c --------------------------- */

/* node_classes() below hands libcss the whole class list, so the shared
 * single-class version from hastest.c is not usable; everything else is. */
#define node_classes		hastest_node_classes
#define node_has_class		hastest_node_has_class
#define node_name		hastest_node_name
#define node_has_name		hastest_node_has_name
#include "_hasperf_cb.inc"
#undef node_classes
#undef node_has_class
#undef node_name
#undef node_has_name

static css_error node_name(void *pw, void *n, css_qname *qname)
{
	(void) pw;
	qname->ns = NULL;
	qname->name = lwc_string_ref(tree[INDEX(n)].i_tag);
	return CSS_OK;
}

static css_error node_has_name(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	(void) pw;
	return lwc_string_caseless_isequal(qname->name, tree[INDEX(n)].i_tag,
			match) == lwc_error_ok ? CSS_OK : CSS_NOMEM;
}

static css_error node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	struct tnode *t = &tree[INDEX(n)];
	lwc_string **c;
	int i;
	(void) pw;

	if (t->n_cls == 0) {
		*classes = NULL;
		*n_classes = 0;
		return CSS_OK;
	}
	c = malloc(sizeof(*c) * t->n_cls);
	for (i = 0; i < t->n_cls; i++)
		c[i] = lwc_string_ref(t->i_cls[i]);
	*classes = c;
	*n_classes = (uint32_t) t->n_cls;
	return CSS_OK;
}

static css_error node_has_class(void *pw, void *n,
		lwc_string *name, bool *match)
{
	struct tnode *t = &tree[INDEX(n)];
	int i;
	(void) pw;

	*match = false;
	for (i = 0; i < t->n_cls; i++) {
		bool m = false;
		if (lwc_string_caseless_isequal(name, t->i_cls[i], &m) !=
				lwc_error_ok)
			return CSS_NOMEM;
		if (m) {
			*match = true;
			return CSS_OK;
		}
	}
	return CSS_OK;
}

/* Real node data: the ancestor bloom and the sharing cache live here, so
 * stubbing it out (as hastest.c does, where it does not matter) would measure
 * libcss with its own optimisations disabled. */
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

/* Callback census. Time on the host is a poor proxy for time on ColibriOS:
 * these callbacks cost ~nothing here (array lookups) but go through libdom
 * there (attribute fetch, class-list walk, interning). What transfers is the
 * CALL COUNT -- device select time is roughly sum(count x device cost) -- so
 * count the hot ones and let the device costs be estimated separately. */
static unsigned long long cb_has_name, cb_has_class, cb_parent, cb_first,
		cb_next, cb_ancestor, cb_classes;

static css_error c_node_has_name(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	cb_has_name++;
	return node_has_name(pw, n, qname, match);
}
static css_error c_node_has_class(void *pw, void *n,
		lwc_string *name, bool *match)
{
	cb_has_class++;
	return node_has_class(pw, n, name, match);
}
static css_error c_parent_node(void *pw, void *n, void **parent)
{
	cb_parent++;
	return parent_node(pw, n, parent);
}
static css_error c_node_first_child(void *pw, void *n, void **child)
{
	cb_first++;
	return node_first_child(pw, n, child);
}
static css_error c_node_next_sibling(void *pw, void *n, void **sibling)
{
	cb_next++;
	return node_next_sibling(pw, n, sibling);
}
static css_error c_named_ancestor_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	cb_ancestor++;
	return named_ancestor_node(pw, n, qname, parent);
}
static css_error c_node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	cb_classes++;
	return node_classes(pw, n, classes, n_classes);
}

static css_select_handler handler = {
	CSS_SELECT_HANDLER_VERSION_3,
	node_name, c_node_classes, node_id,
	c_named_ancestor_node, named_parent_node, named_sibling_node,
	named_generic_sibling_node, c_parent_node, sibling_node,
	c_node_has_name, c_node_has_class, node_has_id,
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
	parent_style, node_scope,
	c_node_first_child, c_node_next_sibling,
};

/* --- tree construction --------------------------------------------------- */

static int next_free;
static unsigned rng_state = 12345;

static unsigned rng(void)
{
	rng_state = rng_state * 1103515245u + 12345u;
	return (rng_state >> 16) & 0x7fff;
}

static int alloc_node(const char *tag, lwc_string *i_tag, int parent,
		int n_cls)
{
	int i = next_free++, k;

	tree[i].tag = tag;
	tree[i].i_tag = i_tag;
	tree[i].parent = parent;
	tree[i].n_cls = n_cls;
	for (k = 0; k < n_cls; k++)
		tree[i].i_cls[k] = pool[rng() % n_pool];

	if (parent != 0) {
		/* Append, so document order matches construction order. */
		int c = tree[parent].first_child;
		if (c == 0) {
			tree[parent].first_child = i;
		} else {
			while (tree[c].next_sibling != 0)
				c = tree[c].next_sibling;
			tree[c].next_sibling = i;
		}
	}
	return i;
}

static void build(int parent, int depth, int max_depth, int fanout, int n_cls)
{
	int f;

	if (depth >= max_depth) {
		/* Leaves carry the content `:has()` looks for -- but only
		 * some of them, so the misses (which cost a full subtree
		 * walk) are represented too. */
		if (next_free + 2 < n_nodes && (rng() & 3) == 0)
			alloc_node("span", i_span, parent, 1);
		if (next_free + 2 < n_nodes && (rng() & 7) == 0)
			alloc_node("a", i_a, parent, 1);
		return;
	}

	for (f = 0; f < fanout; f++) {
		int c;

		if (next_free + 4 >= n_nodes)
			return;
		c = alloc_node("div", i_div, parent, n_cls);
		build(c, depth + 1, max_depth, fanout, n_cls);
	}
}

/* --- sheets and the run -------------------------------------------------- */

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

static double now_ms(void)
{
	return (double) clock() * 1000.0 / (double) CLOCKS_PER_SEC;
}

int main(int argc, char **argv)
{
	int depth = 18, fanout = 3, n_cls = 6, budget = 6000;
	const char *poolfile = NULL;
	css_select_ctx *ctx;
	css_media media;
	css_unit_ctx unit_ctx;
	int i, pass, argi = 1, nsheets = 0;
	unsigned long matched = 0;
	double t0, dt;
	char name[32];

	while (argi < argc && argv[argi][0] == '-') {
		const char *o = argv[argi++];
		if (argi >= argc) break;
		if (strcmp(o, "-d") == 0) depth = atoi(argv[argi++]);
		else if (strcmp(o, "-f") == 0) fanout = atoi(argv[argi++]);
		else if (strcmp(o, "-c") == 0) n_cls = atoi(argv[argi++]);
		else if (strcmp(o, "-n") == 0) budget = atoi(argv[argi++]);
		else if (strcmp(o, "-p") == 0) poolfile = argv[argi++];
		else { fprintf(stderr, "unknown option %s\n", o); return 2; }
	}
	if (argi >= argc) {
		fprintf(stderr, "usage: hasperf [-d depth] [-f fanout] "
				"[-c classes] [-n nodes] -p pool.txt "
				"sheet.css...\n");
		return 2;
	}
	if (poolfile == NULL) {
		fprintf(stderr, "-p pool.txt is required: see the note on "
				"the class pool\n");
		return 2;
	}
	if (n_cls > MAX_CLASSES) n_cls = MAX_CLASSES;

	/* Intern the tag names and the class pool. */
	lwc_intern_string("div", 3, &i_div);
	lwc_intern_string("span", 4, &i_span);
	lwc_intern_string("a", 1, &i_a);
	{
		FILE *pf = fopen(poolfile, "r");
		char line[128];

		if (pf == NULL) {
			fprintf(stderr, "cannot read %s
", poolfile);
			return 1;
		}
		while (n_pool < N_POOL_MAX && fgets(line, sizeof line, pf)) {
			size_t l = strlen(line);
			while (l > 0 && (line[l - 1] == '
' ||
					 line[l - 1] == '
'))
				line[--l] = 0;
			if (l == 0)
				continue;
			lwc_intern_string(line, l, &pool[n_pool++]);
		}
		fclose(pf);
		if (n_pool == 0) {
			fprintf(stderr, "%s is empty
", poolfile);
			return 1;
		}
		printf("pool: %d class names from %s
", n_pool, poolfile);
	}
	(void) name;

	n_nodes = budget + 8;
	tree = calloc(n_nodes, sizeof(*tree));
	next_free = 1;
	{
		int root = alloc_node("div", i_div, 0, n_cls);
		build(root, 0, depth, fanout, n_cls);
	}
	n_nodes = next_free;

	printf("tree: %d nodes, depth<=%d, fanout %d, %d classes/node\n",
			n_nodes - 1, depth, fanout, n_cls);

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return 1;

	for (; argi < argc; argi++) {
		css_stylesheet_params params;
		css_stylesheet *sheet;
		size_t len = 0;
		char *text = readall(argv[argi], &len);

		if (text == NULL) {
			fprintf(stderr, "cannot read %s\n", argv[argi]);
			return 1;
		}
		memset(&params, 0, sizeof(params));
		params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
		params.level = CSS_LEVEL_DEFAULT;
		params.url = "http://test/";
		params.resolve = resolve_url;

		t0 = now_ms();
		if (css_stylesheet_create(&params, &sheet) != CSS_OK)
			return 1;
		css_stylesheet_append_data(sheet, (const uint8_t *) text, len);
		if (css_stylesheet_data_done(sheet) != CSS_OK)
			return 1;
		css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR,
				NULL);
		dt = now_ms() - t0;
		printf("sheet: %-40s %7u bytes  parse %8.1f ms\n",
				argv[argi], (unsigned) len, dt);
		nsheets++;
	}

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

	/* Select for every node, parents before children, so the ancestor
	 * bloom each node inherits has really been built by its parent's
	 * select -- which is how box construction drives this.
	 *
	 * Pass 1 is the initial load and is not measured; pass 2 is the re-box,
	 * and is. They are deliberately identical otherwise: what a re-box
	 * does to an element whose cache entry was dropped is exactly this
	 * call again. */
	for (pass = 0; pass < 2; pass++) {
		if (pass == 1) {
			matched = 0;
			salloc_arm();
		}
		t0 = now_ms();
		for (i = 1; i < n_nodes; i++) {
			css_select_results *res = NULL;
			css_fixed w = 0;
			css_unit u = CSS_UNIT_PX;

			if (css_select_style(ctx, NODE(i), &unit_ctx, &media,
					NULL, &handler, NULL, &res) != CSS_OK) {
				fprintf(stderr, "select failed at node %d\n",
						i);
				return 1;
			}
			if (css_computed_width(
					res->styles[CSS_PSEUDO_ELEMENT_NONE],
					&w, &u) == CSS_WIDTH_SET)
				matched++;
			css_select_results_destroy(res);
		}
		dt = now_ms() - t0;
		printf("pass %d (%s): %d nodes in %.1f ms  (%.3f ms/node)  "
		       "width set on %lu\n", pass + 1,
		       pass == 0 ? "initial load" : "re-box, measured",
		       n_nodes - 1, dt, dt / (double) (n_nodes - 1), matched);
	}
	salloc_disarm();
	salloc_report("select allocations", (unsigned long) (n_nodes - 1));

	printf("callbacks/node: has_name %llu  has_class %llu  classes %llu\n"
	       "                first_child %llu  next_sibling %llu  "
	       "parent %llu  ancestor %llu\n",
			cb_has_name / (n_nodes - 1),
			cb_has_class / (n_nodes - 1),
			cb_classes / (n_nodes - 1),
			cb_first / (n_nodes - 1),
			cb_next / (n_nodes - 1),
			cb_parent / (n_nodes - 1),
			cb_ancestor / (n_nodes - 1));

	css_select_ctx_destroy(ctx);
	return 0;
}
