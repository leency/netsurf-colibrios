/* What shape of tree does DOMParser hand back?
 *
 * git.kolibrios.org dies at module scope on
 *
 *     parseDom(svg, 'image/svg+xml').firstChild.getAttribute('viewBox')
 *
 * because the port parses everything through hubbub, an HTML parser, which
 * fabricates <html><head></head><body> around whatever it is given. This
 * exercises the exact code the binding runs -- domparser_unwrap.h, included
 * from DOMParser.bnd -- against libdom on the host, so the tree can be
 * inspected without a ColibriOS boot.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#include <dom/dom.h>
#include <dom/bindings/hubbub/parser.h>

#include "../netsurf-all-3.11/netsurf/content/handlers/javascript/quickjs/domparser_unwrap.h"

static int failures = 0;
static int checks = 0;

static void
report(const char *name, bool ok, const char *detail)
{
	checks++;
	if (!ok) {
		failures++;
	}
	printf("%-40s %s%s%s\n", name, ok ? "PASS" : "FAIL",
	       detail ? "  " : "", detail ? detail : "");
}

/**
 * tagName of a node as a plain C string, or NULL. Caller frees.
 */
static char *
tag_of(dom_node *node)
{
	dom_string *name = NULL;
	char *out;

	if (node == NULL) {
		return NULL;
	}
	if (dom_node_get_node_name(node, &name) != DOM_NO_ERR || name == NULL) {
		return NULL;
	}
	out = strdup(dom_string_data(name));
	dom_string_unref(name);
	return out;
}

/**
 * getAttribute() on an element, or NULL when absent. Caller frees.
 */
static char *
attr_of(dom_node *node, const char *attr)
{
	dom_string *key = NULL, *value = NULL;
	char *out;

	if (dom_string_create((const uint8_t *)attr, strlen(attr),
			      &key) != DOM_NO_ERR) {
		return NULL;
	}
	if (dom_element_get_attribute((dom_element *)node, key,
				      &value) != DOM_NO_ERR || value == NULL) {
		dom_string_unref(key);
		return NULL;
	}
	out = strdup(dom_string_data(value));
	dom_string_unref(value);
	dom_string_unref(key);
	return out;
}

/**
 * Parse markup the way the binding does, optionally unwrapping as an XML type.
 */
static dom_document *
parse(const char *src, bool is_xml)
{
	dom_hubbub_parser_params params;
	dom_hubbub_parser *parser = NULL;
	dom_document *doc = NULL;
	dom_hubbub_error error;

	params.enc = "UTF-8";
	params.fix_enc = true;
	params.enable_script = false;
	params.msg = NULL;
	params.script = NULL;
	params.ctx = NULL;
	params.daf = NULL;

	if (dom_hubbub_parser_create(&params, &parser, &doc) != DOM_HUBBUB_OK) {
		return NULL;
	}

	error = dom_hubbub_parser_parse_chunk(parser, (const uint8_t *)src,
					      strlen(src));
	if (error == DOM_HUBBUB_OK) {
		error = dom_hubbub_parser_completed(parser);
	}
	dom_hubbub_parser_destroy(parser);

	if (doc != NULL && is_xml) {
		dom_exception err = domparser_unwrap(doc);
		if (err != DOM_NO_ERR) {
			printf("    domparser_unwrap: dom_exception %d\n",
			       (int)err);
		}
	}

	return doc;
}

/**
 * Dump the top of a tree: what a script sees through documentElement and
 * firstChild.
 */
static void
dump(const char *label, dom_document *doc)
{
	dom_node *root = NULL, *first = NULL;
	char *rtag, *ftag;

	if (doc == NULL) {
		printf("%s: parse failed\n", label);
		return;
	}

	dom_document_get_document_element(doc, &root);
	dom_node_get_first_child((dom_node *)doc, &first);
	rtag = tag_of(root);
	ftag = tag_of(first);

	printf("%s: documentElement=%s firstChild=%s\n", label,
	       rtag ? rtag : "(null)", ftag ? ftag : "(null)");

	if (root != NULL) {
		char *vb = attr_of(root, "viewBox");
		char *vblc = attr_of(root, "viewbox");
		printf("    viewBox=%s viewbox=%s\n",
		       vb ? vb : "(null)", vblc ? vblc : "(null)");
		free(vb);
		free(vblc);
	}

	free(rtag);
	free(ftag);
	if (root != NULL) {
		dom_node_unref(root);
	}
	if (first != NULL) {
		dom_node_unref(first);
	}
}

/**
 * Print the whole tree, so a missing or misplaced node is visible rather than
 * inferred from a failing check.
 */
static void
dump_tree(dom_node *node, int depth)
{
	dom_node *child = NULL, *next = NULL;
	dom_node_type type = DOM_ELEMENT_NODE;
	char *name = tag_of(node);
	int i;

	dom_node_get_node_type(node, &type);
	for (i = 0; i < depth; i++) {
		printf("  ");
	}
	printf("[%d] %s\n", (int)type, name ? name : "(null)");
	free(name);

	if (dom_node_get_first_child(node, &child) != DOM_NO_ERR) {
		return;
	}
	while (child != NULL) {
		dump_tree(child, depth + 1);
		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(child);
		child = next;
		next = NULL;
	}
}

static const char *svg_src =
	"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 640 640\">"
	"<path d=\"M0 0\"/></svg>";

int
main(void)
{
	dom_document *html_doc, *svg_doc;
	dom_node *root = NULL, *first = NULL;
	char *tag, *vb;

	svg_doc = parse(svg_src, true);
	html_doc = parse(svg_src, false);

	dump("as image/svg+xml", svg_doc);
	dump("as text/html    ", html_doc);

	printf("\ntree as parsed (text/html):\n");
	if (html_doc != NULL) {
		dump_tree((dom_node *)html_doc, 1);
	}
	printf("\ntree after unwrap (image/svg+xml):\n");
	if (svg_doc != NULL) {
		dump_tree((dom_node *)svg_doc, 1);
	}
	printf("\n");

	if (svg_doc == NULL) {
		report("xml parse produced a document", false, NULL);
		return 1;
	}

	dom_document_get_document_element(svg_doc, &root);
	dom_node_get_first_child((dom_node *)svg_doc, &first);

	tag = tag_of(root);
	report("documentElement is svg",
	       tag != NULL && strcasecmp(tag, "svg") == 0, tag);
	free(tag);

	report("firstChild is documentElement", first == root, NULL);

	vb = (root != NULL) ? attr_of(root, "viewBox") : NULL;
	report("viewBox reads back camel-cased",
	       vb != NULL && strcmp(vb, "0 0 640 640") == 0,
	       vb ? vb : "(null)");
	free(vb);

	printf("\n%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
