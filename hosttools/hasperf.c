/* Host harness: what does `:has()` cost over a real-shaped document?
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

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

/* --- the generated tree -------------------------------------------------- */

#define MAX_CLASSES 96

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

/* -i: keep every node's composed style so parent_style() can hand libcss the
 * real inherited style. Without it the harness selects every element against
 * a NULL parent, which silently switches off inheritance AND the custom
 * property environment -- and on a sheet like airbnb's, where :root declares
 * 396 variables and 2405 rules declare one of their own, that environment is
 * most of what a select costs. */
static css_select_results **res_of;
static css_computed_style **style_of;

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
/* Real per-element class lists (-C file): one node's classes per line,
 * space separated, taken straight out of a BOXDUMP cls[...] column. The
 * generated pool draws uniformly, which cannot reproduce a page where 100%
 * of elements carry `dir` and one element carries 90 classes. */
#define N_CLSET_MAX 8192
static lwc_string *clset[N_CLSET_MAX][MAX_CLASSES];
static int clset_n[N_CLSET_MAX];
static int n_clset;
static int clset_next;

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
/* The rest of the census, named to line up with the device's SELCB dump so
 * the two can be read side by side. */
static unsigned long long cb_name, cb_id, cb_has_id, cb_has_attr,
		cb_has_attr_value, cb_named_parent, cb_sibling,
		cb_count_siblings, cb_is_root, cb_is_empty, cb_is_link,
		cb_data_get, cb_data_set, cb_parent_style;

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
static css_error c_node_name(void *pw, void *n, css_qname *qname)
{
	cb_name++;
	return node_name(pw, n, qname);
}
static css_error c_node_id(void *pw, void *n, lwc_string **id)
{
	cb_id++;
	return node_id(pw, n, id);
}
static css_error c_node_has_id(void *pw, void *n, lwc_string *name,
		bool *match)
{
	cb_has_id++;
	return node_has_id(pw, n, name, match);
}
static css_error c_named_parent_node(void *pw, void *n,
		const css_qname *qname, void **parent)
{
	cb_named_parent++;
	return named_parent_node(pw, n, qname, parent);
}
static css_error c_sibling_node(void *pw, void *n, void **sibling)
{
	cb_sibling++;
	return sibling_node(pw, n, sibling);
}
static css_error c_node_has_attribute(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	cb_has_attr++;
	return node_has_attribute(pw, n, qname, match);
}
static css_error c_node_has_attribute_equal(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	cb_has_attr_value++;
	return node_has_attribute_equal(pw, n, qname, value, match);
}
static css_error c_node_has_attribute_dashmatch(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	cb_has_attr_value++;
	return node_has_attribute_dashmatch(pw, n, qname, value, match);
}
static css_error c_node_has_attribute_includes(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	cb_has_attr_value++;
	return node_has_attribute_includes(pw, n, qname, value, match);
}
static css_error c_node_has_attribute_prefix(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	cb_has_attr_value++;
	return node_has_attribute_prefix(pw, n, qname, value, match);
}
static css_error c_node_has_attribute_suffix(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	cb_has_attr_value++;
	return node_has_attribute_suffix(pw, n, qname, value, match);
}
static css_error c_node_has_attribute_substring(void *pw, void *n,
		const css_qname *qname, lwc_string *value, bool *match)
{
	cb_has_attr_value++;
	return node_has_attribute_substring(pw, n, qname, value, match);
}
static css_error c_node_is_root(void *pw, void *n, bool *match)
{
	cb_is_root++;
	return node_is_root(pw, n, match);
}
static css_error c_node_count_siblings(void *pw, void *n,
		bool same_name, bool after, int32_t *count)
{
	cb_count_siblings++;
	return node_count_siblings(pw, n, same_name, after, count);
}
static css_error c_node_is_empty(void *pw, void *n, bool *match)
{
	cb_is_empty++;
	return node_is_empty(pw, n, match);
}
static css_error c_node_is_link(void *pw, void *n, bool *match)
{
	cb_is_link++;
	return node_is_link(pw, n, match);
}
static css_error c_parent_style(void *pw, void *n,
		const css_computed_style **style)
{
	cb_parent_style++;
	return parent_style(pw, n, style);
}

