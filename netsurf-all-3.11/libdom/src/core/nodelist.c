/*
 * This file is part of libdom.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2007 John-Mark Bell <jmb@netsurf-browser.org>
 * Copyright 2009 Bo Yang <struggleyb.nku@gmail.com>
 */

#include <assert.h>
#include <stdlib.h>

#include <dom/core/node.h>
#include <dom/core/document.h>
#include <dom/core/nodelist.h>
#include <dom/core/string.h>

#include "core/document.h"
#include "core/node.h"
#include "core/nodelist.h"

#include "utils/utils.h"

/**
 * DOM node list
 */
struct dom_nodelist {
	dom_document *owner;	/**< Owning document */

	dom_node_internal *root;	
			/**< Root of applicable subtree */

	nodelist_type type;	/**< Type of this list */

	union {
		struct {
			dom_string *name;
					/**< Tag name to match */
			bool any_name;		/**< The name is '*' */
		} n;
		struct {
			bool any_namespace;	/**< The namespace is '*' */
			bool any_localname;	/**< The localname is '*' */
			dom_string *namespace;	/**< Namespace */
			dom_string *localname;	/**< Localname */
		} ns;			/**< Data for namespace matching */
	} data;

	uint32_t refcnt;		/**< Reference count */

	/**
	 * Memoised walk. See the note above dom_nodelist_get_length().
	 * Valid only while cache_gen equals the owning document's list_gen.
	 * cache_node is BORROWED.
	 */
	uint32_t cache_gen;
	uint32_t cache_len;
	bool cache_len_valid;
	uint32_t cache_idx;
	dom_node_internal *cache_node;
};

/**
 * Create a nodelist
 *
 * \param doc        Owning document
 * \param type	     The type of the NodeList
 * \param root       Root node of subtree that list applies to
 * \param tagname    Name of nodes in list (or NULL)
 * \param namespace  Namespace part of nodes in list (or NULL)
 * \param localname  Local part of nodes in list (or NULL)
 * \param list       Pointer to location to receive list
 * \return DOM_NO_ERR on success, DOM_NO_MEM_ERR on memory exhaustion
 *
 * ::root must be a node owned by ::doc
 *
 * The returned list will already be referenced, so the client need not
 * do so explicitly. The client must unref the list once finished with it.
 */
dom_exception _dom_nodelist_create(dom_document *doc, nodelist_type type,
		dom_node_internal *root, dom_string *tagname,
		dom_string *namespace, dom_string *localname,
		dom_nodelist **list)
{
	dom_nodelist *l;

	l = malloc(sizeof(dom_nodelist));
	if (l == NULL)
		return DOM_NO_MEM_ERR;

	dom_node_ref(doc);
	l->owner = doc;

	dom_node_ref(root);
	l->root = root;

	l->type = type;

	/* Empty, and stamped one generation behind whatever the document is
	 * on now, so the first read cannot mistake uninitialised state for a
	 * valid cache. */
	l->cache_gen = (doc != NULL) ? doc->list_gen - 1 : 1;
	l->cache_len = 0;
	l->cache_len_valid = false;
	l->cache_idx = 0;
	l->cache_node = NULL;

	if (type == DOM_NODELIST_BY_NAME || 
	    type == DOM_NODELIST_BY_NAME_CASELESS) {
		assert(tagname != NULL);
		l->data.n.any_name = false;
		if (dom_string_byte_length(tagname) == 1) {
			const char *ch = dom_string_data(tagname);
			if (*ch == '*') {
				l->data.n.any_name = true;
			}
		}
	
		l->data.n.name = dom_string_ref(tagname);
	} else if (type == DOM_NODELIST_BY_NAMESPACE ||
		   type == DOM_NODELIST_BY_NAMESPACE_CASELESS) {
		l->data.ns.any_localname = false;
		l->data.ns.any_namespace = false;
		if (localname != NULL) {
			if (dom_string_byte_length(localname) == 1) {
				const char *ch = dom_string_data(localname);
				if (*ch == '*') {
				   l->data.ns.any_localname = true;
				}
			}
			dom_string_ref(localname);
		}
		if (namespace != NULL) {
			if (dom_string_byte_length(namespace) == 1) {
				const char *ch = dom_string_data(namespace);
				if (*ch == '*') {
					l->data.ns.any_namespace = true;
				}
			}
			dom_string_ref(namespace);
		}

		l->data.ns.namespace = namespace;
		l->data.ns.localname = localname;
	} 

	l->refcnt = 1;

	*list = l;

	return DOM_NO_ERR;
}

