/* Host harness: does dom_element's attribute COUNT stay in step with its list?
 *
 * NamedNodeMap.length used to walk the circular dom_attr_list every time it
 * was asked, which is once per step of every `for (const a of el.attributes)`.
 * It is a stored counter now (element->n_attributes), maintained by
 * _dom_element_attr_list_add() and _dom_element_attr_list_remove().
 *
 * A stored count is only ever as good as its bookkeeping, and the failure mode
 * is silent: the number drifts, and much later an iteration stops early or
 * runs off the end. So this harness does not test `length` against an expected
 * number -- it tests it against the LIST, by walking the list itself after
 * every single mutation and demanding the two agree. Anything that can add or
 * remove an attribute is exercised: setAttribute over new and existing names,
 * removeAttribute of present and absent names, the *NS forms, the Attr-node
 * forms (setAttributeNode / removeAttributeNode), parsing a document full of
 * attributes, and cloning an element.
 *
 * Build & run:
 *   ./build-attrtest.sh && ./attrtest.exe
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <dom/dom.h>
#include <dom/bindings/hubbub/parser.h>

/* The counter and the list live in libdom's private element header. Reaching
 * into it is the point: the harness has to see both halves to compare them. */
#include "core/element.h"

static int fails;
static int checks;

static dom_string *str(const char *s)
{
	dom_string *d = NULL;

	if (dom_string_create((const uint8_t *) s, strlen(s), &d) != DOM_NO_ERR)
		exit(2);
	return d;
}

/** Count the attributes by walking them, independently of the counter.
 *
 * `dom_attr_list` is private to element.c, so the walk goes through
 * NamedNodeMap::item(), which still traverses the list for real
 * (attributes_item -> _dom_element_attr_list_get_by_index). That makes it an
 * independent answer AND the exact path nsListIterator now relies on: it stops
 * when item() returns NULL rather than when an index reaches a length.
 */
static unsigned int walk_count(dom_element *e)
{
	dom_namednodemap *map = NULL;
	unsigned int n = 0;

	if (dom_node_get_attributes(e, &map) != DOM_NO_ERR || map == NULL)
		return 0;

	while (n < 10000) {
		dom_node *node = NULL;

		if (dom_namednodemap_item(map, n, &node) != DOM_NO_ERR ||
		    node == NULL)
			break;
		dom_node_unref(node);
		n++;
	}

	dom_namednodemap_unref(map);
	return n;
}

/** The attribute-name bloom (element->attr_bloom) against the LIST.
 *
 * Same contract as the class bloom: MAYBE is fine, NO where the list says
 * yes is the failure. Every attribute the element carries must read present
 * through hasAttribute() (which consults the bloom first), and a name that
 * matches nothing in the list -- caselessly, the wider mode -- must read
 * absent. Exercised through the public API so the gate itself is on trial.
 */
