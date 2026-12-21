/*
 * This file is part of libdom.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 Bo Yang <struggleyb.nku@gmail.com>
 */

#include <assert.h>
#include <stdlib.h>
#include <time.h>

#include "events/event.h"

#include "core/string.h"
#include "core/node.h"
#include "core/document.h"
#include "utils/utils.h"

static void _virtual_dom_event_destroy(dom_event *evt);

static const struct dom_event_private_vtable _event_vtable = {
	_virtual_dom_event_destroy
};

/* Constructor */
dom_exception _dom_event_create(dom_event **evt)
{
	*evt = (dom_event *) malloc(sizeof(dom_event));
	if (*evt == NULL) 
		return DOM_NO_MEM_ERR;
	
	(*evt)->vtable = &_event_vtable;

	return _dom_event_initialise(*evt);
}

/* Destructor */
void _dom_event_destroy(dom_event *evt)
{
	_dom_event_finalise(evt);

	free(evt);
}

/* Initialise function */
dom_exception _dom_event_initialise(dom_event *evt)
{
	evt->stop = false;
	evt->stop_now = false;
	evt->prevent_default = false;
	evt->custom = false;
	evt->composed = false;

	evt->type = NULL;

	evt->namespace = NULL;

	/* Never set anywhere but dispatch, so an event that is read before it
	 * is dispatched -- document.createEvent(), then .target -- handed out
	 * whatever malloc() left here. _dom_event_get_target() then took a
	 * reference on that garbage and the bindings pushed it as a node. */
	evt->target = NULL;
	evt->current = NULL;

	evt->refcnt = 1;
	evt->in_dispatch = false;
	evt->is_initialised = false;
	evt->is_trusted = true;

	return DOM_NO_ERR;
}

/**
 * Set the event's target, holding a reference to it.
 *
 * Dispatch used to assign these two fields directly, borrowing the node for
 * as long as the dispatch ran and leaving the pointer behind afterwards. That
 * is safe only while nothing keeps the event: script that stores the event
 * object -- or merely reads e.target from a later turn -- comes back to a node
 * that may since have been freed, and on a page whose iframes are town down
 * and rebuilt on a timer that is a matter of when, not if.
 *
 * Owning the target is also what the DOM says: event.target keeps the node
 * reachable for as long as the event is.
 */
void _dom_event_set_target(dom_event *evt, dom_event_target *et)
{
	if (evt->target == et)
		return;
	if (et != NULL)
		dom_node_ref(et);
	if (evt->target != NULL)
		dom_node_unref(evt->target);
	evt->target = et;
}

/**
 * Set the event's current target, holding a reference to it.
 *
 * Reassigned at every step of the capture/bubble walk, so this must release
 * the previous one as it goes.
 */
void _dom_event_set_current(dom_event *evt, dom_event_target *et)
{
	if (evt->current == et)
		return;
	if (et != NULL)
		dom_node_ref(et);
	if (evt->current != NULL)
		dom_node_unref(evt->current);
	evt->current = et;
}

/* Finalise function */
void _dom_event_finalise(dom_event *evt)
{
	if (evt->type != NULL)
		dom_string_unref(evt->type);
	if (evt->namespace != NULL)
		dom_string_unref(evt->namespace);
	
	evt->stop = false;
	evt->stop_now = false;
	evt->prevent_default = false;
	evt->custom = false;
	evt->composed = false;

	evt->type = NULL;

	evt->namespace = NULL;

	_dom_event_set_target(evt, NULL);
	_dom_event_set_current(evt, NULL);

	evt->in_dispatch = false;
}

/* The virtual destroy function */
void _virtual_dom_event_destroy(dom_event *evt)
{
	_dom_event_destroy(evt);
}

/*----------------------------------------------------------------------*/
/* The public API */

/**
 * Claim a reference on this event object
 *
 * \param evt  The Event object
 */
void _dom_event_ref(dom_event *evt)
{
	evt->refcnt++;
}

/**
 * Release a reference on this event object
 *
 * \param evt  The Event object
 */
void _dom_event_unref(dom_event *evt)
{
	if (evt->refcnt > 0)
		evt->refcnt--;

	if (evt->refcnt == 0)
		dom_event_destroy(evt);
}


