/*
 * This file is part of libdom.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2007 John-Mark Bell <jmb@netsurf-browser.org>
 * Copyright 2009 Bo Yang <struggleyb.nku@gmail.com>
 * Copyright 2012 Daniel Silverstone <dsilvers@netsurf-browser.org>
 */

#include <stdio.h>
#include <string.h>

#include <hubbub/errors.h>
#include <hubbub/hubbub.h>
#include <hubbub/parser.h>

#include <dom/dom.h>

#include "parser.h"
#include "utils.h"

#include "core/document.h"
#include "core/element.h"
#include "core/string.h"
#include "core/node.h"

#include "html/html_document.h"
#include "html/html_button_element.h"
#include "html/html_input_element.h"
#include "html/html_select_element.h"
#include "html/html_text_area_element.h"

#include <libwapcaplet/libwapcaplet.h>

/**
 * libdom Hubbub parser context
 */
struct dom_hubbub_parser {
	hubbub_parser *parser;		/**< Hubbub parser instance */
	hubbub_tree_handler tree_handler;
					/**< Hubbub parser tree handler */

	struct dom_document *doc;	/**< DOM Document we're building within */

	dom_hubbub_encoding_source encoding_source;
					/**< The document's encoding source */
	const char *encoding; 		/**< The document's encoding */

	bool complete;			/**< Indicate stream completion */

	dom_msg msg;		/**< Informational messaging function */

	dom_script script;      /**< Script callback function */

	void *mctx;		/**< Pointer to client data */
};

/* Forward declaration to break reference loop */
static hubbub_error add_attributes(void *parser, void *node,
		const hubbub_attribute *attributes, uint32_t n_attributes);





/*--------------------- The callbacks definitions --------------------*/
static hubbub_error create_comment(void *parser, const hubbub_string *data,
		void **result)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;
	dom_exception err;
	dom_string *str;
	struct dom_comment *comment;

	*result = NULL;

	err = dom_string_create(data->ptr, data->len, &str);
	if (err != DOM_NO_ERR) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Can't create comment node text");
		return HUBBUB_UNKNOWN;
	}

	err = dom_document_create_comment(dom_parser->doc, str, &comment);
	if (err != DOM_NO_ERR) {
		dom_string_unref(str);
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Can't create comment node with text '%.*s'",
				data->len, data->ptr);
		return HUBBUB_UNKNOWN;
	}

	*result = comment;

	dom_string_unref(str);

	return HUBBUB_OK;
}

static char *parser_strndup(const char *s, size_t n)
{
	size_t len;
	char *s2;

	for (len = 0; len != n && s[len] != '\0'; len++)
		continue;

	s2 = malloc(len + 1);
	if (s2 == NULL)
		return NULL;

	memcpy(s2, s, len);
	s2[len] = '\0';
	return s2;
}

static hubbub_error create_doctype(void *parser, const hubbub_doctype *doctype,
		void **result)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;
	dom_exception err;
	char *qname, *public_id = NULL, *system_id = NULL;
	struct dom_document_type *dtype;

	*result = NULL;

	qname = parser_strndup((const char *) doctype->name.ptr,
			(size_t) doctype->name.len);
	if (qname == NULL) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Can't create doctype name");
		goto fail;
	}

	if (doctype->public_missing == false) {
		public_id = parser_strndup(
				(const char *) doctype->public_id.ptr,
				(size_t) doctype->public_id.len);
	} else {
		public_id = strdup("");
	}
	if (public_id == NULL) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Can't create doctype public id");
		goto clean1;
	}

	if (doctype->system_missing == false) {
		system_id = parser_strndup(
				(const char *) doctype->system_id.ptr,
				(size_t) doctype->system_id.len);
	} else {
		system_id = strdup("");
	}
	if (system_id == NULL) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Can't create doctype system id");
		goto clean2;
	}

	err = dom_implementation_create_document_type(qname,
			public_id, system_id, &dtype);
	if (err != DOM_NO_ERR) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Can't create the document type");
		goto clean3;
	}

	*result = dtype;

clean3:
	free(system_id);

clean2:
	free(public_id);

clean1:
	free(qname);

fail:
	if (*result == NULL)
		return HUBBUB_UNKNOWN;
	else
		return HUBBUB_OK;
}

static hubbub_error create_element(void *parser, const hubbub_tag *tag,
		void **result)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;
	dom_exception err;
	dom_string *name;
	struct dom_element *element = NULL;
	hubbub_error herr;

	*result = NULL;

	err = dom_string_create_interned(tag->name.ptr, tag->name.len, &name);
	if (err != DOM_NO_ERR) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Can't create element name");
		goto fail;
	}

	if (tag->ns == HUBBUB_NS_NULL) {
		err = dom_document_create_element(dom_parser->doc, name,
				&element);
		if (err != DOM_NO_ERR) {
			dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
					"Can't create the DOM element");
			goto clean1;
		}
	} else {
		err = dom_document_create_element_ns(dom_parser->doc,
				dom_namespaces[tag->ns], name, &element);
		if (err != DOM_NO_ERR) {
			dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
					"Can't create the DOM element");
			goto clean1;
		}
	}

	/* By now, we MUST have constructed an element */
	assert(element != NULL);

	if (tag->n_attributes > 0) {
		herr = add_attributes(parser, element, tag->attributes,
				tag->n_attributes);
		if (herr != HUBBUB_OK)
			goto clean1;
	}

	/* Now do some special per-element-type handling */
	dom_html_element_type tag_type;
	err = dom_html_element_get_tag_type(element, &tag_type);
	if (err != DOM_NO_ERR) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Can't get tag type out of element");
		goto clean1;
	}

	switch (tag_type) {
	case DOM_HTML_ELEMENT_TYPE_SCRIPT: {
		/* Kickstart of https://html.spec.whatwg.org/multipage/scripting.html#script-processing-model */
		dom_html_script_element *script = (dom_html_script_element *)element;
		dom_html_script_element_flags flags;
		err = dom_html_script_element_get_flags(script, &flags);
		if (err != DOM_NO_ERR) {
			dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
					"Can't get flags out of script element");
			goto clean1;
		}
		flags |= DOM_HTML_SCRIPT_ELEMENT_FLAG_PARSER_INSERTED;
		err = dom_html_script_element_set_flags(script, flags);
		if (err != DOM_NO_ERR) {
			dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
					"Can't set flags into script element");
			goto clean1;
		}
		break;
	}
	default:
		/* Nothing */
		break;
	}


	*result = element;

