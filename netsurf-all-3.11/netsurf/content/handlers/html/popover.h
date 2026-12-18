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
 * The HTML `popover` attribute.
 *
 * A popover is a declarative disclosure widget: the panel carries
 * `popover=auto|manual|hint`, and a `<button popovertarget=id>` shows and
 * hides it with no script at all. That is how one.com's "24/7 support" menu
 * works, and why it opens in Chrome with scripting switched off.
 *
 * Two pieces make it work here:
 *
 *  - the SHOWING STATE, which is not a content attribute (HTML gives
 *    `popover` no `open` counterpart on purpose, so a page cannot fake it
 *    with setAttribute). It lives in node user data under
 *    `__ns_key_popover_open`, which is what css/select.c reads to answer
 *    `:popover-open` -- and the UA sheet's `[popover]:not(:popover-open)
 *    { display:none }` is what actually hides a closed panel.
 *
 *  - the TOP LAYER, kept as html_content::popover_stack. HTML puts a showing
 *    popover in a layer above the whole document; we approximate that with
 *    `position:fixed` and the largest z-index (see default.css) and use the
 *    stack only for ordering and for light dismiss.
 */

#ifndef NETSURF_HTML_POPOVER_H_
#define NETSURF_HTML_POPOVER_H_

#include <stdbool.h>

struct html_content;
struct dom_node;

/**
 * Is this element a popover -- does it carry a valid `popover` attribute?
 *
 * \param node  element to test
 * \param auto_state  if non-NULL, receives true for the `auto` and `hint`
 *                    states (the ones light dismiss closes) and false for
 *                    `manual`
 * \return true if \a node is a popover
 */
bool html_popover_is_popover(struct dom_node *node, bool *auto_state);

/**
 * Is this popover currently showing?
 */
bool html_popover_is_showing(struct dom_node *node);

/**
 * Show a popover, pushing it onto the top layer.
 *
 * \return true if the state changed
 */
bool html_popover_show(struct html_content *html, struct dom_node *node);

/**
 * Hide a popover, taking it off the top layer.
 *
 * \return true if the state changed
 */
bool html_popover_hide(struct html_content *html, struct dom_node *node);

/**
 * Toggle a popover.
 *
 * \return true if the state changed
 */
bool html_popover_toggle(struct html_content *html, struct dom_node *node);

/**
 * Run the popover half of a click's activation behaviour.
 *
 * Light dismiss first -- every showing `auto` popover that does not contain
 * \a node closes -- then, if \a node is inside an element with
 * `popovertarget`, that target is shown, hidden or toggled per
 * `popovertargetaction`.
 *
 * \param html  the content
 * \param node  the innermost node the click landed on
 * \return true if the click was consumed by a popover invoker
 */
bool html_popover_click(struct html_content *html, struct dom_node *node);

/**
 * Close the topmost showing `auto` popover, for the Escape key.
 *
 * \return true if one was closed
 */
bool html_popover_dismiss_top(struct html_content *html);

/**
 * Drop the whole top layer, releasing its references.
 *
 * Called when the content is destroyed, and on navigation.
 */
void html_popover_clear(struct html_content *html);

#endif
