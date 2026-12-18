/* Host harness for libdom.
 *
 * libdom is the most heavily modified library in this port and had no test of
 * any kind: live collections, the element/attribute helpers, the form-control
 * dirty flags and the table collections were all only ever exercised by
 * booting ColibriOS and looking at a page. The upstream DOM TS cannot run
 * here -- its generator needs XML::Parser::PerlSAX, XML::XPath and Switch
 * from CPAN, and half of it loads documents through the libxml2 binding -- so
 * this parses HTML from a string through the hubbub binding (no libxml2, no
 * files, no network) and checks the DOM from C.
 *
 * The form-control section is deliberately thorough: form_reset() in the
 * browser is built directly on these dirty-flag calls, and a fixture failing
 * in the guest cannot say whether the DOM primitive or its caller is at
 * fault. Here it can.
 *
 * Build & run:
 *   ./build-domtest.sh && ./domtest.exe
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dom/dom.h>
#include <dom/html/html_document.h>
#include <parser.h>

static int fails;
static int checks;

static void ok(int cond, const char *what)
{
	checks++;
	printf("  %s %s\n", cond ? "ok  " : "FAIL", what);
	if (!cond)
		fails++;
}

static void okv(int cond, const char *what, const char *got)
{
	checks++;
	printf("  %s %-50s %s\n", cond ? "ok  " : "FAIL", what, got);
	if (!cond)
		fails++;
}

static void okn(int cond, const char *what, long got)
{
	char b[32];

	sprintf(b, "%ld", got);
	okv(cond, what, b);
}

/* --- plumbing ----------------------------------------------------------- */

static void msg_stub(uint32_t severity, void *ctx, const char *msg, ...)
{
	(void) severity; (void) ctx; (void) msg;
}

/** Parse \a html into a fresh document, or NULL. */
static dom_document *parse(const char *html)
{
	dom_hubbub_parser_params params;
	dom_hubbub_parser *parser = NULL;
	dom_document *doc = NULL;
	dom_hubbub_error err;

	params.enc = "UTF-8";
	params.fix_enc = true;
	params.enable_script = false;
	params.script = NULL;
	params.msg = msg_stub;
	params.ctx = NULL;
	params.daf = NULL;

	err = dom_hubbub_parser_create(&params, &parser, &doc);
	if (err != DOM_HUBBUB_OK)
		return NULL;

	err = dom_hubbub_parser_parse_chunk(parser, (const uint8_t *) html,
			strlen(html));
	if (err != DOM_HUBBUB_OK) {
		dom_hubbub_parser_destroy(parser);
		return NULL;
	}

	err = dom_hubbub_parser_completed(parser);
	dom_hubbub_parser_destroy(parser);
	if (err != DOM_HUBBUB_OK)
		return NULL;

	return doc;
}

static dom_string *S(const char *s)
{
	dom_string *r = NULL;

	if (dom_string_create((const uint8_t *) s, strlen(s), &r) != DOM_NO_ERR)
		return NULL;
	return r;
}

/** The element with the given id, or NULL. The caller unrefs. */
static dom_element *by_id(dom_document *doc, const char *id)
{
	dom_string *s = S(id);
	dom_element *el = NULL;

	if (s == NULL)
		return NULL;
	dom_document_get_element_by_id(doc, s, &el);
	dom_string_unref(s);

	return el;
}

static const char *str(dom_string *s)
{
	return s == NULL ? "(null)" : dom_string_data(s);
}

static bool streq(dom_string *s, const char *want)
{
	return s != NULL && strcmp(dom_string_data(s), want) == 0;
}

static uint32_t tags(dom_document *doc, const char *name)
{
	dom_string *s = S(name);
	dom_nodelist *list = NULL;
	uint32_t len = 0;

	if (s == NULL)
		return 0;
	if (dom_document_get_elements_by_tag_name(doc, s, &list) == DOM_NO_ERR &&
	    list != NULL) {
		dom_nodelist_get_length(list, &len);
		dom_nodelist_unref(list);
	}
	dom_string_unref(s);

	return len;
}

/* --- the document under test -------------------------------------------- */

