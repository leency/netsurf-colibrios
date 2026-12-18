/* Host harness: what an SVG sprite looks like after our parsers touch it.
 *
 * samsung.com's footer icons are `<svg class="icon"><use href="#facebook-bold">`
 * against a sprite the page XHRs and drops in with
 * `div.innerHTML = responseText`. On the device the icons come out blank while
 * `getElementById("facebook-bold")` finds the <symbol> and its <path> -- but
 * `getAttribute("viewBox")` on that symbol reads null, which is the shape of an
 * attribute that lost its camelCase.
 *
 * HTML parsing lowercases attribute names; the "adjust SVG attributes" table in
 * the foreign-content insertion mode is what puts `viewBox` (and preserveAspect-
 * Ratio, gradientUnits, xlink:href...) back. This checks BOTH ways markup gets
 * into the document -- a whole-document parse and the innerHTML fragment path --
 * because they enter foreign content differently.
 *
 *   ./build-svgusetest.sh && ./svgusetest.exe
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>

#include <dom/dom.h>
#include <dom/bindings/hubbub/parser.h>

#define NSLOG(cat, level, ...) ((void) 0)

#include "frag_extract.inc"

static int failures, total;
static dom_document *doc;

static void report(const char *label, bool ok, const char *detail)
{
	total++;
	if (ok) {
		printf("ok    %s\n", label);
	} else {
		failures++;
		printf("FAIL  %s%s%s\n", label, detail ? " -- " : "",
		       detail ? detail : "");
	}
}

static dom_string *str(const char *s)
{
	dom_string *r = NULL;

	if (dom_string_create((const uint8_t *) s, strlen(s), &r) != DOM_NO_ERR)
		return NULL;
	return r;
}

static const char *node_name(dom_node *n, char *buf, size_t len)
{
	dom_string *s = NULL;
	size_t k;

	buf[0] = '\0';
	if (n == NULL || dom_node_get_node_name(n, &s) != DOM_NO_ERR ||
	    s == NULL)
		return buf;
	k = dom_string_byte_length(s);
	if (k >= len)
		k = len - 1;
	memcpy(buf, dom_string_data(s), k);
	buf[k] = '\0';
	dom_string_unref(s);
	return buf;
}

/** Exact-case attribute read; NULL when absent. Caller frees. */
static char *attr(dom_node *n, const char *name)
{
	dom_string *nm = str(name), *v = NULL;
	char *out;
	size_t k;

	if (nm == NULL)
		return NULL;
	if (dom_element_get_attribute((dom_element *) n, nm, &v) != DOM_NO_ERR ||
	    v == NULL) {
		dom_string_unref(nm);
		return NULL;
	}
	dom_string_unref(nm);

	k = dom_string_byte_length(v);
	out = malloc(k + 1);
	if (out != NULL) {
		memcpy(out, dom_string_data(v), k);
		out[k] = '\0';
	}
	dom_string_unref(v);
	return out;
}

/** Print every attribute of an element, names verbatim. */
static void dump_attrs(const char *what, dom_node *n)
{
	dom_namednodemap *map = NULL;
	uint32_t len = 0, i;
	char buf[128];

	printf("      %s attrs:", what);
	if (dom_node_get_attributes(n, &map) != DOM_NO_ERR || map == NULL) {
		printf(" (none)\n");
		return;
	}
	dom_namednodemap_get_length(map, &len);
	for (i = 0; i < len; i++) {
		dom_node *a = NULL;

		if (dom_namednodemap_item(map, i, &a) != DOM_NO_ERR || a == NULL)
			continue;
		printf(" %s", node_name(a, buf, sizeof(buf)));
		dom_node_unref(a);
	}
	printf("\n");
	dom_namednodemap_unref(map);
}

