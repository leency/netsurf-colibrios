/*
 * This file is part of libdom.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 Bo Yang <struggleyb.nku@gmail.com>
 */

#ifndef dom_events_custom_event_h_
#define dom_events_custom_event_h_

#include <stdbool.h>
#include <dom/core/exceptions.h>
#include <dom/core/string.h>

typedef struct dom_custom_event dom_custom_event;

struct dom_event;

/* Exact-class test, as for UI/mouse/keyboard events. Distinct from
 * dom_event_is_custom(), whose flag is never set. */
bool _dom_event_is_custom_event(struct dom_event *evt);
#define dom_event_is_custom_event(e) \
		_dom_event_is_custom_event((struct dom_event *) (e))

dom_exception _dom_custom_event_get_detail(dom_custom_event *evt,
		void **detail);
#define dom_custom_event_get_detail(e, d) \
		_dom_custom_event_get_detail((dom_custom_event *) (e),\
		(void **) (d))

dom_exception _dom_custom_event_init_ns(dom_custom_event *evt, 
		dom_string *namespace, dom_string *type,
		bool bubble, bool cancelable, void *detail);
#define dom_custom_event_init_ns(e, n, t, b, c, d) \
		_dom_custom_event_init_ns((dom_custom_event *) (e), \
		(dom_string *) (n), (dom_string *) (t), \
		(bool) (b), (bool) (c), (void *) (d))

#endif
