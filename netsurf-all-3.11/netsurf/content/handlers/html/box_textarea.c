/*
 * Copyright 2013 Michael Drake <tlsa@netsurf-browser.org>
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
 * Box tree treeview box replacement (implementation).
 */

#include <string.h>
#include <dom/dom.h>

#include "utils/config.h"
#include "utils/corestrings.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "netsurf/css.h"
#include "netsurf/keypress.h"
#include "netsurf/misc.h"
#include "desktop/textarea.h"

#include "html/private.h"
#include "html/interaction.h"
#include "html/box.h"
#include "html/box_inspect.h"
#include "html/box_textarea.h"
#include "html/font.h"
#include "html/form_internal.h"


/**
 * Is this text widget parked out of sight, so that the core's caret would be
 * drawn somewhere the user is not looking?
 *
 * The "hidden textarea" is how every in-browser code editor takes input: a
 * real <textarea>, kept a pixel or two wide inside a box collapsed to nothing
 * with `overflow: hidden`, exists purely to receive keystrokes, while the
 * editor paints the text and its own caret itself. The focus belongs there --
 * that is the whole point of the element -- but our caret does not. It would
 * be a SECOND caret, drawn at the parking spot rather than at the text.
 *
 * CodeMirror on beautifier.io parks its textarea at `x2 y-2 w1 h12` inside a
 * `width: 3px; height: 0` wrapper it moves near the cursor, so the red core
 * caret landed a few pixels left of, and two above, the real one -- and
 * shifted as the wrapper was repositioned.
 *
 * A collapsed clip is the signal, and it is a safe one: a field the user is
 * meant to see and type into is never inside a zero-sized `overflow: hidden`
 * ancestor.
 */
static bool box_textarea_caret_parked(struct box *box)
{
	struct box *b;

	/* A transparent caret-color (auto = the text colour) draws nothing:
	 * Monaco's hidden <textarea> is `color:transparent`. */
	if (box->style != NULL) {
		css_color c = 0;

		if (css_computed_caret_color(box->style, &c) !=
				CSS_CARET_COLOR_COLOR)
			css_computed_color(box->style, &c);
		if ((c >> 24) == 0)
			return true;
	}

	for (b = box->parent; b != NULL; b = b->parent) {
		if (b->style == NULL) {
			continue;
		}

		/* Root and <body>: their overflow goes to the viewport and clips
		 * nothing. youtube's body is `overflow-y: scroll` at 0px tall
		 * (ytd-app is absolute), and its search box lost the caret. */
		if (b->parent == NULL || b->parent->parent == NULL) {
			continue;
		}

		if (css_computed_overflow_x(b->style) == CSS_OVERFLOW_VISIBLE &&
		    css_computed_overflow_y(b->style) == CSS_OVERFLOW_VISIBLE) {
			continue;
		}

		if (b->width <= 0 || b->height <= 0) {
			return true;
		}
	}

	return false;
}


nserror box_textarea_keypress(html_content *html, struct box *box, uint32_t key)
{
	struct form_control *gadget = box->gadget;
	struct textarea *ta = gadget->data.text.ta;
	struct form* form = box->gadget->form;
	struct content *c = (struct content *)html;
	nserror res = NSERROR_OK;

	assert(ta != NULL);

	if (gadget->type == GADGET_TEXTAREA) {
		if (textarea_keypress(ta, key)) {
			return NSERROR_OK;
		} else {
			return NSERROR_INVALID;
		}
	}

	/* non textarea input */
	switch (key) {
	case NS_KEY_NL:
	case NS_KEY_CR:
		if (form) {
			/* Implicit submission: same activation path as
			 * clicking the submit button, so the submit event
			 * has to fire (and be cancelable) here too. */
			res = form_submit_activated(content_get_url(c),
					  html->bw,
					  form,
					  NULL);
		}
		break;

	case NS_KEY_TAB:
		{
			struct form_control *next_input;
			/* Find next text entry field that is actually
			 * displayed (i.e. has an associated box) */
			for (next_input = gadget->next;
			     next_input &&
				     ((next_input->type != GADGET_TEXTBOX &&
				       next_input->type != GADGET_TEXTAREA &&
				       next_input->type != GADGET_PASSWORD) ||
				      !next_input->box);
			     next_input = next_input->next)
				;

			if (next_input != NULL) {
				textarea_set_caret(ta, -1);
				textarea_set_caret(next_input->data.text.ta, 0);
			}
		}
		break;

	case NS_KEY_SHIFT_TAB:
		{
			struct form_control *prev_input;
			/* Find previous text entry field that is actually
			 * displayed (i.e. has an associated box) */
			for (prev_input = gadget->prev;
			     prev_input &&
				     ((prev_input->type != GADGET_TEXTBOX &&
				       prev_input->type != GADGET_TEXTAREA &&
				       prev_input->type != GADGET_PASSWORD) ||
				      !prev_input->box);
			     prev_input = prev_input->prev)
				;

			if (prev_input != NULL) {
				textarea_set_caret(ta, -1);
				textarea_set_caret(prev_input->data.text.ta, 0);
			}
		}
		break;

	default:
		/* Pass to textarea widget */
		if (!textarea_keypress(ta, key)) {
			res = NSERROR_INVALID;
		}
		break;
	}

	return res;
}