/* Why a lookup misses: name mismatch, or a namespace on the stored attr? */
static void diagnose(dom_node *n, const char *want)
{
	dom_namednodemap *map = NULL;
	uint32_t len = 0, i;
	char buf[128];

	if (dom_node_get_attributes(n, &map) != DOM_NO_ERR || map == NULL)
		return;
	dom_namednodemap_get_length(map, &len);
	for (i = 0; i < len; i++) {
		dom_node *a = NULL;
		dom_string *ns = NULL, *ln = NULL, *v = NULL;

		if (dom_namednodemap_item(map, i, &a) != DOM_NO_ERR || a == NULL)
			continue;
		node_name(a, buf, sizeof(buf));
		if (strcmp(buf, want) != 0) {
			dom_node_unref(a);
			continue;
		}

		dom_node_get_namespace(a, &ns);
		dom_node_get_local_name(a, &ln);
		printf("      [%s] stored: ns=%s local=%s\n", want,
		       ns ? dom_string_data(ns) : "(null)",
		       ln ? dom_string_data(ln) : "(null)");

		/* Look it up again using the attribute's OWN name object: if
		 * even that misses, the miss is the namespace, not the case. */
		{
			dom_string *own = NULL;

			if (dom_node_get_node_name(a, &own) == DOM_NO_ERR &&
			    own != NULL) {
				dom_element_get_attribute((dom_element *) n,
							  own, &v);
				printf("      [%s] get_attribute(own name) -> %s\n",
				       want, v ? "found" : "MISS");
				if (v != NULL)
					dom_string_unref(v);
				dom_string_unref(own);
			}
		}
		if (ns != NULL) {
			v = NULL;
			dom_element_get_attribute_ns((dom_element *) n, ns,
						     ln, &v);
			printf("      [%s] get_attribute_ns(stored ns) -> %s\n",
			       want, v ? "found" : "MISS");
			if (v != NULL)
				dom_string_unref(v);
			dom_string_unref(ns);
		}
		if (ln != NULL)
			dom_string_unref(ln);
		dom_node_unref(a);
	}
	dom_namednodemap_unref(map);
}

/** Depth-first search for the first element with this exact node name. */
static dom_node *find_by_name(dom_node *root, const char *want)
{
	dom_node *child = NULL, *hit = NULL;
	char buf[128];

	if (root == NULL)
		return NULL;
	if (strcasecmp(node_name(root, buf, sizeof(buf)), want) == 0)
		return root;

	dom_node_get_first_child(root, &child);
	while (child != NULL) {
		dom_node *next = NULL;

		hit = find_by_name(child, want);
		if (hit != NULL) {
			if (hit != child)
				dom_node_unref(child);
			return hit;
		}
		dom_node_get_next_sibling(child, &next);
		dom_node_unref(child);
		child = next;
	}
	return NULL;
}

static const char *SPRITE =
	"<svg xmlns=\"http://www.w3.org/2000/svg\">"
	"<symbol viewBox=\"0 0 96 96\" id=\"facebook-bold\">"
	"<path d=\"M92 48.267a44 44 0 1 0-88 0\"/></symbol>"
	"<symbol viewBox=\"0 0 96 96\" id=\"chevron\" "
	"preserveAspectRatio=\"xMidYMid meet\">"
	"<path d=\"M0 0h96v96H0z\"/></symbol></svg>";

static void check_symbol(const char *how, dom_node *root)
{
	dom_node *sym = find_by_name(root, "symbol");
	char *vb, *vb_lower, *id, *par;
	char label[160];

	if (sym == NULL) {
		snprintf(label, sizeof(label), "%s: <symbol> present", how);
		report(label, false, "no symbol element in the tree");
		return;
	}

	dump_attrs(how, sym);
	diagnose(sym, "viewBox");

	vb = attr(sym, "viewBox");
	vb_lower = attr(sym, "viewbox");
	id = attr(sym, "id");
	par = attr(sym, "preserveAspectRatio");

	snprintf(label, sizeof(label), "%s: viewBox keeps its case", how);
	report(label, vb != NULL,
	       (vb == NULL && vb_lower != NULL) ?
	       "only the lowercase 'viewbox' exists" : "absent entirely");

	snprintf(label, sizeof(label), "%s: id survives", how);
	report(label, id != NULL, NULL);

	free(vb);
	free(vb_lower);
	free(id);
	free(par);
	dom_node_unref(sym);
}