clean1:
	dom_string_unref(name);

fail:
	if (*result == NULL)
		return HUBBUB_UNKNOWN;
	else
		return HUBBUB_OK;
}

static hubbub_error create_text(void *parser, const hubbub_string *data,
		void **result)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;
	dom_exception err;
	dom_string *str;
	struct dom_text *text = NULL;

	*result = NULL;

	err = dom_string_create(data->ptr, data->len, &str);
	if (err != DOM_NO_ERR) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Can't create text '%.*s'", data->len,
				data->ptr);
		goto fail;
	}

	err = dom_document_create_text_node(dom_parser->doc, str, &text);
	if (err != DOM_NO_ERR) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Can't create the DOM text node");
		goto clean1;
	}

	*result = text;
clean1:
	dom_string_unref(str);

fail:
	if (*result == NULL)
		return HUBBUB_UNKNOWN;
	else
		return HUBBUB_OK;

}

static hubbub_error ref_node(void *parser, void *node)
{
	struct dom_node *dnode = (struct dom_node *) node;

	UNUSED(parser);

	dom_node_ref(dnode);

	return HUBBUB_OK;
}

static hubbub_error unref_node(void *parser, void *node)
{
	struct dom_node *dnode = (struct dom_node *) node;

	UNUSED(parser);

	dom_node_unref(dnode);

	return HUBBUB_OK;
}

/* "Insert a character" per the HTML parsing spec: character data joins the
 * Text node already at the insertion point, if there is one. Hubbub flushes
 * its character run at every entity ("BBC&#x27;s" arrives as three tokens),
 * so appending each token as its own node splits what every real browser
 * keeps as one Text node. Layout never noticed; React hydration walks
 * childNodes and treats the extra nodes as a server/client mismatch (its
 * error #418), throwing bbc.com into a broken client re-render. */
static bool merge_text_into(struct dom_node *prev, struct dom_node *child,
		void **result)
{
	dom_exception err;
	dom_node_type type;
	dom_string *data;

	if (prev == NULL)
		return false;

	err = dom_node_get_node_type(prev, &type);
	if (err != DOM_NO_ERR || type != DOM_TEXT_NODE)
		return false;

	err = dom_characterdata_get_data((dom_characterdata *) child, &data);
	if (err != DOM_NO_ERR || data == NULL)
		return false;

	err = dom_characterdata_append_data((dom_characterdata *) prev, data);
	dom_string_unref(data);
	if (err != DOM_NO_ERR)
		return false;

	*result = dom_node_ref(prev);
	return true;
}

/**
 * Whether \a node is an HTML <template> element.
 *
 * By local name, because that is all a template is here: libdom has no
 * HTMLTemplateElement specialisation, so the element is a plain HTMLElement
 * and the type enum cannot be asked.
 */
static bool node_is_template(struct dom_node *node)
{
	dom_string *name = NULL;
	dom_node_type type;
	bool match;

	if (node == NULL ||
	    dom_node_get_node_type(node, &type) != DOM_NO_ERR ||
	    type != DOM_ELEMENT_NODE) {
		return false;
	}

	if (dom_node_get_node_name(node, &name) != DOM_NO_ERR || name == NULL) {
		return false;
	}

	/* HTML element names come back uppercased; an XML-parsed document
	 * keeps its source case. Compared by hand rather than with
	 * strncasecmp(), which is not dependable across this port's libcs. */
	match = false;
	if (dom_string_length(name) == 8) {
		static const char lower[] = "template";
		const char *s = (const char *) dom_string_data(name);
		size_t i;

		match = true;
		for (i = 0; i < 8; i++) {
			char c = s[i];

			if (c >= 'A' && c <= 'Z') {
				c = (char) (c - 'A' + 'a');
			}
			if (c != lower[i]) {
				match = false;
				break;
			}
		}
	}
	dom_string_unref(name);

	return match;
}