static css_select_handler handler = {
	CSS_SELECT_HANDLER_VERSION_3,
	c_node_name, c_node_classes, c_node_id,
	c_named_ancestor_node, c_named_parent_node, named_sibling_node,
	named_generic_sibling_node, c_parent_node, c_sibling_node,
	c_node_has_name, c_node_has_class, c_node_has_id,
	c_node_has_attribute, c_node_has_attribute_equal,
	c_node_has_attribute_dashmatch, c_node_has_attribute_includes,
	c_node_has_attribute_prefix, c_node_has_attribute_suffix,
	c_node_has_attribute_substring,
	c_node_is_root, c_node_count_siblings, c_node_is_empty,
	c_node_is_link, node_is_visited, node_is_hover, node_is_active,
	node_is_focus, node_is_enabled, node_is_disabled, node_is_checked,
	node_is_target, node_is_lang,
	node_presentational_hint, ua_default_for_property,
	set_libcss_node_data, get_libcss_node_data,
	c_parent_style, node_scope,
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
	if (n_clset > 0 && n_cls > 0) {
		int src = clset_next++ % n_clset;
		tree[i].n_cls = clset_n[src];
		for (k = 0; k < clset_n[src]; k++)
			tree[i].i_cls[k] = clset[src][k];
	} else {
		tree[i].n_cls = n_cls;
		for (k = 0; k < n_cls; k++)
			tree[i].i_cls[k] = pool[rng() % n_pool];
	}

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

/* Load a real element tree: one line per element,
 *   <depth>\t<TAG>\t<class class ...>
 * as produced from a BOXDUMP by tools/boxdump_tree.py. Anonymous boxes are
 * expected to be gone already; depth is the element nesting level, so a
 * child's parent is the nearest preceding line with a smaller depth. The
 * generated tree cannot reproduce a real page's tag mix, sibling counts or
 * class distribution, and all three move the callback census.
 */
static void load_tree(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[16384];
	int stack[512];
	int i;

	if (f == NULL) {
		fprintf(stderr, "cannot read %s\n", path);
		exit(1);
	}
	for (i = 0; i < 512; i++)
		stack[i] = 0;

	while (fgets(line, sizeof line, f) != NULL) {
		char *tab1, *tab2, *q, *tag;
		int depth, node, k = 0;

		tab1 = strchr(line, '\t');
		if (tab1 == NULL)
			continue;
		*tab1++ = '\0';
		depth = atoi(line);
		if (depth < 0 || depth > 500)
			continue;
		tab2 = strchr(tab1, '\t');
		if (tab2 != NULL)
			*tab2++ = '\0';
		tag = tab1;
		for (q = tag; *q != '\0'; q++) {
			if (*q >= 'A' && *q <= 'Z')
				*q += 32;
			if (*q == '\n' || *q == '\r')
				*q = '\0';
		}
		if (*tag == '\0' || next_free + 2 >= n_nodes)
			continue;

		node = next_free++;
		tree[node].tag = "el";
		lwc_intern_string(tag, strlen(tag), &tree[node].i_tag);
		tree[node].parent = depth > 0 ? stack[depth - 1] : 0;
		stack[depth] = node;

		if (tab2 != NULL) {
			q = tab2;
			while (*q != '\0' && k < MAX_CLASSES) {
				char *e;
				while (*q == ' ' || *q == '\t' ||
						*q == '\n' || *q == '\r')
					q++;
				if (*q == '\0')
					break;
				e = q;
				while (*e != '\0' && *e != ' ' &&
						*e != '\t' && *e != '\n' &&
						*e != '\r')
					e++;
				lwc_intern_string(q, (size_t) (e - q),
						&tree[node].i_cls[k++]);
				q = e;
			}
		}
		tree[node].n_cls = k;

		if (tree[node].parent != 0) {
			int c = tree[tree[node].parent].first_child;
			if (c == 0) {
				tree[tree[node].parent].first_child = node;
			} else {
				while (tree[c].next_sibling != 0)
					c = tree[c].next_sibling;
				tree[c].next_sibling = node;
			}
		}
	}
	fclose(f);
	printf("tree: %d elements from %s\n", next_free - 1, path);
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
	const char *clsetfile = NULL;
	const char *treefile = NULL;
	int inherit = 0;
	css_select_ctx *ctx;
	css_media media;
	css_unit_ctx unit_ctx;
	int i, argi = 1, nsheets = 0;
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
		else if (strcmp(o, "-C") == 0) clsetfile = argv[argi++];
		else if (strcmp(o, "-T") == 0) treefile = argv[argi++];
		else if (strcmp(o, "-i") == 0) inherit = 1;
		else { fprintf(stderr, "unknown option %s\n", o); return 2; }
	}
	if (argi >= argc) {
		fprintf(stderr, "usage: hasperf [-d depth] [-f fanout] "
				"[-c classes] [-n nodes] [-C clsets] [-T tree] [-i] -p pool.txt "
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
			fprintf(stderr, "cannot read %s\n", poolfile);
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
			fprintf(stderr, "%s is empty\n", poolfile);
			return 1;
		}
		printf("pool: %d class names from %s\n", n_pool, poolfile);
	}

	if (clsetfile != NULL) {
		FILE *cf = fopen(clsetfile, "r");
		char line[8192];
		unsigned long long tot = 0;

		if (cf == NULL) {
			fprintf(stderr, "cannot read %s\n", clsetfile);
			return 1;
		}
		while (n_clset < N_CLSET_MAX && fgets(line, sizeof line, cf)) {
			char *q = line;
			int k = 0;

			while (*q != '\0' && k < MAX_CLASSES) {
				char *e;
				while (*q == ' ' || *q == '\t' ||
						*q == '\n' || *q == '\r')
					q++;
				if (*q == '\0')
					break;
				e = q;
				while (*e != '\0' && *e != ' ' &&
						*e != '\t' && *e != '\n' &&
						*e != '\r')
					e++;
				lwc_intern_string(q, (size_t) (e - q),
						&clset[n_clset][k++]);
				q = e;
			}
			if (k == 0)
				continue;
			clset_n[n_clset++] = k;
			tot += k;
		}
		fclose(cf);
		printf("clsets: %d elements from %s (%.1f classes each)\n",
				n_clset, clsetfile,
				n_clset ? (double) tot / n_clset : 0.0);
	}
	(void) name;

	n_nodes = budget + 8;
	tree = calloc(n_nodes, sizeof(*tree));
	next_free = 1;
	{
		if (treefile != NULL) {
			load_tree(treefile);
		} else {
			int root = alloc_node("div", i_div, 0, n_cls);
			build(root, 0, depth, fanout, n_cls);
		}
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
	 * select -- which is how box construction drives this. */
	t0 = now_ms();
	if (inherit) {
		res_of = calloc(n_nodes, sizeof(*res_of));
		style_of = calloc(n_nodes, sizeof(*style_of));
	}

	for (i = 1; i < n_nodes; i++) {
		css_select_results *res = NULL;
		css_fixed w = 0;
		css_unit u = CSS_UNIT_PX;

		if (inherit) {
			int par = tree[i].parent;
			g_parent_style = par ? style_of[par] : NULL;
		}

		if (css_select_style(ctx, NODE(i), &unit_ctx, &media, NULL,
				&handler, NULL, &res) != CSS_OK) {
			fprintf(stderr, "select failed at node %d\n", i);
			return 1;
		}
		if (inherit && g_parent_style != NULL) {
			css_computed_style *composed = NULL;

			if (css_computed_style_compose(g_parent_style,
					res->styles[CSS_PSEUDO_ELEMENT_NONE],
					&unit_ctx, &composed) != CSS_OK) {
				fprintf(stderr, "compose failed at %d\n", i);
				return 1;
			}
			css_computed_style_destroy(
					res->styles[CSS_PSEUDO_ELEMENT_NONE]);
			res->styles[CSS_PSEUDO_ELEMENT_NONE] = composed;
		}
		if (css_computed_width(res->styles[CSS_PSEUDO_ELEMENT_NONE],
				&w, &u) == CSS_WIDTH_SET)
			matched++;
		if (inherit) {
			/* Held until the run ends: a child's parent_style
			 * must still be alive when the child is selected. */
			res_of[i] = res;
			style_of[i] = res->styles[CSS_PSEUDO_ELEMENT_NONE];
		} else {
			css_select_results_destroy(res);
		}
	}
	g_parent_style = NULL;
	dt = now_ms() - t0;

	printf("select: %d nodes in %.1f ms  (%.3f ms/node)  width set on %lu\n",
			n_nodes - 1, dt, dt / (double) (n_nodes - 1), matched);

	/* Taint census: what fraction of nodes would the structural
	 * invalidation get to SPARE on this sheet? kept=0 on the device
	 * means some rule shape mass-taints; this is where to see it
	 * without a boot. */
	{
		unsigned int cnt[4] = { 0, 0, 0, 0 };
		unsigned int clean = 0, pseudo_n = 0, nod = 0;

		for (i = 1; i < n_nodes; i++) {
			uint32_t ts;
			bool tp;

			if (tree[i].node_data == NULL ||
			    css_libcss_node_data_get_taints(
					tree[i].node_data, &ts, &tp) != CSS_OK) {
				nod++;
				continue;
			}
			if (ts == 0)
				clean++;
			if (ts & CSS_STRUCTURE_DEP_FIRST) cnt[0]++;
			if (ts & CSS_STRUCTURE_DEP_LAST) cnt[1]++;
			if (ts & CSS_STRUCTURE_DEP_NTH) cnt[2]++;
			if (ts & CSS_STRUCTURE_DEP_SIB) cnt[3]++;
			if (tp) pseudo_n++;
		}
		printf("taints: clean %u  first %u  last %u  nth %u  sib %u  "
		       "pseudo %u  nodata %u
", clean, cnt[0], cnt[1],
		       cnt[2], cnt[3], pseudo_n, nod);
	}
	/* Style sharing, in the device's own words: `shared` against
	 * `selected` is the hit rate, and the rest say what turned each
	 * candidate away. One `X ~ *` rule anywhere in a sheet taints every
	 * element in the document and takes the hit rate to nothing. */
	{
		extern unsigned int css_share_stat[];
		static const char *const sname[] = {
			"shared", "selected", "node-id", "inline-style",
			"cand-nodata", "cand-nostyle", "scope", "hints-flag",
			"pseudo", "attr-opaque", "attr-absent", "attr-probe",
			"taint", "cand-id", "class-n", "class-mismatch",
			"hints-hash",
			"taint:pseudo", "taint:sibling", "taint:inline" };
		size_t k;

		printf("share");
		for (k = 0; k < sizeof(sname) / sizeof(sname[0]); k++) {
			if (css_share_stat[k] != 0)
				printf(" %s=%u", sname[k],
						css_share_stat[k]);
		}
		printf("
");
	}

	/* Laid out like the device's SELCB block so the two dumps can be
	 * diffed line for line. Only the names the device counts are listed
	 * in that order; parent/first_child/next_sibling have no device
	 * counterpart and follow at the end. */
	{
		unsigned long long sel = (unsigned long long) (n_nodes - 1);
		unsigned long long total = cb_name + cb_classes + cb_id +
			cb_has_name + cb_has_class + cb_has_id + cb_has_attr +
			cb_has_attr_value + cb_ancestor + cb_named_parent +
			cb_sibling + cb_count_siblings + cb_parent_style +
			cb_is_link + cb_is_root + cb_is_empty;
		struct { const char *n; unsigned long long v; } row[] = {
			{ "node_name",        0 }, { "node_classes",     0 },
			{ "node_id",          0 }, { "has_name",         0 },
			{ "has_class",        0 }, { "has_id",           0 },
			{ "has_attr",         0 }, { "has_attr_value",   0 },
			{ "named_ancestor",   0 }, { "named_parent",     0 },
			{ "sibling",          0 }, { "count_siblings",   0 },
			{ "parent_style",     0 }, { "is_link",          0 },
			{ "is_root",          0 }, { "is_empty",         0 },
			{ "parent_node",      0 }, { "first_child",      0 },
			{ "next_sibling",     0 },
		};
		int i;

		row[0].v = cb_name;          row[1].v = cb_classes;
		row[2].v = cb_id;            row[3].v = cb_has_name;
		row[4].v = cb_has_class;     row[5].v = cb_has_id;
		row[6].v = cb_has_attr;      row[7].v = cb_has_attr_value;
		row[8].v = cb_ancestor;      row[9].v = cb_named_parent;
		row[10].v = cb_sibling;      row[11].v = cb_count_siblings;
		row[12].v = cb_parent_style; row[13].v = cb_is_link;
		row[14].v = cb_is_root;      row[15].v = cb_is_empty;
		row[16].v = cb_parent;       row[17].v = cb_first;
		row[18].v = cb_next;

		printf("SELCB selects=%llu callbacks=%llu (%llu/select)\n",
				sel, total, sel ? total / sel : 0);
		for (i = 0; i < (int) (sizeof row / sizeof row[0]); i++)
			printf("SELCB   %-18s %10llu %6llu/select\n",
					row[i].n, row[i].v,
					sel ? row[i].v / sel : 0);
	}

	if (inherit) {
		for (i = 1; i < n_nodes; i++)
			if (res_of[i] != NULL)
				css_select_results_destroy(res_of[i]);
	}

	css_select_ctx_destroy(ctx);
	return 0;
}
