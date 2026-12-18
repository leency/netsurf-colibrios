/* Host harness: innerHTML fragment parsing, one html5test assertion at a time.
 *
 * html5test scores "Parsing rules" out of five, and all five points sit in two
 * tests -- `parsing.tokenizer` and `parsing.tree` -- each of which is a long
 * chain of `result &= ...` over innerHTML. One failing link answers No for the
 * whole test and says nothing about which link it was. This runs every
 * assertion separately against the real libhubbub + libdom + the shipped
 * element_insert_html(), so the failures name themselves.
 *
 *   ./build-fragtest.sh && ./fragtest.exe
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>

#include <dom/dom.h>
#include <dom/bindings/hubbub/parser.h>

/* element_insert_html() logs through NetSurf's macro; the harness has no log. */
#define NSLOG(cat, level, ...) ((void) 0)

#include "frag_extract.inc"

/* ---- tiny assertion plumbing ------------------------------------------- */

static int failures;
static int total;

static void report(const char *label, bool ok, const char *detail)
{
	total++;
	if (ok) {
		printf("ok    %s\n", label);
	} else {
		failures++;
		printf("FAIL  %s%s%s\n", label,
		       (detail != NULL) ? " -- " : "",
		       (detail != NULL) ? detail : "");
	}
}

/* ---- DOM helpers ------------------------------------------------------- */

static dom_document *doc;

static dom_string *str(const char *s)
{
	dom_string *r = NULL;

	if (dom_string_create((const uint8_t *) s, strlen(s),
			      &r) != DOM_NO_ERR) {
		return NULL;
	}
	return r;
}

static dom_node *make_element(const char *tag)
{
	dom_string *name = str(tag);
	dom_element *e = NULL;

	if (name == NULL ||
	    dom_document_create_element(doc, name, &e) != DOM_NO_ERR) {
		return NULL;
	}
	dom_string_unref(name);

	return (dom_node *) e;
}

/** Replace a node's children from markup, exactly as the innerHTML setter does. */
static void set_inner_html(dom_node *node, const char *html)
{
	dom_node *child = NULL;

	if (dom_node_get_first_child(node, &child) != DOM_NO_ERR) {
		return;
	}
	while (child != NULL) {
		dom_node *cref = NULL;

		if (dom_node_remove_child(node, child, &cref) != DOM_NO_ERR) {
			dom_node_unref(child);
			return;
		}
		dom_node_unref(cref);
		dom_node_unref(child);
		child = NULL;
		if (dom_node_get_first_child(node, &child) != DOM_NO_ERR) {
			return;
		}
	}

	/* NULL context means "use the parent", which is what the
	 * innerHTML setter wants: the node being filled is the
	 * fragment-parsing context element. */
	element_insert_html(node, NULL, NULL, html, strlen(html));
}

static dom_node *first_child(dom_node *n)
{
	dom_node *c = NULL;

	if (n == NULL || dom_node_get_first_child(n, &c) != DOM_NO_ERR) {
		return NULL;
	}
	return c;
}

static dom_node *last_child(dom_node *n)
{
	dom_node *c = NULL;

	if (n == NULL || dom_node_get_last_child(n, &c) != DOM_NO_ERR) {
		return NULL;
	}
	return c;
}

static dom_node *next_sibling(dom_node *n)
{
	dom_node *c = NULL;

	if (n == NULL || dom_node_get_next_sibling(n, &c) != DOM_NO_ERR) {
		return NULL;
	}
	return c;
}

static const char *node_name(dom_node *n, char *buf, size_t len)
{
	dom_string *s = NULL;
	size_t k;

	buf[0] = '\0';
	if (n == NULL || dom_node_get_node_name(n, &s) != DOM_NO_ERR ||
	    s == NULL) {
		return buf;
	}
	k = dom_string_byte_length(s);
	if (k >= len) {
		k = len - 1;
	}
	memcpy(buf, dom_string_data(s), k);
	buf[k] = '\0';
	dom_string_unref(s);

	return buf;
}