/**
 * User-data handler for a template's content fragment: releases it with the
 * template element, and CARRIES IT ACROSS A DEEP CLONE.
 *
 * The clone half is not a nicety. A <template>'s children are not children of
 * the element -- they live in the content fragment this file parks in a
 * user-data slot -- so libdom's generic deep clone, which copies
 * node->first_child downwards, finds a template empty and produces an empty
 * one. `tpl.cloneNode(true).content` then came back with nothing in it, and
 * the entire templating idiom (clone the template, fill the copy, insert it)
 * silently produced blank output.
 *
 * chatgpt.com is where that surfaced: its streamed answers arrive as
 * <template for="..."> frames, and its runtime queues each one as
 * `e.cloneNode(true)` before applying it. Every frame therefore applied an
 * EMPTY fragment -- the placeholder between the two marker comments was
 * removed and nothing put back -- so the answer bubble stayed blank, no
 * exception was raised anywhere, and the site's own 10s watchdog eventually
 * painted "Unable to connect".
 *
 * Only a DEEP clone copies the content; a shallow one yields an empty
 * template, which is what browsers do. _dom_node_cloning_deep() is how the
 * depth reaches here -- the handler is told the source and the copy but not
 * how the caller asked for it.
 */
static void template_content_cleanup(dom_node_operation op, dom_string *key,
		void *data, struct dom_node *src, struct dom_node *dst)
{
	UNUSED(key);
	UNUSED(src);

	if (op == DOM_NODE_DELETED && data != NULL) {
		dom_node_unref((struct dom_node *) data);
		return;
	}

	if (op == DOM_NODE_CLONED && data != NULL && dst != NULL &&
	    _dom_node_cloning_deep()) {
		struct dom_node *frag = (struct dom_node *) data;
		struct dom_node *copy = NULL;
		struct dom_node *child = NULL;

		/* Makes the copy's own fragment if it has none yet, and
		 * registers this handler on it, so a clone of a clone works
		 * the same way. */
		if (dom_html_template_get_content(dst, &copy) != DOM_NO_ERR ||
		    copy == NULL) {
			return;
		}

		if (dom_node_get_first_child(frag, &child) != DOM_NO_ERR) {
			child = NULL;
		}

		while (child != NULL) {
			struct dom_node *next = NULL;
			struct dom_node *dup = NULL;

			/* Deep, so a <template> nested in the content brings
			 * its own content along -- this handler fires again
			 * for it. */
			if (dom_node_clone_node(child, true, &dup) ==
					DOM_NO_ERR && dup != NULL) {
				struct dom_node *spare = NULL;

				if (dom_node_append_child(copy, dup,
						&spare) == DOM_NO_ERR) {
					dom_node_unref(spare);
				}
				dom_node_unref(dup);
			}

			if (dom_node_get_next_sibling(child, &next) !=
					DOM_NO_ERR) {
				next = NULL;
			}
			dom_node_unref(child);
			child = next;
		}

		dom_node_unref(copy);
	}
}

/* Exported interface, documented in bindings/hubbub/parser.h */
dom_exception dom_html_template_get_content(struct dom_node *tmpl,
		struct dom_node **content)
{
	struct dom_document *doc = NULL;
	struct dom_string *key = NULL;
	struct dom_node *frag = NULL;
	dom_exception err;
	void *prev = NULL;

	*content = NULL;

	if (!node_is_template(tmpl)) {
		return DOM_NO_ERR;
	}

	err = dom_string_create((const uint8_t *) "__ns_template_content", 21,
				&key);
	if (err != DOM_NO_ERR) {
		return err;
	}

	if (dom_node_get_user_data(tmpl, key, &frag) == DOM_NO_ERR &&
	    frag != NULL) {
		dom_string_unref(key);
		*content = dom_node_ref(frag);
		return DOM_NO_ERR;
	}

	err = dom_node_get_owner_document(tmpl, &doc);
	if (err != DOM_NO_ERR || doc == NULL) {
		dom_string_unref(key);
		return err == DOM_NO_ERR ? DOM_NOT_FOUND_ERR : err;
	}

	err = dom_document_create_document_fragment(doc,
			(struct dom_document_fragment **) &frag);
	dom_node_unref(doc);
	if (err != DOM_NO_ERR || frag == NULL) {
		dom_string_unref(key);
		return err == DOM_NO_ERR ? DOM_NO_MEM_ERR : err;
	}

	/* The reference from create is the one the user-data slot holds; it is
	 * dropped by the cleanup handler when the template is destroyed. The
	 * caller gets its own. */
	err = dom_node_set_user_data(tmpl, key, frag,
				     template_content_cleanup, &prev);
	dom_string_unref(key);
	if (err != DOM_NO_ERR) {
		dom_node_unref(frag);
		return err;
	}

	/* The way back: the fragment records which template owns it, or a
	 * parent-chain climb that lands on the fragment dead-ends -- a
	 * fragment has no parent, and worse, it has no ELEMENT vtable, so a
	 * climber treating it as one calls through garbage. BORROWED pointer:
	 * the template's user-data slot owns the fragment, so the fragment
	 * cannot normally outlive it; no cleanup handler on purpose. */
	err = dom_string_create((const uint8_t *) "__ns_template_element", 21,
				&key);
	if (err == DOM_NO_ERR) {
		(void) dom_node_set_user_data(frag, key, tmpl, NULL, &prev);
		dom_string_unref(key);
	}

	*content = dom_node_ref(frag);

	return DOM_NO_ERR;
}

/* Exported interface, documented in bindings/hubbub/parser.h */
dom_exception dom_html_template_get_element(struct dom_node *frag,
		struct dom_node **tmpl)
{
	struct dom_string *key = NULL;
	struct dom_node *t = NULL;
	dom_node_type type;
	dom_exception err;

	*tmpl = NULL;

	if (dom_node_get_node_type(frag, &type) != DOM_NO_ERR ||
	    type != DOM_DOCUMENT_FRAGMENT_NODE) {
		return DOM_NO_ERR;
	}

