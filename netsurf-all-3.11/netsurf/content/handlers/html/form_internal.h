/*
 * Copyright 2014 Vincent Sanders <vince@netsurf-browser.org>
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
 * Interface to form handling functions internal to HTML content handler.
 */

#ifndef NETSURF_HTML_FORM_INTERNAL_H
#define NETSURF_HTML_FORM_INTERNAL_H

#include <stdbool.h>

#include "netsurf/form.h"

struct box;
struct form_control;
struct form_option;
struct form_select_menu;
struct form;
struct html_content;
struct dom_string;
struct content;
struct nsurl;
struct fetch_multipart_data;
struct redraw_context;
struct browser_window;

enum browser_mouse_state;

/** Type of a struct form_control. */
typedef enum {
	GADGET_HIDDEN,
	GADGET_TEXTBOX,
	GADGET_RADIO,
	GADGET_CHECKBOX,
	GADGET_SELECT,
	GADGET_TEXTAREA,
	GADGET_IMAGE,
	GADGET_PASSWORD,
	GADGET_SUBMIT,
	GADGET_RESET,
	GADGET_FILE,
	GADGET_BUTTON,
	GADGET_RANGE	/**< <input type=range>, painted as a slider */
} form_control_type;

/** Data for textarea */
struct form_textarea_data {
	struct form_control *gadget;
};

struct image_input_coords {
	int x;
	int y;
};

/** Form control. */
struct form_control {
	void *node;			/**< Corresponding DOM node */
	struct dom_string *node_value;  /**< The last value sync'd with the DOM */
	bool syncing;                   /**< Set if a DOM sync is in-progress */
	bool seeding;                   /**< Set while the widget is being
					 *   (re)filled FROM the DOM: the
					 *   TEXT_MODIFIED it reports then is
					 *   not a user edit and fires no
					 *   `input` (see form_gadget_update_value) */
	bool change_pending;            /**< User edited the value since focus,
					 *   so a change event is due at blur */
	bool value_state_valid;         /**< value_state has been taken once */
	unsigned int value_state;       /**< Last seen value-dependent selector
					 *   states, see
					 *   nscss_value_state_signature() */
	struct html_content *html;	/**< HTML content containing control */

	form_control_type type;		/**< Type of control */

	struct form *form;		/**< Containing form */

	char *name;			/**< Control name */
	char *value;			/**< Current value of control */
	char *initial_value;		/**< Initial value of control */
	char *last_synced_value;        /**< The last value sync'd to the DOM */
	bool disabled;			/**< Whether control is disabled */

	struct box *box;		/**< Box for control */

	unsigned int length;		/**< Number of characters in control */
	unsigned int maxlength;		/**< Maximum characters permitted */

	int rows;			/**< textarea rows= attribute (0 if
					 *   absent); layout rescales the em
					 *   height hint to line-heights.
					 *
					 *   On a select this is the DISPLAY
					 *   SIZE, and it is what makes the
					 *   control a list box rather than a
					 *   dropdown: 0 means a dropdown,
					 *   anything else is that many rows
					 *   shown at once (HTML: `multiple`,
					 *   or `size` greater than one). The
					 *   same em height hint carries it. */

	bool selected;			/**< Whether control is selected */

	/** Checkbox only: the third state, `input.indeterminate`. Script-set
	 * and never an attribute, so it has no home in the DOM element; the
	 * durable copy is a flag under __ns_key_indeterminate on the node,
	 * which is what a re-box reads this back from. */
	bool indeterminate;

	union {
		struct {
			int mx, my;
		} image;
		struct {
			int num_items;
			struct form_option *items, *last_item;
			bool multiple;
			int num_selected;
			/** Currently selected item, if num_selected == 1. */
			struct form_option *current;
			struct form_select_menu *menu;
		} select;
		struct {
			struct textarea *ta;
			struct dom_string *initial;
			struct form_textarea_data data;
			/** Flags `ta` was created with, so a re-box can tell
			 * whether the existing widget still fits the element
			 * and can be kept (ColibriOS: see
			 * box_textarea_create_textarea). */
			unsigned int ta_flags;
			/** True once ta_flags holds a real value. */
			bool ta_flags_valid;
		} text;			/**< input type=text or textarea */
	} data;

	struct form_control *prev;      /**< Previous control in this form */
	struct form_control *next;	/**< Next control in this form. */
};