/**
 * Get the event type
 *
 * \param evt   The event object
 * \parnm type  The returned event type
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_event_get_type(dom_event *evt, dom_string **type)
{
	*type = dom_string_ref(evt->type);
	
	return DOM_NO_ERR;
}

/**
 * Get the target node of this event
 *
 * \param evt     The event object
 * \param target  The target node
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_event_get_target(dom_event *evt, dom_event_target **target)
{
	*target = evt->target;
	dom_node_ref(*target);

	return DOM_NO_ERR;
}

/**
 * Get the current target of this event
 *
 * \param evt      The event object
 * \param current  The current event target node
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_event_get_current_target(dom_event *evt,
		dom_event_target **current)
{
	*current = evt->current;
	dom_node_ref(*current);

	return DOM_NO_ERR;
}

/**
 * Get the current phase of this event
 *
 * \param evt    The Event object
 * \param phase  The returned value
 * \return DOM_NO_ERR.
 */
dom_exception _dom_event_get_event_phase(dom_event *evt,
		dom_event_flow_phase *phase)
{
	*phase = evt->phase;
	return DOM_NO_ERR;
}

/**
 * Get whether this event can bubble
 *
 * \param evt      The Event object
 * \param bubbles  The returned value
 * \return DOM_NO_ERR.
 */
dom_exception _dom_event_get_bubbles(dom_event *evt, bool *bubbles)
{
	*bubbles = evt->bubble;
	return DOM_NO_ERR;
}

/**
 * Get whether this event can be cancelable
 *
 * \param evt         The Event object
 * \param cancelable  The returned value
 * \return DOM_NO_ERR.
 */
dom_exception _dom_event_get_cancelable(dom_event *evt, bool *cancelable)
{
	*cancelable = evt->cancelable;
	return DOM_NO_ERR;
}

/**
 * Get the event's generation timestamp 
 *
 * \param evt        The Event object
 * \param timestamp  The returned value
 * \return DOM_NO_ERR.
 */
dom_exception _dom_event_get_timestamp(dom_event *evt, unsigned int *timestamp)
{
	*timestamp = evt->timestamp;
	return DOM_NO_ERR;
}

/**
 * Stop propagation of the event
 *
 * \param evt  The Event object
 * \return DOM_NO_ERR.
 */
dom_exception _dom_event_stop_propagation(dom_event *evt)
{
	evt->stop = true;

	return DOM_NO_ERR;
}

/**
 * Prevent the default action of this event
 *
 * \param evt  The Event object
 * \return DOM_NO_ERR.
 */
dom_exception _dom_event_prevent_default(dom_event *evt)
{
	/* DOM 3.6: preventDefault() does nothing at all unless the event is
	 * cancelable. Honouring it regardless made `dispatchEvent()` answer
	 * false and `defaultPrevented` answer true for events nobody can
	 * cancel -- and pages call preventDefault() defensively inside
	 * handlers for non-cancelable events all the time, so the callers
	 * that act on that answer were being told to stand down by code that
	 * had asked for nothing. */
	if (evt->cancelable == false) {
		return DOM_NO_ERR;
	}

	evt->prevent_default = true;
	return DOM_NO_ERR;
}

/**
 * Initialise the event object 
 *
 * \param evt         The event object
 * \param type        The type of this event
 * \param bubble      Whether this event can bubble
 * \param cancelable  Whether this event is cancelable
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_event_init(dom_event *evt, dom_string *type, 
		bool bubble, bool cancelable)
{
	evt->type = dom_string_ref(type);
	evt->bubble = bubble;
	evt->cancelable = cancelable;
	evt->is_initialised = true;

	/* No clock read here: a page load creates ~100k mutation events and a
	 * clock read costs ~9us under QEMU. Event.timeStamp fills it lazily. */
	evt->timestamp = 0;

	return DOM_NO_ERR;
}