/**
 * Callback for html form textareas.
 */
static void box_textarea_callback(void *data, struct textarea_msg *msg)
{
	struct form_textarea_data *d = data;
	struct form_control *gadget = d->gadget;
	struct html_content *html = d->gadget->html;
	struct box *box = gadget->box;

	/* The control outlives any one box (it is shared across rebuilds),
	 * so its back-pointer can be empty while the element still has a
	 * live box: the mapping on the element is the truth. With neither
	 * there is nothing on screen for the message to act on. */
	if (box == NULL && gadget->node != NULL)
		box = box_for_node((dom_node *) gadget->node);
	if (box == NULL) {
		{ extern void nsk_log(const char *); static int budget = 20;
		  if (budget > 0) { budget--; char lb[80];
			snprintf(lb, sizeof(lb), "TACB nobox msg=%d gadget=%p\n",
				 (int) msg->type, (void *) gadget);
			nsk_log(lb); } }
		return;
	}
	if (gadget->box == NULL)
		gadget->box = box;

	switch (msg->type) {
	case TEXTAREA_MSG_DRAG_REPORT:
		if (msg->data.drag == TEXTAREA_DRAG_NONE) {
			/* Textarea drag finished */
			html_drag_type drag_type = HTML_DRAG_NONE;
			union html_drag_owner drag_owner;
			drag_owner.no_owner = true;

			html_set_drag_type(html, drag_type, drag_owner,
					NULL);
		} else {
			/* Textarea drag started */
			struct rect rect = {
				.x0 = INT_MIN,
				.y0 = INT_MIN,
				.x1 = INT_MAX,
				.y1 = INT_MAX
			};
			union html_drag_owner drag_owner;
			drag_owner.textarea = box;

			switch (msg->data.drag) {
			case TEXTAREA_DRAG_SCROLLBAR:
				html_set_drag_type(html,
						   HTML_DRAG_TEXTAREA_SCROLLBAR,
						   drag_owner,
						   &rect);
				break;

			case TEXTAREA_DRAG_SELECTION:
				html_set_drag_type(html,
						   HTML_DRAG_TEXTAREA_SELECTION,
						   drag_owner,
						   &rect);
				break;

			default:
				NSLOG(netsurf, INFO,
				      "Drag type %d not handled.",
				      msg->data.drag);
				/* This is a logic faliure in the
				 * front end code so abort.
				 */
				assert(0);
				break;
			}
		}
		break;

	case TEXTAREA_MSG_REDRAW_REQUEST:
	{
		/* Request redraw of the required textarea rectangle */
		int x, y;

		if (html->reflowing == true) {
			/* Can't redraw during layout, and it will
			 * be redrawn after layout anyway. */
			break;
		}

		box_coords(box, &x, &y);

		/* The widget paints inside its own border box and nowhere
		 * else, but asks for its whole text run: Monaco's 1px hidden
		 * <textarea> holds a few lines of context, and every key
		 * repainted 581x600 of the editor around it. */
		{
			int x0 = msg->data.redraw.x0;
			int y0 = msg->data.redraw.y0;
			int x1 = msg->data.redraw.x1;
			int y1 = msg->data.redraw.y1;
			int l = -box->border[LEFT].width;
			int t = -box->border[TOP].width;
			int r = box->padding[LEFT] + box->width +
					box->padding[RIGHT] +
					box->border[RIGHT].width;
			int b = box->padding[TOP] + box->height +
					box->padding[BOTTOM] +
					box->border[BOTTOM].width;

			if (x0 < l) x0 = l;
			if (y0 < t) y0 = t;
			if (x1 > r) x1 = r;
			if (y1 > b) y1 = b;
			if (x1 <= x0 || y1 <= y0)
				break;

			content__request_redraw((struct content *)html,
					x + x0, y + y0, x1 - x0, y1 - y0);
		}
	}
		break;

	case TEXTAREA_MSG_SELECTION_REPORT:
		if (msg->data.selection.have_selection) {
			/* Textarea now has a selection */
			union html_selection_owner sel_owner;
			sel_owner.textarea = box;

			html_set_selection(html, HTML_SELECTION_TEXTAREA,
					sel_owner,
					msg->data.selection.read_only);
		} else {
			/* The textarea now has no selection */
			union html_selection_owner sel_owner;
			sel_owner.none = true;

			html_set_selection(html, HTML_SELECTION_NONE,
					sel_owner, true);
		}
		break;

	case TEXTAREA_MSG_CARET_UPDATE:
		if (html->bw == NULL)
			break;

		/* A reflow putting back the caret of a field that does not hold
		 * the focus is not focus arriving. Monaco's palette <input> and
		 * the editor's <textarea> both keep a caret; each layout handed
		 * the focus to the other, the class flip re-boxed, and the next
		 * layout handed it back -- endlessly (tests/vscode, F1). */
		if (textarea_caret_restoring(msg->ta) &&
		    (dom_node *)gadget->node != html->focus_node)
			break;

		if (msg->data.caret.type == TEXTAREA_CARET_HIDE ||
		    box_textarea_caret_parked(box)) {
			union html_focus_owner focus_owner;
			focus_owner.textarea = box;
			html_set_focus(html, HTML_FOCUS_TEXTAREA,
					focus_owner, true, 0, 0, 0, NULL);
		} else {
			union html_focus_owner focus_owner;
			focus_owner.textarea = box;
			html_set_focus(html, HTML_FOCUS_TEXTAREA,
					focus_owner, false,
					msg->data.caret.pos.x,
					msg->data.caret.pos.y,
					msg->data.caret.pos.height,
					msg->data.caret.pos.clip);
		}
		break;

	case TEXTAREA_MSG_TEXT_MODIFIED:
		form_gadget_update_value(gadget,
					 strndup(msg->data.modified.text,
						 msg->data.modified.len));
		break;
	}
}