static const char *node_value(dom_node *n, char *buf, size_t len)
{
	dom_string *s = NULL;
	size_t k;

	buf[0] = '\0';
	if (n == NULL || dom_node_get_node_value(n, &s) != DOM_NO_ERR ||
	    s == NULL) {
		return buf;
	}
	k = dom_string_byte_length(s);
	if (k >= len) {
		k = len - 1;
	}
	memcpy(buf, dom_string_data(s), k);
	buf[k] = '\0';
	dom_string_unref(s);

	return buf;
}

static dom_node_type node_type(dom_node *n)
{
	dom_node_type t = DOM_ELEMENT_NODE;

	if (n == NULL || dom_node_get_node_type(n, &t) != DOM_NO_ERR) {
		return (dom_node_type) 0;
	}
	return t;
}

static const char *attr_value(dom_node *n, const char *name,
			      char *buf, size_t len)
{
	dom_string *key = str(name);
	dom_string *val = NULL;
	size_t k;

	buf[0] = '\0';
	if (n == NULL || key == NULL) {
		return buf;
	}
	if (dom_element_get_attribute((dom_element *) n, key,
				      &val) == DOM_NO_ERR && val != NULL) {
		k = dom_string_byte_length(val);
		if (k >= len) {
			k = len - 1;
		}
		memcpy(buf, dom_string_data(val), k);
		buf[k] = '\0';
		dom_string_unref(val);
	}
	dom_string_unref(key);

	return buf;
}

/** The name of the element's first attribute, as attributes[0].name reads. */
static const char *first_attr_name(dom_node *n, char *buf, size_t len)
{
	dom_namednodemap *map = NULL;
	dom_node *a = NULL;

	buf[0] = '\0';
	if (n == NULL ||
	    dom_node_get_attributes(n, &map) != DOM_NO_ERR || map == NULL) {
		return buf;
	}
	if (dom_namednodemap_item(map, 0, &a) == DOM_NO_ERR && a != NULL) {
		node_name(a, buf, len);
		dom_node_unref(a);
	}
	dom_namednodemap_unref(map);

	return buf;
}

static unsigned int child_count(dom_node *n)
{
	dom_node *c = first_child(n);
	unsigned int k = 0;

	while (c != NULL) {
		dom_node *next = next_sibling(c);

		k++;
		dom_node_unref(c);
		c = next;
	}
	return k;
}

/** nth child, 0-based; caller unrefs. */
static dom_node *child_at(dom_node *n, unsigned int idx)
{
	dom_node *c = first_child(n);

	while (c != NULL && idx-- > 0) {
		dom_node *next = next_sibling(c);

		dom_node_unref(c);
		c = next;
	}
	return c;
}

/* ---- the assertions ---------------------------------------------------- */

/* Each of these is one `result &= ...` from html5test's engine.js, in order. */

static void check_name(const char *label, dom_node *div, const char *html,
		       const char *want)
{
	char buf[64];
	dom_node *c;

	set_inner_html(div, html);
	c = first_child(div);
	node_name(c, buf, sizeof(buf));
	report(label, strcmp(buf, want) == 0, buf);
	if (c != NULL) {
		dom_node_unref(c);
	}
}

static void check_first_attr(const char *label, dom_node *div,
			     const char *html, const char *want)
{
	char buf[64];
	dom_node *c;

	set_inner_html(div, html);
	c = first_child(div);
	first_attr_name(c, buf, sizeof(buf));
	report(label, strcmp(buf, want) == 0, buf);
	if (c != NULL) {
		dom_node_unref(c);
	}
}

static void check_attr(const char *label, dom_node *div, const char *html,
		       const char *name, const char *want)
{
	char buf[64];
	dom_node *c;

	set_inner_html(div, html);
	c = first_child(div);
	attr_value(c, name, buf, sizeof(buf));
	report(label, strcmp(buf, want) == 0, buf);
	if (c != NULL) {
		dom_node_unref(c);
	}
}