static void check_attr_bloom(dom_element *e, const char *what)
{
	static const char *const strangers[] = {
		"nope", "data-миссинг", "AXIS", "hreff", "xlink:href",
		"onmadeup"
	};
	dom_namednodemap *map = NULL;
	unsigned int n = 0;
	size_t k;

	checks++;

	if (dom_node_get_attributes(e, &map) == DOM_NO_ERR && map != NULL) {
		while (n < 10000) {
			dom_node *node = NULL;
			dom_string *nm = NULL;
			bool present = false;

			if (dom_namednodemap_item(map, n, &node) != DOM_NO_ERR ||
			    node == NULL)
				break;
			if (dom_node_get_node_name(node, &nm) == DOM_NO_ERR &&
			    nm != NULL) {
				dom_element_has_attribute(e, nm, &present);
				if (present == false) {
					fails++;
					printf("  FAIL %-38s own attr '%s' "
					       "reads absent\n", what,
					       dom_string_data(nm));
				}
				dom_string_unref(nm);
			}
			dom_node_unref(node);
			n++;
		}
		dom_namednodemap_unref(map);
	}

	for (k = 0; k < sizeof strangers / sizeof strangers[0]; k++) {
		dom_string *nm = str(strangers[k]);
		dom_string *got = NULL;
		bool present = false, in_list = false;
		unsigned int j;

		/* Present caselessly (or by qualified name) in the real list? */
		if (dom_node_get_attributes(e, &map) == DOM_NO_ERR &&
		    map != NULL) {
			for (j = 0; in_list == false; j++) {
				dom_node *node = NULL;
				dom_string *onm = NULL;

				if (dom_namednodemap_item(map, j, &node) !=
						DOM_NO_ERR || node == NULL)
					break;
				if (dom_node_get_node_name(node, &onm) ==
						DOM_NO_ERR && onm != NULL) {
					if (dom_string_caseless_isequal(nm,
							onm))
						in_list = true;
					dom_string_unref(onm);
				}
				dom_node_unref(node);
			}
			dom_namednodemap_unref(map);
		}

		dom_element_has_attribute(e, nm, &present);
		dom_element_get_attribute(e, nm, &got);
		if (got != NULL)
			dom_string_unref(got);

		if (in_list == false && (present || got != NULL)) {
			fails++;
			printf("  FAIL %-38s stranger '%s' reads present\n",
			       what, strangers[k]);
		}
		dom_string_unref(nm);
	}
}

/** The counter, the walk and NamedNodeMap.length must all say the same thing. */
static void check(dom_element *e, const char *what)
{
	unsigned int walked = walk_count(e);
	uint32_t stored = e->n_attributes;
	dom_namednodemap *map = NULL;
	uint32_t via_map = 0xffffffffu;
	bool has = false;

	check_attr_bloom(e, what);

	checks++;

	if (dom_node_get_attributes(e, &map) == DOM_NO_ERR && map != NULL) {
		dom_namednodemap_get_length(map, &via_map);
		dom_namednodemap_unref(map);
	}

	dom_node_has_attributes(e, &has);

	if (walked == stored && via_map == stored &&
	    has == (stored != 0)) {
		printf("  ok   %-38s n=%u\n", what, stored);
		return;
	}

	fails++;
	printf("  FAIL %-38s list=%u counter=%u map.length=%u "
	       "hasAttributes=%d\n",
	       what, walked, (unsigned) stored, (unsigned) via_map, (int) has);
}

/** The class bloom (element->class_bloom) against the class LIST.
 *
 * Same shape as check() above and for the same reason: the filter is a
 * stored summary of a list, so the failure mode is silent drift, and the
 * only honest test is to ask the list.
 *
 * The filter is allowed to say MAYBE -- the exact scan behind it settles
 * those -- but never NO where the list says yes. So: every class the
 * element carries must read present, and a name that matches nothing in
 * the list (caselessly, which is the wider of the two matching modes) must
 * read absent. Mixed-case names are in the pool on purpose: the filter
 * hashes caselessly, and hashing it any other way turns a legitimate
 * quirks-mode match into a wrong answer rather than a slow one.
 */
static void check_classes(dom_element *e, const char *what)
{
	static const char *const strangers[] = {
		"nope", "atm_zz_none", "Alpha", "ALPHA", "bet", "betaa",
		"gamma", "", "a b"
	};
	uint32_t i;
	size_t k;

	checks++;

	for (i = 0; i < e->n_classes; i++) {
		bool m = false;

		dom_element_has_class(e, e->classes[i], &m);
		if (m == false) {
			fails++;
			printf("  FAIL %-38s own class '%s' reads absent\n",
			       what, lwc_string_data(e->classes[i]));
			return;
		}
	}

	for (k = 0; k < sizeof strangers / sizeof strangers[0]; k++) {
		lwc_string *n = NULL;
		bool m = false, in_list = false;
		uint32_t j;

		if (lwc_intern_string(strangers[k], strlen(strangers[k]),
				&n) != lwc_error_ok)
			continue;

		for (j = 0; j < e->n_classes && in_list == false; j++)
			lwc_string_caseless_isequal(n, e->classes[j],
					&in_list);

		dom_element_has_class(e, n, &m);
		lwc_string_unref(n);

		if (in_list == false && m != false) {
			fails++;
			printf("  FAIL %-38s '%s' reads present\n",
			       what, strangers[k]);
			return;
		}
	}

	printf("  ok   %-38s n_classes=%u bloom=%08x%08x\n", what,
	       (unsigned) e->n_classes,
	       (unsigned) e->class_bloom[1], (unsigned) e->class_bloom[0]);
}

