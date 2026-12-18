/*
 * Copyright 2026 NetSurf KolibriOS port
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

/**
 * \file
 * The HTML `popover` attribute -- see popover.h for what this is and why.
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <dom/dom.h>

#include "utils/corestrings.h"
#include "utils/log.h"

#include "html/private.h"
#include "html/dom_event.h"
#include "html/popover.h"

/* The session log (LOGS/NSDBG.TXT). NSLOG at INFO never reaches it. */
extern void nsk_log(const char *);

/** Marker stored as user data: the address is the value, nothing is read
 * through it, and it is never freed. */
static const char popover_open_marker[] = "popover-open";


/* exported interface documented in html/popover.h */
bool html_popover_is_popover(dom_node *node, bool *auto_state)
{
	dom_string *state = NULL;
	bool is_auto = true;
	bool ok = false;

	if (node != NULL) {
		dom_node_type type = DOM_NODE_TYPE_COUNT;

		if (dom_node_get_node_type(node, &type) != DOM_NO_ERR ||
				type != DOM_ELEMENT_NODE) {
			node = NULL;
		}
	}

	if (node == NULL) {
		if (auto_state != NULL) {
			*auto_state = false;
		}
		return false;
	}

	if (dom_element_get_attribute(node, corestring_dom_popover, &state) ==
			DOM_NO_ERR && state != NULL) {
		const char *s = dom_string_data(state);
		size_t n = dom_string_byte_length(state);

		/* The attribute is an enumerated one with an empty/invalid
		 * value default of "auto", so `popover` and `popover=""` and
		 * `popover=nonsense` are all auto popovers. "manual" is the
		 * one state light dismiss leaves alone. */
		ok = true;
		is_auto = !(n == 6 && strncasecmp(s, "manual", 6) == 0);
		dom_string_unref(state);
	}

	if (auto_state != NULL) {
		*auto_state = ok && is_auto;
	}

	return ok;
}


/* exported interface documented in html/popover.h */
bool html_popover_is_showing(dom_node *node)
{
	void *open = NULL;

	if (node == NULL) {
		return false;
	}

	if (dom_node_get_user_data(node, corestring_dom___ns_key_popover_open,
			&open) != DOM_NO_ERR) {
		return false;
	}

	return open != NULL;
}


/**
 * Restyle and re-box for a popover that has just appeared or gone.
 *
 * The scope is the panel's PARENT, never the panel itself: the state is read
 * from outside the panel too, by rules that select its siblings and by the
 * `:has()` that one.com hangs the chevron and the button tint off
 * (`._dropdown:has(._popover:popover-open) ._chevron`). The parent covers
 * both, because in this idiom the `:has()` subject IS the parent.
 *
 * Noting the ROOT instead -- which is what this did first, on the theory
 * that a `:has()` can sit on any ancestor and no scoped note covers that
 * (html_style_features_has(), a known gap) -- made every toggle a FULL
 * re-box: the climb that looks for a box to splice into runs off the top
 * (`INCDRY HTML:noparent`), bails, and rebuilds the document. On one.com
 * that was 3.5 seconds per click on the menu. A `:has()` further up than the
 * parent stays unrestyled, which is the same gap the rest of the engine
 * already has.
 */
static void popover_state_changed(html_content *html, dom_node *node)
{
	dom_node *scope = NULL;

	if (dom_node_get_parent_node(node, &scope) != DOM_NO_ERR) {
		scope = NULL;
	}

	if (scope == NULL) {
		scope = dom_node_ref(node);
	}

	/* Repaint everything, rather than the band the re-box works out for
	 * itself. That band is derived from where the disturbed subtree sits
	 * in the DOCUMENT, and a popover paints where its own `position:fixed`
	 * puts it -- which for the UA `top:0` is the top of the VIEWPORT, with
	 * no relation to the button that opened it. A menu hung off a button
	 * partway down the page produced `REBOXBAND band y=98` against a panel
	 * drawn at y=0..66: the state flipped, the box was built, the panel
	 * rendered correctly in a full render, and nothing appeared on screen.
	 * A toggle is one user action; the window is cheap next to the re-box
	 * it already pays for. */
	html->kos_dirty_all = true;

	html_kos_state_change_noted(html, scope, true);

	dom_node_unref(scope);
}


/**
 * Set or clear the showing flag on a node.
 *
 * \return true on success
 */
static bool popover_set_flag(dom_node *node, bool showing)
{
	void *old = NULL;

	return dom_node_set_user_data(node,
			corestring_dom___ns_key_popover_open,
			showing ? (void *) popover_open_marker : NULL,
			NULL, &old) == DOM_NO_ERR;
}