static void check_text(const char *label, dom_node *div, const char *html,
		       const char *want)
{
	char buf[128];
	dom_node *c;

	set_inner_html(div, html);
	c = first_child(div);
	node_value(c, buf, sizeof(buf));
	report(label, strcmp(buf, want) == 0, buf);
	if (c != NULL) {
		dom_node_unref(c);
	}
}

static void check_comment(const char *label, dom_node *div, const char *html,
			  const char *want)
{
	char buf[128];
	dom_node *c;
	bool ok;

	set_inner_html(div, html);
	c = first_child(div);
	node_value(c, buf, sizeof(buf));
	ok = (c != NULL) && (node_type(c) == DOM_COMMENT_NODE) &&
	     (strcmp(buf, want) == 0);
	report(label, ok, buf);
	if (c != NULL) {
		dom_node_unref(c);
	}
}

/** first child's first child's text, for the RCDATA/RAWTEXT probes */
static void check_inner_text(const char *label, dom_node *div,
			     const char *html, const char *want)
{
	char buf[128];
	dom_node *c = NULL, *g = NULL;
	bool ok;

	set_inner_html(div, html);
	c = first_child(div);
	g = first_child(c);
	node_value(g, buf, sizeof(buf));
	ok = (g != NULL) && (strcmp(buf, want) == 0);
	report(label, ok, buf);
	if (g != NULL) {
		dom_node_unref(g);
	}
	if (c != NULL) {
		dom_node_unref(c);
	}
}

static void tokeniser_tests(void)
{
	dom_node *div = make_element("div");
	dom_node *c;
	char buf[128];

	puts("-- parsing.tokenizer");

	/* Controls: if these fail the harness is wrong, not the parser. */
	check_first_attr("[control] a plain attribute name reads back", div,
			 "<div foo=''>", "foo");
	check_text("[control] plain text arrives", div, "hi", "hi");
	check_comment("[control] a plain comment arrives", div,
		      "<!--x-->", "x");

	check_name("<div<div> is one tag named DIV<DIV", div,
		   "<div<div>", "DIV<DIV");
	check_first_attr("<div foo<bar=''> attribute name keeps the <", div,
			 "<div foo<bar=''>", "foo<bar");
	check_attr("backticks are not quotes", div,
		   "<div foo=`bar`>", "foo", "`bar`");
	check_first_attr("a bare \" starts an attribute name", div,
			 "<div \"foo=''>", "\"foo");
	check_attr("a newline survives in an attribute value", div,
		   "<a href='\nbar'></a>", "href", "\nbar");

	set_inner_html(div, "<!DOCTYPE html>");
	c = first_child(div);
	report("a DOCTYPE in a fragment produces nothing", c == NULL,
	       (c != NULL) ? node_name(c, buf, sizeof(buf)) : NULL);
	if (c != NULL) {
		dom_node_unref(c);
	}

	check_text("a lone CR becomes LF", div, "\r", "\n");

	check_text("&lang;&rang;", div, "&lang;&rang;", "\xE2\x9F\xA8\xE2\x9F\xA9");
	check_text("&apos;", div, "&apos;", "'");
	check_text("&ImaginaryI;", div, "&ImaginaryI;", "\xE2\x85\x88");
	check_text("&Kopf;", div, "&Kopf;", "\xF0\x9D\x95\x82");
	check_text("&notinva;", div, "&notinva;", "\xE2\x88\x89");

	check_comment("<?...> is a bogus comment", div,
		      "<?import namespace=\"foo\" implementation=\"#bar\">",
		      "?import namespace=\"foo\" implementation=\"#bar\"");
	check_comment("-- inside a comment", div,
		      "<!--foo--bar-->", "foo--bar");
	check_comment("CDATA in HTML is a bogus comment", div,
		      "<![CDATA[x]]>", "[CDATA[x]]");

	/* Narrowing probes for the RCDATA/RAWTEXT pair. */
	check_inner_text("[probe] plain <textarea>x</textarea>", div,
			 "<textarea>x</textarea>", "x");
	check_inner_text("[probe] <textarea>a<b>c</textarea>", div,
			 "<textarea>a<b>c</textarea>", "a<b>c");
	check_inner_text("[probe] plain <style>x</style>", div,
			 "<style>x</style>", "x");

	check_inner_text("textarea is RCDATA (with a trailing close)", div,
			 "<textarea><!--</textarea>--></textarea>", "<!--");
	check_inner_text("textarea is RCDATA", div,
			 "<textarea><!--</textarea>-->", "<!--");
	check_inner_text("style is RAWTEXT (with a trailing close)", div,
			 "<style><!--</style>--></style>", "<!--");
	check_inner_text("style is RAWTEXT", div,
			 "<style><!--</style>-->", "<!--");

	dom_node_unref(div);
}