static void set_attr(dom_element *e, const char *n, const char *v,
		const char *what)
{
	dom_string *dn = str(n), *dv = str(v);

	dom_element_set_attribute(e, dn, dv);
	dom_string_unref(dn);
	dom_string_unref(dv);
	check(e, what);
}

static void remove_attr(dom_element *e, const char *n, const char *what)
{
	dom_string *dn = str(n);

	dom_element_remove_attribute(e, dn);
	dom_string_unref(dn);
	check(e, what);
}

static void set_attr_ns(dom_element *e, const char *ns, const char *qn,
		const char *v, const char *what)
{
	dom_string *dns = str(ns), *dq = str(qn), *dv = str(v);

	dom_element_set_attribute_ns(e, dns, dq, dv);
	dom_string_unref(dns);
	dom_string_unref(dq);
	dom_string_unref(dv);
	check(e, what);
}

static void remove_attr_ns(dom_element *e, const char *ns, const char *ln,
		const char *what)
{
	dom_string *dns = str(ns), *dl = str(ln);

	dom_element_remove_attribute_ns(e, dns, dl);
	dom_string_unref(dns);
	dom_string_unref(dl);
	check(e, what);
}

/* --- the document -------------------------------------------------------- */

static dom_document *parse(const char *html)
{
	dom_hubbub_parser *parser = NULL;
	dom_hubbub_parser_params params;
	dom_document *doc = NULL;

	memset(&params, 0, sizeof(params));
	params.enc = NULL;
	params.fix_enc = true;
	params.enable_script = false;
	params.msg = NULL;
	params.script = NULL;
	params.ctx = NULL;
	params.daf = NULL;

	if (dom_hubbub_parser_create(&params, &parser, &doc) != DOM_HUBBUB_OK)
		exit(2);

	dom_hubbub_parser_parse_chunk(parser,
			(const uint8_t *) html, strlen(html));
	dom_hubbub_parser_completed(parser);
	dom_hubbub_parser_destroy(parser);

	return doc;
}

/** First element with the given tag name. */
static dom_element *first(dom_document *doc, const char *tag)
{
	dom_string *name = str(tag);
	dom_nodelist *list = NULL;
	dom_node *node = NULL;

	dom_document_get_elements_by_tag_name(doc, name, &list);
	dom_string_unref(name);
	if (list == NULL)
		return NULL;

	dom_nodelist_item(list, 0, &node);
	dom_nodelist_unref(list);

	return (dom_element *) node;
}

