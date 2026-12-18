/*
 * This file is part of libdom.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 Bo Yang <struggleyb.nku@gmail.com>
 */

#include <assert.h>

#include "core/document.h"
#include "events/dispatch.h"
#include "events/mutation_event.h"

#include "utils/utils.h"


/* Re-entrancy guard for the mutation events.
 *
 * These are dispatched synchronously from inside the tree operation that
 * caused them, so a listener that mutates the tree lands straight back here,
 * one C frame chain deeper. Real pages nest one or two levels; a page that
 * nests without bound takes the whole 8 MiB stack with it, and what the user
 * sees is not a misbehaving page but a wedged browser -- chatgpt.com's
 * composer did exactly that on submit: tens of thousands of
 * `Uncaught error in JS DOMAttrModified listener: RangeError: Maximum call
 * stack size exceeded`, two JS frames apiece, because the depth was all in C.
 *
 * Past the cap the event is simply not dispatched. That is a loss -- a
 * MutationObserver misses records it should have had -- but it is the same
 * loss the spec's own batching would have imposed on a page looping this
 * way, and it leaves a browser that still answers.
 */
#define DOM_MUTATION_MAX_DEPTH 64

static unsigned dom_mutation_depth;

static bool dom_mutation_enter(void)
{
	if (dom_mutation_depth >= DOM_MUTATION_MAX_DEPTH) {
		return false;
	}
	dom_mutation_depth++;
	return true;
}

static void dom_mutation_leave(void)
{
	if (dom_mutation_depth > 0) {
		dom_mutation_depth--;
	}
}

/**
 * Dispatch a DOMNodeInserted/DOMNodeRemoved event
 *
 * \param doc      The document object
 * \param et       The EventTarget object
 * \param type     "DOMNodeInserted" or "DOMNodeRemoved"
 * \param related  The parent of the removed/inserted node
 * \param success  Whether this event's default action get called
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception __dom_dispatch_node_change_event(dom_document *doc,
		dom_event_target *et, dom_event_target *related,
		dom_mutation_type change, bool *success)
{
	struct dom_mutation_event *evt;
	dom_string *type = NULL;
	dom_exception err;

	/* Same guard as the document variant below (reddit, 2026-09-11):
	 * the second crash came through here, at a fragment child that was
	 * __idata_start. */
	if (et != NULL && (((dom_node *) et)->vtable == NULL ||
			   !DOM_REFCNT_SANE(((dom_node *) et)->refcnt))) {
		if (dom_refcnt_bogus_report != NULL)
			dom_refcnt_bogus_report(et,
				__builtin_return_address(0),
				"node_change_target");
		return DOM_NO_ERR;
	}

	/* No target, nothing to dispatch at. A mutation event goes to the
	 * changed node's parent, and a detached node has none: setting .data
	 * on a text node that is not in the tree arrives here with et == NULL.
	 * dom_event_target_dispatch_event() reads the vtable straight off the
	 * target, and on ColibriOS the zero page is mapped -- so instead of
	 * trapping cleanly it loads "MENU" out of the executable header and
	 * calls through it. */
	if (et == NULL) {
		return DOM_NO_ERR;
	}

	err = _dom_mutation_event_create(&evt);
	if (err != DOM_NO_ERR)
		return err;

	if (change == DOM_MUTATION_ADDITION) {
		type = dom_string_ref(doc->_memo_domnodeinserted);
	} else if (change == DOM_MUTATION_REMOVAL) {
		type = dom_string_ref(doc->_memo_domnoderemoved);
	} else {
		assert("Should never be here" == NULL);
	}

	/* Initialise the event with corresponding parameters */
	err = dom_mutation_event_init(evt, type, true, false, 
			related, NULL, NULL, NULL, change);
	dom_string_unref(type);
	if (err != DOM_NO_ERR) {
		goto cleanup;
	}

	if (dom_mutation_enter() == false) {
		/* Capped: nothing was dispatched, so nothing cancelled the
		 * default action. Saying so explicitly matters -- `success`
		 * is the caller's answer, and it would otherwise keep
		 * whatever was on the stack. */
		if (success != NULL) {
			*success = true;
		}
		err = DOM_NO_ERR;
		goto cleanup;
	}
	err = dom_event_target_dispatch_event(et, evt, success);
	dom_mutation_leave();
	if (err != DOM_NO_ERR)
		goto cleanup;
	
