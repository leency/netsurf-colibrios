/* Undoing the HTML wrapper an XML DOMParser parse must not have.
 *
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 *
 * Included, not linked: the binding generator inlines .bnd prologues into one
 * generated translation unit, so there is no object file to link against. The
 * same include gives hosttools/svgparsetest.c the identical code to exercise
 * against libdom directly, without the JS engine or ColibriOS in the way.
 */

#include <dom/core/document.h>
#include <dom/core/node.h>

/**
 * The first element child of node, or NULL.
 */
static dom_node *
domparser_first_element(dom_node *node)
{
	dom_node *child = NULL, *next = NULL;

	if (dom_node_get_first_child(node, &child) != DOM_NO_ERR) {
		return NULL;
	}

	while (child != NULL) {
		dom_node_type type;

		if (dom_node_get_node_type(child, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE) {
			return child;
		}

		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(child);
		child = next;
		next = NULL;
	}

	return NULL;
}

/**
 * Move node under new_parent, dropping the reference remove/append hand back.
 */
static dom_exception
domparser_reparent(dom_node *node, dom_node *old_parent, dom_node *new_parent)
{
	dom_node *spare = NULL;
	dom_exception err;

	err = dom_node_remove_child(old_parent, node, &spare);
	if (err != DOM_NO_ERR) {
		return err;
	}
	if (spare != NULL) {
		dom_node_unref(spare);
		spare = NULL;
	}

	err = dom_node_append_child(new_parent, node, &spare);
	if (err != DOM_NO_ERR) {
		return err;
	}
	if (spare != NULL) {
		dom_node_unref(spare);
	}

	return DOM_NO_ERR;
}

/**
 * Undo the <html><head></head><body> hubbub wraps every parse in, so that the
 * markup the caller handed us is the document element.
 *
 * The document must end up with exactly one element child, so the order
 * matters: the wrapper comes off the document first, and only then does the
 * real root go on. Markup that produced nothing but the wrapper (an empty
 * string, or text with no element in it) is left exactly as parsed, and so is
 * a document any step failed on -- half an unwrap is worse than none.
 *
 * Returns the exception that stopped it, for the host harness to print;
 * callers in the browser have nothing useful to do with it.
 */
static dom_exception
domparser_unwrap(dom_document *doc)
{
	dom_node *html = NULL, *section = NULL, *next = NULL;
	dom_node *root = NULL, *parent = NULL, *spare = NULL;
	dom_exception err;

	err = dom_document_get_document_element(doc, &html);
	if (err != DOM_NO_ERR || html == NULL) {
		return err;
	}

	/* head first, then body: an <svg> lands in the body, but a bare
	 * <title> or <meta> root is swallowed by the head. */
	for (section = domparser_first_element(html);
	     section != NULL && root == NULL;
	     section = next) {
		root = domparser_first_element(section);
		if (dom_node_get_next_sibling(section, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(section);
	}
	if (next != NULL) {
		dom_node_unref(next);
	}

	if (root == NULL) {
		dom_node_unref(html);
		return DOM_NO_ERR;
	}

	err = dom_node_get_parent_node(root, &parent);
	if (err != DOM_NO_ERR || parent == NULL) {
		dom_node_unref(root);
		dom_node_unref(html);
		return err;
	}

	/* Take the wrapper off the document before detaching the root from it,
	 * so the root never sits parentless while the document still holds a
	 * document element. */
	err = dom_node_remove_child((dom_node *)doc, html, &spare);
	if (err == DOM_NO_ERR) {
		if (spare != NULL) {
			dom_node_unref(spare);
		}
		err = domparser_reparent(root, parent, (dom_node *)doc);
		if (err != DOM_NO_ERR) {
			/* Nothing sensible left to do: put the wrapper back so
			 * the document keeps a document element. */
			spare = NULL;
			if (dom_node_append_child((dom_node *)doc, html,
						  &spare) == DOM_NO_ERR &&
			    spare != NULL) {
				dom_node_unref(spare);
			}
		}
	}

	dom_node_unref(parent);
	dom_node_unref(root);
	dom_node_unref(html);

	return err;
}