static const char DOC[] =
	"<!DOCTYPE html><html><head><title>dom harness</title></head>"
	"<body>"
	"<div id='wrap' class='a b'>"
	"<p id='p1' class='b'>one</p>"
	"<p id='p2'>two</p>"
	"</div>"
	"<form id='f'>"
	"<input id='txt' type='text' name='who' value='initial'>"
	"<input id='cb' type='checkbox' name='cb' checked>"
	"<select id='sel' name='lang'>"
	"<option id='o1' value='ru'>Russian</option>"
	"<option id='o2' value='en' selected>English</option>"
	"</select>"
	"<textarea id='ta' name='note'>note text</textarea>"
	"</form>"
	"<table id='t'>"
	"<tr id='r1'><td>a</td><td>b</td></tr>"
	"<tr id='r2'><td>c</td></tr>"
	"</table>"
	"</body></html>";

/* --- checks ------------------------------------------------------------- */

static void check_document(dom_document *doc)
{
	dom_string *title = NULL;
	dom_element *el;

	printf("document:\n");
	dom_html_document_get_title(doc, &title);
	okv(streq(title, "dom harness"), "document.title", str(title));
	if (title != NULL)
		dom_string_unref(title);

	el = by_id(doc, "p2");
	ok(el != NULL, "getElementById finds a mid-document element");
	if (el != NULL)
		dom_node_unref(el);

	el = by_id(doc, "nosuch");
	ok(el == NULL, "getElementById of an absent id is NULL");
	if (el != NULL)
		dom_node_unref(el);
}

static void check_attrs(dom_document *doc)
{
	dom_element *wrap = by_id(doc, "wrap");
	dom_string *v = NULL, *name;
	bool has = false;

	printf("element attributes and classes:\n");
	if (wrap == NULL) {
		ok(false, "#wrap is there at all");
		return;
	}

	name = S("class");
	dom_element_get_attribute(wrap, name, &v);
	okv(streq(v, "a b"), "getAttribute(class)", str(v));
	if (v != NULL)
		dom_string_unref(v);

	dom_element_has_attribute(wrap, name, &has);
	ok(has, "hasAttribute(class)");
	dom_string_unref(name);

	name = S("data-x");
	dom_element_has_attribute(wrap, name, &has);
	ok(!has, "hasAttribute of an absent attribute is false");

	/* set / read back / remove: the path a script takes, and the one the
	 * attribute-name bloom has to stay in step with. */
	v = S("42");
	dom_element_set_attribute(wrap, name, v);
	dom_string_unref(v);
	v = NULL;
	dom_element_get_attribute(wrap, name, &v);
	okv(streq(v, "42"), "setAttribute then getAttribute", str(v));
	if (v != NULL)
		dom_string_unref(v);
	dom_element_has_attribute(wrap, name, &has);
	ok(has, "hasAttribute after setAttribute");
	dom_element_remove_attribute(wrap, name);
	dom_element_has_attribute(wrap, name, &has);
	ok(!has, "hasAttribute after removeAttribute");
	dom_string_unref(name);

	/* has_class is libdom's hottest call in this port. Note it takes an
	 * INTERNED lwc_string, not a dom_string, and the macro casts without
	 * checking -- hand it the wrong type and every class silently misses. */
	{
		static const char *const in[] = { "a", "b" };
		static const char *const out[] = { "c", "ab" };
		lwc_string *cls;
		size_t k;

		for (k = 0; k < sizeof(in) / sizeof(in[0]); k++) {
			if (lwc_intern_string(in[k], strlen(in[k]), &cls) !=
					lwc_error_ok)
				continue;
			dom_element_has_class(wrap, cls, &has);
			okv(has, "has_class finds a class the element carries",
			    in[k]);
			lwc_string_unref(cls);
		}
		for (k = 0; k < sizeof(out) / sizeof(out[0]); k++) {
			if (lwc_intern_string(out[k], strlen(out[k]), &cls) !=
					lwc_error_ok)
				continue;
			dom_element_has_class(wrap, cls, &has);
			okv(!has, "has_class says no to one it does not",
			    out[k]);
			lwc_string_unref(cls);
		}
	}

	dom_node_unref(wrap);
}