	err = dom_string_create((const uint8_t *) "__ns_template_element", 21,
				&key);
	if (err != DOM_NO_ERR) {
		return err;
	}

	if (dom_node_get_user_data(frag, key, &t) == DOM_NO_ERR && t != NULL) {
		*tmpl = dom_node_ref(t);
	}
	dom_string_unref(key);

	return DOM_NO_ERR;
}

/**
 * Where a child of  parent actually goes.
 *
 * A template's children belong to its content DocumentFragment, not to the
 * template element: that is what keeps them out of the rendered tree, out of
 * selector matching, and out of the script and stylesheet collectors, while
 * leaving them reachable as `template.content`. Redirecting the insertion
 * here rather than teaching the tree builder about templates costs one
 * comparison per append and gets the important half of the behaviour.
 *
 * Returns a borrowed pointer: either  parent unchanged, or its fragment,
 * which the user-data slot keeps alive for as long as the template exists.
 */
static struct dom_node *insertion_target(dom_hubbub_parser *dom_parser,
		struct dom_node *parent)
{
	struct dom_node *frag = NULL;

	UNUSED(dom_parser);

	if (dom_html_template_get_content(parent, &frag) != DOM_NO_ERR ||
	    frag == NULL) {
		return parent;
	}

	dom_node_unref(frag);

	return frag;
}

static hubbub_error append_child(void *parser, void *parent, void *child,
		void **result)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;
	dom_exception err;
	dom_node_type ctype;

	parent = insertion_target(dom_parser, (struct dom_node *) parent);

	if (dom_node_get_node_type((struct dom_node *) child, &ctype) ==
			DOM_NO_ERR && ctype == DOM_TEXT_NODE) {
		struct dom_node *last = NULL;

		err = dom_node_get_last_child((struct dom_node *) parent,
				&last);
		if (err == DOM_NO_ERR && last != NULL) {
			if (merge_text_into(last, (struct dom_node *) child,
					result)) {
				dom_node_unref(last);
				return HUBBUB_OK;
			}
			dom_node_unref(last);
		}
	}

	err = dom_node_append_child((struct dom_node *) parent,
				    (struct dom_node *) child,
				    (struct dom_node **) result);
	if (err != DOM_NO_ERR) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Can't append child '%p' for parent '%p'",
				child, parent);
		return HUBBUB_UNKNOWN;
	}

	return HUBBUB_OK;
}

static hubbub_error insert_before(void *parser, void *parent, void *child,
		void *ref_child, void **result)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;
	dom_exception err;
	dom_node_type ctype;

	parent = insertion_target(dom_parser, (struct dom_node *) parent);

	/* Foster-parented character data merges with the Text node it lands
	 * after, same as the plain append path above. */
	if (dom_node_get_node_type((struct dom_node *) child, &ctype) ==
			DOM_NO_ERR && ctype == DOM_TEXT_NODE) {
		struct dom_node *prev = NULL;

		if (ref_child != NULL)
			err = dom_node_get_previous_sibling(
					(struct dom_node *) ref_child, &prev);
		else
			err = dom_node_get_last_child(
					(struct dom_node *) parent, &prev);

		if (err == DOM_NO_ERR && prev != NULL) {
			if (merge_text_into(prev, (struct dom_node *) child,
					result)) {
				dom_node_unref(prev);
				return HUBBUB_OK;
			}
			dom_node_unref(prev);
		}
	}

	err = dom_node_insert_before((struct dom_node *) parent,
			(struct dom_node *) child,
			(struct dom_node *) ref_child,
			(struct dom_node **) result);
	if (err != DOM_NO_ERR) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Can't insert node '%p' before node '%p'",
				child, ref_child);
		return HUBBUB_UNKNOWN;
	}

	return HUBBUB_OK;
}

static hubbub_error remove_child(void *parser, void *parent, void *child,
		void **result)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;
	dom_exception err;

	err = dom_node_remove_child((struct dom_node *) parent,
			(struct dom_node *) child,
			(struct dom_node **) result);
	if (err != DOM_NO_ERR) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Can't remove child '%p'", child);
		return HUBBUB_UNKNOWN;
	}

	return HUBBUB_OK;
}

static hubbub_error clone_node(void *parser, void *node, bool deep,
		void **result)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;
	dom_exception err;

	err = dom_node_clone_node((struct dom_node *) node, deep,
			(struct dom_node **) result);
	if (err != DOM_NO_ERR) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Can't clone node '%p'", node);
		return HUBBUB_UNKNOWN;
	}

	return HUBBUB_OK;
}

static hubbub_error reparent_children(void *parser, void *node,
		void *new_parent)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;
	dom_exception err;
	struct dom_node *child, *result;

	while(true) {
		err = dom_node_get_first_child((struct dom_node *) node,
				&child);
		if (err != DOM_NO_ERR) {
			dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
					"Error in dom_note_get_first_child");
			return HUBBUB_UNKNOWN;
		}
		if (child == NULL)
			break;

		err = dom_node_remove_child(node, (struct dom_node *) child,
				&result);
		if (err != DOM_NO_ERR) {
			dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
					"Error in dom_node_remove_child");
			goto fail;
		}
		dom_node_unref(result);

		err = dom_node_append_child((struct dom_node *) new_parent,
				(struct dom_node *) child, &result);
		if (err != DOM_NO_ERR) {
			dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
					"Error in dom_node_append_child");
			goto fail;
		}
		dom_node_unref(result);
		dom_node_unref(child);
	}
	return HUBBUB_OK;