/**
 * Is this control a list box?
 *
 * A `<select>` with a display size greater than one shows its options in
 * place, in a scrolling box, and picks one with a plain click -- there is no
 * menu to open. See #form_control::rows.
 *
 * \param control  form control, may be NULL
 * \return true if the control is a select rendered as a list box
 */
static inline bool form_control_is_listbox(const struct form_control *control)
{
	return control != NULL && control->type == GADGET_SELECT &&
			control->rows > 0;
}

/** Form submit method. */
typedef enum {
	method_GET,		/**< GET, always url encoded. */
	method_POST_URLENC,	/**< POST, url encoded. */
	method_POST_MULTIPART	/**< POST, multipart/form-data. */
} form_method;

/** HTML form. */
struct form {
	void *node;			/**< Corresponding DOM node */

	char *action;			/**< Absolute URL to submit to. */
	char *target;			/**< Target to submit to. */
	form_method method;		/**< Method and enctype. */
	char *accept_charsets;		/**< Charset to submit form in */
	char *document_charset;		/**< Charset of document containing form */
	struct form_control *controls;	/**< Linked list of controls. */
	struct form_control *last_control;	/**< Last control in list. */

	bool script_owned;		/**< Made on demand for a <form> that
					 * script added after conversion, and
					 * therefore holding a reference on
					 * ::node -- the parser-built forms
					 * borrow theirs from the document. */

	bool submitting;		/**< "Locked for submission" flag.
					 * Set while the submit event is being
					 * dispatched, so a handler that calls
					 * form.submit() cannot start a second
					 * navigation for one activation. */

	struct form *prev;		/**< Previous form in doc. */
};

/**
 * Called by the select menu when it wants an area to be redrawn. The
 * coordinates are menu origin relative.
 *
 * \param client_data	data which was passed to form_open_select_menu
 * \param x		X coordinate of redraw rectangle
 * \param y		Y coordinate of redraw rectangle
 * \param width		width of redraw rectangle
 * \param height	height of redraw rectangle
 */
typedef void(*select_menu_redraw_callback)(void *client_data,
		int x, int y, int width, int height);

/**
 * Create a struct form.
 *
 * \param node         DOM node associated with form
 * \param action       URL to submit form to, or NULL for default
 * \param target       Target frame of form, or NULL for default
 * \param method       method and enctype
 * \param charset      acceptable encodings for form submission, or NULL
 * \param doc_charset  encoding of containing document, or NULL
 * \return A new form or NULL on memory exhaustion
 */
struct form *form_new(void *node, const char *action, const char *target,
		form_method method, const char *charset,
		const char *doc_charset);

/**
 * Free a form and any controls it owns.
 *
 * \note There may exist controls attached to box tree nodes which are not
 * associated with any form. These will leak at present. Ideally, they will
 * be cleaned up when the box tree is destroyed. As that currently happens
 * via talloc, this won't happen. These controls are distinguishable, as their
 * form field will be NULL.
 *
 * \param form The form to free
 */
void form_free(struct form *form);


/**
 * Create a struct form_control.
 *
 * \param  node  Associated DOM node
 * \param  type  control type
 * \return  a new structure, or NULL on memory exhaustion
 */
struct form_control *form_new_control(void *node, form_control_type type);


/**
 * Add a control to the list of controls in a form.
 *
 * \param form  The form to add the control to
 * \param control  The control to add
 */
void form_add_control(struct form *form, struct form_control *control);


/**
 * Free a struct form_control.
 *
 * \param  control  structure to free
 */
void form_free_control(struct form_control *control);


/**
 * Add an option to a form select control.
 *
 * \param  control   form control of type GADGET_SELECT
 * \param  value     value of option, used directly (not copied)
 * \param  text      text for option, used directly (not copied)
 * \param  selected  this option is selected now
 * \param  initial   this option is selected in the markup, which is where a
 *                   form reset puts the control back to; usually equal to
 *                   \a selected, but a script may already have moved the
 *                   selection before the box was built
 * \param  node      the DOM node this option is associated with
 * \return  true on success, false on memory exhaustion
 */
bool form_add_option(struct form_control *control, char *value, char *text,
		     bool selected, bool initial, void *node);


