/* Host harness: the ColibriOS querySelector(All) matcher from netsurf.bnd.
 *
 * The matcher lives in the .bnd prologue, which is not includable C, so
 * build-qsatest.sh slices the QSA region out into qsa_extract.inc first --
 * the code under test is the shipped code, not a copy.
 *
 * Everything libdom and duktape provide is stubbed here with a toy tree.
 *
 *   ./build-qsatest.sh && ./qsatest.exe
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>

/* ---- libdom stubs -------------------------------------------------- */

typedef struct dom_string { const char *d; size_t n; } dom_string;

typedef enum { DOM_NO_ERR = 0, DOM_ERR = 1 } dom_exception;
typedef enum { DOM_ELEMENT_NODE = 1, DOM_TEXT_NODE = 3, DOM_CDATA_SECTION_NODE = 4, DOM_COMMENT_NODE = 8, DOM_DOCUMENT_NODE = 9, DOM_DOCUMENT_FRAGMENT_NODE = 11 } dom_node_type;

typedef struct tnode {
	const char *tag;		/* NULL => text node */
	const char *attr[8][2];		/* name, value; NULL-terminated */
	struct tnode *parent, *first, *next;
} tnode;

typedef struct tnode dom_node;
typedef struct tnode dom_element;

static dom_string *corestring_dom_id;
static dom_string *corestring_dom_class;

static dom_string *mkstr(const char *s, size_t n)
{
	dom_string *r = malloc(sizeof(*r));
	r->d = s;
	r->n = n;
	return r;
}

static dom_exception dom_string_create(const uint8_t *s, size_t n,
		dom_string **out)
{
	char *c = malloc(n + 1);
	memcpy(c, s, n);
	c[n] = 0;
	*out = mkstr(c, n);
	return DOM_NO_ERR;
}
static void dom_string_unref(dom_string *s) { (void)s; }
static const char *dom_string_data(dom_string *s) { return s->d; }
static size_t dom_string_byte_length(dom_string *s) { return s->n; }

static dom_exception dom_element_get_attribute(dom_element *e,
		dom_string *name, dom_string **out)
{
	int i;
	*out = NULL;
	for (i = 0; i < 8 && e->attr[i][0] != NULL; i++) {
		if (strlen(e->attr[i][0]) == name->n &&
		    strncmp(e->attr[i][0], name->d, name->n) == 0) {
			*out = mkstr(e->attr[i][1], strlen(e->attr[i][1]));
			return DOM_NO_ERR;
		}
	}
	return DOM_NO_ERR;
}

static dom_exception dom_element_get_tag_name(dom_element *e, dom_string **out)
{
	*out = e->tag ? mkstr(e->tag, strlen(e->tag)) : NULL;
	return DOM_NO_ERR;
}

static dom_exception dom_node_get_node_type(dom_node *n, dom_node_type *t)
{
	*t = n->tag ? DOM_ELEMENT_NODE : DOM_TEXT_NODE;
	return DOM_NO_ERR;
}
static dom_exception dom_node_get_parent_node(dom_node *n, dom_node **o)
{
	*o = n->parent;
	return DOM_NO_ERR;
}
static dom_exception dom_node_get_first_child(dom_node *n, dom_node **o)
{
	*o = n->first;
	return DOM_NO_ERR;
}
static dom_exception dom_node_get_next_sibling(dom_node *n, dom_node **o)
{
	*o = n->next;
	return DOM_NO_ERR;
}
static dom_exception dom_node_get_previous_sibling(dom_node *n, dom_node **o)
{
	dom_node *c = n->parent ? n->parent->first : NULL;

	*o = NULL;
	while (c != NULL && c != n) {
		*o = c;
		c = c->next;
	}
	if (c == NULL)		/* n is not among its parent's children */
		*o = NULL;
	return DOM_NO_ERR;
}
static void dom_node_ref(dom_node *n) { (void)n; }
static void dom_node_unref(dom_node *n) { (void)n; }

/* ---- form-state stubs ----------------------------------------------
 * The matcher answers :disabled/:checked/:valid/... from the form code and
 * the HTML element bindings. None of that is under test here, so the toy
 * tree has no controls and every state question answers "no".
 */
typedef struct tnode dom_html_input_element;
typedef struct tnode dom_html_option_element;
typedef struct tnode dom_html_text_area_element;