fail:
	dom_node_unref(child);
	return HUBBUB_UNKNOWN;
}

static hubbub_error get_parent(void *parser, void *node, bool element_only,
		void **result)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;
	dom_exception err;
	struct dom_node *parent;
	dom_node_type type = DOM_NODE_TYPE_COUNT;

	err = dom_node_get_parent_node((struct dom_node *) node,
			&parent);
	if (err != DOM_NO_ERR) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Error in dom_node_get_parent");
		return HUBBUB_UNKNOWN;
	}
	if (element_only == false) {
		*result = parent;
		return HUBBUB_OK;
	}

	err = dom_node_get_node_type(parent, &type);
	if (err != DOM_NO_ERR) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Error in dom_node_get_type");
		goto fail;
	}
	if (type == DOM_ELEMENT_NODE) {
		*result = parent;
		return HUBBUB_OK;
	} else {
		*result = NULL;
		dom_node_unref(parent);
		return HUBBUB_OK;
	}

	return HUBBUB_OK;
fail:
	dom_node_unref(parent);
	return HUBBUB_UNKNOWN;
}

static hubbub_error has_children(void *parser, void *node, bool *result)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;
	dom_exception err;

	err = dom_node_has_child_nodes((struct dom_node *) node, result);
	if (err != DOM_NO_ERR) {
		dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
				"Error in dom_node_has_child_nodes");
		return HUBBUB_UNKNOWN;
	}
	return HUBBUB_OK;
}

static hubbub_error form_associate(void *parser, void *form, void *node)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;
	dom_html_form_element *form_ele = form;
	dom_node_internal *ele = node;
	dom_html_document *doc = (dom_html_document *)ele->owner;
	dom_exception err = DOM_NO_ERR;
	
	/* Determine the kind of the node we have here. */
	if (dom_string_caseless_isequal(ele->name,
			doc->elements[DOM_HTML_ELEMENT_TYPE_BUTTON])) {
		err = _dom_html_button_element_set_form(
			(dom_html_button_element *)node, form_ele);
		if (err != DOM_NO_ERR) {
			dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
					"Error in form_associate");
			return HUBBUB_UNKNOWN;
		}
	} else if (dom_string_caseless_isequal(ele->name,
			doc->elements[DOM_HTML_ELEMENT_TYPE_INPUT])) {
		err = _dom_html_input_element_set_form(
			(dom_html_input_element *)node, form_ele);
		if (err != DOM_NO_ERR) {
			dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
					"Error in form_associate");
			return HUBBUB_UNKNOWN;
		}
	} else if (dom_string_caseless_isequal(ele->name,
			doc->elements[DOM_HTML_ELEMENT_TYPE_SELECT])) {
		err = _dom_html_select_element_set_form(
			(dom_html_select_element *)node, form_ele);
		if (err != DOM_NO_ERR) {
			dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
					"Error in form_associate");
			return HUBBUB_UNKNOWN;
		}
	} else if (dom_string_caseless_isequal(ele->name,
			doc->elements[DOM_HTML_ELEMENT_TYPE_TEXTAREA])) {
		err = _dom_html_text_area_element_set_form(
			(dom_html_text_area_element *)node, form_ele);
		if (err != DOM_NO_ERR) {
			dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
					"Error in form_associate");
			return HUBBUB_UNKNOWN;
		}
	}
	
	return HUBBUB_OK;
}

static hubbub_error add_attributes(void *parser, void *node,
		const hubbub_attribute *attributes, uint32_t n_attributes)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;
	dom_exception err;
	uint32_t i;

	for (i = 0; i < n_attributes; i++) {
		dom_string *name, *value;

		err = dom_string_create_interned(attributes[i].name.ptr,
				attributes[i].name.len, &name);
		if (err != DOM_NO_ERR) {
			dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
					"Can't create attribute name");
			goto fail;
		}

		err = dom_string_create(attributes[i].value.ptr,
				attributes[i].value.len, &value);
		if (err != DOM_NO_ERR) {
			dom_parser->msg(DOM_MSG_CRITICAL, dom_parser->mctx,
					"Can't create attribute value");
			dom_string_unref(name);
			goto fail;
		}

		if (attributes[i].ns == HUBBUB_NS_NULL) {
			/* Unchecked: the tokeniser is defined to produce names
			 * the XML Name production rejects -- `<div foo<bar="">`
			 * really does have an attribute called `foo<bar` -- and
			 * validating them here dropped the attribute without a
			 * word. */
			err = _dom_element_set_attr_unchecked(
					(struct dom_element *) node, NULL, name,
					value);
			dom_string_unref(name);
			dom_string_unref(value);
			if (err != DOM_NO_ERR) {
				dom_parser->msg(DOM_MSG_CRITICAL,
						dom_parser->mctx,
						"Can't add attribute");
			}
		} else {
			err = dom_element_set_attribute_ns(
					(struct dom_element *) node,
					dom_namespaces[attributes[i].ns], name,
					value);
			dom_string_unref(name);
			dom_string_unref(value);
			if (err != DOM_NO_ERR) {
				dom_parser->msg(DOM_MSG_CRITICAL,
						dom_parser->mctx,
						"Can't add attribute ns");
			}
		}
	}

	return HUBBUB_OK;

fail:
	return HUBBUB_UNKNOWN;
}

