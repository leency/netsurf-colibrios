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
 * The text-selection half of HTMLInputElement and HTMLTextAreaElement.
 *
 * selectionStart, selectionEnd, selectionDirection, setSelectionRange(),
 * select() and setRangeText() are word-for-word the same on both interfaces,
 * and nsgenbind emits one translation unit per interface -- so the shared
 * body lives in a header both prologues include, the way nsk_cssrules.h is
 * shared between CSSStyleSheet and CSSRuleList.
 *
 * All of it was declared and none of it implemented, which is what input
 * masks, autocomplete widgets, "select the text on focus" handlers and
 * caret-position arithmetic are all built on: reading selectionStart gave
 * undefined, so every one of them computed NaN and either did nothing or
 * wiped the field.
 */

#ifndef NETSURF_QUICKJS_NSK_TEXTSEL_H
#define NETSURF_QUICKJS_NSK_TEXTSEL_H

#include <limits.h>
#include <stdbool.h>
#include <string.h>

#include "desktop/textarea.h"
#include "html/box.h"
#include "html/box_construct.h"
#include "html/form_internal.h"
#include "javascript/quickjs/qjs.h"

/**
 * The editable widget behind a form control, or NULL.
 *
 * There is only one while the control has a box: an input that has never
 * been laid out, or one inside `display: none`, has no widget and therefore
 * no selection to report.
 */
static struct textarea *nsk_textsel_widget(dom_node *node)
{
	struct box *box;

	if (node == NULL) {
		return NULL;
	}

	box = box_for_node(node);
	if (box == NULL || box->gadget == NULL) {
		return NULL;
	}

	if (box->gadget->type != GADGET_TEXTAREA &&
	    box->gadget->type != GADGET_TEXTBOX &&
	    box->gadget->type != GADGET_PASSWORD) {
		return NULL;
	}

	return box->gadget->data.text.ta;
}

/**
 * Length of a control's value in characters, for the no-widget fallback.
 *
 * A control with no box still has a value, and the DOM answer for an
 * unfocused field is a collapsed selection at its end.  Returning that beats
 * returning null: script that reads selectionStart to slice the value gets a
 * sane index rather than one that throws.
 */
/* Push a scripted `.value` write into the widget NOW.
 *
 * libdom's set_value stores the string and raises no mutation event, so
 * nothing told the widget until the next re-box re-seeded it. Between the
 * two, the element lied in both directions: setSelectionRange() was
 * clamped against the OLD text, and the next keystroke was inserted into
 * the old text and reported through `input` as such. Monaco writes the
 * current line into its hidden textarea and then places the selection at
 * every cursor move, so each typed character came back as "old line plus
 * one char at a stale caret" and the editor deduced garbage from the diff
 * -- "export default editor;" duplicated on every key (tests/vscode,
 * 2026-09-05). The sync compares DOM against widget and seeds without an
 * `input` (form_gadget_update_value: control->value already matches). */
static void nsk_textsel_sync_widget(dom_node *node)
{
	struct box *box = (node == NULL) ? NULL : box_for_node(node);

	if (box != NULL && box->gadget != NULL) {
		form_gadget_sync_with_dom(box->gadget);
	}
}

static unsigned int nsk_textsel_value_length(dom_node *node)
{
	struct box *box = (node == NULL) ? NULL : box_for_node(node);
	unsigned int len = 0;

	if (box != NULL && box->gadget != NULL &&
	    box->gadget->value != NULL) {
		len = (unsigned int)strlen(box->gadget->value);
	}

	return len;
}

/* A selection offset argument: negatives and NaN are 0, the widget clamps
 * the top. -1 with an exception pending. */
static int nsk_textsel_arg(JSContext *ctx, JSValueConst v, unsigned int *out)
{
	double d;

	if (JS_ToFloat64(ctx, &d, v) < 0) {
		return -1;
	}
	if (!(d > 0)) {
		*out = 0;
	} else if (d >= (double)UINT_MAX) {
		*out = UINT_MAX;
	} else {
		*out = (unsigned int)d;
	}
	return 0;
}

/** selectionStart or selectionEnd. */
static JSValue nsk_textsel_get(JSContext *ctx, dom_node *node, bool want_end)
{
	struct textarea *ta = nsk_textsel_widget(node);
	unsigned int start = 0, end = 0;

	if (ta == NULL ||
	    textarea_get_selection_range(ta, &start, &end) == false) {
		start = end = nsk_textsel_value_length(node);
	}
	return JS_NewUint32(ctx, want_end ? end : start);
}

/**
 * Move one end of the selection, leaving the other where it is.
 *
 * Assigning to selectionStart past the current end collapses the range there,
 * which is what the DOM specifies rather than an error.
 */
static JSValue nsk_textsel_set(JSContext *ctx, dom_node *node, bool set_end,
			       JSValueConst v)
{
	struct textarea *ta = nsk_textsel_widget(node);
	unsigned int start = 0, end = 0, val;

	if (nsk_textsel_arg(ctx, v, &val) < 0) {
		return JS_EXCEPTION;
	}
	if (ta == NULL ||
	    textarea_get_selection_range(ta, &start, &end) == false) {
		return JS_UNDEFINED;
	}
	if (set_end) {
		end = val;
		if (start > end) {
			start = end;
		}
	} else {
		start = val;
		if (end < start) {
			end = start;
		}
	}
	textarea_set_selection_range(ta, start, end);
	return JS_UNDEFINED;
}

/**
 * The current selection as a pair, for callers that need it as data rather
 * than as a pushed value.
 *
 * setRangeText() with no explicit range splices over the selection, so it
 * wants the two numbers the getters would have pushed.  A control with no
 * widget yet reports an empty range at the start, which makes setRangeText()
 * an insert at position 0 rather than a no-op.
 *
 * \param node   the input or textarea
 * \param start  updated with the selection start
 * \param end    updated with the selection end
 */
static void nsk_textsel_range(dom_node *node, unsigned int *start,
			      unsigned int *end)
{
	struct textarea *ta = nsk_textsel_widget(node);

	*start = *end = 0;

	if (ta != NULL) {
		textarea_get_selection_range(ta, start, end);
	}
}

/**
 * setSelectionRange(start, end [, direction]).
 *
 * The direction argument is accepted and dropped: the widget keeps a
 * selection anchor for shift-arrow editing but has no notion of a
 * script-chosen direction, and no caller has ever needed the value back
 * other than to pass it in.
 */
static JSValue nsk_textsel_set_range(JSContext *ctx, dom_node *node,
				     JSValueConst *argv)
{
	struct textarea *ta = nsk_textsel_widget(node);
	unsigned int start, end;

	if (nsk_textsel_arg(ctx, argv[0], &start) < 0 ||
	    nsk_textsel_arg(ctx, argv[1], &end) < 0) {
		return JS_EXCEPTION;
	}
	if (ta == NULL) {
		return JS_UNDEFINED;
	}
	if (end < start) {
		end = start;
	}
	textarea_set_selection_range(ta, start, end);
	return JS_UNDEFINED;
}

/**
 * select() -- select the whole value.
 *
 * textarea_set_selection_range() clamps, so UINT_MAX is "to the end" without
 * having to measure the text first.
 */
static void nsk_textsel_select_all(dom_node *node)
{
	struct textarea *ta = nsk_textsel_widget(node);

	if (ta != NULL) {
		textarea_set_selection_range(ta, 0, UINT_MAX);
	}
}

#endif