/* ---- adoptNode ---------------------------------------------------------
 *
 * libdom used to duplicate unconditionally -- its own comment admitted it --
 * so document.adoptNode(n) handed back a copy and `adopted === n` was false.
 * Callers keep the reference they passed in, which is the whole point of the
 * call, so the copy silently detached them from the node they went on to
 * insert.  Text and comment nodes were worse still: the old code returned
 * NULL for them outright.
 */
static void adopt_tests(void)
{
	dom_node *p = make_element("p");
	dom_node *parent = make_element("div");
	dom_node *child = make_element("span");
	dom_node *text = NULL;
	dom_node *got = NULL;
	dom_node *spare = NULL;
	dom_string *data = str("hi");

	puts("");
	puts("-- adoptNode");

	/* Detached, already owned by this document: identity. */
	report("adoptNode returns the same element",
	       dom_document_adopt_node(doc, p, &got) == DOM_NO_ERR &&
	       got == p, NULL);
	if (got != NULL) { dom_node_unref(got); got = NULL; }

	/* A text node is adoptable, not a NULL. */
	if (data != NULL &&
	    dom_document_create_text_node(doc, data, (dom_text **) &text) !=
			DOM_NO_ERR) {
		text = NULL;
	}
	report("adoptNode returns the same text node",
	       text != NULL &&
	       dom_document_adopt_node(doc, text, &got) == DOM_NO_ERR &&
	       got == text, NULL);
	if (got != NULL) { dom_node_unref(got); got = NULL; }

	/* Adopting an attached node unlinks it from its parent, and the node
	 * survives that unlink even though the parent held a reference. */
	if (parent != NULL && child != NULL) {
		dom_node_append_child(parent, child, &spare);
		if (spare != NULL) { dom_node_unref(spare); spare = NULL; }
	}
	report("adoptNode unlinks and still returns the same node",
	       dom_document_adopt_node(doc, child, &got) == DOM_NO_ERR &&
	       got == child, NULL);
	if (got != NULL) {
		dom_node *up = NULL;

		dom_node_get_parent_node(got, &up);
		report("...and its parent is gone", up == NULL, NULL);
		if (up != NULL) { dom_node_unref(up); }
		dom_node_unref(got);
	}

	if (data != NULL) { dom_string_unref(data); }
	if (text != NULL) { dom_node_unref(text); }
	if (p != NULL) { dom_node_unref(p); }
	if (child != NULL) { dom_node_unref(child); }
	if (parent != NULL) { dom_node_unref(parent); }
}