/**
 * Claim a reference on a DOM node list
 *
 * \param list  The list to claim a reference on
 */
void dom_nodelist_ref(dom_nodelist *list)
{
	assert(list != NULL);
	list->refcnt++;
}

/**
 * Release a reference on a DOM node list
 *
 * \param list  The list to release the reference from
 *
 * If the reference count reaches zero, any memory claimed by the
 * list will be released
 */
void dom_nodelist_unref(dom_nodelist *list)
{
	if (list == NULL)
		return;

	if (--list->refcnt == 0) {
		dom_node_internal *owner = (dom_node_internal *) list->owner;
		switch (list->type) {
		case DOM_NODELIST_CHILDREN:
			/* Nothing to do */
			break;
		case DOM_NODELIST_BY_NAMESPACE:
		case DOM_NODELIST_BY_NAMESPACE_CASELESS:
			if (list->data.ns.namespace != NULL)
				dom_string_unref(list->data.ns.namespace);
			if (list->data.ns.localname != NULL)
				dom_string_unref(list->data.ns.localname);
			break;
		case DOM_NODELIST_BY_NAME:
		case DOM_NODELIST_BY_NAME_CASELESS:
			assert(list->data.n.name != NULL);
			dom_string_unref(list->data.n.name);
			break;
		}

		dom_node_unref(list->root);

		/* Remove list from document */
		_dom_document_remove_nodelist(list->owner, list);

		/* Destroy the list object */
		free(list);

		/* And release our reference on the owning document
		 * This must be last as, otherwise, it's possible that
		 * the document is destroyed before we are */
		dom_node_unref(owner);
	}
}

/* ---- live-list traversal --------------------------------------------------
 *
 * Both entry points below used to walk the subtree from the root on EVERY
 * call, so `for (i = 0; i < list.length; i++) list[i]` over N matches in a
 * document of M nodes cost O(N*M) -- two full walks per step. Sizzle does
 * exactly that: its matcher starts from `Expr.find.TAG("*", context)` and
 * indexes straight through the result, so one `$('div')` on thegoodocs.com
 * (6883 elements, 2383 divs) took 11.5 s here against 40 ms for the same
 * query through querySelectorAll, which answers with a snapshot. Reading
 * 2383 elements out of the live list alone was 19 s; `.length` on its own
 * was 2.8 ms a time (2026-08-30).
 *
 * The list stays live -- what is cached is the walk, stamped with the
 * document's list generation. Any node attach/detach and any attribute write
 * bumps that (see _dom_document_lists_dirty), so a cache never outlives a
 * change it could not see.
 *
 * Two things are remembered: the length, and the last (index, node) answered.
 * Sequential iteration resumes from that node instead of the root, which is
 * what turns the loop above back into a single walk. Going backwards, or
 * jumping to a smaller index, restarts from the root as before.
 *
 * cache_node is a BORROWED pointer, on the same argument the getElementById
 * index uses: a node cannot be destroyed while it is attached, and detaching
 * it bumps the generation, so a stale pointer can never be reached.
 */

/**
 * Does \a cur belong in \a list?
 */
