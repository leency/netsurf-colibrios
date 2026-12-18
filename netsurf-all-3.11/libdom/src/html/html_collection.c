/*
 * This file is part of libdom.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 Bo Yang <struggleyb.nku@gmail.com>
 */

#include <assert.h>
#include <stdlib.h>

#include <libwapcaplet/libwapcaplet.h>

#include "html/html_collection.h"
#include "html/html_document.h"

#include "core/document.h"
#include "core/node.h"
#include "core/element.h"
#include "core/string.h"

/*-----------------------------------------------------------------------*/
/* Constructor and destructor */

/**
 * Create a dom_html_collection
 *
 * \param doc   The document
 * \param root  The root element of the collection
 * \param ic    The callback function used to determin whether certain node
 *              belongs to the collection
 * \param col   The result collection object
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_html_collection_create(struct dom_html_document *doc,
		struct dom_node_internal *root,
		dom_callback_is_in_collection ic,
		void *ctx,
		struct dom_html_collection **col)
{
	*col = malloc(sizeof(dom_html_collection));
	if (*col == NULL)
		return DOM_NO_MEM_ERR;
	
	return _dom_html_collection_initialise(doc, *col, root, ic, ctx);
}

/**
 * Intialiase a dom_html_collection
 *
 * \param doc   The document
 * \param col   The collection object to be initialised
 * \param root  The root element of the collection
 * \param ic    The callback function used to determin whether certain node
 *              beint32_ts to the collection
 * \return DOM_NO_ERR on success.
 */
dom_exception _dom_html_collection_initialise(struct dom_html_document *doc,
		struct dom_html_collection *col,
		struct dom_node_internal *root,
		dom_callback_is_in_collection ic, void *ctx)
{
	assert(doc != NULL);
	assert(ic != NULL);
	assert(root != NULL);

	col->doc = doc;
	dom_node_ref(doc);

	col->root = root;
	dom_node_ref(root);

	col->ic = ic;
	col->ctx = ctx;
	col->ctx_destroy = NULL;
	col->refcnt = 1;
	col->children_only = false;

	/* Empty, and stamped one generation behind the document, so the
	 * first read cannot mistake uninitialised state for a valid cache. */
	col->cache_gen = ((struct dom_document *) doc)->list_gen - 1;
	col->cache_len = 0;
	col->cache_len_valid = false;
	col->cache_idx = 0;
	col->cache_node = NULL;

	return DOM_NO_ERR;
}

/**
 * Finalise a dom_html_collection object
 *
 * \param col  The dom_html_collection object
 */
void _dom_html_collection_finalise(struct dom_html_collection *col)
{
	dom_node_unref(col->doc);
	col->doc = NULL;

	dom_node_unref(col->root);
	col->root = NULL;

	if (col->ctx_destroy != NULL) {
		col->ctx_destroy(col->ctx);
		col->ctx_destroy = NULL;
	}
	col->ctx = NULL;

	col->ic = NULL;
}

/**
 * Destroy a dom_html_collection object
 * \param col  The dom_html_collection object
 */
void _dom_html_collection_destroy(struct dom_html_collection *col)
{
	_dom_html_collection_finalise(col);

	free(col);
}


/*-----------------------------------------------------------------------*/
/* Public API */

/* ---- memoised walk --------------------------------------------------------
 *
 * Same shape, same reason, as the NodeList one (core/nodelist.c): length and
 * item() both walked the subtree from the root on every call, so indexing
 * straight through a collection was quadratic. The collection stays live --
 * what is cached is the walk, stamped with the owning document's list
 * generation, which every tree change and every attribute write bumps. The
 * attribute half matters more here than it does for a NodeList: the
 * membership test is a caller-supplied predicate, and document.forms or
 * getElementsByClassName read attributes to answer it.
 *
 * cache_node is BORROWED: a node cannot be destroyed while attached, and
 * detaching it bumps the generation.
 */

static bool _dom_html_collection_in(dom_html_collection *col,
		struct dom_node_internal *n)
{
	return n->type == DOM_ELEMENT_NODE && col->ic(n, col->ctx) == true;
}


/**
 * The node after \a n in the collection's traversal order, or NULL.
 */
static struct dom_node_internal *_dom_html_collection_next(
		dom_html_collection *col, struct dom_node_internal *n)
{
	struct dom_node_internal *parent;

	if (col->children_only)
		return (n == col->root) ? n->first_child : n->next;

	/* Depth first iterating. The root's own siblings are outside the
	 * collection: stepping to root->next escaped the subtree, and the
	 * climb below then never met the root again and ran off the top of
	 * the document through a NULL parent. */
	if (n->first_child != NULL)
		return n->first_child;
	if (n == col->root)
		return NULL;
	if (n->next != NULL)
		return n->next;

	/* No children and siblings */
	parent = n->parent;
	while (n != col->root && n == parent->last_child) {
		n = parent;
		parent = parent->parent;
	}

	if (n == col->root)
		return NULL;

	return n->next;
}