static void check_live_lists(dom_document *doc)
{
	dom_string *tag = S("p");
	dom_nodelist *list = NULL;
	dom_element *wrap = by_id(doc, "wrap");
	dom_element *fresh = NULL;
	uint32_t len = 0;

	printf("live collections:\n");
	if (dom_document_get_elements_by_tag_name(doc, tag, &list) != DOM_NO_ERR ||
	    list == NULL) {
		ok(false, "getElementsByTagName returned a list");
		dom_string_unref(tag);
		if (wrap != NULL)
			dom_node_unref(wrap);
		return;
	}

	dom_nodelist_get_length(list, &len);
	okn(len == 2, "getElementsByTagName('p').length", len);

	/* The whole point of the type: a list handed out earlier must see an
	 * insertion made later. */
	if (wrap != NULL &&
	    dom_document_create_element(doc, tag, &fresh) == DOM_NO_ERR &&
	    fresh != NULL) {
		dom_node *added = NULL;

		dom_node_append_child(wrap, fresh, &added);
		dom_nodelist_get_length(list, &len);
		okn(len == 3, "...and again after appending a third <p>", len);

		if (added != NULL) {
			dom_node *removed = NULL;

			dom_node_remove_child(wrap, added, &removed);
			dom_nodelist_get_length(list, &len);
			okn(len == 2, "...and back down after removing it", len);
			if (removed != NULL)
				dom_node_unref(removed);
			dom_node_unref(added);
		}
		dom_node_unref(fresh);
	} else {
		ok(false, "could not create a <p> to append");
	}

	dom_nodelist_unref(list);
	dom_string_unref(tag);
	if (wrap != NULL)
		dom_node_unref(wrap);

	okn(tags(doc, "input") == 2, "getElementsByTagName('input').length",
	    tags(doc, "input"));
	okn(tags(doc, "nosuchtag") == 0,
	    "an unknown tag name gives an empty list", tags(doc, "nosuchtag"));
}

static void check_form_controls(dom_document *doc)
{
	dom_html_input_element *txt =
		(dom_html_input_element *) by_id(doc, "txt");
	dom_html_input_element *cb =
		(dom_html_input_element *) by_id(doc, "cb");
	dom_html_option_element *o1 =
		(dom_html_option_element *) by_id(doc, "o1");
	dom_html_option_element *o2 =
		(dom_html_option_element *) by_id(doc, "o2");
	dom_html_text_area_element *ta =
		(dom_html_text_area_element *) by_id(doc, "ta");
	dom_string *v = NULL;
	bool flag = false;

	printf("form controls: value, checkedness, selectedness, and the resets:\n");
	if (txt == NULL || cb == NULL || o1 == NULL || o2 == NULL ||
	    ta == NULL) {
		ok(false, "every control in the fixture was found");
		goto out;
	}

	/* --- input value ------------------------------------------------ */
	dom_html_input_element_get_value(txt, &v);
	okv(streq(v, "initial"), "input.value reads the value attribute",
	    str(v));
	if (v != NULL)
		dom_string_unref(v);

	v = S("typed over");
	dom_html_input_element_set_value(txt, v);
	dom_string_unref(v);
	v = NULL;
	dom_html_input_element_get_value(txt, &v);
	okv(streq(v, "typed over"), "input.value reads back what was set",
	    str(v));
	if (v != NULL)
		dom_string_unref(v);

	/* Setting the value must NOT touch the content attribute: that is
	 * exactly what a reset goes back to. */
	v = NULL;
	{
		dom_string *name = S("value");

		dom_element_get_attribute((dom_element *) txt, name, &v);
		dom_string_unref(name);
	}
	okv(streq(v, "initial"), "...without disturbing the value ATTRIBUTE",
	    str(v));
	if (v != NULL)
		dom_string_unref(v);

	dom_html_input_element_reset_value(txt);
	v = NULL;
	dom_html_input_element_get_value(txt, &v);
	okv(streq(v, "initial"),
	    "reset_value undirties it back to the attribute", str(v));
	if (v != NULL)
		dom_string_unref(v);

	/* --- input checkedness ------------------------------------------ */
	dom_html_input_element_get_checked(cb, &flag);
	ok(flag, "input.checked follows the checked attribute");

	dom_html_input_element_set_checked(cb, false);
	dom_html_input_element_get_checked(cb, &flag);
	ok(!flag, "input.checked reads back what was set");

	dom_html_input_element_reset_checked(cb);
	dom_html_input_element_get_checked(cb, &flag);
	ok(flag, "reset_checked undirties it back to the attribute");

	/* --- option selectedness ---------------------------------------- */
	dom_html_option_element_get_selected(o2, &flag);
	ok(flag, "option.selected follows the selected attribute");
	dom_html_option_element_get_selected(o1, &flag);
	ok(!flag, "...and the unmarked one is not selected");

	dom_html_option_element_set_selected(o1, true);
	dom_html_option_element_get_selected(o1, &flag);
	ok(flag, "option.selected reads back what was set");

	dom_html_option_element_reset_selected(o1);
	dom_html_option_element_get_selected(o1, &flag);
	ok(!flag, "reset_selected undirties it back to the attribute");
	dom_html_option_element_reset_selected(o2);
	dom_html_option_element_get_selected(o2, &flag);
	ok(flag, "...and leaves the marked option selected");

	/* --- textarea value --------------------------------------------- */
	v = NULL;
	dom_html_text_area_element_get_value(ta, &v);
	okv(streq(v, "note text"), "textarea.value is its text content",
	    str(v));
	if (v != NULL)
		dom_string_unref(v);

	v = S("edited");
	dom_html_text_area_element_set_value(ta, v);
	dom_string_unref(v);
	v = NULL;
	dom_html_text_area_element_get_value(ta, &v);
	okv(streq(v, "edited"), "textarea.value reads back what was set",
	    str(v));
	if (v != NULL)
		dom_string_unref(v);

	dom_html_text_area_element_reset_value(ta);
	v = NULL;
	dom_html_text_area_element_get_value(ta, &v);
	okv(streq(v, "note text"),
	    "reset_value undirties it back to the markup", str(v));
	if (v != NULL)
		dom_string_unref(v);

out:
	if (txt != NULL) dom_node_unref(txt);
	if (cb != NULL) dom_node_unref(cb);
	if (o1 != NULL) dom_node_unref(o1);
	if (o2 != NULL) dom_node_unref(o2);
	if (ta != NULL) dom_node_unref(ta);
}