/**
 * Take a node off the top layer, if it is on it. Does not touch the flag.
 *
 * \return true if it was there
 */
static bool popover_stack_remove(html_content *html, dom_node *node)
{
	unsigned int i;

	for (i = 0; i < html->popover_count; i++) {
		if (html->popover_stack[i] != node) {
			continue;
		}

		dom_node_unref(html->popover_stack[i]);
		memmove(&html->popover_stack[i], &html->popover_stack[i + 1],
			(html->popover_count - i - 1) *
				sizeof(html->popover_stack[0]));
		html->popover_count--;
		html->popover_stack[html->popover_count] = NULL;
		return true;
	}

	return false;
}


/**
 * Reflect the showing state on the invoker that was just clicked.
 *
 * Only `aria-expanded`, and only where the author already put one -- one.com
 * ships `aria-expanded="false"` on the button precisely so it can be
 * updated. Done from the click rather than from show/hide because the click
 * already holds the invoker: finding the invokers of a given panel means
 * walking every button in the document, and there is nothing here worth
 * that.
 */
static void popover_update_invoker(dom_node *invoker, bool showing)
{
	bool has = false;

	if (invoker == NULL) {
		return;
	}

	if (dom_element_has_attribute(invoker, corestring_dom_aria_expanded,
			&has) != DOM_NO_ERR || has == false) {
		return;
	}

	dom_element_set_attribute(invoker, corestring_dom_aria_expanded,
			showing ? corestring_dom_true_ :
				  corestring_dom_false_);
}


/**
 * One line per state change into the session log: what moved, which
 * element, and how deep the top layer is now.
 */
static void popover_log(const char *what, dom_node *node,
		unsigned int count)
{
	dom_string *id = NULL;
	char b[160];

	if (dom_element_get_attribute(node, corestring_dom_id, &id) !=
			DOM_NO_ERR) {
		id = NULL;
	}

	snprintf(b, sizeof(b), "POPOVER %s node=%p id=%s open=%u\n",
		 what, (void *) node,
		 id != NULL ? dom_string_data(id) : "-", count);
	nsk_log(b);

	if (id != NULL) {
		dom_string_unref(id);
	}
}


/* exported interface documented in html/popover.h */
bool html_popover_show(html_content *html, dom_node *node)
{
	if (html == NULL || node == NULL ||
			html_popover_is_popover(node, NULL) == false) {
		return false;
	}

	if (html_popover_is_showing(node)) {
		return false;
	}

	/* A nesting deeper than the stack is a page doing something this
	 * engine has no use for; drop the oldest rather than refuse to open
	 * the one the reader just asked for. */
	if (html->popover_count == HTML_POPOVER_STACK_MAX) {
		dom_node *oldest = dom_node_ref(html->popover_stack[0]);

		html_popover_hide(html, oldest);
		dom_node_unref(oldest);
	}

	if (popover_set_flag(node, true) == false) {
		return false;
	}

	html->popover_stack[html->popover_count++] = dom_node_ref(node);

	popover_state_changed(html, node);

	popover_log("show", node, html->popover_count);

	return true;
}


/* exported interface documented in html/popover.h */
bool html_popover_hide(html_content *html, dom_node *node)
{
	if (html == NULL || node == NULL) {
		return false;
	}

	if (html_popover_is_showing(node) == false) {
		/* Still take it off the stack: a page that swapped the
		 * attribute out from under us must not strand an entry. */
		popover_stack_remove(html, node);
		return false;
	}

	popover_set_flag(node, false);
	popover_stack_remove(html, node);

	popover_state_changed(html, node);

	popover_log("hide", node, html->popover_count);

	return true;
}


/* exported interface documented in html/popover.h */
bool html_popover_toggle(html_content *html, dom_node *node)
{
	if (html_popover_is_showing(node)) {
		return html_popover_hide(html, node);
	}

	return html_popover_show(html, node);
}


/* exported interface documented in html/popover.h */
void html_popover_clear(html_content *html)
{
	unsigned int i;

	for (i = 0; i < html->popover_count; i++) {
		popover_set_flag(html->popover_stack[i], false);
		dom_node_unref(html->popover_stack[i]);
		html->popover_stack[i] = NULL;
	}

	html->popover_count = 0;
}


/**
 * Does \a outer contain \a inner, or are they the same node?
 */
static bool popover_contains(dom_node *outer, dom_node *inner)
{
	bool contains = false;

	if (outer == NULL || inner == NULL) {
		return false;
	}

	if (outer == inner) {
		return true;
	}

	if (dom_node_contains(outer, inner, &contains) != DOM_NO_ERR) {
		return false;
	}

	return contains;
}