/**
 * Drop every option of a select control, leaving it empty.
 *
 * A re-box hands box_select() the SAME gadget it built the first time
 * (html_forms_get_control_for_node keeps controls across conversions, so the
 * user's selection survives), and box_select() then walks the <option>
 * children and appends them again. Without this the list grew by the whole
 * markup on every rebuild -- a two-option "Metric" menu on a page that
 * re-boxes a hundred times ends up with two hundred entries.
 *
 * \param control  form control of type GADGET_SELECT
 */
void form_select_clear_options(struct form_control *control);


/**
 * Open a select menu for a select form control, creating it if necessary.
 *
 * \param client_data data passed to the redraw callback
 * \param control The select form control for which the menu is being opened
 * \param redraw_callback The callback to redraw the select menu.
 * \param c The content the select menu is opening for.
 * \return NSERROR_OK on sucess else error code.
 */
nserror form_open_select_menu(void *client_data,
		struct form_control *control,
		select_menu_redraw_callback redraw_callback,
		struct content *c);


/**
 * Destroy a select menu and free allocated memory.
 *
 * \param control  the select form control owning the select menu being
 *                  destroyed.
 */
void form_free_select_menu(struct form_control *control);


/**
 * Redraw an opened select menu.
 *
 * \param control  the select menu being redrawn
 * \param x        the X coordinate to draw the menu at
 * \param y        the Y coordinate to draw the menu at
 * \param scale    current redraw scale
 * \param clip     clipping rectangle
 * \param ctx      current redraw context
 * \return         true on success, false otherwise
 */
bool form_redraw_select_menu(struct form_control *control, int x, int y,
		float scale, const struct rect *clip,
		const struct redraw_context *ctx);


/**
 * Check whether a clipping rectangle is completely contained in the
 * select menu.
 *
 * \param control  the select menu to check the clipping rectangle for
 * \param scale    the current browser window scale
 * \param clip     the clipping rectangle
 * \return true if inside false otherwise
 */
bool form_clip_inside_select_menu(struct form_control *control, float scale,
		const struct rect *clip);


/**
 * Handle mouse action for the currently opened select menu.
 *
 * \param control the select menu which received the mouse action
 * \param mouse current mouse state
 * \param x X coordinate of click
 * \param y Y coordinate of click
 * \return text for the browser status bar or NULL if the menu has to be closed
 */
const char *form_select_mouse_action(struct form_control *control,
		enum browser_mouse_state mouse, int x, int y);


/**
 * Handle mouse drag end for the currently opened select menu.
 *
 * \param control the select menu which received the mouse drag end
 * \param mouse current mouse state
 * \param x X coordinate of drag end
 * \param y Y coordinate of drag end
 */
void form_select_mouse_drag_end(struct form_control *control,
		enum browser_mouse_state mouse, int x, int y);


/**
 * Get the dimensions of a select menu.
 *
 * \param control	the select menu to get the dimensions of
 * \param width		gets updated to menu width
 * \param height	gets updated to menu height
 */
void form_select_get_dimensions(struct form_control *control,
		int *width, int *height);


/**
 * Callback for the core select menu.
 */
void form_select_menu_callback(void *client_data,
		int x, int y, int width, int height);


/**
 * Set a radio form control and clear the others in the group.
 *
 * \param radio form control of type GADGET_RADIO
 */
void form_radio_set(struct form_control *radio);

/**
 * navigate browser window based on form submission.
 *
 * \param page_url content url
 * \param target The browsing context in which the navigation will occour.
 * \param form The form to submit.
 * \param submit_button The control used to submit the form.
 */
nserror form_submit(struct nsurl *page_url, struct browser_window *target,
		struct form *form, struct form_control *submit_button);


/**
 * Submit a form on behalf of the user, firing the submit event first.
 *
 * This is the "submit button activation"/"implicit submission" entry point.
 * Per HTML, those paths fire a bubbling, cancelable `submit` event at the
 * form element and abort the navigation if a handler cancels it. Scripted
 * form.submit() deliberately does *not* fire the event, and so calls
 * form_submit() directly.
 *
 * \param page_url content url
 * \param target The browsing context in which the navigation will occur.
 * \param form The form to submit.
 * \param submit_button The control used to submit the form.
 */
nserror form_submit_activated(struct nsurl *page_url,
		struct browser_window *target, struct form *form,
		struct form_control *submit_button);


/**
 * Reset a form's controls to their initial values.
 *
 * Restores gadget state, the DOM and the rendered widgets together, as a
 * reset button or a scripted form.reset() requires.
 *
 * \param form The form to reset
 */