static bool _dom_nodelist_matches(dom_nodelist *list, dom_node_internal *cur)
{
	switch (list->type) {
	case DOM_NODELIST_CHILDREN:
		return true;

	case DOM_NODELIST_BY_NAME:
		if (list->data.n.any_name == true ||
				(cur->name != NULL &&
				 dom_string_isequal(cur->name,
					 list->data.n.name)))
			return cur->type == DOM_ELEMENT_NODE;
		return false;

	case DOM_NODELIST_BY_NAME_CASELESS:
		if (list->data.n.any_name == true ||
				(cur->name != NULL &&
				 dom_string_caseless_isequal(cur->name,
					 list->data.n.name)))
			return cur->type == DOM_ELEMENT_NODE;
		return false;

	case DOM_NODELIST_BY_NAMESPACE:
		/* The NULL guard on the namespace comes from the item()
		 * version of this test; get_length() had none, so the two
		 * disagreed on a node with no namespace. Guarded is right. */
		if (list->data.ns.any_namespace == true ||
				(cur->namespace != NULL &&
				 dom_string_isequal(cur->namespace,
					 list->data.ns.namespace))) {
			if (list->data.ns.any_localname == true ||
					(cur->name != NULL &&
					 dom_string_isequal(cur->name,
						 list->data.ns.localname)))
				return cur->type == DOM_ELEMENT_NODE;
		}
		return false;

	case DOM_NODELIST_BY_NAMESPACE_CASELESS:
		if (list->data.ns.any_namespace == true ||
				(cur->namespace != NULL &&
				 dom_string_caseless_isequal(cur->namespace,
					 list->data.ns.namespace))) {
			if (list->data.ns.any_localname == true ||
					(cur->name != NULL &&
					 dom_string_caseless_isequal(cur->name,
						 list->data.ns.localname)))
				return cur->type == DOM_ELEMENT_NODE;
		}
		return false;
	}

	assert("Unknown list type" == NULL);
	return false;
}


/**
 * The node after \a cur in the list's traversal order, or NULL at the end.
 */
static dom_node_internal *_dom_nodelist_next(dom_nodelist *list,
		dom_node_internal *cur)
{
	dom_node_internal *parent;

	if (list->type == DOM_NODELIST_CHILDREN) {
		/* Just interested in sibling list */
		return cur->next;
	}

	/* Want a full in-order tree traversal */
	if (cur->first_child != NULL)
		return cur->first_child;
	if (cur->next != NULL)
		return cur->next;

	/* No children or siblings. Find first unvisited relation. */
	parent = cur->parent;
	while (parent != list->root && cur == parent->last_child) {
		cur = parent;
		parent = parent->parent;
	}

	return cur->next;
}


/**
 * The document generation this list's caches are valid for.
 */
static uint32_t _dom_nodelist_gen(dom_nodelist *list)
{
	return (list->owner != NULL) ? list->owner->list_gen : 0;
}


/**
 * Throw the caches away if the document has moved under them.
 */
static void _dom_nodelist_sync(dom_nodelist *list)
{
	uint32_t gen = _dom_nodelist_gen(list);

	if (list->cache_gen != gen) {
		list->cache_gen = gen;
		list->cache_len_valid = false;
		list->cache_node = NULL;
	}
}


/**
 * Retrieve the length of a node list
 *
 * \param list    List to retrieve length of
 * \param length  Pointer to location to receive length
 * \return DOM_NO_ERR.
 */
dom_exception dom_nodelist_get_length(dom_nodelist *list, uint32_t *length)
{
	dom_node_internal *cur;
	uint32_t len = 0;

	_dom_nodelist_sync(list);
	if (list->cache_len_valid) {
		*length = list->cache_len;
		return DOM_NO_ERR;
	}

	/* Traverse data structure */
	for (cur = list->root->first_child; cur != NULL;
			cur = _dom_nodelist_next(list, cur)) {
		if (_dom_nodelist_matches(list, cur))
			len++;
	}

	list->cache_len = len;
	list->cache_len_valid = true;

	*length = len;

	return DOM_NO_ERR;
}