static dom_string *corestring_lwc_input;
static dom_string *corestring_lwc_select;
static dom_string *corestring_lwc_textarea;
static dom_string *corestring_lwc_option;
static dom_string *corestring_dom_type;
static dom_string *corestring_dom_readonly;
static dom_string *corestring_dom_required;
static dom_string *corestring_dom_placeholder;
static dom_string *corestring_dom_contenteditable;

static dom_exception dom_node_get_node_name(dom_node *n, dom_string **out)
{
	return dom_element_get_tag_name(n, out);
}
static bool dom_string_caseless_isequal(dom_string *a, dom_string *b)
{
	size_t i;
	if (a == NULL || b == NULL || a->n != b->n) return false;
	for (i = 0; i < a->n; i++)
		if (tolower((unsigned char)a->d[i]) != tolower((unsigned char)b->d[i]))
			return false;
	return true;
}
static bool dom_string_caseless_lwc_isequal(dom_string *a, dom_string *b)
{
	return a != NULL && b != NULL && a->n == b->n &&
	       strncmp(a->d, b->d, a->n) == 0;
}
static dom_exception dom_element_has_attribute(dom_element *e,
		dom_string *name, bool *out)
{
	dom_string *v = NULL;
	dom_element_get_attribute(e, name, &v);
	*out = v != NULL;
	return DOM_NO_ERR;
}
static bool form_node_is_disabled(dom_node *n) { (void)n; return false; }
static bool form_node_get_indeterminate(dom_node *n) { (void)n; return false; }
static dom_exception dom_html_input_element_get_checked(
		dom_html_input_element *e, bool *o) { (void)e; *o = false; return DOM_NO_ERR; }
static dom_exception dom_html_option_element_get_selected(
		dom_html_option_element *e, bool *o) { (void)e; *o = false; return DOM_NO_ERR; }
static dom_exception dom_html_input_element_get_value(
		dom_html_input_element *e, dom_string **o) { (void)e; *o = NULL; return DOM_NO_ERR; }
static dom_exception dom_html_text_area_element_get_value(
		dom_html_text_area_element *e, dom_string **o) { (void)e; *o = NULL; return DOM_NO_ERR; }

/* ---- QuickJS stubs: collect matches into a global list --------------- */

typedef struct JSContext JSContext;
typedef struct { int tag; dom_node *n; } JSValue;
typedef JSValue JSValueConst;
enum { QT_NULL, QT_UNDEF, QT_EXC, QT_NODE, QT_ARR };
static const JSValue JS_NULL = { QT_NULL, NULL };
static const JSValue JS_EXCEPTION = { QT_EXC, NULL };
#define JS_PROP_WRITABLE	0
#define JS_PROP_CONFIGURABLE	0

#define NSK_RES_MAX 64
static dom_node *res[NSK_RES_MAX];
static int res_n;
static dom_node *pending;

static JSValue nsq_node(JSContext *ctx, dom_node *n)
{
	JSValue v = { QT_NODE, n };
	(void)ctx;
	return v;
}
static JSValue JS_NewArray(JSContext *ctx)
{
	JSValue v = { QT_ARR, NULL };
	(void)ctx; res_n = 0;
	return v;
}
static int JS_SetPropertyUint32(JSContext *ctx, JSValueConst a, uint32_t k,
		JSValue v)
{
	(void)ctx; (void)a; (void)k;
	if (res_n < NSK_RES_MAX)
		res[res_n++] = v.n;
	return 0;
}
static JSValue JS_GetPropertyUint32(JSContext *ctx, JSValueConst a, uint32_t k)
{
	JSValue v = { QT_UNDEF, NULL };
	(void)ctx; (void)a;
	if (k < (uint32_t)res_n) { v.tag = QT_NODE; v.n = res[k]; }
	return v;
}
static bool JS_IsException(JSValueConst v) { return v.tag == QT_EXC; }
static bool JS_IsUndefined(JSValueConst v) { return v.tag == QT_UNDEF; }
static void JS_FreeValue(JSContext *ctx, JSValue v) { (void)ctx; (void)v; }
static int JS_ToInt32(JSContext *ctx, int32_t *o, JSValueConst v)
{ (void)ctx; (void)v; *o = 0; return 0; }

/* nsk_list_finish() hangs an item() method off the array; none of that is
 * under test. */
typedef JSValue JSCFunction(JSContext *, JSValueConst, int, JSValueConst *);
static JSValue JS_NewCFunction(JSContext *ctx, JSCFunction *f, const char *n,
		int len)
{ (void)ctx; (void)f; (void)n; (void)len; return JS_NULL; }
static int JS_DefinePropertyValueStr(JSContext *ctx, JSValueConst o,
		const char *n, JSValue v, int fl)
{ (void)ctx; (void)o; (void)n; (void)v; (void)fl; return 0; }