/**
 * Read the element's `placeholder` attribute into the widget.
 *
 * The hint is not part of the control's value and owns no box, so nothing in
 * the layout path ever looks at it again: the attribute was consulted once,
 * when the widget was built, and a later write never reached the field.
 * web.mit.edu renders its search box with a decorative
 * `<span class="es-search__placeholder">` over the input and hands Vue the
 * same string as `:placeholder`, then clears it in the component's mounted()
 * hook -- so a browser that keeps reading the attribute paints the span
 * alone, and this one painted both, the hint in the field's own 22px grey
 * across the site's 15px overlay.
 *
 * NULL (no attribute) and "" both clear the hint, which is what removing the
 * attribute has to mean.
 */
static void box_textarea_load_placeholder(struct textarea *ta,
		struct dom_node *node)
{
	dom_string *hint = NULL;

	if (dom_element_get_attribute((dom_element *) node,
			corestring_dom_placeholder, &hint) != DOM_NO_ERR) {
		return;
	}

	textarea_set_placeholder(ta,
			hint != NULL ? dom_string_data(hint) : NULL);

	/* TEMPORARY: paired with PHCOL -- did the attribute survive the
	 * shadow-root template, what did it say, and (now that reuse and
	 * attribute writes come through here too) when did it change. */
	{ extern void nsk_log(const char *);
	  static int phset_n;
	  if (phset_n < 12) {
		char b[120];
		phset_n++;
		snprintf(b, sizeof(b), "PHSET have=%d [%.40s]\n",
			hint != NULL, hint != NULL ?
				dom_string_data(hint) : "");
		nsk_log(b);
	  }
	}

	if (hint != NULL) {
		dom_string_unref(hint);
	}
}


/**
 * Push an author `::placeholder` colour into the widget, if there is one.
 *
 * Colour and opacity both matter: github.com hides its hint under a floating
 * label with `::placeholder { opacity: 0 }`, and without honouring that the
 * two strings draw on top of each other.  Called on reuse as well as on
 * creation, because a late-arriving sheet restyles an existing widget.
 */
static void box_textarea_style_placeholder(struct box *box,
		struct textarea *ta)
{
	const css_computed_style *ps;
	css_color col = 0;
	css_fixed opacity = INTTOFIX(1);
	int alpha;