static hubbub_error set_quirks_mode(void *parser, hubbub_quirks_mode mode)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;

	switch (mode) {
	case HUBBUB_QUIRKS_MODE_NONE:
		dom_document_set_quirks_mode(dom_parser->doc,
					     DOM_DOCUMENT_QUIRKS_MODE_NONE);
		break;
	case HUBBUB_QUIRKS_MODE_LIMITED:
		dom_document_set_quirks_mode(dom_parser->doc,
					     DOM_DOCUMENT_QUIRKS_MODE_LIMITED);
		break;
	case HUBBUB_QUIRKS_MODE_FULL:
		dom_document_set_quirks_mode(dom_parser->doc,
					     DOM_DOCUMENT_QUIRKS_MODE_FULL);
		break;
	}

	return HUBBUB_OK;
}

static hubbub_error change_encoding(void *parser, const char *charset)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;
	hubbub_charset_source source;
	const char *name;

	/* If we have an encoding here, it means we are *certain* */
	if (dom_parser->encoding != NULL) {
		return HUBBUB_OK;
	}

	/* Find the confidence otherwise (can only be from a BOM) */
	name = hubbub_parser_read_charset(dom_parser->parser, &source);

	if (source == HUBBUB_CHARSET_CONFIDENT) {
		dom_parser->encoding_source = DOM_HUBBUB_ENCODING_SOURCE_DETECTED;
		dom_parser->encoding = charset;
		return HUBBUB_OK;
	}

	/* So here we have something of confidence tentative... */
	/* http://www.whatwg.org/specs/web-apps/current-work/#change */

	/* 2. "If the new encoding is identical or equivalent to the encoding
	 * that is already being used to interpret the input stream, then set
	 * the confidence to confident and abort these steps." */

	/* Whatever happens, the encoding should be set here; either for
	 * reprocessing with a different charset, or for confirming that the
	 * charset is in fact correct */
	dom_parser->encoding = charset;
	dom_parser->encoding_source = DOM_HUBBUB_ENCODING_SOURCE_META;

	/* Equal encodings will have the same string pointers */
	return (charset == name) ? HUBBUB_OK : HUBBUB_ENCODINGCHANGE;
}

static hubbub_error complete_script(void *parser, void *script)
{
	dom_hubbub_parser *dom_parser = (dom_hubbub_parser *) parser;
	dom_hubbub_error err;

	err = dom_parser->script(dom_parser->mctx, (struct dom_node *)script);

	if (err == DOM_HUBBUB_OK) {
		return HUBBUB_OK;
	}

	if ((err & DOM_HUBBUB_HUBBUB_ERR) != 0) {
		return err & (~DOM_HUBBUB_HUBBUB_ERR);
	}

	return HUBBUB_UNKNOWN;
}

static hubbub_tree_handler tree_handler = {
	create_comment,
	create_doctype,
	create_element,
	create_text,
	ref_node,
	unref_node,
	append_child,
	insert_before,
	remove_child,
	clone_node,
	reparent_children,
	get_parent,
	has_children,
	form_associate,
	add_attributes,
	set_quirks_mode,
	change_encoding,
	complete_script,
	NULL
};

/**
 * Default message callback
 */
static void dom_hubbub_parser_default_msg(uint32_t severity, void *ctx,
		const char *msg, ...)
{
	UNUSED(severity);
	UNUSED(ctx);
	UNUSED(msg);
}

/**
 * Default script callback.
 */
static dom_hubbub_error
dom_hubbub_parser_default_script(void *ctx, struct dom_node *node)
{
	UNUSED(ctx);
	UNUSED(node);
	return DOM_HUBBUB_OK;
}

/**
 * Create a Hubbub parser instance
 *
 * \param params The binding creation parameters
 * \param parser Pointer to location to recive instance.
 * \param document Pointer to location to receive document.
 * \return Error code
 */