/* ---- the code under test ------------------------------------------- */

static bool nsk_will_validate(dom_node *n) { (void)n; return false; }
static bool nsk_control_is_valid(JSContext *c, dom_node *n)
{ (void)c; (void)n; return true; }
static bool nsk_has_range_limits(JSContext *c, dom_node *n, bool *out)
{ (void)c; (void)n; *out = false; return false; }

/* libwapcaplet and the class bloom, as the matcher sees them: an interned
 * name is a plain copy here, and dom_element_has_class() is the exact
 * word-in-list test libdom gives in standards mode. The bloom is libdom's
 * business; this checks that the matcher asks the right question. */
typedef struct lwc_string { char *s; size_t n; } lwc_string;
typedef enum { lwc_error_ok = 0, lwc_error_oom = 1 } lwc_error;
static lwc_error lwc_intern_string(const char *str, size_t len,
		lwc_string **out)
{
	lwc_string *l = malloc(sizeof(*l));
	if (l == NULL) return lwc_error_oom;
	l->s = malloc(len + 1);
	if (l->s == NULL) { free(l); return lwc_error_oom; }
	memcpy(l->s, str, len); l->s[len] = 0; l->n = len;
	*out = l;
	return lwc_error_ok;
}
static void lwc_string_unref(lwc_string *l) { free(l->s); free(l); }
static int qsatest_has_class_calls;
static dom_exception dom_element_has_class(dom_element *e, lwc_string *name,
		bool *match)
{
	dom_string *v = NULL;
	size_t p = 0;

	qsatest_has_class_calls++;
	*match = false;
	if (dom_element_get_attribute(e, corestring_dom_class, &v) != DOM_NO_ERR ||
	    v == NULL)
		return DOM_NO_ERR;
	while (p < v->n) {
		size_t st;
		while (p < v->n && v->d[p] == ' ') p++;
		st = p;
		while (p < v->n && v->d[p] != ' ') p++;
		if (p - st == name->n && memcmp(v->d + st, name->s, name->n) == 0) {
			*match = true;
			break;
		}
	}
	return DOM_NO_ERR;
}

#include "qsa_extract.inc"

/* ---- the toy document ---------------------------------------------- */

static tnode *el(const char *tag, const char *a0, const char *v0,
		const char *a1, const char *v1)
{
	tnode *n = calloc(1, sizeof(*n));
	n->tag = tag;
	if (a0) { n->attr[0][0] = a0; n->attr[0][1] = v0; }
	if (a1) { n->attr[1][0] = a1; n->attr[1][1] = v1; }
	return n;
}

static tnode *add(tnode *parent, tnode *child)
{
	tnode **p = &parent->first;
	while (*p != NULL)
		p = &(*p)->next;
	*p = child;
	child->parent = parent;
	return child;
}

static int fails;

static void chk(dom_node *root, const char *sel, const char *want)
{
	char got[256] = "";
	int i;

	pending = NULL;
	nsk_query_selector(NULL, root, sel, strlen(sel), false);

	for (i = 0; i < res_n; i++) {
		const char *id = res[i]->attr[0][0] &&
				 strcmp(res[i]->attr[0][0], "id") == 0 ?
					res[i]->attr[0][1] : "?";
		if (i)
			strcat(got, ",");
		strcat(got, id);
	}

	printf("%-56s -> [%s]%s\n", sel, got,
		strcmp(got, want) == 0 ? "" : "   <-- FAIL");
	if (strcmp(got, want) != 0) {
		printf("%-56s    want [%s]\n", "", want);
		fails++;
	}
}

static void chk_matches(dom_node *n, const char *sel, bool want)
{
	bool got = nsk_matches(NULL, n, sel, strlen(sel));

	printf("matches(%-46s) -> %d%s\n", sel, (int)got,
		got == want ? "" : "   <-- FAIL");
	if (got != want)
		fails++;
}

/* soundcloud.com's trending marquee, the shape that hung the browser.
 *
 * It clones its <li>s, marks each clone aria-hidden, and keeps the two apart
 * with ":scope > :not([aria-hidden])" -- then re-clones from a
 * MutationObserver whenever that count changes. While '>' was a descendant
 * combinator the count swept up the contents of the clones as well, so it
 * changed on every re-clone and the list grew without bound.
 */