cleanup:
	dom_event_unref(evt);

	return err;
}

/**
 * Dispatch a DOMNodeInsertedIntoDocument/DOMNodeRemovedFromDocument event
 *
 * \param doc      The document object
 * \param et       The EventTarget object
 * \param type     "DOMNodeInserted" or "DOMNodeRemoved"
 * \param success  Whether this event's default action get called
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception __dom_dispatch_node_change_document_event(dom_document *doc,
		dom_event_target *et, dom_mutation_type change, bool *success)
{
	struct dom_mutation_event *evt;
	dom_string *type = NULL;
	dom_exception err;

	/* The same call through the header, one level down (reddit,
	 * 2026-09-11): a target whose memory had been reused -- vtable 0,
	 * first_child pointing into crt0's command-line buffer -- came in
	 * from the subtree walk under an insertBefore. `call *8(vtable)`
	 * then ran the MENUET02 header and faulted at 0x13, three frames
	 * away from anything that names the node. Refuse it here and hand
	 * the pointer to the refcount tripwire, which prints the heap
	 * guard's allocation and free sites for the block. */
	if (et != NULL && (((dom_node *) et)->vtable == NULL ||
			   !DOM_REFCNT_SANE(((dom_node *) et)->refcnt))) {
		if (dom_refcnt_bogus_report != NULL)
			dom_refcnt_bogus_report(et,
				__builtin_return_address(0),
				"node_change_document_target");
		return DOM_NO_ERR;
	}

	/* No target, nothing to dispatch at. A mutation event goes to the
	 * changed node's parent, and a detached node has none: setting .data
	 * on a text node that is not in the tree arrives here with et == NULL.
	 * dom_event_target_dispatch_event() reads the vtable straight off the
	 * target, and on ColibriOS the zero page is mapped -- so instead of
	 * trapping cleanly it loads "MENU" out of the executable header and
	 * calls through it. */
	if (et == NULL) {
		return DOM_NO_ERR;
	}

	err = _dom_mutation_event_create(&evt);
	if (err != DOM_NO_ERR)
		return err;

	if (change == DOM_MUTATION_ADDITION) {
		type = dom_string_ref(doc->_memo_domnodeinsertedintodocument);
	} else if (change == DOM_MUTATION_REMOVAL) {
		type = dom_string_ref(doc->_memo_domnoderemovedfromdocument);
	} else {
		assert("Should never be here" == NULL);
	}

	/* Initialise the event with corresponding parameters */
	err = dom_mutation_event_init(evt, type, true, false, NULL,
			NULL, NULL, NULL, change);
	dom_string_unref(type);
	if (err != DOM_NO_ERR)
		goto cleanup;

	if (dom_mutation_enter() == false) {
		/* Capped: nothing was dispatched, so nothing cancelled the
		 * default action. Saying so explicitly matters -- `success`
		 * is the caller's answer, and it would otherwise keep
		 * whatever was on the stack. */
		if (success != NULL) {
			*success = true;
		}
		err = DOM_NO_ERR;
		goto cleanup;
	}
	err = dom_event_target_dispatch_event(et, evt, success);
	dom_mutation_leave();
	if (err != DOM_NO_ERR)
		goto cleanup;
	
cleanup:
	dom_event_unref(evt);

	return err;
}

/**
 * Dispatch a DOMAttrModified event
 *
 * \param doc        The Document object
 * \param et         The EventTarget
 * \param prev       The previous value before change
 * \param new        The new value after change
 * \param related    The related EventTarget
 * \param attr_name  The Attribute name
 * \param change     How this attribute change
 * \param success    Whether this event's default handler get called
 * \return DOM_NO_ERR on success, appropirate dom_exception on failure.
 */