static void tree_tests(void)
{
	dom_node *div = make_element("div");
	dom_node *html = make_element("html");
	dom_node *table = make_element("table");
	dom_node *a, *b, *c, *d;
	char buf[64], buf2[64];
	bool ok;

	puts("");
	puts("-- parsing.tree");

	/* An empty fragment in an <html> context still produces head + body:
	 * the context element picks the insertion mode. */
	set_inner_html(html, "");
	a = first_child(html);
	b = last_child(html);
	c = next_sibling(a);
	ok = (a != NULL) && (b != NULL) &&
	     strcmp(node_name(a, buf, sizeof(buf)), "HEAD") == 0 &&
	     strcmp(node_name(b, buf2, sizeof(buf2)), "BODY") == 0 &&
	     (c == b);
	report("html context: empty markup gives HEAD then BODY", ok, buf);
	if (a != NULL) { dom_node_unref(a); }
	if (b != NULL) { dom_node_unref(b); }
	if (c != NULL) { dom_node_unref(c); }

	/* A <col> in a table context is wrapped in a COLGROUP. */
	set_inner_html(table, "<col>");
	a = first_child(table);
	ok = (a != NULL) &&
	     strcmp(node_name(a, buf, sizeof(buf)), "COLGROUP") == 0;
	report("table context: <col> is wrapped in COLGROUP", ok, buf);
	if (a != NULL) { dom_node_unref(a); }

	/* Trailing space in the first <li> is kept. */
	set_inner_html(div, "<ul><li>A </li> <li>B</li></ul>");
	a = first_child(div);
	b = first_child(a);
	c = first_child(b);
	report("<li>A </li> keeps its trailing space",
	       (c != NULL) &&
	       strcmp(node_value(c, buf, sizeof(buf)), "A ") == 0, buf);
	if (c != NULL) { dom_node_unref(c); }
	if (b != NULL) { dom_node_unref(b); }
	if (a != NULL) { dom_node_unref(a); }

	/* Foster parenting: the inputs and the div come out before the table. */
	set_inner_html(div,
		"<table><form><input type=hidden><input></form><div></div></table>");
	a = child_at(div, 0);
	b = child_at(div, 1);
	c = child_at(div, 2);
	d = last_child(div);
	ok = (a != NULL) && (b != NULL) && (c != NULL) &&
	     strcmp(node_name(a, buf, sizeof(buf)), "INPUT") == 0 &&
	     strcmp(node_name(b, buf2, sizeof(buf2)), "DIV") == 0 &&
	     (c == d) &&
	     strcmp(node_name(d, buf, sizeof(buf)), "TABLE") == 0;
	report("foster parenting moves the inputs out of the table", ok, buf);
	if (a != NULL) { dom_node_unref(a); }
	if (b != NULL) { dom_node_unref(b); }
	if (c != NULL) { dom_node_unref(c); }
	if (d != NULL) { dom_node_unref(d); }

	/* Adoption agency. */
	set_inner_html(div, "<i>A<b>B<p></i>C</b>D");
	ok = (child_count(div) == 3);
	if (ok) {
		a = child_at(div, 0);
		b = child_at(div, 1);
		c = child_at(div, 2);
		ok = strcmp(node_name(a, buf, sizeof(buf)), "I") == 0 &&
		     child_count(a) == 2 &&
		     strcmp(node_name(b, buf2, sizeof(buf2)), "B") == 0 &&
		     first_child(b) == NULL &&
		     strcmp(node_name(c, buf, sizeof(buf)), "P") == 0 &&
		     child_count(c) == 2;
		if (a != NULL) { dom_node_unref(a); }
		if (b != NULL) { dom_node_unref(b); }
		if (c != NULL) { dom_node_unref(c); }
		snprintf(buf, sizeof(buf), "shape mismatch");
	} else {
		snprintf(buf, sizeof(buf), "%u children, want 3",
			 child_count(div));
	}
	report("adoption agency on <i>A<b>B<p></i>C</b>D", ok, buf);

	/* Namespace of a plain element. */
	set_inner_html(div, "<div></div>");
	a = first_child(div);
	{
		dom_string *ns = NULL;

		buf[0] = '\0';
		if (a != NULL &&
		    dom_node_get_namespace(a, &ns) == DOM_NO_ERR &&
		    ns != NULL) {
			size_t k = dom_string_byte_length(ns);

			if (k >= sizeof(buf)) { k = sizeof(buf) - 1; }
			memcpy(buf, dom_string_data(ns), k);
			buf[k] = '\0';
			dom_string_unref(ns);
		}
	}
	report("a parsed <div> is in the XHTML namespace",
	       strcmp(buf, "http://www.w3.org/1999/xhtml") == 0, buf);
	if (a != NULL) { dom_node_unref(a); }

	/* Bonus, from parsing.svg: <svg> parses into the SVG namespace. */
	set_inner_html(div, "<svg></svg>");
	a = first_child(div);
	{
		dom_string *ns = NULL;

		buf[0] = '\0';
		if (a != NULL &&
		    dom_node_get_namespace(a, &ns) == DOM_NO_ERR &&
		    ns != NULL) {
			size_t k = dom_string_byte_length(ns);

			if (k >= sizeof(buf)) { k = sizeof(buf) - 1; }
			memcpy(buf, dom_string_data(ns), k);
			buf[k] = '\0';
			dom_string_unref(ns);
		}
	}
	report("a parsed <svg> is in the SVG namespace",
	       strcmp(buf, "http://www.w3.org/2000/svg") == 0, buf);
	if (a != NULL) { dom_node_unref(a); }

	dom_node_unref(table);
	dom_node_unref(html);
	dom_node_unref(div);
}