static void check_form_elements(dom_document *doc)
{
	dom_html_form_element *f = (dom_html_form_element *) by_id(doc, "f");
	dom_html_collection *els = NULL;
	uint32_t len = 0;

	printf("form.elements:\n");
	if (f == NULL) {
		ok(false, "the form was found");
		return;
	}

	if (dom_html_form_element_get_elements(f, &els) == DOM_NO_ERR &&
	    els != NULL) {
		dom_html_collection_get_length(els, &len);
		/* text, checkbox, select, textarea */
		okn(len == 4, "form.elements.length", len);
		dom_html_collection_unref(els);
	} else {
		ok(false, "form.elements came back");
	}

	dom_node_unref(f);
}

static void check_tables(dom_document *doc)
{
	dom_html_table_element *t = (dom_html_table_element *) by_id(doc, "t");
	dom_html_table_row_element *r1 =
		(dom_html_table_row_element *) by_id(doc, "r1");
	dom_html_collection *c = NULL;
	uint32_t len = 0;

	printf("table collections:\n");
	if (t == NULL || r1 == NULL) {
		ok(false, "the table and its first row were found");
		goto out;
	}

	if (dom_html_table_element_get_rows(t, &c) == DOM_NO_ERR && c != NULL) {
		dom_html_collection_get_length(c, &len);
		okn(len == 2, "table.rows.length", len);
		dom_html_collection_unref(c);
		c = NULL;
	} else {
		ok(false, "table.rows came back");
	}

	if (dom_html_table_row_element_get_cells(r1, &c) == DOM_NO_ERR &&
	    c != NULL) {
		dom_html_collection_get_length(c, &len);
		okn(len == 2, "row.cells.length", len);
		dom_html_collection_unref(c);
	} else {
		ok(false, "row.cells came back");
	}

out:
	if (t != NULL) dom_node_unref(t);
	if (r1 != NULL) dom_node_unref(r1);
}

/* Tearing a document down must not re-enter itself.
 *
 * Detach a child and put it straight back: nothing takes it off the
 * document's pending list (_dom_node_remove_pending() has no callers), so it
 * is a child AND pending at once. Destroying it from the document's own
 * child walk then runs the tail of _dom_node_finalise(), which takes it off
 * the pending list and calls _dom_document_try_destroy() -- landing back in
 * the document teardown while the first one is still walking.
 *
 * That used to meet the same children a second time and finalise them twice.
 * With a <!DOCTYPE> in the document it unreffed public_id and system_id
 * twice and page-faulted on freed strings, at a random point in whatever
 * page happened to be unloading.
 *
 * Be clear about what this proves: the same case passes against the UNFIXED
 * libdom too, because whether re-reading a freed node hurts depends on the
 * allocator, and the host's is forgiving where the guest's is not. It walks
 * the path and asserts we come out the other side; the fault itself was only
 * ever caught in the guest, from the crash dump in logs/nsdbg.txt.
 */