dom_exception __dom_dispatch_attr_modified_event(dom_document *doc,
		dom_event_target *et, dom_string *prev, dom_string *new,
		dom_event_target *related, dom_string *attr_name, 
		dom_mutation_type change, bool *success)
{
	struct dom_mutation_event *evt;
	dom_string *type = NULL;
	dom_exception err;

	/* No target, nothing to dispatch at. A mutation event goes to the
	 * changed node's parent, and a detached node has none: setting .data
	 * on a text node that is not in the tree arrives here with et == NULL.
	 * dom_event_target_dispatch_event() reads the vtable straight off the
	 * target, and on ColibriOS the zero page is mapped -- so instead of
	 * trapping cleanly it loads "MENU" out of the executable header and
	 * calls through it. */
	if (et == NULL) {
		return DOM_NO_ERR;
	}

	err = _dom_mutation_event_create(&evt);
	if (err != DOM_NO_ERR)
		return err;
	
	type = dom_string_ref(doc->_memo_domattrmodified);

	/* Initialise the event with corresponding parameters */
	err = dom_mutation_event_init(evt, type, true, false, related, 
			prev, new, attr_name, change);
	dom_string_unref(type);
	if (err != DOM_NO_ERR) {
		goto cleanup;
	}

	if (dom_mutation_enter() == false) {
		/* Capped: nothing was dispatched, so nothing cancelled the
		 * default action. Saying so explicitly matters -- `success`
		 * is the caller's answer, and it would otherwise keep
		 * whatever was on the stack. */
		if (success != NULL) {
			*success = true;
		}
		err = DOM_NO_ERR;
		goto cleanup;
	}
	err = dom_event_target_dispatch_event(et, evt, success);
	dom_mutation_leave();

cleanup:
	dom_event_unref(evt);

	return err;
}

/**
 * Dispatch a DOMCharacterDataModified event
 *
 * \param et       The EventTarget object
 * \param prev     The preValue of the DOMCharacterData
 * \param new      The newValue of the DOMCharacterData
 * \param success  Whether this event's default handler get called
 * \return DOM_NO_ERR on success, appropirate dom_exception on failure.
 *
 * TODO:
 * The character_data object may be a part of a Attr node, if so, another 
 * DOMAttrModified event should be dispatched, too. But for now, we did not
 * support any XML feature, so just leave it as this.
 */
dom_exception __dom_dispatch_characterdata_modified_event(
		dom_document *doc, dom_event_target *et,
		dom_string *prev, dom_string *new, bool *success)
{
	struct dom_mutation_event *evt;
	dom_string *type = NULL;
	dom_exception err;

	/* No target, nothing to dispatch at. A mutation event goes to the
	 * changed node's parent, and a detached node has none: setting .data
	 * on a text node that is not in the tree arrives here with et == NULL.
	 * dom_event_target_dispatch_event() reads the vtable straight off the
	 * target, and on ColibriOS the zero page is mapped -- so instead of
	 * trapping cleanly it loads "MENU" out of the executable header and
	 * calls through it. */
	if (et == NULL) {
		return DOM_NO_ERR;
	}

	err = _dom_mutation_event_create(&evt);
	if (err != DOM_NO_ERR)
		return err;
	
	type = dom_string_ref(doc->_memo_domcharacterdatamodified);

	err = dom_mutation_event_init(evt, type, true, false, et, prev, 
			new, NULL, DOM_MUTATION_MODIFICATION);
	dom_string_unref(type);
	if (err != DOM_NO_ERR) {
		goto cleanup;
	}

	if (dom_mutation_enter() == false) {
		/* Capped: nothing was dispatched, so nothing cancelled the
		 * default action. Saying so explicitly matters -- `success`
		 * is the caller's answer, and it would otherwise keep
		 * whatever was on the stack. */
		if (success != NULL) {
			*success = true;
		}
		err = DOM_NO_ERR;
		goto cleanup;
	}
	err = dom_event_target_dispatch_event(et, evt, success);
	dom_mutation_leave();

cleanup:
	dom_event_unref(evt);

	return err;
}