static void marquee_tests(void)
{
	tnode *ul, *li1, *li2, *clone;

	ul = el("ul", "id", "ul", NULL, NULL);
	li1 = add(ul, el("li", "id", "li1", NULL, NULL));
	add(li1, el("a", "id", "a1", NULL, NULL));
	li2 = add(ul, el("li", "id", "li2", NULL, NULL));
	add(li2, el("a", "id", "a2", NULL, NULL));

	chk(ul, ":scope > :not([aria-hidden])", "li1,li2");

	/* one round of cloning: the clone is aria-hidden, its contents are
	 * not -- which is exactly what the descendant reading counted */
	clone = add(ul, el("li", "id", "cl1", "aria-hidden", "true"));
	add(clone, el("a", "id", "ca1", NULL, NULL));

	chk(ul, ":scope > :not([aria-hidden])", "li1,li2");
	chk(ul, ":scope > [aria-hidden]", "cl1");
}

int main(void)
{
	tnode *root, *pre, *code1, *div, *code2, *code3, *a, *p, *tile, *deck;
	uint8_t idn[] = "id", cln[] = "class";

	corestring_dom_id = mkstr((const char *)idn, 2);
	corestring_dom_class = mkstr((const char *)cln, 5);

	/* <div id=root>
	 *   <pre id=pre><code id=c1 class="language-html">   (prism target)
	 *   <div id=wrap class="language-css"><code id=c2>   (prism target)
	 *   <code id=c3 class="lang-js">                     (prism target)
	 *   <a id=a href="http://x/y" hreflang="en-GB">
	 *   <p id=p class="one two three">
	 */
	root = el("div", "id", "root", NULL, NULL);
	pre = add(root, el("pre", "id", "pre", NULL, NULL));
	code1 = add(pre, el("code", "id", "c1", "class", "language-html"));
	div = add(root, el("div", "id", "wrap", "class", "language-css"));
	code2 = add(div, el("code", "id", "c2", NULL, NULL));
	code3 = add(root, el("code", "id", "c3", "class", "lang-js"));
	a = add(root, el("a", "id", "a", "href", "http://x/y"));
	a->attr[2][0] = "hreflang"; a->attr[2][1] = "en-GB";
	p = add(root, el("p", "id", "p", "class", "one two three"));
	tile = add(root, el("div", "id", "tile", "class",
		"cy-thumbnail scrollTo_d7382ce7-bb9b-412a-afcd-26051a129f55_g4GJla fwn-1fv4fju"));
	deck = add(root, el("fw-player-deck", "id", "deck",
		"channel", "toms_hardware"));
	(void)code1; (void)code2; (void)code3; (void)p; (void)tile; (void)deck;

	/* the selector Prism 1.15 uses for highlightAll -- the whole reason
	 * comma lists and *= exist here */
	chk(root, "code[class*=\"language-\"], [class*=\"language-\"] code, "
		  "code[class*=\"lang-\"], [class*=\"lang-\"] code",
		"c1,c2,c3");

	/* document order across groups, not group order */
	chk(root, "p, pre", "pre,p");
	/* a group that matches nothing is simply dropped */
	chk(root, "nosuch, pre", "pre");
	chk(root, "nosuch", "");
	/* whitespace around the commas is optional */
	chk(root, "pre,p", "pre,p");

	/* attribute operators */
	chk(root, "[href^=\"http://\"]", "a");
	chk(root, "[href$=\"/y\"]", "a");
	chk(root, "[href*=\"//x\"]", "a");
	chk(root, "[hreflang|=\"en\"]", "a");
	chk(root, "[hreflang|=\"e\"]", "");
	chk(root, "[class~=\"two\"]", "p");
	chk(root, "[class~=\"tw\"]", "");
	chk(root, "[class*=\"\"]", "");
	/* plain presence and exact match still work */
	chk(root, "[href]", "a");
	chk(root, "[href=\"http://x/y\"]", "a");
	chk(root, "[href=\"http://x\"]", "");
	/* a comma inside the brackets is part of the value */
	chk(root, "[class=\"one two three\"]", "p");

	/* .class compounds now ask dom_element_has_class() (libdom's class
	 * bloom) instead of scanning the class attribute: word-exact, in
	 * any position, and :not(.x) through the same door. */
	chk(root, ".two", "p");
	chk(root, ".one.three", "p");
	chk(root, "p.one", "p");
	chk(root, ".three.one", "p");
	chk(root, "div.language-css", "wrap");
	chk(root, ".language-css", "wrap");
	chk(root, ".language", "");
	chk(root, ".lang-js", "c3");
	chk(root, ".one.four", "");
	chk(root, "code:not(.language-html)", "c2,c3");
	chk(root, ":not(.one):not(.language-css) code", "c1,c2,c3");

	/* A class name longer than the compound's inline buffer.
	 * tomshardware.com's Firework carousel puts its scroll target in
	 * `scrollTo_<widget uuid>_<video id>` -- 52 characters -- and the
	 * "next" arrow finds the tile to scroll to with
	 * `querySelector('.' + that)`. Truncated, it matched nothing and the
	 * arrow moved the strip by zero. */
	chk(root, ".scrollTo_d7382ce7-bb9b-412a-afcd-26051a129f55_g4GJla",
		"tile");
	chk(root, "div.scrollTo_d7382ce7-bb9b-412a-afcd-26051a129f55_g4GJla"
		  ".cy-thumbnail", "tile");
	chk(root, ".scrollTo_d7382ce7-bb9b-412a-afcd-26051a129f55_gOTHER", "");
	chk(root, ":not(.scrollTo_d7382ce7-bb9b-412a-afcd-26051a129f55_g4GJla)"
		  " code", "c1,c2,c3");
	/* A custom-element tag: what Firework scans for to find its mount
	 * point on tomshardware.com. */
	chk(root, "fw-player-deck", "deck");
	chk(root, "fw-player-deck[channel]", "deck");
	chk(root, "fw-widget, fw-embed-feed, fw-carousel, fw-grid, fw-player-deck", "deck");
	chk_matches(p, ".two", true);
	chk_matches(p, ".tw", false);

	/* Descendant selectors anchored on a leftmost class/id compound walk
	 * only the anchor subtrees (nsk_qsa_walk_anchored). */
	chk(root, ".language-css code", "c2");
	chk(root, ".language-css > code", "c2");
	chk(root, "#wrap code", "c2");
	chk(root, ".one code", "");
	chk(root, ".nope div code", "");
	chk(root, ".language-css code, .lang-js", "c2,c3");
	chk(root, ".language-css ~ code", "c3");

	/* The anchored walk (an id or class in the leftmost compound): the
	 * query root is an ANCESTOR of the anchor, as document.querySelectorAll
	 * is on a page (tests/qsacombinator.html: `#root > code`). */
	{
		tnode *html = el("html", NULL, NULL, NULL, NULL);
		tnode *body = add(html, el("body", NULL, NULL, NULL, NULL));
		add(body, root);
		chk(html, "#root > code", "c3");
		chk(html, "#root code", "c1,c2,c3");
		chk(html, "#wrap > code", "c2");
		chk(html, ".language-css code", "c2");
		chk(root, "#root > code", "c3");
		chk(html, "#nosuch code", "");
	}

	/* descendant combinators still work, and inside a list */
	chk(root, "pre code", "c1");
	/* c3 counts too: the root itself is a div */
	chk(root, "pre code, div code", "c1,c2,c3");

	/* child combinator: the root's own children only */
	chk(root, "div > code", "c2,c3");
	chk(root, "div>code", "c2,c3");
	chk(root, "pre > code", "c1");
	chk(root, "div > pre > code", "c1");
	/* c2's chain really is div>div>code; c1's parent is a <pre>, so the
	 * descendant form's extra match is gone */
	chk(root, "div > div > code", "c2");
	chk(root, "pre > pre > code", "");
	chk(root, "p > code", "");

	/* sibling combinators. The children of #root are, in order:
	 * pre, div#wrap, code#c3, a, p */
	chk(root, "pre + div", "wrap");
	chk(root, "pre + code", "");		/* not immediately after */
	chk(root, "pre ~ code", "c3");
	chk(root, "pre ~ p", "p");
	chk(root, "code + a", "a");
	chk(root, "a + p", "p");
	chk(root, "p + a", "");			/* wrong way round */

	chk_matches(code1, "code[class*=\"language-\"], p", true);
	chk_matches(p, "code[class*=\"language-\"], p", true);
	chk_matches(a, "code[class*=\"language-\"], p", false);
	chk_matches(code2, "div > code", true);
	chk_matches(code1, "div > code", false);
	chk_matches(div, "pre + div", true);
	chk_matches(pre, "pre + div", false);

	marquee_tests();

	printf("\n%s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
	return fails != 0;
}