/**
 * Get the namespace of this event
 *
 * \param evt        The event object
 * \param namespace  The returned namespace of this event
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_event_get_namespace(dom_event *evt,
		dom_string **namespace)
{
	*namespace = dom_string_ref(evt->namespace);
	
	return DOM_NO_ERR;
}

/**
 * Whether this is a custom event
 *
 * \param evt     The event object
 * \param custom  The returned value
 * \return DOM_NO_ERR.
 */
dom_exception _dom_event_is_custom(dom_event *evt, bool *custom)
{
	*custom = evt->custom;

	return DOM_NO_ERR;
}
	
/**
 * Stop the event propagation immediately
 *
 * \param evt  The event object
 * \return DOM_NO_ERR.
 */
dom_exception _dom_event_stop_immediate_propagation(dom_event *evt)
{
	evt->stop_now = true;

	return DOM_NO_ERR;
}

/**
 * Whether the default action is prevented
 *
 * \param evt        The event object
 * \param prevented  The returned value
 * \return DOM_NO_ERR.
 */
dom_exception _dom_event_is_default_prevented(dom_event *evt, bool *prevented)
{
	*prevented = evt->prevent_default;

	return DOM_NO_ERR;
}

/**
 * Initialise the event with namespace
 *
 * \param evt         The event object
 * \param namespace   The namespace of this event
 * \param type        The event type
 * \param bubble      Whether this event has a bubble phase
 * \param cancelable  Whether this event is cancelable
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_event_init_ns(dom_event *evt, dom_string *namespace,
		dom_string *type, bool bubble, bool cancelable)
{
	evt->type = dom_string_ref(type);

	evt->namespace = dom_string_ref(namespace);

	evt->bubble = bubble;
	evt->cancelable = cancelable;
	evt->is_initialised = true;

	return DOM_NO_ERR;
}

/**
 * Return whether or not the event is in dispatch currently.
 *
 * \param evt The event object
 * \param result Pointer to result object
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_event_in_dispatch(dom_event *evt, bool *result)
{
	*result = evt->in_dispatch;

	return DOM_NO_ERR;
}

/**
 * Has stopPropagation() or stopImmediatePropagation() been called on the
 * event during the dispatch in progress?
 *
 * The dispatch loop reads the two flags itself between path targets; this
 * lets the embedder's default-action hook -- which runs after the loop, and
 * runs even when propagation was stopped -- decide whether to continue the
 * path to a target libdom does not model (the Window).
 *
 * \param evt     The event object
 * \param result  Pointer to result
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_event_is_propagation_stopped(dom_event *evt, bool *result)
{
	*result = (evt->stop || evt->stop_now);

	return DOM_NO_ERR;
}

dom_exception _dom_event_is_immediate_propagation_stopped(dom_event *evt,
		bool *result)
{
	*result = evt->stop_now;

	return DOM_NO_ERR;
}

/**
 * Return whether or not the event is currently initialised.
 *
 * \param evt The event object
 * \param result Pointer to result object
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_event_is_initialised(dom_event *evt, bool *result)
{
	*result = evt->is_initialised;

	return DOM_NO_ERR;
}

/**
 * Return whether or not the event is currently trusted.
 *
 * \param evt The event object
 * \param result Pointer to result object
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_event_get_is_trusted(dom_event *evt, bool *result)
{
	*result = evt->is_trusted;

	return DOM_NO_ERR;
}

/**
 * Set whether or not the event is currently trusted.
 *
 * \param evt The event object
 * \param trusted Whether or not the event is to be trusted
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_event_set_is_trusted(dom_event *evt, bool trusted)
{
	evt->is_trusted = trusted;

	return DOM_NO_ERR;
}

/**
 * Get the composed flag: whether the event propagates out of a shadow tree
 * that is its target's own root.
 *
 * \param evt     The event object
 * \param result  The returned flag
 * \return DOM_NO_ERR.
 */
dom_exception _dom_event_get_composed(dom_event *evt, bool *result)
{
	*result = evt->composed;

	return DOM_NO_ERR;
}

/**
 * Set the composed flag.
 *
 * \param evt       The event object
 * \param composed  The new value
 * \return DOM_NO_ERR.
 */
dom_exception _dom_event_set_composed(dom_event *evt, bool composed)
{
	evt->composed = composed;

	return DOM_NO_ERR;
}