void form_reset(struct form *form);


/**
 * Update gadget value.
 */
void form_gadget_update_value(struct form_control *control, char *value);


/**
 * Is a form control actually disabled?
 *
 * True for its own `disabled` attribute, and for any control inside a
 * disabled `<fieldset>` other than through that fieldset's first `<legend>`.
 *
 * \param node The element
 * \return whether the control is disabled
 */
bool form_node_is_disabled(struct dom_node *node);

/**
 * Is this control disabled right now?
 *
 * Reads the DOM rather than the flag cached when the box was built, which
 * script invalidates every time it enables a pending button. Refreshes the
 * cached flag as a side effect.
 *
 * \param control  control to test, may be NULL
 * \return true if the control takes no input
 */
bool form_control_disabled(struct form_control *control);

/**
 * A range control's position along its track, 0..1, from its DOM value,
 * min and max (the spec's defaults: 0, 100, midway when unset or bad).
 */
double form_range_fraction(struct form_control *control);

/**
 * Move a range control to the value at `frac` along its track, snapped to
 * its step, writing the DOM value. True when the value changed.
 */
bool form_range_set_fraction(struct form_control *control, double frac);

/**
 * Radius of a range control's thumb for a content box `height` tall: our
 * own slider sizes it to the box, an `appearance:none` one (whose track the
 * page draws) gets a fixed 15px thumb, Chrome's default.
 */
float form_range_thumb_radius(int height, bool themed);


/**
 * Read a checkbox's third state back off its element.
 *
 * \param node The input element
 * \return whether `indeterminate` is set on it
 */
bool form_node_get_indeterminate(struct dom_node *node);


/**
 * Set a checkbox's third state, and repaint it if it is on screen.
 *
 * \param node  The input element
 * \param value The new state
 */
void form_node_set_indeterminate(struct dom_node *node, bool value);


/**
 * Select an item in a select gadget on behalf of a script.
 *
 * Same effect as the user picking the item -- DOM option state, the gadget's
 * own state and the rendered box all follow -- except that no input/change
 * events are fired, which is what the spec requires of a scripted assignment.
 *
 * \param control The select gadget
 * \param item    Index of the item to select, or -1 to select nothing
 * \return NSERROR_OK or appropriate error code.
 */
nserror form_select_set_index(struct form_control *control, int item);


/**
 * Pick the option a click landed on in a list box.
 *
 * There is no menu to open for these: the options are laid out in the box
 * itself, so the click picks one directly and fires input/change like any
 * other user selection.
 *
 * \param control The select gadget, which must be a list box
 * \param y       Click position relative to the box's content origin, with
 *                the box's own scroll offset already taken off
 * \return NSERROR_OK or appropriate error code.
 */
nserror form_select_listbox_click(struct form_control *control, int y);


/**
 * Pull a select gadget's state back out of the DOM.
 *
 * For the paths that move selectedness one option at a time -- a script
 * assigning to option.selected -- rather than naming an index.  The gadget
 * keeps its own copy of which options are current, and the text drawn in the
 * box comes from that, so it has to be re-read afterwards.
 *
 * \param control The select gadget
 * \return NSERROR_OK or appropriate error code.
 */
nserror form_select_sync_from_dom(struct form_control *control);


/**
 * Fire an "input" event at a gadget's DOM node.
 *
 * \param control The gadget whose value the user just altered
 */
void form_gadget_fire_input(struct form_control *control);


/**
 * Fire a "change" event at a gadget's DOM node.
 *
 * \param control The gadget whose value the user committed
 */
void form_gadget_fire_change(struct form_control *control);


/**
 * Fire the pending "change" event at a text gadget losing focus, if the
 * user altered its value while it was focussed.
 *
 * \param control The gadget losing focus
 */
void form_gadget_blur(struct form_control *control);


/**
 * Synchronise this gadget with its associated DOM node.
 *
 * If the DOM has changed and the gadget has not, the DOM's new value is
 * imported into the gadget.  If the gadget's value has changed and the DOM's
 * has not, the gadget's value is pushed into the DOM.
 * If both have changed, the gadget's value wins.
 *
 * \param control The form gadget to synchronise
 *
 * \note Currently this will only synchronise input gadgets (text/password)
 */
void form_gadget_sync_with_dom(struct form_control *control);

#endif