static void _dom_html_collection_sync(dom_html_collection *col)
{
	uint32_t gen = (col->doc != NULL) ?
			((struct dom_document *) col->doc)->list_gen : 0;

	if (col->cache_gen != gen) {
		col->cache_gen = gen;
		col->cache_len_valid = false;
		col->cache_node = NULL;
	}
}


/**
 * Get the length of this dom_html_collection
 *
 * \param col  The dom_html_collection object
 * \param len  The returned length of this collection
 * \return DOM_NO_ERR on success.
 */
dom_exception dom_html_collection_get_length(dom_html_collection *col,
		uint32_t *len)
{
	struct dom_node_internal *node;
	uint32_t n = 0;

	_dom_html_collection_sync(col);
	if (col->cache_len_valid) {
		*len = col->cache_len;
		return DOM_NO_ERR;
	}

	for (node = col->root; node != NULL;
			node = _dom_html_collection_next(col, node)) {
		if (_dom_html_collection_in(col, node))
			n++;
	}

	col->cache_len = n;
	col->cache_len_valid = true;

	*len = n;

	return DOM_NO_ERR;
}

/**
 * Get the node with certain index
 *
 * \param col  The dom_html_collection object
 * \param index  The index number based on zero
 * \param node   The returned node object
 * \return DOM_NO_ERR on success.
 */
dom_exception dom_html_collection_item(dom_html_collection *col,
		uint32_t index, struct dom_node **node)
{
	struct dom_node_internal *n;
	uint32_t len;

	_dom_html_collection_sync(col);

	if (col->cache_len_valid && index >= col->cache_len) {
		*node = NULL;
		return DOM_NO_ERR;
	}

	if (col->cache_node != NULL && index >= col->cache_idx) {
		n = col->cache_node;
		len = col->cache_idx + 1;
		if (len == index + 1) {
			dom_node_ref(n);
			*node = (struct dom_node *) n;
			return DOM_NO_ERR;
		}
		n = _dom_html_collection_next(col, n);
	} else {
		n = col->root;
		len = 0;
	}

	while (n != NULL) {
		if (_dom_html_collection_in(col, n)) {
			len++;

			if (len == index + 1) {
				col->cache_idx = index;
				col->cache_node = n;
				dom_node_ref(n);
				*node = (struct dom_node *) n;
				return DOM_NO_ERR;
			}
		}

		n = _dom_html_collection_next(col, n);
	}

	/* Not find the node */
	*node = NULL;
	return DOM_NO_ERR;
}

/**
 * Get the node in the collection according name
 *
 * \param col   The collection
 * \param name  The name of target node
 * \param node  The returned node object
 * \return DOM_NO_ERR on success.
 */
dom_exception dom_html_collection_named_item(dom_html_collection *col,
		dom_string *name, struct dom_node **node)
{
	struct dom_node_internal *n = col->root;
	dom_html_document *doc = (dom_html_document *)dom_node_get_owner(n);
	dom_exception err;

	while (n != NULL) {
		if (n->type == DOM_ELEMENT_NODE &&
		    col->ic(n, col->ctx) == true) {
			dom_string *id = NULL;
			dom_string *id_name = NULL;

			err = _dom_element_get_id((struct dom_element *) n,
					&id);
			if (err != DOM_NO_ERR) {
				return err;
			}

			if (id != NULL) {
				if (dom_string_isequal(name, id)) {
					*node = dom_node_ref(n);
					dom_string_unref(id);

					return DOM_NO_ERR;
				}
				dom_string_unref(id);
			}

			/* Check for Name attr if id not matched/found */
			err = _dom_element_get_attribute((dom_element *)n,
					doc->memoised[hds_name], &id_name);
			if(err != DOM_NO_ERR) {
				return err;
			}

			if (id_name != NULL) {
				if (dom_string_isequal(name, id_name)) {
					*node = dom_node_ref(n);
					dom_string_unref(id_name);

					return DOM_NO_ERR;
				}
				dom_string_unref(id_name);
			}
		}

		/* Depth first iterating; never out to the root's siblings,
		 * see _dom_html_collection_next() */
		if (n->first_child != NULL) {
			n = n->first_child;
		} else if (n == col->root) {
			n = NULL;
		} else if (n->next != NULL) {
			n = n->next;
		} else {
			/* No children and siblings */
			struct dom_node_internal *parent = n->parent;

			while (n != col->root &&
					n == parent->last_child) {
				n = parent;
				parent = parent->parent;
			}
			
			if (n == col->root)
				n = NULL;
			else
				n = n->next;
		}
	}

	/* Not found the target node */
	*node = NULL;

	return DOM_NO_ERR;
}