int main(void)
{
	dom_document *doc;
	dom_element *div, *body, *clone = NULL;
	dom_attr *attr = NULL, *old = NULL;
	dom_string *s;

	/* A parsed element arrives with its attributes already in place, so
	 * the count has to be right before anything here touches it. */
	doc = parse("<html><body>"
		    "<div id='d' class='a b' data-x='1' title='t' lang='en'>"
		    "</div></body></html>");

	body = first(doc, "body");
	div = first(doc, "div");
	if (body == NULL || div == NULL) {
		printf("SETUP FAIL: no body/div\n");
		return 2;
	}

	printf("parsed:\n");
	check(div, "5 attributes straight from the parser");
	check(body, "an element with none");

	printf("setAttribute:\n");
	set_attr(div, "role", "main", "add a 6th");
	set_attr(div, "role", "banner", "overwrite it (still 6)");
	set_attr(div, "hidden", "", "add an empty-valued one");

	printf("removeAttribute:\n");
	remove_attr(div, "role", "remove one that is there");
	remove_attr(div, "nosuch", "remove one that is not");
	remove_attr(div, "hidden", "remove the empty-valued one");

	printf("namespaced:\n");
	set_attr_ns(div, "http://www.w3.org/1999/xlink", "xlink:href", "#a",
		    "setAttributeNS");
	set_attr_ns(div, "http://www.w3.org/1999/xlink", "xlink:href", "#b",
		    "setAttributeNS again (no growth)");
	remove_attr_ns(div, "http://www.w3.org/1999/xlink", "href",
		       "removeAttributeNS");
	remove_attr_ns(div, "http://www.w3.org/1999/xlink", "href",
		       "removeAttributeNS of an absent one");

	printf("Attr nodes:\n");
	s = str("tabindex");
	dom_document_create_attribute(doc, s, &attr);
	dom_string_unref(s);
	if (attr == NULL) {
		printf("SETUP FAIL: no attr node\n");
		return 2;
	}
	dom_element_set_attribute_node(div, attr, &old);
	if (old != NULL)
		dom_node_unref(old);
	check(div, "setAttributeNode");

	old = NULL;
	dom_element_remove_attribute_node(div, attr, &old);
	if (old != NULL)
		dom_node_unref(old);
	check(div, "removeAttributeNode");
	dom_node_unref(attr);

	printf("clone:\n");
	dom_node_clone_node(div, false, (dom_node **) &clone);
	if (clone == NULL) {
		printf("SETUP FAIL: no clone\n");
		return 2;
	}
	check(clone, "the copy carries the count");
	check(div, "and the original is untouched");

	/* Strip the clone bare, one attribute at a time, the way React's
	 * hydration reset does: `while (l.length) removeAttributeNode(l[0])`.
	 * If the count and the list ever disagree, this is where it shows --
	 * either it stops with attributes left or it runs past empty. */
	printf("strip to empty:\n");
	{
		int guard = 0;
		uint32_t len = 0;
		dom_namednodemap *map = NULL;

		dom_node_get_attributes(clone, &map);
		while (map != NULL && guard++ < 100) {
			dom_node *node = NULL;

			dom_namednodemap_get_length(map, &len);
			if (len == 0)
				break;

			dom_namednodemap_item(map, 0, &node);
			if (node == NULL) {
				printf("  FAIL item(0) is NULL with "
				       "length=%u\n", (unsigned) len);
				fails++;
				break;
			}
			old = NULL;
			dom_element_remove_attribute_node(clone,
					(dom_attr *) node, &old);
			if (old != NULL)
				dom_node_unref(old);
			dom_node_unref(node);
			check(clone, "after one removeAttributeNode");
		}
		if (map != NULL)
			dom_namednodemap_unref(map);

		if (guard >= 100) {
			printf("  FAIL the strip loop did not terminate\n");
			fails++;
		}
	}

	printf("class bloom:\n");
	{
		dom_element *c2 = NULL;

		check_classes(div, "the parser's class='a b'");

		set_attr(div, "class", "Alpha beta GAMMA", "mixed case");
		check_classes(div, "mixed case");

		set_attr(div, "class", "Alpha beta GAMMA delta",
			 "one more class");
		check_classes(div, "one more class");

		set_attr(div, "class", "  spaced\tout\nover lines  ",
			 "whitespace-separated");
		check_classes(div, "whitespace-separated");

		set_attr(div, "class", "", "emptied");
		check_classes(div, "emptied");

		set_attr(div, "class", "back again", "re-set after empty");
		check_classes(div, "re-set after empty");

		if (dom_node_clone_node(div, true, (void *) &c2) ==
				DOM_NO_ERR && c2 != NULL) {
			check_classes(c2, "the clone carries the filter");
			dom_node_unref(c2);
		}

		remove_attr(div, "class", "class attribute removed");
		check_classes(div, "class attribute removed");
	}

	dom_node_unref(clone);
	dom_node_unref(div);
	dom_node_unref(body);
	dom_node_unref(doc);

	printf("\n%s (%d checks, %d failures)\n",
	       fails == 0 ? "PASS" : "FAILED", checks, fails);
	return fails != 0;
}