/* Not from html5test: the same missing context element, in the shape real
 * pages hit every day. A table body filled from a template string is the
 * single most common innerHTML in the wild after plain divs. */
static void real_world_tests(void)
{
	dom_node *tbody = make_element("tbody");
	dom_node *tr = make_element("tr");
	dom_node *sel = make_element("select");
	dom_node *ul = make_element("ul");
	dom_node *a;
	char buf[64];

	puts("");
	puts("-- innerHTML in a context that is not <div>");

	set_inner_html(tbody, "<tr><td>x</td></tr>");
	a = first_child(tbody);
	report("tbody.innerHTML = '<tr>...' keeps the row",
	       (a != NULL) &&
	       strcmp(node_name(a, buf, sizeof(buf)), "TR") == 0, buf);
	if (a != NULL) { dom_node_unref(a); }

	set_inner_html(tr, "<td>x</td>");
	a = first_child(tr);
	report("tr.innerHTML = '<td>x' keeps the cell",
	       (a != NULL) &&
	       strcmp(node_name(a, buf, sizeof(buf)), "TD") == 0, buf);
	if (a != NULL) { dom_node_unref(a); }

	set_inner_html(sel, "<option>a</option>");
	a = first_child(sel);
	report("select.innerHTML = '<option>' keeps the option",
	       (a != NULL) &&
	       strcmp(node_name(a, buf, sizeof(buf)), "OPTION") == 0, buf);
	if (a != NULL) { dom_node_unref(a); }

	set_inner_html(ul, "<li>a</li>");
	a = first_child(ul);
	report("ul.innerHTML = '<li>a' keeps the item",
	       (a != NULL) &&
	       strcmp(node_name(a, buf, sizeof(buf)), "LI") == 0, buf);
	if (a != NULL) { dom_node_unref(a); }

	dom_node_unref(ul);
	dom_node_unref(sel);
	dom_node_unref(tr);
	dom_node_unref(tbody);
}

/* ---- driver ------------------------------------------------------------ */

int main(void)
{
	dom_hubbub_parser_params params;
	dom_hubbub_parser *parser = NULL;
	dom_hubbub_error err;
	static const char *page = "<!DOCTYPE html><html><body></body></html>";

	params.enc = "UTF-8";
	params.fix_enc = true;
	params.enable_script = false;
	params.msg = NULL;
	params.script = NULL;
	params.ctx = NULL;
	params.daf = NULL;

	err = dom_hubbub_parser_create(&params, &parser, &doc);
	if (err != DOM_HUBBUB_OK) {
		fprintf(stderr, "cannot create a parser (%d)\n", (int) err);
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

	tokeniser_tests();
	tree_tests();
	real_world_tests();
	adopt_tests();

	printf("\n%d of %d assertions failed\n", failures, total);

	return failures != 0;
}