/**
 * The nearest ancestor-or-self of \a node carrying `popovertarget`.
 *
 * A walk, not a test on the hit node: the click lands on whatever is
 * innermost, and one.com's button wraps its label in a `<span>` and its
 * chevron in an `<svg>`, so the hit node is never the button itself.
 *
 * \return referenced element, or NULL
 */
static dom_node *popover_invoker_for(dom_node *node, dom_string **target)
{
	dom_node *n = node;
	int depth;

	*target = NULL;

	if (n == NULL) {
		return NULL;
	}

	dom_node_ref(n);

	for (depth = 0; n != NULL && depth < 64; depth++) {
		dom_node *parent = NULL;
		dom_node_type type = DOM_NODE_TYPE_COUNT;

		if (dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
				type == DOM_ELEMENT_NODE) {
			dom_string *t = NULL;

			if (dom_element_get_attribute(n,
					corestring_dom_popovertarget, &t) ==
					DOM_NO_ERR && t != NULL) {
				*target = t;
				return n;
			}
		}

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
			parent = NULL;
		}
		dom_node_unref(n);
		n = parent;
	}

	if (n != NULL) {
		dom_node_unref(n);
	}

	return NULL;
}


/**
 * Close every showing `auto` popover the click landed outside of.
 *
 * "Outside" spares two things: the panel itself (and anything in it, so the
 * links inside a menu still work), and any ancestor chain leading to it,
 * which is what keeps a nested submenu from closing its parent. \a keep is
 * the popover the same click is about to toggle -- closing it here and
 * reopening it there would make the button that closes a menu reopen it.
 */
static void popover_light_dismiss(html_content *html, dom_node *node,
		dom_node *keep)
{
	unsigned int i = html->popover_count;

	/* Top down: hiding shortens the stack from wherever the entry sits. */
	while (i-- > 0) {
		dom_node *p;
		bool is_auto = false;

		if (i >= html->popover_count) {
			continue;
		}

		p = html->popover_stack[i];

		if (p == keep || popover_contains(p, node)) {
			continue;
		}

		if (html_popover_is_popover(p, &is_auto) && is_auto == false) {
			continue;
		}

		dom_node_ref(p);
		html_popover_hide(html, p);
		dom_node_unref(p);
	}
}


/* exported interface documented in html/popover.h */
bool html_popover_click(html_content *html, dom_node *node)
{
	dom_string *target_id = NULL;
	dom_node *invoker = NULL;
	dom_node *target = NULL;
	dom_string *action = NULL;
	bool acted = false;

	if (html == NULL || html->document == NULL) {
		return false;
	}

	invoker = popover_invoker_for(node, &target_id);

	if (invoker != NULL && dom_string_length(target_id) > 0) {
		dom_document_get_element_by_id(html->document, target_id,
				&target);
	}

	/* A target that is not a popover is not one of ours -- leave the
	 * click, and the open menus, alone. */
	if (target != NULL && html_popover_is_popover(target, NULL) == false) {
		dom_node_unref(target);
		target = NULL;
	}

	if (html->popover_count > 0) {
		popover_light_dismiss(html, node, target);
	}

	if (target == NULL) {
		goto out;
	}

	if (dom_element_get_attribute(invoker,
			corestring_dom_popovertargetaction, &action) !=
			DOM_NO_ERR) {
		action = NULL;
	}

	if (action != NULL && dom_string_byte_length(action) == 4 &&
			strncasecmp(dom_string_data(action), "show", 4) == 0) {
		html_popover_show(html, target);
	} else if (action != NULL && dom_string_byte_length(action) == 4 &&
			strncasecmp(dom_string_data(action), "hide", 4) == 0) {
		html_popover_hide(html, target);
	} else {
		html_popover_toggle(html, target);
	}

	popover_update_invoker(invoker, html_popover_is_showing(target));

	acted = true;

out:
	if (action != NULL) {
		dom_string_unref(action);
	}
	if (target != NULL) {
		dom_node_unref(target);
	}
	if (invoker != NULL) {
		dom_node_unref(invoker);
	}
	if (target_id != NULL) {
		dom_string_unref(target_id);
	}

	return acted;
}


/* exported interface documented in html/popover.h */
bool html_popover_dismiss_top(html_content *html)
{
	unsigned int i = html->popover_count;

	while (i-- > 0) {
		dom_node *p = html->popover_stack[i];
		bool is_auto = false;

		if (html_popover_is_popover(p, &is_auto) && is_auto == false) {
			continue;
		}

		dom_node_ref(p);
		html_popover_hide(html, p);
		dom_node_unref(p);
		return true;
	}

	return false;
}
