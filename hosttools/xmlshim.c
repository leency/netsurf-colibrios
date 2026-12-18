/* dom_xml_parser_* implemented over libdom's HUBBUB binding, for the host
 * harnesses.
 *
 * libsvgtiny parses through libdom's XML binding, whose two implementations
 * need expat or libxml2 -- neither of which the bundled tcc has. The hubbub
 * binding is already compiled for these harnesses (build-svgparse.sh uses it),
 * and hubbub's error-tolerant parse is perfectly adequate for reading an SVG's
 * attributes and structure, which is all the shape dump inspects.
 *
 * Caveat, and the reason this lives in hosttools rather than the library:
 * hubbub is an HTML parser, so it lowercases element names and wraps the
 * document in <html><head></head><body> (see svgparsetest.c, which exists
 * because of exactly that). svgtiny compares tag names case-insensitively and
 * finds the root by document element, so it copes -- but a harness result that
 * hinges on case or on the root's identity should be double-checked against
 * the real build.
 */
#include <stdlib.h>
#include <string.h>

#include <dom/dom.h>
#include <dom/bindings/hubbub/parser.h>
#include <dom/bindings/xml/xmlparser.h>

struct dom_xml_parser {
	dom_hubbub_parser *hubbub;
	dom_document **document;
};

/**
 * Promote the first <svg> element to document element.
 *
 * hubbub fabricates <html><head></head><body> around whatever it is handed, so
 * the document element is <html> and svgtiny_parse() bails with
 * svgtiny_SVG_ERROR before it looks at anything. Lift the <svg> out of the body
 * and hang it off the document in place of <html>.
 */
static void xmlshim_promote_svg(dom_document *doc)
{
	dom_string *name = NULL;
	dom_nodelist *list = NULL;
	dom_element *root = NULL, *svg = NULL;
	dom_node *parent = NULL, *unused = NULL;
	uint32_t len = 0;

	if (doc == NULL)
		return;
	if (dom_document_get_document_element(doc, &root) != DOM_NO_ERR ||
			root == NULL)
		return;

	if (dom_string_create_interned((const uint8_t *) "svg", 3, &name) !=
			DOM_NO_ERR)
		goto out;
	if (dom_document_get_elements_by_tag_name(doc, name, &list) !=
			DOM_NO_ERR || list == NULL)
		goto out;
	if (dom_nodelist_get_length(list, &len) != DOM_NO_ERR || len == 0)
		goto out;
	if (dom_nodelist_item(list, 0, (dom_node **) (void *) &svg) !=
			DOM_NO_ERR || svg == NULL)
		goto out;
	if ((dom_node *) svg == (dom_node *) root)
		goto out;

	if (dom_node_get_parent_node((dom_node *) svg, &parent) == DOM_NO_ERR &&
			parent != NULL) {
		if (dom_node_remove_child(parent, (dom_node *) svg,
				&unused) == DOM_NO_ERR && unused != NULL)
			dom_node_unref(unused);
		dom_node_unref(parent);
	}

	unused = NULL;
	if (dom_node_remove_child((dom_node *) doc, (dom_node *) root,
			&unused) == DOM_NO_ERR && unused != NULL)
		dom_node_unref(unused);

	unused = NULL;
	if (dom_node_append_child((dom_node *) doc, (dom_node *) svg,
			&unused) == DOM_NO_ERR && unused != NULL)
		dom_node_unref(unused);

out:
	if (svg != NULL)
		dom_node_unref(svg);
	if (list != NULL)
		dom_nodelist_unref(list);
	if (name != NULL)
		dom_string_unref(name);
	dom_node_unref(root);
}

dom_xml_parser *dom_xml_parser_create(const char *enc, const char *int_enc,
		dom_msg msg, void *mctx, dom_document **document)
{
	dom_xml_parser *p = calloc(1, sizeof(*p));
	dom_hubbub_parser_params params;

	(void) int_enc;

	if (p == NULL)
		return NULL;

	memset(&params, 0, sizeof(params));
	params.enc = enc;
	params.fix_enc = true;
	params.enable_script = false;
	params.msg = msg;
	params.script = NULL;
	params.ctx = mctx;
	params.daf = NULL;

	p->document = document;

	if (dom_hubbub_parser_create(&params, &p->hubbub, document) !=
			DOM_HUBBUB_OK) {
		free(p);
		return NULL;
	}

	return p;
}

void dom_xml_parser_destroy(dom_xml_parser *parser)
{
	if (parser == NULL)
		return;
	dom_hubbub_parser_destroy(parser->hubbub);
	free(parser);
}

dom_xml_error dom_xml_parser_parse_chunk(dom_xml_parser *parser,
		uint8_t *data, size_t len)
{
	if (dom_hubbub_parser_parse_chunk(parser->hubbub, data, len) !=
			DOM_HUBBUB_OK)
		return DOM_XML_EXTERNAL_ERR;
	return DOM_XML_OK;
}

dom_xml_error dom_xml_parser_completed(dom_xml_parser *parser)
{
	if (dom_hubbub_parser_completed(parser->hubbub) != DOM_HUBBUB_OK)
		return DOM_XML_EXTERNAL_ERR;
	xmlshim_promote_svg(*parser->document);
	return DOM_XML_OK;
}
