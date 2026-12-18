/*
 * This file is part of libdom.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 Bo Yang <struggleyb.nku@gmail.com>
 */

#ifndef dom_html_collection_h_
#define dom_html_collection_h_

#include <dom/core/exceptions.h>
#include <dom/core/string.h>

struct dom_node;

typedef struct dom_html_collection dom_html_collection;

dom_exception dom_html_collection_get_length(dom_html_collection *col,
		uint32_t *len);
dom_exception dom_html_collection_item(dom_html_collection *col,
		uint32_t index, struct dom_node **node);
dom_exception dom_html_collection_named_item(dom_html_collection *col,
		dom_string *name, struct dom_node **node);

/* Live collections keyed on an attribute, for the two DOM calls libdom has
 * no collection of its own for: getElementsByClassName and
 * getElementsByName. \a root is searched but never itself a member, which is
 * what el.getElementsByClassName() wants; pass the document node for a
 * document-wide search. */
dom_exception dom_html_collection_create_by_class_name(struct dom_node *root,
		dom_string *classnames, dom_html_collection **col);
dom_exception dom_html_collection_create_by_attribute(struct dom_node *root,
		dom_string *name, dom_string *value,
		dom_html_collection **col);

/* Live collection of root's element children (Element.children). */
dom_exception dom_html_collection_create_children(struct dom_node *root,
		dom_html_collection **col);

void dom_html_collection_ref(dom_html_collection *col);
void dom_html_collection_unref(dom_html_collection *col);

#endif