/**
 * Dispatch a DOMSubtreeModified event
 *
 * \param doc      The Document
 * \param et       The EventTarget object
 * \param success  Whether this event's default handler get called
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception __dom_dispatch_subtree_modified_event(dom_document *doc,
		dom_event_target *et, bool *success)
{
	struct dom_mutation_event *evt;
	dom_string *type = NULL;
	dom_exception err;

	/* No target, nothing to dispatch at. A mutation event goes to the
	 * changed node's parent, and a detached node has none: setting .data
	 * on a text node that is not in the tree arrives here with et == NULL.
	 * dom_event_target_dispatch_event() reads the vtable straight off the
	 * target, and on ColibriOS the zero page is mapped -- so instead of
	 * trapping cleanly it loads "MENU" out of the executable header and
	 * calls through it. */
	if (et == NULL) {
		return DOM_NO_ERR;
	}

	err = _dom_mutation_event_create(&evt);
	if (err != DOM_NO_ERR)
		return err;
	
	type = dom_string_ref(doc->_memo_domsubtreemodified);

	err = dom_mutation_event_init(evt, type, true, false, et, NULL, 
			NULL, NULL, DOM_MUTATION_MODIFICATION);
	dom_string_unref(type);
	if (err != DOM_NO_ERR) {
		goto cleanup;
	}

	if (dom_mutation_enter() == false) {
		/* Capped: nothing was dispatched, so nothing cancelled the
		 * default action. Saying so explicitly matters -- `success`
		 * is the caller's answer, and it would otherwise keep
		 * whatever was on the stack. */
		if (success != NULL) {
			*success = true;
		}
		err = DOM_NO_ERR;
		goto cleanup;
	}
	err = dom_event_target_dispatch_event(et, evt, success);
	dom_mutation_leave();

cleanup:
	dom_event_unref(evt);

	return err;
}

/**
 * Dispatch a generic event
 *
 * \param doc         The Document
 * \param et          The EventTarget object
 * \param name        The name of the event
 * \param len         The length of the name string
 * \param bubble      Whether this event bubbles
 * \param cancelable  Whether this event can be cancelable
 * \param success     Whether this event's default handler get called
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_dispatch_generic_event(dom_document *doc,
		dom_event_target *et, dom_string *event_name,
		bool bubble, bool cancelable, bool *success)
{
	struct dom_event *evt;
	dom_exception err;

	/* No target, nothing to dispatch at. A mutation event goes to the
	 * changed node's parent, and a detached node has none: setting .data
	 * on a text node that is not in the tree arrives here with et == NULL.
	 * dom_event_target_dispatch_event() reads the vtable straight off the
	 * target, and on ColibriOS the zero page is mapped -- so instead of
	 * trapping cleanly it loads "MENU" out of the executable header and
	 * calls through it. */
	if (et == NULL) {
		return DOM_NO_ERR;
	}

	UNUSED(doc);

	err = _dom_event_create(&evt);
	if (err != DOM_NO_ERR)
		return err;
	
	err = dom_event_init(evt, event_name, bubble, cancelable);

	if (err != DOM_NO_ERR) {
		goto cleanup;
	}

	if (dom_mutation_enter() == false) {
		/* Capped: nothing was dispatched, so nothing cancelled the
		 * default action. Saying so explicitly matters -- `success`
		 * is the caller's answer, and it would otherwise keep
		 * whatever was on the stack. */
		if (success != NULL) {
			*success = true;
		}
		err = DOM_NO_ERR;
		goto cleanup;
	}
	err = dom_event_target_dispatch_event(et, evt, success);
	dom_mutation_leave();

cleanup:
	dom_event_unref(evt);

	return err;
}