dom_hubbub_error
dom_hubbub_parser_create(dom_hubbub_parser_params *params,
			 dom_hubbub_parser **parser,
			 dom_document **document)
{
	dom_hubbub_parser *binding;
	hubbub_parser_optparams optparams;
	hubbub_error error;
	dom_exception err;
	dom_string *idname = NULL;

	/* check result parameters */
	if (document == NULL) {
		return DOM_HUBBUB_BADPARM;
	}

	if (parser == NULL) {
		return DOM_HUBBUB_BADPARM;
	}

	/* setup binding parser context */
	binding = malloc(sizeof(dom_hubbub_parser));
	if (binding == NULL) {
		return DOM_HUBBUB_NOMEM;
	}

	binding->parser = NULL;
	binding->doc = NULL;
	binding->encoding = params->enc;

	if (params->enc != NULL) {
		binding->encoding_source = DOM_HUBBUB_ENCODING_SOURCE_HEADER;
	} else {
		binding->encoding_source = DOM_HUBBUB_ENCODING_SOURCE_DETECTED;
	}

	binding->complete = false;

	if (params->msg == NULL) {
		binding->msg = dom_hubbub_parser_default_msg;
	} else {
		binding->msg = params->msg;
	}
	binding->mctx = params->ctx;

	/* ensure script function is valid or use the default */
	if (params->script == NULL) {
		binding->script = dom_hubbub_parser_default_script;
	} else {
		binding->script = params->script;
	}

	/* create hubbub parser */
	error = hubbub_parser_create(binding->encoding,
				     params->fix_enc,
				     &binding->parser);
	if (error != HUBBUB_OK)	 {
		free(binding);
		return (DOM_HUBBUB_HUBBUB_ERR | error);
	}

	/* create DOM document */
	err = dom_implementation_create_document(DOM_IMPLEMENTATION_HTML,
						 NULL,
						 NULL,
						 NULL,
						 params->daf,
						 params->ctx,
						 &binding->doc);
	if (err != DOM_NO_ERR) {
		hubbub_parser_destroy(binding->parser);
		free(binding);
		return DOM_HUBBUB_DOM;
	}

	binding->tree_handler = tree_handler;
	binding->tree_handler.ctx = (void *)binding;

	/* set tree handler on parser */
	optparams.tree_handler = &binding->tree_handler;
	hubbub_parser_setopt(binding->parser,
			     HUBBUB_PARSER_TREE_HANDLER,
			     &optparams);

	/* set document node*/
	optparams.document_node = dom_node_ref((struct dom_node *)binding->doc);
	hubbub_parser_setopt(binding->parser,
			     HUBBUB_PARSER_DOCUMENT_NODE,
			     &optparams);

	/* set scripting state */
	optparams.enable_scripting = params->enable_script;
	hubbub_parser_setopt(binding->parser,
			     HUBBUB_PARSER_ENABLE_SCRIPTING,
			     &optparams);

	/* set the document id parameter before the parse so searches
	 * based on id succeed.
	 */
	err = dom_string_create_interned((const uint8_t *) "id",
					 SLEN("id"),
					 &idname);
	if (err != DOM_NO_ERR) {
		binding->msg(DOM_MSG_ERROR, binding->mctx, "Can't set DOM document id name");
		hubbub_parser_destroy(binding->parser);
		free(binding);
		return DOM_HUBBUB_DOM;
	}
	_dom_document_set_id_name(binding->doc, idname);
	dom_string_unref(idname);

	/* set return parameters */
	*document = (dom_document *)dom_node_ref(binding->doc);
	*parser = binding;

	return DOM_HUBBUB_OK;
}


/**
 * Create a Hubbub parser instance
 *
 * \param params The binding creation parameters
 * \param parser Pointer to location to recive instance.
 * \param document Pointer to location to receive document.
 * \return Error code
 */
dom_hubbub_error
dom_hubbub_fragment_parser_create(dom_hubbub_parser_params *params,
				  dom_document *document,
				  dom_hubbub_parser **parser,
				  dom_document_fragment **fragment)
{
	dom_hubbub_parser *binding;
	hubbub_parser_optparams optparams;
	hubbub_error error;
	dom_exception err;

	if (document == NULL) {
		return DOM_HUBBUB_BADPARM;
	}

	/* check result parameters */
	if (fragment == NULL) {
		return DOM_HUBBUB_BADPARM;
	}

	if (parser == NULL) {
		return DOM_HUBBUB_BADPARM;
	}

	/* setup binding parser context */
	binding = malloc(sizeof(dom_hubbub_parser));
	if (binding == NULL) {
		return DOM_HUBBUB_NOMEM;
	}

	binding->parser = NULL;
	binding->doc = (struct dom_document *)dom_node_ref(document);
	binding->encoding = params->enc;

	if (params->enc != NULL) {
		binding->encoding_source = DOM_HUBBUB_ENCODING_SOURCE_HEADER;
	} else {
		binding->encoding_source = DOM_HUBBUB_ENCODING_SOURCE_DETECTED;
	}

	binding->complete = false;

	if (params->msg == NULL) {
		binding->msg = dom_hubbub_parser_default_msg;
	} else {
		binding->msg = params->msg;
	}
	binding->mctx = params->ctx;

	/* ensure script function is valid or use the default */
	if (params->script == NULL) {
		binding->script = dom_hubbub_parser_default_script;
	} else {
		binding->script = params->script;
	}

	/* create hubbub parser */
	error = hubbub_parser_create(binding->encoding,
				     params->fix_enc,
				     &binding->parser);
	if (error != HUBBUB_OK)	 {
		dom_node_unref(binding->doc);
		free(binding);
		return (DOM_HUBBUB_HUBBUB_ERR | error);
	}

	/* create DOM document fragment */
	err = dom_document_create_document_fragment(binding->doc,
						    fragment);
	if (err != DOM_NO_ERR) {
		hubbub_parser_destroy(binding->parser);
		dom_node_unref(binding->doc);
		free(binding);
		return DOM_HUBBUB_DOM;
	}

	binding->tree_handler = tree_handler;
	binding->tree_handler.ctx = (void *)binding;

	/* set tree handler on parser */
	optparams.tree_handler = &binding->tree_handler;
	hubbub_parser_setopt(binding->parser,
			     HUBBUB_PARSER_TREE_HANDLER,
			     &optparams);

	/* set document node*/
	optparams.document_node = dom_node_ref((struct dom_node *)*fragment);
	hubbub_parser_setopt(binding->parser,
			     HUBBUB_PARSER_DOCUMENT_NODE,
			     &optparams);

	/* set scripting state */
	optparams.enable_scripting = params->enable_script;
	hubbub_parser_setopt(binding->parser,
			     HUBBUB_PARSER_ENABLE_SCRIPTING,
			     &optparams);

	/* set return parameters */
	*parser = binding;
	/* fragment is already set up */

	return DOM_HUBBUB_OK;
}


/* exported function documented in bindings/hubbub/parser.h */
dom_hubbub_error
dom_hubbub_fragment_parser_create_in_context(dom_hubbub_parser_params *params,
					     dom_document *document,
					     dom_string *context_name,
					     dom_hubbub_parser **parser,
					     dom_document_fragment **fragment)
{
	return dom_hubbub_fragment_parser_create_in_context_ns(params,
			document, context_name, NULL, parser, fragment);
}