/**
 * Claim a reference on this collection
 *
 * \param col  The collection object
 */
void dom_html_collection_ref(dom_html_collection *col)
{
	if (col == NULL)
		return;
	
	col->refcnt ++;
}

/**
 * Relese a reference on this collection
 *
 * \param col  The collection object
 */
void dom_html_collection_unref(dom_html_collection *col)
{
	if (col == NULL)
		return;
	
	if (col->refcnt > 0)
		col->refcnt --;

	if (col->refcnt == 0)
		_dom_html_collection_destroy(col);
}


/* ---- collections keyed on an attribute ------------------------------------
 *
 * libdom ships no getElementsByClassName of its own: every collection above
 * is one the HTML DOM names (images, forms, rows...), each with a predicate
 * compiled in. These two are the general case -- the predicate carries state
 * chosen by the caller -- so they own their `ctx` and hand the collection a
 * destructor for it, which the fixed collections do not need.
 *
 * The root is EXCLUDED from both. The walk starts at col->root and tests it,
 * which is right for the fixed collections (a table is never a row) but not
 * here: el.getElementsByClassName() is specified over descendants only, and
 * an element carrying the class it is asked about would otherwise answer
 * with itself. Document-wide calls pass the document node as the root, so
 * excluding it costs nothing and the document element is still in.
 */

typedef struct {
	struct dom_node_internal *root;	/**< Borrowed; excluded */
	uint32_t n_classes;
	lwc_string **classes;
} dom_collection_class_ctx;

typedef struct {
	struct dom_node_internal *root;	/**< Borrowed; excluded */
	dom_string *name;		/**< Attribute to read */
	dom_string *value;		/**< Value it must have */
} dom_collection_attr_ctx;


/**
 * An element belongs if it carries EVERY class asked for.
 *
 * dom_element_has_class() answers from the element's pre-separated class
 * list rather than re-reading and re-splitting the attribute, and it is the
 * function that already knows a quirks-mode document matches classes
 * caselessly -- so this stays the same comparison the selector engine makes.
 */
static bool _dom_collection_has_classes(struct dom_node_internal *node,
		void *vctx)
{
	dom_collection_class_ctx *ctx = vctx;
	uint32_t i;

	if (node == ctx->root)
		return false;

	/* "Has all of no classes" is true of every element, so the empty
	 * set has to be rejected here rather than fall out of the loop. */
	if (ctx->n_classes == 0)
		return false;

	for (i = 0; i < ctx->n_classes; i++) {
		bool match = false;

		if (dom_element_has_class(node, ctx->classes[i],
					  &match) != DOM_NO_ERR)
			return false;
		if (match == false)
			return false;
	}

	return true;
}

static void _dom_collection_class_ctx_destroy(void *vctx)
{
	dom_collection_class_ctx *ctx = vctx;
	uint32_t i;

	for (i = 0; i < ctx->n_classes; i++)
		lwc_string_unref(ctx->classes[i]);

	free(ctx->classes);
	free(ctx);
}


/**
 * An element belongs if the named attribute is present and equal.
 */
static bool _dom_collection_has_attr(struct dom_node_internal *node,
		void *vctx)
{
	dom_collection_attr_ctx *ctx = vctx;
	dom_string *value = NULL;
	bool match;

	if (node == ctx->root)
		return false;

	if (dom_element_get_attribute(node, ctx->name,
				      &value) != DOM_NO_ERR)
		return false;
	if (value == NULL)
		return false;

	match = dom_string_isequal(value, ctx->value);
	dom_string_unref(value);

	return match;
}

static void _dom_collection_attr_ctx_destroy(void *vctx)
{
	dom_collection_attr_ctx *ctx = vctx;

	dom_string_unref(ctx->name);
	dom_string_unref(ctx->value);
	free(ctx);
}


/**
 * The HTML document \a node belongs to, which for a document is itself.
 */
static struct dom_html_document *_dom_collection_document(
		struct dom_node_internal *node)
{
	if (node->type == DOM_DOCUMENT_NODE)
		return (struct dom_html_document *) node;

	return (struct dom_html_document *) node->owner;
}


/**
 * Finish a collection off with a context it owns.
 */
static dom_exception _dom_collection_create_owned(
		struct dom_node_internal *root,
		dom_callback_is_in_collection ic, void *ctx,
		void (*ctx_destroy)(void *),
		struct dom_html_collection **col)
{
	struct dom_html_document *doc = _dom_collection_document(root);
	dom_exception err;

	if (doc == NULL) {
		ctx_destroy(ctx);
		return DOM_NOT_SUPPORTED_ERR;
	}

