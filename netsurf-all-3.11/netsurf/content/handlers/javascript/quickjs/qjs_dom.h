/*
 * Copyright 2026 NetSurf ColibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 */

/**
 * \file
 * DOM helpers shared by the bindings: selectors, the ChildNode/ParentNode
 * mixins, URL decomposition, token lists, reflection (qjs_dom.c).
 */

#ifndef NETSURF_JAVASCRIPT_QUICKJS_QJS_DOM_H
#define NETSURF_JAVASCRIPT_QUICKJS_QJS_DOM_H

#include "javascript/quickjs/qjs.h"
#include "quickjs/private.h"
#include "utils/nsurl.h"

/* selectors */
bool nsk_matches(JSContext *ctx, dom_node *node, const char *sel,
		 size_t sel_len);
JSValue nsk_closest(JSContext *ctx, dom_node *node, const char *sel,
		    size_t sel_len);
/** A new HTML document: doctype, <html><head>[<title>]</head><body>. The
 * <title> is there only when title is not NULL (createHTMLDocument's rule). */
dom_exception nsk_new_html_document(dom_string *title,
				    struct dom_document **out);

JSValue nsk_query_selector(JSContext *ctx, dom_node *root, const char *sel,
			   size_t sel_len, bool first_only);

/* collections */
/** An array standing in for a static NodeList (gets item()). */
void nsk_list_finish(JSContext *ctx, JSValueConst arr);
/** A live HTMLCollection over coll; takes the caller's reference. */
JSValue nsk_collection(JSContext *ctx, struct dom_html_collection *coll);

/* NodeList members, libdom's or a RadioNodeList's (NodeList.bnd); the item
 * comes back referenced, NULL past the end. */
bool nsq_nodelist_length(node_list_private_t *p, uint32_t *len);
struct dom_node *nsq_nodelist_item(node_list_private_t *p, uint32_t i);
/** As above, an HTMLFormControlsCollection (form.elements). */
JSValue nsk_form_controls_collection(JSContext *ctx,
				     struct dom_html_collection *coll);
JSValue nsk_get_elements_by_class_name(JSContext *ctx, dom_node *root,
				       const char *names, size_t names_len);
JSValue nsk_get_elements_by_name(JSContext *ctx, dom_node *root,
				 const char *name, size_t name_len);

/* ChildNode / ParentNode: the arguments are the (Node or DOMString)... */
JSValue nsk_child_node_remove(JSContext *ctx, dom_node *node);
JSValue nsk_child_node_insert(JSContext *ctx, dom_node *node, bool after,
			      bool replace, int argc, JSValueConst *argv);
JSValue nsk_parent_node_insert(JSContext *ctx, dom_node *parent,
			       bool prepend, int argc, JSValueConst *argv);

/* URLs */
enum nsk_url_part {
	NSK_URL_HREF,
	NSK_URL_ORIGIN,
	NSK_URL_PROTOCOL,
	NSK_URL_USERNAME,
	NSK_URL_PASSWORD,
	NSK_URL_HOST,
	NSK_URL_HOSTNAME,
	NSK_URL_PORT,
	NSK_URL_PATHNAME,
	NSK_URL_SEARCH,
	NSK_URL_HASH
};
JSValue nsk_push_url_part(JSContext *ctx, nsurl *url, enum nsk_url_part part);
nsurl *nsk_url_with_part(nsurl *url, enum nsk_url_part part,
			 const char *value);
nsurl *nsk_attr_url(dom_node *node, dom_string *attr);
JSValue nsk_hrefel_get(JSContext *ctx, dom_node *node, enum nsk_url_part part);
JSValue nsk_hrefel_set(JSContext *ctx, dom_node *node, enum nsk_url_part part,
		       JSValueConst val);

/* element helpers */
/** The [SameObject] DOMTokenList of `this` over attr. */
JSValue nsk_token_list(JSContext *ctx, JSValueConst this_val, dom_node *node,
		       dom_string *attr);
JSValue nsk_element_labels(JSContext *ctx, dom_node *node);
void nsk_set_bool_attr(dom_node *node, dom_string *attr, bool on);
JSValue nsk_reflect_get(JSContext *ctx, dom_node *node, dom_string *attr);
JSValue nsk_reflect_set(JSContext *ctx, dom_node *node, dom_string *attr,
			JSValueConst val);

/* <progress>, <meter>, <output> */
double nsk_el_attr_double(struct dom_node *node, dom_string *name,
			  double dflt);
void nsk_el_set_attr_double(struct dom_node *node, dom_string *name,
			    double v);
double nsk_progress_max(struct dom_node *node);
bool nsk_el_has_value(struct dom_node *node);
struct nsk_meter_values {
	double min, max, low, high, optimum, value;
};
void nsk_meter_values(struct dom_node *node, struct nsk_meter_values *mv);

#endif
