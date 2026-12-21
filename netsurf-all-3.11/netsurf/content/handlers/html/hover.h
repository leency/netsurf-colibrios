/*
 * Copyright 2026 NetSurf Browser Project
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
 */

/**
 * \file
 * `:hover` state tracking and the restyle it drives (ColibriOS).
 *
 * The pointer moves far more often than anything else the browser reacts to,
 * and the port's only way to apply a changed style used to be a full re-box
 * of the document. Hovering cannot pay that. So the state change is applied
 * as narrowly as it can be:
 *
 *  - a document whose sheets never mention `:hover` does nothing at all;
 *  - otherwise only the elements whose hover state actually changed -- the
 *    two pointer-to-root chains below their common ancestor -- are
 *    re-selected;
 *  - when the resulting style differs only in properties that affect
 *    painting, the new style is swapped into the boxes in place and the area
 *    is repainted, with no layout and no box construction;
 *  - anything else falls back to the ordinary debounced re-box.
 */

#ifndef NETSURF_HTML_HOVER_H
#define NETSURF_HTML_HOVER_H

#include <stdbool.h>

struct html_content;
struct dom_node;

/**
 * Note the element the pointer is now over and restyle what that changed.
 *
 * \param html  the content
 * \param node  innermost node under the pointer, or NULL if the pointer is
 *              not over the document at all. Need not be an element: the
 *              nearest enclosing one is used.
 */
void html_hover_update(struct html_content *html, struct dom_node *node);

/**
 * Drop the hover state, without restyling. For content destruction, and for
 * a re-box, which re-selects everything anyway.
 */
void html_hover_fini(struct html_content *html);

/**
 * Apply a changed inline `style` to one element without a re-box.
 *
 * Same machinery as the hover fast path, driven from the attribute mutation
 * instead of the pointer: the element is re-selected, and if the new style
 * differs only in paint properties it is swapped into the boxes and the area
 * repainted. Descendants are re-selected when an inherited property moved.
 *
 * This is what keeps an animated `style` off the re-box path. A blinking
 * caret, a fading overlay and a progress bar are all one element's `style`
 * rewritten several times a second, and a re-box each time costs the whole
 * DOM->box rebuild -- and takes the focused text widget with it.
 *
 * \return true if the change was fully applied, so no re-box is needed.
 *         False means the caller must schedule one as before.
 */
bool html_restyle_element_inplace(struct html_content *html,
				  struct dom_node *node);

/**
 * Forget which subtree the in-place restyle last gave up on for budget.
 *
 * Call when the re-box that refusal owed starts, and on content destruction:
 * until then a write inside that subtree is refused without walking it again.
 */
void html_restyle_inplace_forget(void);

/**
 * Restyle what a change of input focus moved, on the same fast path.
 *
 * `:focus` and `:focus-within` behave exactly as `:hover` does -- one element
 * and all of its ancestors change state -- so the same chain walk applies
 * them. Call it AFTER the new focus is in place, since the walk re-selects
 * against it.
 *
 * \param html  the content
 * \param was   the element that had the focus, or NULL
 * \param now   the element that has it now, or NULL
 */
void html_focus_restyle(struct html_content *html, struct dom_node *was,
			struct dom_node *now);

extern const char *nsk_hover_diff_prop;
extern int nsk_hover_diff_pseudo;
extern const char *nsk_inlstyle_why;

#endif