	err = _dom_html_collection_create(doc, root, ic, ctx, col);
	if (err != DOM_NO_ERR) {
		ctx_destroy(ctx);
		return err;
	}

	(*col)->ctx_destroy = ctx_destroy;

	return DOM_NO_ERR;
}


/* Every element but the root (ctx, borrowed: the collection refs it). */
static bool _dom_collection_any(struct dom_node_internal *node, void *ctx)
{
	return node != ctx;
}

static void _dom_collection_no_ctx(void *ctx)
{
	(void) ctx;
}

/**
 * A live collection of the element children of \a root (Element.children,
 * ParentNode.children): siblings only, not the whole subtree.
 */
dom_exception dom_html_collection_create_children(struct dom_node *root,
		struct dom_html_collection **col)
{
	dom_exception err;

	if (root == NULL)
		return DOM_NOT_SUPPORTED_ERR;
	err = _dom_collection_create_owned((struct dom_node_internal *) root,
			_dom_collection_any, root, _dom_collection_no_ctx, col);
	if (err == DOM_NO_ERR)
		(*col)->children_only = true;
	return err;
}

/**
 * A live collection of the descendants of \a root carrying every class in
 * \a classnames.
 *
 * \param root        Node to search under; excluded from the result
 * \param classnames  Whitespace-separated set of class names
 * \param col         Pointer to location to receive the collection
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 *
 * An empty or whitespace-only \a classnames matches nothing, per spec --
 * NOT everything, which is what an empty "must have all of these" test
 * would otherwise say.
 */
dom_exception dom_html_collection_create_by_class_name(struct dom_node *root,
		dom_string *classnames, struct dom_html_collection **col)
{
	struct dom_node_internal *node = (struct dom_node_internal *) root;
	dom_collection_class_ctx *ctx;
	const char *data;
	size_t len, pos;
	uint32_t n = 0;

	if (node == NULL || classnames == NULL)
		return DOM_NOT_SUPPORTED_ERR;

	data = dom_string_data(classnames);
	len = dom_string_byte_length(classnames);

	/* The token separators are the HTML "ASCII whitespace" set, matching
	 * _dom_element_create_classes(): a class attribute wrapped across
	 * source lines separates its names with newlines. */
#define COLL_WS(c) ((c) == ' ' || (c) == '\t' || (c) == '\n' || \
		(c) == '\r' || (c) == '\f')

	for (pos = 0; pos < len; ) {
		if (COLL_WS(data[pos])) {
			pos++;
			continue;
		}
		while (pos < len && !COLL_WS(data[pos]))
			pos++;
		n++;
	}

	ctx = malloc(sizeof(*ctx));
	if (ctx == NULL)
		return DOM_NO_MEM_ERR;

	ctx->root = node;
	ctx->n_classes = 0;
	ctx->classes = (n > 0) ? malloc(n * sizeof(lwc_string *)) : NULL;

	if (n > 0 && ctx->classes == NULL) {
		free(ctx);
		return DOM_NO_MEM_ERR;
	}

	for (pos = 0; pos < len; ) {
		size_t start;

		if (COLL_WS(data[pos])) {
			pos++;
			continue;
		}
		start = pos;
		while (pos < len && !COLL_WS(data[pos]))
			pos++;

		if (lwc_intern_string(data + start, pos - start,
				&ctx->classes[ctx->n_classes]) !=
				lwc_error_ok) {
			_dom_collection_class_ctx_destroy(ctx);
			return DOM_NO_MEM_ERR;
		}
		ctx->n_classes++;
	}
#undef COLL_WS

	return _dom_collection_create_owned(node, _dom_collection_has_classes,
			ctx, _dom_collection_class_ctx_destroy, col);
}


/**
 * A live collection of the descendants of \a root whose \a name attribute
 * equals \a value.
 *
 * \param root   Node to search under; excluded from the result
 * \param name   Attribute to test
 * \param value  Value it must have, compared exactly
 * \param col    Pointer to location to receive the collection
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_collection_create_by_attribute(struct dom_node *root,
		dom_string *name, dom_string *value,
		struct dom_html_collection **col)
{
	struct dom_node_internal *node = (struct dom_node_internal *) root;
	dom_collection_attr_ctx *ctx;

	if (node == NULL || name == NULL || value == NULL)
		return DOM_NOT_SUPPORTED_ERR;

	ctx = malloc(sizeof(*ctx));
	if (ctx == NULL)
		return DOM_NO_MEM_ERR;

	ctx->root = node;
	ctx->name = dom_string_ref(name);
	ctx->value = dom_string_ref(value);

	return _dom_collection_create_owned(node, _dom_collection_has_attr,
			ctx, _dom_collection_attr_ctx_destroy, col);
}