	if (box->styles == NULL)
		return;
	ps = box->styles->styles[CSS_PSEUDO_ELEMENT_PLACEHOLDER];
	if (ps == NULL)
		return;

	css_computed_color(ps, &col);
	css_computed_opacity(ps, &opacity);

	alpha = FIXTOINT(FMUL(opacity, INTTOFIX(col >> 24)));

	/* TEMPORARY: an alpha of 0 here silences the hint entirely
	 * (textarea.c only paints a styled placeholder while alpha > 0), and
	 * reddit.com's search field came up blank. Say what the pseudo style
	 * actually resolved to, once per control. */
	{ extern void nsk_log(const char *);
	  static int phcol_n;
	  if (phcol_n < 12) {
		char b[120];
		phcol_n++;
		snprintf(b, sizeof(b), "PHCOL col=%08x op=%d alpha=%d\n",
			(unsigned) col, (int) FIXTOINT(FMUL(opacity,
				INTTOFIX(100))), alpha);
		nsk_log(b);
	  }
	}
	if (alpha < 0)
		alpha = 0;
	else if (alpha > 255)
		alpha = 255;

	textarea_set_placeholder_colour(ta, nscss_color_to_ns(col) & 0xffffff,
			(uint8_t) alpha);
}


/* Exported interface, documented in box_textarea.h */
bool box_textarea_create_textarea(html_content *html,
		struct box *box, struct dom_node *node)
{
	dom_string *dom_text = NULL;
	dom_exception err;
	textarea_setup ta_setup;
	textarea_flags ta_flags;
	plot_font_style_t fstyle = {
		.family = PLOT_FONT_FAMILY_SANS_SERIF,
		.size = 10 * PLOT_STYLE_SCALE,
		.weight = 400,
		.flags = FONTF_NONE,
		.background = 0,
		.foreground = 0,
	};
	bool read_only = false;
	bool disabled = false;
	struct form_control *gadget = box->gadget;
	const char *text;

	assert(gadget != NULL);

	/* A script can retype an input under its parse-time gadget
	 * (input.type = 'text' on what was type=hidden): the re-box then
	 * builds a text box against a gadget of the old type. Render it
	 * widgetless rather than asserting the whole browser down. */
	if (gadget->type != GADGET_TEXTAREA &&
	    gadget->type != GADGET_TEXTBOX &&
	    gadget->type != GADGET_PASSWORD)
		return false;

	if (gadget->type == GADGET_TEXTAREA) {
		dom_html_text_area_element *textarea =
				(dom_html_text_area_element *) node;
		int32_t rows = 0;
		ta_flags = TEXTAREA_MULTILINE;

		/* Remember rows= so layout can rescale the em height hint
		 * (css/hints.c) into line-heights. */
		if (dom_html_text_area_element_get_rows(textarea, &rows) ==
				DOM_NO_ERR && rows > 0) {
			gadget->rows = rows;
		}

		err = dom_html_text_area_element_get_read_only(
				textarea, &read_only);
		if (err != DOM_NO_ERR)
			return false;

		err = dom_html_text_area_element_get_disabled(
				textarea, &disabled);
		if (err != DOM_NO_ERR)
			return false;

		/* Get the textarea's initial content */
		err = dom_html_text_area_element_get_value(textarea, &dom_text);
		if (err != DOM_NO_ERR)
			return false;

	} else {
		dom_html_input_element *input = (dom_html_input_element *) node;

		err = dom_html_input_element_get_read_only(
				input, &read_only);
		if (err != DOM_NO_ERR)
			return false;

		err = dom_html_input_element_get_disabled(
				input, &disabled);
		if (err != DOM_NO_ERR)
			return false;

		if (gadget->type == GADGET_PASSWORD)
			ta_flags = TEXTAREA_PASSWORD;
		else
			ta_flags = TEXTAREA_DEFAULT;

		/* Get initial text */
		err = dom_html_input_element_get_value(input, &dom_text);
		if (err != DOM_NO_ERR)
			return false;
	}

	if (dom_text != NULL) {
		text = dom_string_data(dom_text);
	} else {
		/* No initial text, or failed reading it;
		 * use a blank string */
		text = "";
	}

	if (read_only || disabled)
		ta_flags |= TEXTAREA_READONLY;

	gadget->data.text.data.gadget = gadget;

	/* Reset to correct values by layout */
	ta_setup.width = 200;
	ta_setup.height = 20;
	ta_setup.pad_top = 4;
	ta_setup.pad_right = 4;
	ta_setup.pad_bottom = 4;
	ta_setup.pad_left = 4;

