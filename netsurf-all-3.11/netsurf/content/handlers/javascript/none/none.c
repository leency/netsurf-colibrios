/*
 * Copyright 2012 Vincent Sanders <vince@netsurf-browser.org>
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

/** \file
 * Dummy implementation of javascript engine functions.
 */

#include "utils/errors.h"
#include "content/content.h"
#include "utils/nsoption.h"

#include "javascript/js.h"
#include "utils/log.h"

void js_initialise(void)
{
	nsoption_set_bool(enable_js, false);
}

void js_finalise(void)
{
}

nserror js_newheap(int timeout, jsheap **heap)
{
	*heap = NULL;
	return NSERROR_OK;
}

void js_destroyheap(jsheap *heap)
{
}

nserror js_newthread(jsheap *heap, void *win_priv, void *doc_priv, bool borrowed_heap, jsthread **thread)
{
	*thread = NULL;
	return NSERROR_NOT_IMPLEMENTED;
}

nserror js_closethread(jsthread *thread)
{
	return NSERROR_OK;
}

void js_destroythread(jsthread *thread)
{
}

bool js_exec(jsthread *thread, const uint8_t *txt, size_t txtlen, const char *name)
{
	return true;
}

bool js_fire_event(jsthread *thread, const char *type, struct dom_document *doc, struct dom_node *target)
{
	return true;
}

bool js_fire_window_event(jsthread *thread, const char *type, const char *state_json)
{
	return true;
}

bool js_fire_window_dom_event_phase(jsthread *thread, struct dom_event *evt,
				    struct dom_node *doc, bool capture)
{
	return true;
}

void js_handle_new_element(jsthread *thread, struct dom_element *node)
{
}

bool js_input_pattern_mismatch(jsthread *thread, struct dom_node *node)
{
	return false;
}

void js_handle_element_attribute(jsthread *thread, struct dom_element *node,
		struct dom_string *name)
{
}

void js_handle_element_connected(jsthread *thread, struct dom_element *node)
{
}

bool js_element_may_react(jsthread *thread, struct dom_element *node)
{
	return false;
}

bool js_custom_element_defined(const char *name, size_t len)
{
	return false;
}

void js_module_set_map(jsthread *thread, js_module_map_fn map)
{
}

void js_module_set_hooks(jsthread *thread, js_module_source_fn source,
			 js_module_request_fn request,
			 js_module_cancel_fn cancel, void *source_pw,
			 const char *base)
{
}

size_t js_form_custom_values(jsthread *thread, struct dom_node *form,
			     char ***values_out)
{
	*values_out = NULL;
	return 0;
}

void js_form_custom_reset(jsthread *thread, struct dom_node *form)
{
}

void js_handle_element_disconnected(jsthread *thread, struct dom_element *node)
{
}

void js_handle_attribute_changed(jsthread *thread, struct dom_element *node,
				 struct dom_string *name,
				 struct dom_string *old,
				 struct dom_string *nval)
{
}

void js_event_cleanup(jsthread *thread, struct dom_event *evt)
{
}

void js_parse_hold(int delta)
{
}

void js_drain_jobs(jsthread *thread)
{
}