static void check_teardown_reentry(void)
{
	dom_document *doc = parse(DOC);
	dom_element *wrap;
	dom_node *p1 = NULL, *out = NULL, *back = NULL;

	printf("document teardown:
");
	if (doc == NULL) {
		ok(false, "the document parsed");
		return;
	}

	wrap = by_id(doc, "wrap");
	p1 = (dom_node *) by_id(doc, "p1");
	if (wrap == NULL || p1 == NULL) {
		ok(false, "#wrap and #p1 are there");
		if (wrap != NULL) dom_node_unref(wrap);
		if (p1 != NULL) dom_node_unref(p1);
		dom_node_unref(doc);
		return;
	}

	dom_node_remove_child(wrap, p1, &out);
	dom_node_append_child(wrap, p1, &back);
	ok(back != NULL, "a detached child goes back into the tree");

	if (back != NULL) dom_node_unref(back);
	if (out != NULL) dom_node_unref(out);
	dom_node_unref(p1);
	dom_node_unref(wrap);

	/* The teardown itself is the test. */
	dom_node_unref(doc);
	ok(true, "destroying the document did not re-enter its own walk");
}


/* A foreign element with an HTML name must not stop an end tag.
 *
 * hubbub types stack entries by tag name alone, so SVG's <image> is IMAGE,
 * and the generic end-tag walk took it for a special element: behind an
 * unclosed <image> (lit writes it without the slash) the </svg> and </span>
 * were ignored and the next <span> broke out of foreign content into the
 * span holding the <svg> -- reddit's author names drawn inside the avatar
 * (2026-09-11). The name has to come out as the outer span's sibling.
 */
static void check_foreign_end_tags(void)
{
	static const char html[] =
		"<!DOCTYPE html><html><body><div id='row'>"
		"<span id='av'><svg viewBox='0 0 1 1'><defs></defs> "
		"<image href='x.png' height='100%'> </svg></span>"
		"<span id='name'>u/x</span></div></body></html>";
	dom_document *doc = parse(html);
	dom_element *name = NULL;
	dom_node *parent = NULL;
	dom_string *id = NULL;

	printf("end tags behind a foreign <image>:\n");
	if (doc == NULL) {
		ok(0, "document parsed");
		return;
	}

	name = by_id(doc, "name");
	ok(name != NULL, "the name span exists");
	if (name != NULL) {
		dom_node_get_parent_node(name, &parent);
		if (parent != NULL)
			dom_element_get_attribute(parent, S("id"), &id);
		okv(streq(id, "row"), "its parent is the row, not the avatar",
		    str(id));
		if (id != NULL)
			dom_string_unref(id);
		if (parent != NULL)
			dom_node_unref(parent);
		dom_node_unref(name);
	}
	dom_node_unref(doc);
}


/* `svg.innerHTML = '<path/><path/>'` gives two sibling paths.
 *
 * The fragment context used to be HTML whatever the element was, so the
 * markup went "in body", the self-closing slash was ignored and the second
 * path came out INSIDE the first -- spotify's search and "Install App" icons
 * drew only their first path (2026-09-15).
 */
static void check_svg_fragment_context(void)
{
	static const char markup[] = "<path d='a'/><path d='b'/>";
	dom_document *doc = parse("<!DOCTYPE html><html><body></body></html>");
	dom_hubbub_parser_params params;
	dom_hubbub_parser *parser = NULL;
	dom_document_fragment *frag = NULL;
	dom_node *root = NULL, *first = NULL, *inner = NULL, *second = NULL;

	printf("svg.innerHTML with self-closing paths:\n");
	if (doc == NULL) {
		ok(0, "document parsed");
		return;
	}
	memset(&params, 0, sizeof(params));
	params.enc = "UTF-8";
	params.fix_enc = true;

	if (dom_hubbub_fragment_parser_create_in_context_ns(&params, doc,
			S("svg"), S("http://www.w3.org/2000/svg"),
			&parser, &frag) != DOM_HUBBUB_OK) {
		ok(0, "fragment parser created");
		dom_node_unref(doc);
		return;
	}
	dom_hubbub_parser_parse_chunk(parser, (const uint8_t *) markup,
			sizeof(markup) - 1);
	dom_hubbub_parser_completed(parser);

	dom_node_get_first_child(frag, &root);
	if (root != NULL)
		dom_node_get_first_child(root, &first);
	ok(first != NULL, "the first path exists");
	if (first != NULL) {
		dom_node_get_first_child(first, &inner);
		ok(inner == NULL, "the first path has no children");
		dom_node_get_next_sibling(first, &second);
		ok(second != NULL, "the second path is its sibling");
	}

	if (second != NULL) dom_node_unref(second);
	if (inner != NULL) dom_node_unref(inner);
	if (first != NULL) dom_node_unref(first);
	if (root != NULL) dom_node_unref(root);
	dom_hubbub_parser_destroy(parser);
	dom_node_unref(frag);
	dom_node_unref(doc);
}


/* An SVG <style> is a document stylesheet, and libdom keeps it generic.
 *
 * The HTML parser puts everything inside an inline <svg> in the SVG
 * namespace, and _dom_html_document_create_element_ns() gives foreign
 * elements no dom_html_element_type at all -- so a browser that recognises
 * <style> by tag type walks straight past this one. Its rules still apply to
 * the whole document (webkit.org zeroes the <svg> holding its filter that
 * way, `svg{display:block;width:0;height:0}`), which is why css.c matches it
 * by namespace and local name instead. This pins both halves: the namespace
 * is the SVG one, the local name is "style", and the tag type is not
 * DOM_HTML_ELEMENT_TYPE_STYLE.
 */
static void check_foreign_style(void)
{
	static const char html[] =
		"<!DOCTYPE html><html><body>"
		"<svg xmlns='http://www.w3.org/2000/svg'>"
		"<style> svg { display: block; width: 0; height: 0; } </style>"
		"<filter id='f'></filter></svg>"
		"</body></html>";
	dom_document *doc = parse(html);
	dom_nodelist *list = NULL;
	dom_node *style = NULL;
	dom_string *s = NULL;
	uint32_t len = 0;

	printf("foreign <style>:\n");
	if (doc == NULL) {
		ok(0, "document parsed");
		return;
	}

	s = S("style");
	if (s != NULL &&
	    dom_document_get_elements_by_tag_name(doc, s, &list) == DOM_NO_ERR &&
	    list != NULL) {
		dom_nodelist_get_length(list, &len);
		dom_nodelist_item(list, 0, &style);
		dom_nodelist_unref(list);
	}
	if (s != NULL)
		dom_string_unref(s);

	okn(len == 1, "one <style> element", (long) len);
	if (style == NULL) {
		ok(0, "the <style> element was found");
		dom_node_unref(doc);
		return;
	}

	s = NULL;
	dom_node_get_namespace(style, &s);
	okv(streq(s, "http://www.w3.org/2000/svg"), "namespace is SVG", str(s));
	if (s != NULL)
		dom_string_unref(s);

	s = NULL;
	dom_node_get_local_name(style, &s);
	okv(streq(s, "style"), "local name is style", str(s));
	if (s != NULL)
		dom_string_unref(s);

	{
		dom_html_element_type tag = DOM_HTML_ELEMENT_TYPE_STYLE;

		dom_html_element_get_tag_type((dom_html_element *) style, &tag);
		okn(tag != DOM_HTML_ELEMENT_TYPE_STYLE,
		    "tag type does NOT say STYLE (hence the namespace check)",
		    (long) tag);
	}

	s = NULL;
	dom_node_get_text_content(style, &s);
	ok(s != NULL && strstr(dom_string_data(s), "display: block") != NULL,
	   "the CSS text survives the parse");
	if (s != NULL)
		dom_string_unref(s);

	dom_node_unref(style);
	dom_node_unref(doc);
}

/* Three libdom fixes from the 2026-09-27 review.
 *
 * replaceChild moved nodes in and out of the tree without retiring the id
 * index, so getElementById kept answering with the replaced (detached, soon
 * freed) node and could not find its replacement. An HTMLCollection rooted
 * at a childless element walked on into the root's siblings. And a dispatch
 * rejected for an empty type left the event flagged as in dispatch, so the
 * next dispatch of it failed with DISPATCH_REQUEST_ERR. */
static void check_review_fixes(void)
{
	dom_document *doc = parse("<!DOCTYPE html><html><body>"
			"<div id='host'><p id='old'>x</p></div>"
			"<div id='empty'></div> <div class='x'></div>"
			"</body></html>");
	dom_element *host = NULL, *old = NULL, *neu = NULL, *got = NULL;
	dom_element *empty = NULL;
	dom_string *tag = NULL, *idattr = NULL, *idval = NULL, *cls = NULL;
	dom_html_collection *coll = NULL;
	dom_event *evt = NULL;
	dom_string *none = NULL;
	dom_node *spare = NULL;
	uint32_t len = 99;
	bool success = false;
	dom_exception e1, e2;

	printf("review fixes (replaceChild, dispatch, collection root):\n");
	if (doc == NULL) {
		ok(false, "the review document parsed");
		return;
	}

	/* The new node gets its id first: an attribute write retires the
	 * index too, and would hide the bug. Then build the index, then
	 * replace -- nothing else may touch it in between. */
	tag = S("p");
	idattr = S("id");
	idval = S("neu");
	if (tag != NULL &&
	    dom_document_create_element(doc, tag, &neu) == DOM_NO_ERR &&
	    neu != NULL)
		dom_element_set_attribute(neu, idattr, idval);
	host = by_id(doc, "host");
	old = by_id(doc, "old");	/* builds the id index */
	if (host == NULL || old == NULL || neu == NULL ||
	    dom_node_replace_child(host, neu, old, &spare) != DOM_NO_ERR) {
		ok(false, "replaceChild ran");
	} else {
		got = by_id(doc, "old");
		ok(got == NULL, "getElementById finds no replaced node");
		if (got != NULL) { dom_node_unref(got); got = NULL; }
		got = by_id(doc, "neu");
		ok(got == neu, "getElementById finds the replacement");
		if (got != NULL) { dom_node_unref(got); got = NULL; }
	}

	none = S("");
	if (host != NULL && none != NULL &&
	    dom_event_create(&evt) == DOM_NO_ERR && evt != NULL &&
	    dom_event_init(evt, none, false, false) == DOM_NO_ERR) {
		e1 = dom_event_target_dispatch_event(host, evt, &success);
		e2 = dom_event_target_dispatch_event(host, evt, &success);
		okn(e1 == DOM_UNSPECIFIED_EVENT_TYPE_ERR,
				"an empty-type dispatch is rejected", e1);
		okn(e2 == DOM_UNSPECIFIED_EVENT_TYPE_ERR,
				"...the same way the second time", e2);
		dom_event_unref(evt);
	} else {
		ok(false, "an empty-type event was made");
	}

	empty = by_id(doc, "empty");
	cls = S("x");
	if (empty != NULL && cls != NULL &&
	    dom_html_collection_create_by_class_name((dom_node *) empty, cls,
			&coll) == DOM_NO_ERR && coll != NULL) {
		dom_node *item = NULL;

		dom_html_collection_get_length(coll, &len);
		okn(len == 0, "childless.getElementsByClassName stays inside",
				len);
		dom_html_collection_item(coll, 0, &item);
		ok(item == NULL, "...and item(0) is null");
		if (item != NULL)
			dom_node_unref(item);
		dom_html_collection_unref(coll);
	} else {
		ok(false, "a class collection on an empty root came back");
	}

	if (spare != NULL) dom_node_unref(spare);
	if (neu != NULL) dom_node_unref(neu);
	if (old != NULL) dom_node_unref(old);
	if (host != NULL) dom_node_unref(host);
	if (empty != NULL) dom_node_unref(empty);
	if (tag != NULL) dom_string_unref(tag);
	if (idattr != NULL) dom_string_unref(idattr);
	if (idval != NULL) dom_string_unref(idval);
	if (cls != NULL) dom_string_unref(cls);
	if (none != NULL) dom_string_unref(none);
	dom_node_unref(doc);
}

int main(void)
{
	dom_document *doc;

	/* Unbuffered: a crash then still shows how far the checks got. */
	setvbuf(stdout, NULL, _IONBF, 0);
	doc = parse(DOC);

	if (doc == NULL) {
		printf("FAILED the document did not parse\n");
		return 1;
	}

	check_document(doc);
	check_attrs(doc);
	check_live_lists(doc);
	check_form_controls(doc);
	check_form_elements(doc);
	check_tables(doc);
	check_foreign_style();
	check_foreign_end_tags();
	check_svg_fragment_context();
	check_review_fixes();

	dom_node_unref(doc);
	doc = NULL;
	check_teardown_reentry();

	printf("\n%s (%d of %d checks failed)\n",
	       fails ? "FAILED" : "PASS", fails, checks);
	return fails != 0;
}