/* exported function documented in bindings/hubbub/parser.h */
dom_hubbub_error
dom_hubbub_fragment_parser_create_in_context_ns(
		dom_hubbub_parser_params *params,
		dom_document *document,
		dom_string *context_name,
		dom_string *context_ns,
		dom_hubbub_parser **parser,
		dom_document_fragment **fragment)
{
	hubbub_parser_optparams optparams;
	dom_hubbub_error err;
	hubbub_error herr;

	err = dom_hubbub_fragment_parser_create(params, document, parser,
						fragment);
	if (err != DOM_HUBBUB_OK || context_name == NULL) {
		return err;
	}

	/* Must come after the tree handler and document node are set: the
	 * treebuilder manufactures the root <html> as part of this call. */
	optparams.fragment_context.name =
		(const uint8_t *) dom_string_data(context_name);
	optparams.fragment_context.len =
		dom_string_byte_length(context_name);
	optparams.fragment_context.ns = HUBBUB_NS_HTML;
	if (context_ns != NULL) {
		if (dom_string_isequal(context_ns,
				dom_namespaces[DOM_NAMESPACE_SVG]))
			optparams.fragment_context.ns = HUBBUB_NS_SVG;
		else if (dom_string_isequal(context_ns,
				dom_namespaces[DOM_NAMESPACE_MATHML]))
			optparams.fragment_context.ns = HUBBUB_NS_MATHML;
	}

	herr = hubbub_parser_setopt((*parser)->parser,
				    HUBBUB_PARSER_FRAGMENT_CONTEXT,
				    &optparams);
	if (herr != HUBBUB_OK) {
		dom_hubbub_parser_destroy(*parser);
		*parser = NULL;
		dom_node_unref(*fragment);
		*fragment = NULL;
		return (DOM_HUBBUB_HUBBUB_ERR | herr);
	}

	return DOM_HUBBUB_OK;
}


dom_hubbub_error
dom_hubbub_parser_insert_chunk(dom_hubbub_parser *parser,
			       const uint8_t *data,
			       size_t length)
{
	hubbub_parser_insert_chunk(parser->parser, data, length);

	return DOM_HUBBUB_OK;
}


/**
 * Destroy a Hubbub parser instance
 *
 * \param parser  The Hubbub parser object
 */
void dom_hubbub_parser_destroy(dom_hubbub_parser *parser)
{
	hubbub_parser_destroy(parser->parser);
	parser->parser = NULL;

	if (parser->doc != NULL) {
		dom_node_unref((struct dom_node *) parser->doc);
		parser->doc = NULL;
	}

	free(parser);
}

/**
 * Parse data with Hubbub parser
 *
 * \param parser  The parser object
 * \param data    The data to be parsed
 * \param len     The length of the data to be parsed
 * \return DOM_HUBBUB_OK on success,
 *         DOM_HUBBUB_HUBBUB_ERR | <hubbub_error> on failure
 */
dom_hubbub_error dom_hubbub_parser_parse_chunk(dom_hubbub_parser *parser,
		const uint8_t *data, size_t len)
{
	hubbub_error err;

	err = hubbub_parser_parse_chunk(parser->parser, data, len);
	if (err != HUBBUB_OK)
		return DOM_HUBBUB_HUBBUB_ERR | err;

	return DOM_HUBBUB_OK;
}

/**
 * Notify the parser to complete parsing
 *
 * \param parser  The parser object
 * \return DOM_HUBBUB_OK                          on success,
 *         DOM_HUBBUB_HUBBUB_ERR | <hubbub_error> on underlaying parser failure
 *         DOMHUBBUB_UNKNOWN | <lwc_error>        on libwapcaplet failure
 */
dom_hubbub_error dom_hubbub_parser_completed(dom_hubbub_parser *parser)
{
	hubbub_error err;

	err = hubbub_parser_completed(parser->parser);
	if (err != HUBBUB_OK) {
		parser->msg(DOM_MSG_ERROR, parser->mctx,
				"hubbub_parser_completed failed: %d", err);
		return DOM_HUBBUB_HUBBUB_ERR | err;
	}

	parser->complete = true;

	return DOM_HUBBUB_OK;
}

/**
 * Retrieve the encoding
 *
 * \param parser  The parser object
 * \param source  The encoding_source
 * \return the encoding name
 */
const char *dom_hubbub_parser_get_encoding(dom_hubbub_parser *parser,
		dom_hubbub_encoding_source *source)
{
	*source = parser->encoding_source;

	return parser->encoding != NULL ? parser->encoding
					: "Windows-1252";
}

/**
 * Set the Parse pause state.
 *
 * \param parser  The parser object
 * \param pause   The pause state to set.
 * \return DOM_HUBBUB_OK on success,
 *         DOM_HUBBUB_HUBBUB_ERR | <hubbub_error> on failure
 */
dom_hubbub_error dom_hubbub_parser_pause(dom_hubbub_parser *parser, bool pause)
{
	hubbub_error err;
	hubbub_parser_optparams params;

	params.pause_parse = pause;
	err = hubbub_parser_setopt(parser->parser, HUBBUB_PARSER_PAUSE, &params);
	if (err != HUBBUB_OK)
		return DOM_HUBBUB_HUBBUB_ERR | err;

	return DOM_HUBBUB_OK;
}