/**
 * Retrieve an item from a node list
 *
 * \param list   The list to retrieve the item from
 * \param index  The list index to retrieve
 * \param node   Pointer to location to receive item
 * \return DOM_NO_ERR.
 *
 * ::index is a zero-based index into ::list.
 * ::index lies in the range [0, length-1]
 *
 * The returned node will have had its reference count increased. The client
 * should unref the node once it has finished with it.
 *
 * NOTE: If \ref node contains a node pointer already, it will *NOT* be
 * unreffed.  Managing the lifetime of that is up to the caller.
 */
dom_exception _dom_nodelist_item(dom_nodelist *list,
		uint32_t index, dom_node **node)
{
	dom_node_internal *cur;
	uint32_t count;

	_dom_nodelist_sync(list);

	/* A known length settles an out-of-range index without walking at
	 * all, which is the other half of `for (i = 0; i < list.length; i++)`
	 * -- the final, failing read. */
	if (list->cache_len_valid && index >= list->cache_len) {
		*node = NULL;
		return DOM_NO_ERR;
	}

	if (list->cache_node != NULL && index >= list->cache_idx) {
		/* Resume: cache_node is the match at cache_idx. */
		cur = list->cache_node;
		count = list->cache_idx + 1;
		if (index + 1 == count) {
			dom_node_ref(cur);
			*node = (dom_node *) cur;
			return DOM_NO_ERR;
		}
		cur = _dom_nodelist_next(list, cur);
	} else {
		cur = list->root->first_child;
		count = 0;
	}

	/* Traverse data structure */
	while (cur != NULL) {
		if (_dom_nodelist_matches(list, cur)) {
			count++;

			/* Stop if this is the requested index */
			if ((index + 1) == count)
				break;
		}

		cur = _dom_nodelist_next(list, cur);
	}

	if (cur != NULL) {
		list->cache_idx = index;
		list->cache_node = cur;
		dom_node_ref(cur);
	}
	*node = (dom_node *) cur;

	return DOM_NO_ERR;
}

/**
 * Match a nodelist instance against a set of nodelist creation parameters
 *
 * \param list       List to match
 * \param type	     The type of the NodeList
 * \param root       Root node of subtree that list applies to
 * \param tagname    Name of nodes in list (or NULL)
 * \param namespace  Namespace part of nodes in list (or NULL)
 * \param localname  Local part of nodes in list (or NULL)
 * \return true if list matches, false otherwise
 */
bool _dom_nodelist_match(dom_nodelist *list, nodelist_type type,
		dom_node_internal *root, dom_string *tagname, 
		dom_string *namespace, dom_string *localname)
{
	if (list->root != root)
		return false;

	if (list->type != type)
		return false;
	
	switch (list->type) {
	case DOM_NODELIST_CHILDREN:
		return true;
	case DOM_NODELIST_BY_NAME:
		return dom_string_isequal(list->data.n.name, tagname);
	case DOM_NODELIST_BY_NAMESPACE:
		return dom_string_isequal(list->data.ns.namespace, namespace) &&
			dom_string_isequal(list->data.ns.localname, localname);
	case DOM_NODELIST_BY_NAME_CASELESS:
		return dom_string_caseless_isequal(list->data.n.name, tagname);
	case DOM_NODELIST_BY_NAMESPACE_CASELESS:
		return dom_string_caseless_isequal(list->data.ns.namespace,
						   namespace) &&
			dom_string_caseless_isequal(list->data.ns.localname,
						    localname);
	}
	
	return false;
}

/**
 * Test whether the two NodeList are equal
 *
 * \param l1  One list
 * \param l2  The other list
 * \reutrn true for equal, false otherwise.
 */
bool _dom_nodelist_equal(dom_nodelist *l1, dom_nodelist *l2)
{
	return _dom_nodelist_match(l1, l1->type, l2->root, l2->data.n.name, 
			l2->data.ns.namespace, l2->data.ns.localname);
}