	/* Set remaining data */
	ta_setup.border_width = 0;
	ta_setup.border_col = 0x000000;
	ta_setup.text = fstyle;
	ta_setup.text.background = NS_TRANSPARENT;
	/* Make selected text either black or white, as gives greatest contrast
	 * with background colour. */
	ta_setup.selected_bg = fstyle.foreground;
	ta_setup.selected_text = colour_to_bw_furthest(ta_setup.selected_bg);

	/* A re-box rebuilds every box but reuses the form controls, which are
	 * keyed on the DOM node -- so an existing widget must be KEPT, not
	 * replaced. Building a fresh one threw away the caret (a new textarea
	 * has none, and the next keypress puts it at offset 0), and since this
	 * port re-boxes on every DOM mutation, each typed character landed
	 * before the last: typing "kolibri" into bing.com's search box left
	 * "irbilok". It leaked the old widget every keystroke too.
	 *
	 * Only the flags decide whether the widget still fits the element --
	 * they are fixed at creation -- so a page that toggles `readonly` or
	 * swaps input types still gets a correct rebuild. */
	if (gadget->data.text.ta != NULL &&
	    gadget->data.text.ta_flags_valid &&
	    gadget->data.text.ta_flags == (unsigned int) ta_flags) {
		const char *cur;
		unsigned int cur_len = 0;

		/* The value may have moved on underneath us (a script writing
		 * .value, a form reset); only then re-seed the text, and put
		 * the caret at the end of it as the HTML spec says a
		 * programmatic value set does. textarea_data() counts the
		 * terminator, so the buffer compares as a plain C string. */
		cur = textarea_data(gadget->data.text.ta, &cur_len);
		if (cur == NULL || cur_len == 0 || strcmp(cur, text) != 0) {
			bool ok;

			/* From the DOM, not from the user: no `input`. */
			gadget->seeding = true;
			ok = textarea_set_text(gadget->data.text.ta, text);
			gadget->seeding = false;
			if (!ok)
				return false;
			textarea_set_caret(gadget->data.text.ta, -1);
		}

		/* `initial` is the value a form reset returns to, so the one
		 * captured when the control was first built is the right one
		 * to keep; this generation's read is surplus. */
		if (dom_text != NULL) {
			dom_string_unref(dom_text);
		}

		box_textarea_load_placeholder(gadget->data.text.ta, node);
		box_textarea_style_placeholder(box, gadget->data.text.ta);

		return true;
	}

	if (gadget->data.text.ta != NULL) {
		textarea_destroy(gadget->data.text.ta);
		gadget->data.text.ta = NULL;
	}
	if (gadget->data.text.initial != NULL) {
		dom_string_unref(gadget->data.text.initial);
	}

	/* Hand reference to dom text over to gadget */
	gadget->data.text.initial = dom_text;

	gadget->data.text.ta = textarea_create(ta_flags, &ta_setup,
			box_textarea_callback, &gadget->data.text.data);

	if (gadget->data.text.ta == NULL) {
		return false;
	}
	gadget->data.text.ta_flags = (unsigned int) ta_flags;
	gadget->data.text.ta_flags_valid = true;

	/* The first fill is the DOM's value, not a user edit: no `input`. */
	gadget->seeding = true;
	if (!textarea_set_text(gadget->data.text.ta, text)) {
		gadget->seeding = false;
		return false;
	}
	gadget->seeding = false;

	box_textarea_load_placeholder(gadget->data.text.ta, node);

	box_textarea_style_placeholder(box, gadget->data.text.ta);

	return true;
}


/* Exported interface, documented in box_textarea.h */
void box_textarea_update_placeholder(struct html_content *html,
		struct box *box, struct dom_node *node)
{
	struct form_control *gadget;

	if (box == NULL || box->gadget == NULL) {
		return;
	}

	gadget = box->gadget;
	switch (gadget->type) {
	case GADGET_TEXTBOX:
	case GADGET_PASSWORD:
	case GADGET_TEXTAREA:
		break;
	default:
		return;
	}

	if (gadget->data.text.ta == NULL) {
		return;
	}

	box_textarea_load_placeholder(gadget->data.text.ta, node);

	/* The hint is drawn by the widget, and a `placeholder` write is
	 * routinely proven to change nothing selectable -- so no re-box and
	 * no repaint is owed by the restyle path. Ask for the one this needs.
	 */
	html__redraw_a_box(html, box);
}