static void check_use(const char *how, dom_node *root)
{
	dom_node *use = find_by_name(root, "use");
	char *href, *xhref;
	char label[160];

	if (use == NULL) {
		snprintf(label, sizeof(label), "%s: <use> present", how);
		report(label, false, "no use element");
		return;
	}

	dump_attrs(how, use);
	href = attr(use, "href");
	xhref = attr(use, "xlink:href");

	snprintf(label, sizeof(label), "%s: use href readable", how);
	report(label, href != NULL || xhref != NULL, NULL);

	free(href);
	free(xhref);
	dom_node_unref(use);
}

int main(void)
{
	dom_hubbub_parser_params params;
	dom_hubbub_parser *parser = NULL;
	dom_node *div = NULL, *body = NULL;
	dom_string *nm = NULL;
	dom_element *found = NULL;
	static const char *page =
		"<!DOCTYPE html><html><body>"
		"<svg class=\"icon\" focusable=\"false\">"
		"<use xlink:href=\"#facebook-bold\" href=\"#facebook-bold\">"
		"</use></svg>"
		"<svg xmlns=\"http://www.w3.org/2000/svg\">"
		"<symbol viewBox=\"0 0 96 96\" id=\"inline-sym\">"
		"<path d=\"M0 0h96v96H0z\"/></symbol></svg>"
		"</body></html>";

	params.enc = "UTF-8";
	params.fix_enc = true;
	params.enable_script = false;
	params.msg = NULL;
	params.script = NULL;
	params.ctx = NULL;
	params.daf = NULL;

	if (dom_hubbub_parser_create(&params, &parser, &doc) != DOM_HUBBUB_OK) {
		fprintf(stderr, "cannot create a parser\n");
		return 2;
	}
	dom_hubbub_parser_parse_chunk(parser, (const uint8_t *) page,
				      strlen(page));
	dom_hubbub_parser_completed(parser);
	dom_hubbub_parser_destroy(parser);
	if (doc == NULL) {
		fprintf(stderr, "no document\n");
		return 2;
	}

	printf("== document parse (the markup came with the page) ==\n");
	check_symbol("doc", (dom_node *) doc);
	check_use("doc", (dom_node *) doc);

	printf("\n== innerHTML fragment parse (the XHR'd sprite) ==\n");
	dom_document_get_document_element(doc, &body);
	nm = str("div");
	dom_document_create_element(doc, nm, (dom_element **) &div);
	dom_string_unref(nm);
	if (div == NULL) {
		fprintf(stderr, "no div\n");
		return 2;
	}
	/* Same call the innerHTML setter makes: parent, before, ctx, markup. */
	element_insert_html(div, NULL, div, SPRITE, strlen(SPRITE));
	check_symbol("frag", div);

	/* getElementById only sees nodes that are IN the document. */
	{
		dom_node *ref = NULL;

		if (body != NULL &&
		    dom_node_append_child(body, div, &ref) == DOM_NO_ERR)
			dom_node_unref(ref);
	}
	nm = str("facebook-bold");
	dom_document_get_element_by_id(doc, nm, &found);
	dom_string_unref(nm);
	report("frag: getElementById finds the symbol", found != NULL, NULL);
	if (found != NULL) {
		char *vb = attr((dom_node *) found, "viewBox");

		report("frag: that symbol still has viewBox", vb != NULL, NULL);
		free(vb);
		dom_node_unref((dom_node *) found);
	}

	printf("\n%d of %d assertions failed\n", failures, total);
	return failures != 0;
}
