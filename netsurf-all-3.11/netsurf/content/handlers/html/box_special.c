/*
 * Copyright 2005 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2003 Phil Mellor <monkeyson@users.sourceforge.net>
 * Copyright 2005 John M Bell <jmb202@ecs.soton.ac.uk>
 * Copyright 2006 Richard Wilson <info@tinct.net>
 * Copyright 2008 Michael Drake <tlsa@netsurf-browser.org>
 * Copyright 2020 Vincent Sanders <vince@netsurf-browser.org>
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
 * Implementation of special element handling conversion.
 */

#include <string.h>
#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
#include <dom/dom.h>

#include "utils/nsoption.h"
#include "utils/corestrings.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "utils/talloc.h"
#include "utils/string.h"
#include "utils/ascii.h"
#include "utils/nsurl.h"
#include "netsurf/plot_style.h"
#include "css/utils.h"
#include "css/hints.h"
#include "css/customprops.h"
#include "desktop/frame_types.h"
#include "content/content_factory.h"

#include "html/html.h"
#include "html/private.h"
#include "html/object.h"
#include "html/box.h"
#include "html/box_manipulate.h"
#include "html/box_construct.h"
#include "html/box_inspect.h"
#include "html/box_special.h"
#include "html/svg_inline.h"
#include "html/box_textarea.h"
#include "html/form_internal.h"
/* The <video> element asks the decoder which media types it can actually
 * play before picking a <source> (box_media_source()). */
#include "kolibrios/kolibri_media.h"


static const content_type image_types = CONTENT_IMAGE;


/**
 * determine if a box is the root node
 *
 * \param n node to check
 * \return true if node is root else false.
 */
static inline bool box_is_root(dom_node *n)
{
	dom_node *parent;
	dom_node_type type;
	dom_exception err;

	err = dom_node_get_parent_node(n, &parent);
	if (err != DOM_NO_ERR)
		return false;

	if (parent != NULL) {
		err = dom_node_get_node_type(parent, &type);

		dom_node_unref(parent);

		if (err != DOM_NO_ERR)
			return false;

		if (type != DOM_DOCUMENT_NODE)
			return false;
	}

	return true;
}


/**
 * Destructor for object_params, for &lt;object&gt; elements
 *
 * \param o  The object params being destroyed.
 * \return 0 to allow talloc to continue destroying the tree.
 */
static int box_object_talloc_destructor(struct object_params *o)
{
	if (o->codebase != NULL)
		nsurl_unref(o->codebase);
	if (o->classid != NULL)
		nsurl_unref(o->classid);
	if (o->data != NULL)
		nsurl_unref(o->data);

	return 0;
}


/**
 * Parse a multi-length-list, as defined by HTML 4.01.
 *
 * \param ds dom string to parse
 * \param count updated to number of entries
 * \return array of struct box_multi_length, or 0 on memory exhaustion
 */
static struct frame_dimension *
box_parse_multi_lengths(const dom_string *ds, unsigned int *count)
{
	char *end;
	unsigned int i, n;
	struct frame_dimension *length;
	const char *s;

	s = dom_string_data(ds);

	for (i = 0, n = 1; s[i]; i++)
		if (s[i] == ',')
			n++;

	length = calloc(n, sizeof(struct frame_dimension));
	if (!length)
		return NULL;

	for (i = 0; i != n; i++) {
		while (ascii_is_space(*s)) {
			s++;
		}
		length[i].value = strtof(s, &end);
		if (length[i].value <= 0) {
			length[i].value = 1;
		}
		s = end;
		switch (*s) {
			case '%':
				length[i].unit = FRAME_DIMENSION_PERCENT;
				break;
			case '*':
				length[i].unit = FRAME_DIMENSION_RELATIVE;
				break;
			default:
				length[i].unit = FRAME_DIMENSION_PIXELS;
				break;
		}
		while (*s && *s != ',') {
			s++;
		}
		if (*s == ',') {
			s++;
		}
	}

	*count = n;
	return length;
}


/**
 * Destructor for content_html_frames, for frame elements
 *
 * \param f  The frame params being destroyed.
 * \return 0 to allow talloc to continue destroying the tree.
 */
static int box_frames_talloc_destructor(struct content_html_frames *f)
{
	if (f->url != NULL) {
		nsurl_unref(f->url);
		f->url = NULL;
	}

	return 0;
}


/**
 * create a frameset box tree
 */
static bool
box_create_frameset(struct content_html_frames *f,
		    dom_node *n,
		    html_content *content)
{
	unsigned int row, col, index, i;
	unsigned int rows = 1, cols = 1;
	dom_string *s;
	dom_exception err;
	nsurl *url;
	struct frame_dimension *row_height = 0, *col_width = 0;
	dom_node *c, *next;
	struct content_html_frames *frame;
	bool default_border = true;
	colour default_border_colour = 0x000000;

	/* parse rows and columns */
	err = dom_element_get_attribute(n, corestring_dom_rows, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		row_height = box_parse_multi_lengths(s, &rows);
		dom_string_unref(s);
		if (row_height == NULL)
			return false;
	} else {
		row_height = calloc(1, sizeof(struct frame_dimension));
		if (row_height == NULL)
			return false;
		row_height->value = 100;
		row_height->unit = FRAME_DIMENSION_PERCENT;
	}

	err = dom_element_get_attribute(n, corestring_dom_cols, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		col_width = box_parse_multi_lengths(s, &cols);
		dom_string_unref(s);
		if (col_width == NULL) {
			free(row_height);
			return false;
		}
	} else {
		col_width = calloc(1, sizeof(struct frame_dimension));
		if (col_width == NULL) {
			free(row_height);
			return false;
		}
		col_width->value = 100;
		col_width->unit = FRAME_DIMENSION_PERCENT;
	}

	/* common extension: border="0|1" to control all children */
	err = dom_element_get_attribute(n, corestring_dom_border, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		if ((dom_string_data(s)[0] == '0') &&
				(dom_string_data(s)[1] == '\0'))
			default_border = false;
		dom_string_unref(s);
	}

	/* common extension: frameborder="yes|no" to control all children */
	err = dom_element_get_attribute(n, corestring_dom_frameborder, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		if (dom_string_caseless_lwc_isequal(s,
				corestring_lwc_no) == 0)
			default_border = false;
		dom_string_unref(s);
	}

	/* common extension: bordercolor="#RRGGBB|<named colour>" to control
	 *all children */
	err = dom_element_get_attribute(n, corestring_dom_bordercolor, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		css_color color;

		if (nscss_parse_colour(dom_string_data(s), &color))
			default_border_colour = nscss_color_to_ns(color);

		dom_string_unref(s);
	}

	/* update frameset and create default children */
	f->cols = cols;
	f->rows = rows;
	f->scrolling = BW_SCROLLING_NO;
	f->children = talloc_array(content->bctx, struct content_html_frames,
								(rows * cols));

	talloc_set_destructor(f->children, box_frames_talloc_destructor);

	for (row = 0; row < rows; row++) {
		for (col = 0; col < cols; col++) {
			index = (row * cols) + col;
			frame = &f->children[index];
			frame->cols = 0;
			frame->rows = 0;
			frame->width = col_width[col];
			frame->height = row_height[row];
			frame->margin_width = 0;
			frame->margin_height = 0;
			frame->name = NULL;
			frame->url = NULL;
			frame->no_resize = false;
			frame->scrolling = BW_SCROLLING_AUTO;
			frame->border = default_border;
			frame->border_colour = default_border_colour;
			frame->children = NULL;
		}
	}
	free(col_width);
	free(row_height);

	/* create the frameset windows */
	err = dom_node_get_first_child(n, &c);
	if (err != DOM_NO_ERR)
		return false;

	for (row = 0; c != NULL && row < rows; row++) {
		for (col = 0; c != NULL && col < cols; col++) {
			while (c != NULL) {
				dom_node_type type;
				dom_string *name;

				err = dom_node_get_node_type(c, &type);
				if (err != DOM_NO_ERR) {
					dom_node_unref(c);
					return false;
				}

				err = dom_node_get_node_name(c, &name);
				if (err != DOM_NO_ERR) {
					dom_node_unref(c);
					return false;
				}

				if (type != DOM_ELEMENT_NODE ||
					(!dom_string_caseless_lwc_isequal(
							name,
							corestring_lwc_frame) &&
					!dom_string_caseless_lwc_isequal(
							name,
							corestring_lwc_frameset
							))) {
					err = dom_node_get_next_sibling(c,
							&next);
					if (err != DOM_NO_ERR) {
						dom_string_unref(name);
						dom_node_unref(c);
						return false;
					}

					dom_string_unref(name);
					dom_node_unref(c);
					c = next;
				} else {
					/* Got a FRAME or FRAMESET element */
					dom_string_unref(name);
					break;
				}
			}

			if (c == NULL)
				break;

			/* get current frame */
			index = (row * cols) + col;
			frame = &f->children[index];

			/* nest framesets */
			err = dom_node_get_node_name(c, &s);
			if (err != DOM_NO_ERR) {
				dom_node_unref(c);
				return false;
			}

			if (dom_string_caseless_lwc_isequal(s,
					corestring_lwc_frameset)) {
				dom_string_unref(s);
				frame->border = 0;
				if (box_create_frameset(frame, c,
						content) == false) {
					dom_node_unref(c);
					return false;
				}

				err = dom_node_get_next_sibling(c, &next);
				if (err != DOM_NO_ERR) {
					dom_node_unref(c);
					return false;
				}

				dom_node_unref(c);
				c = next;
				continue;
			}

			dom_string_unref(s);

			/* get frame URL (not required) */
			url = NULL;
			err = dom_element_get_attribute(c, corestring_dom_src, &s);
			if (err == DOM_NO_ERR && s != NULL) {
				box_extract_link(content, s, content->base_url,
						 &url);
				dom_string_unref(s);
			}

			/* copy url */
			if (url != NULL) {
				/* no self-references */
				if (nsurl_compare(content->base_url, url,
						NSURL_COMPLETE) == false)
					frame->url = url;
				url = NULL;
			}

			/* fill in specified values */
			err = dom_element_get_attribute(c, corestring_dom_name, &s);
			if (err == DOM_NO_ERR && s != NULL) {
				frame->name = talloc_strdup(content->bctx,
						dom_string_data(s));
				dom_string_unref(s);
			}

			if (dom_element_has_attribute(c, corestring_dom_noresize,
						      &frame->no_resize) != DOM_NO_ERR) {
				/* If we can't read the attribute for some reason,
				 * assume we didn't have it.
				 */
				frame->no_resize = false;
			}

			err = dom_element_get_attribute(c, corestring_dom_frameborder,
					&s);
			if (err == DOM_NO_ERR && s != NULL) {
				i = atoi(dom_string_data(s));
				frame->border = (i != 0);
				dom_string_unref(s);
			}

			err = dom_element_get_attribute(c, corestring_dom_scrolling, &s);
			if (err == DOM_NO_ERR && s != NULL) {
				if (dom_string_caseless_lwc_isequal(s,
						corestring_lwc_yes))
					frame->scrolling = BW_SCROLLING_YES;
				else if (dom_string_caseless_lwc_isequal(s,
						corestring_lwc_no))
					frame->scrolling = BW_SCROLLING_NO;
				dom_string_unref(s);
			}

			err = dom_element_get_attribute(c, corestring_dom_marginwidth,
					&s);
			if (err == DOM_NO_ERR && s != NULL) {
				frame->margin_width = atoi(dom_string_data(s));
				dom_string_unref(s);
			}

			err = dom_element_get_attribute(c, corestring_dom_marginheight,
					&s);
			if (err == DOM_NO_ERR && s != NULL) {
				frame->margin_height = atoi(dom_string_data(s));
				dom_string_unref(s);
			}

			err = dom_element_get_attribute(c, corestring_dom_bordercolor,
					&s);
			if (err == DOM_NO_ERR && s != NULL) {
				css_color color;

				if (nscss_parse_colour(dom_string_data(s),
						&color))
					frame->border_colour =
						nscss_color_to_ns(color);

				dom_string_unref(s);
			}

			/* advance */
			err = dom_node_get_next_sibling(c, &next);
			if (err != DOM_NO_ERR) {
				dom_node_unref(c);
				return false;
			}

			dom_node_unref(c);
			c = next;
		}
	}

	/* If the last child wasn't a frame, we still need to unref it */
	if (c != NULL) {
		dom_node_unref(c);
	}

	return true;
}


/**
 * Get the value of a dom node element's attribute.
 *
 * \param  n	      dom element node
 * \param  attribute  name of attribute
 * \param  context    talloc context for result buffer
 * \param  value      updated to value, if the attribute is present
 * \return  true on success, false if attribute present but memory exhausted
 *
 * \note returning true does not imply that the attribute was found. If the
 * attribute was not found, *value will be unchanged.
 */
static bool
box_get_attribute(dom_node *n,
		  const char *attribute,
		  void *context,
		  char **value)
{
	char *result;
	dom_string *attr, *attr_name;
	dom_exception err;

	err = dom_string_create_interned((const uint8_t *) attribute,
			strlen(attribute), &attr_name);
	if (err != DOM_NO_ERR)
		return false;

	err = dom_element_get_attribute(n, attr_name, &attr);
	if (err != DOM_NO_ERR) {
		dom_string_unref(attr_name);
		return false;
	}

	dom_string_unref(attr_name);

	if (attr != NULL) {
		result = talloc_strdup(context, dom_string_data(attr));

		dom_string_unref(attr);

		if (result == NULL)
			return false;

		*value = result;
	}

	return true;
}


/**
 * Has box_construct() already blockified this box as a flex item?
 *
 * CSS Flexbox 1 §4: the display of an in-flow child of a flex container is
 * blockified, and box_construct() does that before the element-specific
 * conversions in this file run.  A form control must not undo it: left as an
 * inline-block it is collected into a shared inline container, and
 * box_normalise() then wraps that whole run in ONE anonymous flex item, so the
 * control's own `flex` never applies.  That is what kept Gitea's sidebar
 * code-search field at its intrinsic 10em instead of filling its wrapper
 * (`.ui.input>input{flex:1 0 auto}`), leaving a gap before the <kbd> hint and
 * detaching the search button from the field.
 */
static bool box_is_blockified_flex_item(const struct box *box)
{
	return box->type == BOX_BLOCK || box->type == BOX_FLEX ||
	       box->type == BOX_GRID;
}


/**
 * Helper function for adding textarea widget to box.
 *
 * This is a load of hacks to ensure boxes replaced with textareas
 * can be handled by the layout code.
 */
static bool
box_input_text(html_content *html, struct box *box, struct dom_node *node)
{
	struct box *inline_container, *inline_box;
	uint8_t display = css_computed_display_static(box->style);

	if (box_is_blockified_flex_item(box)) {
		display = CSS_DISPLAY_BLOCK;
	}

	switch (display) {
	case CSS_DISPLAY_GRID:
	case CSS_DISPLAY_FLEX:
	case CSS_DISPLAY_BLOCK:
		box->type = BOX_BLOCK;
		break;
	default:
		box->type = BOX_INLINE_BLOCK;
		break;
	}

	inline_container = box_create(NULL, 0, false, 0, 0, 0, 0, html->bctx);
	if (!inline_container)
		return false;
	inline_container->type = BOX_INLINE_CONTAINER;
	inline_box = box_create(NULL, box->style, false, 0, 0, box->title, 0,
			html->bctx);
	if (!inline_box)
		return false;
	inline_box->type = BOX_TEXT;
	inline_box->text = talloc_strdup(html->bctx, "");

	box_add_child(inline_container, inline_box);
	box_add_child(box, inline_container);

	return box_textarea_create_textarea(html, box, node);
}


/**
 * Add an option to a form select control (helper function for box_select()).
 *
 * \param  control  select containing the &lt;option&gt;
 * \param  n	    xml element node for &lt;option&gt;
 * \return  true on success, false on memory exhaustion
 */
static bool box_select_add_option(struct form_control *control, dom_node *n)
{
	char *value = NULL;
	char *text = NULL;
	char *text_nowrap = NULL;
	bool selected;
	bool initial;
	dom_string *content, *s;
	dom_exception err;

	err = dom_node_get_text_content(n, &content);
	if (err != DOM_NO_ERR)
		return false;

	if (content != NULL) {
		text = squash_whitespace(dom_string_data(content));
		dom_string_unref(content);
	} else {
		text = strdup("");
	}

	if (text == NULL)
		goto no_memory;

	err = dom_element_get_attribute(n, corestring_dom_value, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		value = strdup(dom_string_data(s));
		dom_string_unref(s);
	} else {
		value = strdup(text);
	}

	if (value == NULL)
		goto no_memory;

	/* The attribute is the default -- what a reset restores; the element's
	 * selectedness is what is selected now, and the two differ whenever a
	 * script picked an option before the box existed. */
	if (dom_element_has_attribute(n, corestring_dom_selected, &initial) !=
	    DOM_NO_ERR) {
		/* Assume not selected if we can't read the attribute presence */
		initial = false;
	}

	if (dom_html_option_element_get_selected((dom_html_option_element *)n,
						 &selected) != DOM_NO_ERR) {
		selected = initial;
	}

	/* replace spaces/TABs with hard spaces to prevent line wrapping */
	text_nowrap = cnv_space2nbsp(text);
	if (text_nowrap == NULL)
		goto no_memory;

	if (form_add_option(control, value, text_nowrap, selected, initial,
			    n) == false)
		goto no_memory;

	free(text);

	return true;

no_memory:
	free(value);
	free(text);
	free(text_nowrap);
	return false;
}


/**
 * \name  Special case element handlers
 *
 * These functions are called by box_construct_element() when an element is
 * being converted, according to the entries in element_table.
 *
 * The parameters are the xmlNode, the content for the document, and a partly
 * filled in box structure for the element.
 *
 * Return true on success, false on memory exhaustion. Set *convert_children
 * to false if children of this element in the XML tree should be skipped (for
 * example, if they have been processed in some special way already).
 *
 * Elements ordered as in the HTML 4.01 specification. Section numbers in
 * brackets [] refer to the spec.
 *
 * \{
 */

/**
 * special element handler for Anchor [12.2].
 */
static bool
box_a(dom_node *n,
      html_content *content,
      struct box *box,
      bool *convert_children)
{
	bool ok;
	nsurl *url;
	dom_string *s;
	dom_exception err;

	err = dom_element_get_attribute(n, corestring_dom_href, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		ok = box_extract_link(content, s, content->base_url, &url);
		dom_string_unref(s);
		if (!ok)
			return false;
		if (url) {
			if (box->href != NULL)
				nsurl_unref(box->href);
			box->href = url;
		}
	}

	/* name and id share the same namespace */
	err = dom_element_get_attribute(n, corestring_dom_name, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		lwc_string *lwc_name;

		err = dom_string_intern(s, &lwc_name);

		dom_string_unref(s);

		if (err == DOM_NO_ERR) {
			/* name replaces existing id
			 * TODO: really? */
			if (box->id != NULL)
				lwc_string_unref(box->id);

			box->id = lwc_name;
		}
	}

	/* target frame [16.3] */
	err = dom_element_get_attribute(n, corestring_dom_target, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		if (dom_string_caseless_lwc_isequal(s,
				corestring_lwc__blank))
			box->target = "_blank";
		else if (dom_string_caseless_lwc_isequal(s,
				corestring_lwc__top))
			box->target = "_top";
		else if (dom_string_caseless_lwc_isequal(s,
				corestring_lwc__parent))
			box->target = "_parent";
		else if (dom_string_caseless_lwc_isequal(s,
				corestring_lwc__self))
			/* the default may have been overridden by a
			 * <base target=...>, so this is different to 0 */
			box->target = "_self";
		else {
			/* 6.16 says that frame names must begin with [a-zA-Z]
			 * This doesn't match reality, so just take anything */
			box->target = talloc_strdup(content->bctx,
					dom_string_data(s));
			if (!box->target) {
				dom_string_unref(s);
				return false;
			}
		}
		dom_string_unref(s);
	}

	return true;
}


/**
 * Document body special element handler [7.5.1].
 */
static bool
box_body(dom_node *n,
	 html_content *content,
	 struct box *box,
	 bool *convert_children)
{
	css_color color;

	css_computed_background_color(box->style, &color);
	if (nscss_color_is_transparent(color)) {
		content->background_colour = NS_TRANSPARENT;
	} else {
		content->background_colour = nscss_color_to_ns(color);
	}

	return true;
}


/**
 * special element handler for forced line break [9.3.2].
 */
static bool
box_br(dom_node *n,
       html_content *content,
       struct box *box,
       bool *convert_children)
{
	box->type = BOX_BR;
	return true;
}


/**
 * special element handler for Push button [17.5].
 */
static bool
box_button(dom_node *n,
	   html_content *content,
	   struct box *box,
	   bool *convert_children)
{
	struct form_control *gadget;

	gadget = html_forms_get_control_for_node(content, n);
	if (!gadget)
		return false;

	gadget->html = content;
	box->gadget = gadget;
	gadget->box = box;

	/* <input type=submit|reset|button> comes through here too -- box_input()
	 * calls this with no convert_children -- and THAT one is replaced: it
	 * paints a value, with no subtree and no ::before/::after. A <button>
	 * renders its own contents and is not a replaced element, so flagging
	 * it as one only had the effect of suppressing its generated content
	 * (the IS_REPLACED gates in box_construct.c; the one other reader,
	 * layout.c's inline height rule, is unreachable for any box with a
	 * gadget).
	 *
	 * hotels.com's Search button is what that cost: `.uitk-button-primary`
	 * is `background: none` with white text, and the blue fill is painted
	 * entirely by `::after { content:""; position:absolute; inset:0;
	 * background-color:<blue>; z-index:-2 }`. With no ::after the button
	 * laid out in the right place on the search card and was drawn as
	 * white text on white -- invisible. */
	if (convert_children == NULL)
		box->flags |= IS_REPLACED;

	/* A button keeps its author-specified flex display: demoting an
	 * inline-flex button to inline-block drops align-items/justify-content
	 * centering of its label (e.g. rozetka's search button). */
	if (box_is_blockified_flex_item(box) == false &&
	    box->type != BOX_INLINE_FLEX &&
	    box->type != BOX_INLINE_GRID)
		box->type = BOX_INLINE_BLOCK;

	/* Just render the contents */

	return true;
}


/**
 * Canvas element
 */
static bool
box_canvas(dom_node *n,
	     html_content *content,
	     struct box *box,
	     bool *convert_children)
{
	/* If scripting is not enabled display the contents of canvas */
	if (!content->enable_scripting) {
		return true;
	}
	*convert_children = false;

	if (box->style && ns_computed_display(box->style,
			box_is_root(n)) == CSS_DISPLAY_NONE)
		return true;

	/* This is replaced content */
	box->flags |= IS_REPLACED | REPLACE_DIM;

	return true;
}


/**
 * Embedded object (not in any HTML specification:
 * see http://wp.netscape.com/assist/net_sites/new_html3_prop.html )
 */
static bool
box_embed(dom_node *n,
	  html_content *content,
	  struct box *box,
	  bool *convert_children)
{
	struct object_params *params;
	struct object_param *param;
	dom_namednodemap *attrs;
	unsigned long idx;
	uint32_t num_attrs;
	dom_string *src;
	dom_exception err;

	if (box->style && ns_computed_display(box->style,
			box_is_root(n)) == CSS_DISPLAY_NONE)
		return true;

	params = talloc(content->bctx, struct object_params);
	if (params == NULL)
		return false;

	talloc_set_destructor(params, box_object_talloc_destructor);

	params->data = NULL;
	params->type = NULL;
	params->codetype = NULL;
	params->codebase = NULL;
	params->classid = NULL;
	params->params = NULL;

	/* src is a URL */
	err = dom_element_get_attribute(n, corestring_dom_src, &src);
	if (err != DOM_NO_ERR || src == NULL)
		return true;
	if (box_extract_link(content, src, content->base_url,
			     &params->data) == false) {
		dom_string_unref(src);
		return false;
	}

	dom_string_unref(src);

	if (params->data == NULL)
		return true;

	/* Don't include ourself */
	if (nsurl_compare(content->base_url, params->data, NSURL_COMPLETE))
		return true;

	/* add attributes as parameters to linked list */
	err = dom_node_get_attributes(n, &attrs);
	if (err != DOM_NO_ERR)
		return false;

	err = dom_namednodemap_get_length(attrs, &num_attrs);
	if (err != DOM_NO_ERR) {
		dom_namednodemap_unref(attrs);
		return false;
	}

	for (idx = 0; idx < num_attrs; idx++) {
		dom_attr *attr;
		dom_string *name, *value;

		err = dom_namednodemap_item(attrs, idx, (void *) &attr);
		if (err != DOM_NO_ERR) {
			dom_namednodemap_unref(attrs);
			return false;
		}

		err = dom_attr_get_name(attr, &name);
		if (err != DOM_NO_ERR) {
			dom_node_unref(attr);
			dom_namednodemap_unref(attrs);
			return false;
		}

		if (dom_string_caseless_lwc_isequal(name, corestring_lwc_src)) {
			dom_node_unref(attr);
			dom_string_unref(name);
			continue;
		}

		err = dom_attr_get_value(attr, &value);
		if (err != DOM_NO_ERR) {
			dom_node_unref(attr);
			dom_string_unref(name);
			dom_namednodemap_unref(attrs);
			return false;
		}

		param = talloc(content->bctx, struct object_param);
		if (param == NULL) {
			dom_node_unref(attr);
			dom_string_unref(value);
			dom_string_unref(name);
			dom_namednodemap_unref(attrs);
			return false;
		}

		param->name = talloc_strdup(content->bctx, dom_string_data(name));
		param->value = talloc_strdup(content->bctx, dom_string_data(value));
		param->type = NULL;
		param->valuetype = talloc_strdup(content->bctx, "data");
		param->next = NULL;

		dom_string_unref(value);
		dom_string_unref(name);
		dom_node_unref(attr);

		if (param->name == NULL || param->value == NULL ||
				param->valuetype == NULL) {
			dom_namednodemap_unref(attrs);
			return false;
		}

		param->next = params->params;
		params->params = param;
	}

	dom_namednodemap_unref(attrs);

	box->object_params = params;

	/* start fetch */
	box->flags |= IS_REPLACED;
	return html_fetch_object(content, params->data, box, CONTENT_ANY, HTML_OBJECT_CONTENT);
}


/**
 * Window subdivision [16.2.1].
 */
static bool
box_frameset(dom_node *n,
	     html_content *content,
	     struct box *box,
	     bool *convert_children)
{
	bool ok;

	if (content->frameset) {
		NSLOG(netsurf, INFO, "Error: multiple framesets in document.");
		/* Don't convert children */
		if (convert_children)
			*convert_children = false;
		/* And ignore this spurious frameset */
		box->type = BOX_NONE;
		return true;
	}

	content->frameset = talloc_zero(content->bctx,
					struct content_html_frames);
	if (!content->frameset) {
		return false;
	}

	ok = box_create_frameset(content->frameset, n, content);
	if (ok) {
		box->type = BOX_NONE;
	}

	if (convert_children) {
		*convert_children = false;
	}
	return ok;
}


/**
 * Inline subwindow [16.5].
 *
 * The browsing context is NOT made here: html_iframe_element_inserted() makes
 * it when the element enters the document, so that a frame nothing paints --
 * `display: none`, which is how cross-domain storage, payment and OAuth
 * frames are all written -- still loads and still runs its scripts. All this
 * does is tell the descriptor which box the frame is drawn into.
 */
static bool
box_iframe(dom_node *n,
	   html_content *content,
	   struct box *box,
	   bool *convert_children)
{
	struct content_html_iframe *iframe;

	iframe = html_iframe_for_node(content, n);
	if (iframe == NULL) {
		/* No insertion event ever reached this element: it was built
		 * by a path that does not dispatch them (a parsed fragment
		 * spliced in wholesale). Make the descriptor now. */
		html_iframe_element_inserted(content, n);
		iframe = html_iframe_for_node(content, n);
		if (iframe == NULL) {
			return true;
		}
	}

	assert(box->style);
	box->flags |= IFRAME;
	box->flags |= IS_REPLACED;

	/* Showing iframe, so don't show alternate content */
	if (convert_children)
		*convert_children = false;

	/* Linked even when visibility:hidden: such a frame still has its
	 * size (paint and hit testing skip hidden boxes). Left unlinked, it
	 * stayed 0x0 after a style change made it visible -- that path does
	 * not re-box -- and the Google apps menu opened empty. */
	iframe->box = box;

	return true;
}


/**
 * One candidate from a srcset attribute.
 */
struct box_img_candidate {
	const char *url;	/**< URL text (not NUL-terminated) */
	size_t url_len;		/**< Length of \a url */
	double density;		/**< Effective pixel density */
	bool has_desc;		/**< A w/x descriptor was given */
};


/**
 * Is this src attribute value the empty string, for image purposes?
 *
 * Whitespace-only counts: box_extract_link() strips leading and trailing
 * ASCII whitespace before resolving, so `src=" "` reaches the network as the
 * document's own URL exactly as `src=""` does. Everything else -- including
 * "/" and "#", which really do resolve to the document and which a real
 * browser really does fetch -- is a URL and is left alone.
 */
static bool box_img_src_is_empty(const dom_string *src)
{
	const char *p = dom_string_data(src);
	size_t len = dom_string_byte_length(src);
	size_t i;

	for (i = 0; i < len; i++) {
		if (ascii_is_space(p[i]) == false)
			return false;
	}
	return true;
}


/**
 * Viewport width in CSS px, for evaluating media conditions and vw lengths.
 */
static int box_img_viewport(const html_content *content)
{
	int vw = FIXTOINT(content->media.width);

	return vw > 0 ? vw : 800;
}


/**
 * Device pixel ratio, i.e. how many device px make up one CSS px.
 */
static double box_img_device_ratio(const html_content *content)
{
	double dpr = FIXTOFLT(content->unit_len_ctx.device_dpi) / 96.0;

	/* A sub-1 ratio would ask for images smaller than the layout box; the
	 * spec's selection is only ever an upgrade, so floor at 1. */
	return dpr < 1.0 ? 1.0 : dpr;
}


/**
 * Is \a type an image MIME type we can actually decode?
 *
 * Used to honour the `type` attribute of `<source>`: a format we would fail on
 * must be skipped so the next source (or the `<img src>` fallback) is taken,
 * exactly as a browser without that codec does.
 */
static bool box_img_type_supported(const char *type, size_t len)
{
	static const char *known[] = {
		"image/jpeg", "image/jpg", "image/pjpeg",
		"image/png", "image/x-png", "image/apng",
		"image/gif",
		"image/bmp", "image/x-ms-bmp",
		"image/x-icon", "image/vnd.microsoft.icon",
		"image/svg+xml",
#ifdef WITH_WEBP
		"image/webp",
#endif
#ifdef WITH_TGS
		"application/x-tgsticker",
#endif
	};
	size_t i;

	/* Trim the codecs=... parameter and surrounding space */
	while (len > 0 && ascii_is_space(type[0])) {
		type++;
		len--;
	}
	for (i = 0; i < len; i++) {
		if (type[i] == ';' || ascii_is_space(type[i])) {
			len = i;
			break;
		}
	}

	for (i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
		size_t kl = strlen(known[i]);
		if (kl == len && strncasecmp(type, known[i], kl) == 0)
			return true;
	}

	return false;
}


/**
 * Parse a single <source-size-value> length into CSS px.
 *
 * \param s    Text of the value (not NUL-terminated)
 * \param len  Number of bytes in \a s
 * \param vw   Viewport width in CSS px
 * \param out  Receives the length in CSS px
 * \return true if the value was understood
 */
static bool box_img_parse_length(const char *s, size_t len, int vw, int *out)
{
	double num = 0.0, frac = 0.1;
	size_t i = 0;
	bool seen = false;

	while (i < len && ascii_is_space(s[i]))
		i++;

	while (i < len && ascii_is_digit(s[i])) {
		num = num * 10 + (s[i] - '0');
		seen = true;
		i++;
	}
	if (i < len && s[i] == '.') {
		i++;
		while (i < len && ascii_is_digit(s[i])) {
			num += (s[i] - '0') * frac;
			frac *= 0.1;
			seen = true;
			i++;
		}
	}
	if (!seen)
		return false;		/* calc(), unresolved var(), ... */

	if (i + 2 <= len && strncasecmp(s + i, "vw", 2) == 0)
		num = num * vw / 100.0;
	else if (i + 1 <= len && s[i] == '%')
		num = num * vw / 100.0;
	else if (i + 3 <= len && strncasecmp(s + i, "rem", 3) == 0)
		num *= 16.0;
	else if (i + 2 <= len && strncasecmp(s + i, "em", 2) == 0)
		num *= 16.0;
	else if (i + 2 <= len && strncasecmp(s + i, "vh", 2) == 0)
		return false;		/* needs the viewport height; rare */
	/* px, or a bare number: as-is */

	*out = (int) (num + 0.5);

	return *out > 0;
}


/**
 * Evaluate a `sizes` attribute to the source size in CSS px.
 *
 * Each comma-separated entry is `[<media-condition>] <length>`; the first
 * entry whose condition matches wins. Per spec an absent or unusable `sizes`
 * means 100vw.
 */
static int box_img_source_size(const char *sizes, size_t len, int vw)
{
	size_t pos = 0;

	while (sizes != NULL && pos < len) {
		size_t start, end, cond_end = 0;
		int px;

		while (pos < len && (ascii_is_space(sizes[pos]) ||
				sizes[pos] == ','))
			pos++;
		start = pos;

		/* to the end of this entry: a comma at paren depth 0 */
		{
			int depth = 0;
			while (pos < len &&
					(depth > 0 || sizes[pos] != ',')) {
				if (sizes[pos] == '(')
					depth++;
				else if (sizes[pos] == ')')
					depth--;
				pos++;
			}
		}
		end = pos;
		while (end > start && ascii_is_space(sizes[end - 1]))
			end--;
		if (end == start)
			continue;

		/* a leading parenthesised group is the media condition */
		if (sizes[start] == '(') {
			int depth = 0;
			size_t i;
			for (i = start; i < end; i++) {
				if (sizes[i] == '(')
					depth++;
				else if (sizes[i] == ')' && --depth == 0) {
					cond_end = i + 1;
					break;
				}
			}
			if (cond_end == 0)
				continue;	/* unterminated */
			if (!nscss_media_condition_matches(sizes + start,
					cond_end - start, vw))
				continue;
		}

		if (box_img_parse_length(sizes + (cond_end ? cond_end : start),
				end - (cond_end ? cond_end : start), vw, &px))
			return px;
	}

	return vw;
}


/**
 * Parse a srcset attribute and pick the best candidate for this device.
 *
 * Follows the HTML "parse a srcset attribute" tokenisation: a candidate's URL
 * is a run of non-whitespace (so the commas inside CDN URLs such as
 * `?q=h_720,w_1280,c_fill` do not split it) optionally followed by a `w` or
 * `x` descriptor, and candidates are separated by commas. With `w`
 * descriptors the effective density is width/source-size, so the smallest
 * image that still covers the box at this device ratio wins -- which is the
 * whole point: CNN offers 480w..3840w for a card that is laid out ~300px wide.
 *
 * \param srcset  Attribute text (not NUL-terminated)
 * \param len     Number of bytes in \a srcset
 * \param sizes   `sizes` attribute text, or NULL
 * \param slen    Number of bytes in \a sizes
 * \param content Content the image belongs to
 * \param out     Receives the winning candidate
 * \param src_1x  If not NULL, receives whether the `<img>`'s own src joins
 *                the set as an implicit 1x candidate: the spec adds it when
 *                the srcset has neither a 1x candidate nor a `w` descriptor
 * \return true if a candidate was found
 */
static bool box_img_select_candidate(const char *srcset, size_t len,
		const char *sizes, size_t slen,
		const html_content *content,
		struct box_img_candidate *out,
		bool *src_1x)
{
	int vw = box_img_viewport(content);
	int source_size = box_img_source_size(sizes, slen, vw);
	double dpr = box_img_device_ratio(content);
	struct box_img_candidate best, largest;
	bool have_best = false, have_largest = false;
	bool have_w = false, have_1x = false;
	size_t pos = 0;

	if (source_size <= 0)
		source_size = vw;

	while (pos < len) {
		struct box_img_candidate cand;
		size_t url_start, url_end;

		while (pos < len && (ascii_is_space(srcset[pos]) ||
				srcset[pos] == ','))
			pos++;
		if (pos >= len)
			break;

		url_start = pos;
		while (pos < len && !ascii_is_space(srcset[pos]))
			pos++;
		url_end = pos;

		cand.density = 1.0;
		cand.has_desc = false;

		if (url_end > url_start && srcset[url_end - 1] == ',') {
			/* trailing commas end the candidate: no descriptor */
			while (url_end > url_start &&
					srcset[url_end - 1] == ',')
				url_end--;
		} else {
			/* descriptors, up to a comma at paren depth 0 */
			size_t d_start, d_end;
			int depth = 0;

			while (pos < len && ascii_is_space(srcset[pos]))
				pos++;
			d_start = pos;
			while (pos < len &&
					(depth > 0 || srcset[pos] != ',')) {
				if (srcset[pos] == '(')
					depth++;
				else if (srcset[pos] == ')')
					depth--;
				pos++;
			}
			d_end = pos;
			while (d_end > d_start && ascii_is_space(srcset[d_end - 1]))
				d_end--;

			if (d_end > d_start) {
				double num = 0.0, frac = 0.1;
				size_t i = d_start;
				bool seen = false;

				while (i < d_end && ascii_is_digit(srcset[i])) {
					num = num * 10 + (srcset[i] - '0');
					seen = true;
					i++;
				}
				if (i < d_end && srcset[i] == '.') {
					i++;
					while (i < d_end &&
							ascii_is_digit(srcset[i])) {
						num += (srcset[i] - '0') * frac;
						frac *= 0.1;
						seen = true;
						i++;
					}
				}
				if (seen && i < d_end && num > 0) {
					if (srcset[i] == 'w' || srcset[i] == 'W') {
						cand.density = num / source_size;
						cand.has_desc = true;
						have_w = true;
					} else if (srcset[i] == 'x' ||
							srcset[i] == 'X') {
						cand.density = num;
						cand.has_desc = true;
					}
					/* `h` descriptors are ignored, as
					 * required by the spec */
				}
			}
		}

		if (url_end == url_start)
			continue;

		cand.url = srcset + url_start;
		cand.url_len = url_end - url_start;

		/* no descriptor at all is 1x too */
		if (cand.density == 1.0)
			have_1x = true;

		/* smallest candidate that still covers the device ratio */
		if (cand.density >= dpr &&
		    (!have_best || cand.density < best.density)) {
			best = cand;
			have_best = true;
		}
		if (!have_largest || cand.density > largest.density) {
			largest = cand;
			have_largest = true;
		}
	}

	if (src_1x != NULL)
		*src_1x = !have_w && !have_1x;

	if (have_best) {
		*out = best;
		return true;
	}
	if (have_largest) {
		/* everything is too small: the largest is the best we have */
		*out = largest;
		return true;
	}

	return false;
}


/**
 * Resolve a candidate's URL against the document base.
 */
static bool box_img_candidate_url(const struct box_img_candidate *cand,
		html_content *content, nsurl **url)
{
	dom_string *s;
	bool ok;

	if (dom_string_create((const uint8_t *) cand->url, cand->url_len,
			&s) != DOM_NO_ERR) {
		return false;
	}

	ok = box_extract_link(content, s, content->base_url, url);
	dom_string_unref(s);

	return ok;
}


/**
 * Pick the image URL for an `<img>`, honouring `<picture>`, srcset and sizes.
 *
 * The selection is the HTML spec's, minus the bits that need a live layout:
 * for each `<source>` preceding the `<img>` inside a `<picture>` parent, skip
 * it if we cannot decode its `type` or its `media` does not match, then choose
 * from its srcset; the `<img>`'s own srcset, and finally its `src`, are the
 * fallbacks. Without this we always took `src`, which sites size for the
 * largest layout they support -- CNN hands out a 2560x1440 JPEG for a card a
 * few hundred px wide.
 *
 * \param n        The `<img>` element
 * \param content  Content the image belongs to
 * \param url      Receives the chosen URL, or NULL if there is none
 * \return false on memory exhaustion
 */
/* exported, see box_special.h -- the speculative fetch on DOM insertion must
 * pick the SAME url as box construction will, or the image is fetched twice
 * (abcnews.com: all 84 photographs came down full size from src, then again
 * as the ?w=384 variant srcset selection actually wanted -- 54 MB of 62
 * thrown away). */
bool box_img_choose_url(dom_node *n, html_content *content, nsurl **url)
{
	struct box_img_candidate cand;
	dom_node *parent = NULL;
	dom_string *s = NULL;
	dom_exception err;
	const char *from = "none";	/* which branch supplied the url */

	*url = NULL;

	/* 1. <source> children of a <picture> parent, in document order */
	err = dom_node_get_parent_node(n, &parent);
	if (err == DOM_NO_ERR && parent != NULL) {
		dom_html_element_type tag = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
		dom_node *child = NULL;
		dom_node_type ntype = DOM_NODE_TYPE_COUNT;

		/* a tag type is only meaningful on an element node */
		if (dom_node_get_node_type(parent, &ntype) == DOM_NO_ERR &&
		    ntype == DOM_ELEMENT_NODE) {
			if (dom_html_element_get_tag_type(parent, &tag) !=
					DOM_NO_ERR) {
				tag = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
			}
		}

		if (tag == DOM_HTML_ELEMENT_TYPE_PICTURE &&
		    dom_node_get_first_child(parent, &child) == DOM_NO_ERR) {
			while (child != NULL && *url == NULL) {
				dom_node *next = NULL;
				dom_html_element_type ctag =
						DOM_HTML_ELEMENT_TYPE__UNKNOWN;

				if (child == n) {
					/* sources after the img are ignored */
					dom_node_unref(child);
					break;
				}

				ntype = DOM_NODE_TYPE_COUNT;
				if (dom_node_get_node_type(child, &ntype) ==
						DOM_NO_ERR &&
				    ntype == DOM_ELEMENT_NODE) {
					if (dom_html_element_get_tag_type(child,
							&ctag) != DOM_NO_ERR) {
						ctag = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
					}
				}

				if (ctag == DOM_HTML_ELEMENT_TYPE_SOURCE) {
					dom_string *type = NULL, *media = NULL;
					dom_string *sizes = NULL;
					bool usable = true;

					err = dom_element_get_attribute(child,
							corestring_dom_type,
							&type);
					if (err == DOM_NO_ERR && type != NULL) {
						usable = box_img_type_supported(
							dom_string_data(type),
							dom_string_byte_length(
								type));
						dom_string_unref(type);
					}

					if (usable) {
						err = dom_element_get_attribute(
							child,
							corestring_dom_media,
							&media);
						if (err == DOM_NO_ERR &&
								media != NULL) {
							usable = nscss_media_condition_matches(
								dom_string_data(media),
								dom_string_byte_length(media),
								box_img_viewport(content));
							dom_string_unref(media);
						}
					}

					if (usable) {
						err = dom_element_get_attribute(
							child,
							corestring_dom_srcset,
							&s);
						if (err != DOM_NO_ERR)
							s = NULL;
					}

					if (usable && s != NULL) {
						(void) dom_element_get_attribute(
							child,
							corestring_dom_sizes,
							&sizes);

						if (box_img_select_candidate(
							dom_string_data(s),
							dom_string_byte_length(s),
							sizes ? dom_string_data(sizes) : NULL,
							sizes ? dom_string_byte_length(sizes) : 0,
							content, &cand, NULL)) {
							if (!box_img_candidate_url(
									&cand,
									content,
									url)) {
								dom_string_unref(s);
								if (sizes != NULL)
									dom_string_unref(sizes);
								dom_node_unref(child);
								dom_node_unref(parent);
								return false;
							}
							from = "picture";
						}
						dom_string_unref(s);
						s = NULL;
						if (sizes != NULL)
							dom_string_unref(sizes);
					}
				}

				if (dom_node_get_next_sibling(child, &next) !=
						DOM_NO_ERR) {
					next = NULL;
				}
				dom_node_unref(child);
				child = next;
			}
			if (child != NULL && child != n)
				dom_node_unref(child);
		}

		dom_node_unref(parent);
	}

	/* 2. the img's own srcset */
	if (*url == NULL) {
		err = dom_element_get_attribute(n, corestring_dom_srcset, &s);
		if (err == DOM_NO_ERR && s != NULL) {
			dom_string *sizes = NULL;
			bool src_1x = false;

			(void) dom_element_get_attribute(n,
					corestring_dom_sizes, &sizes);

			bool picked = box_img_select_candidate(
					dom_string_data(s),
					dom_string_byte_length(s),
					sizes ? dom_string_data(sizes) : NULL,
					sizes ? dom_string_byte_length(sizes) : 0,
					content, &cand, &src_1x);

			if (picked && src_1x) {
				/* src is the implicit 1x candidate. xkcd.com
				 * ships `src="x.png" srcset="x_2x.png 2x"`:
				 * without it the only candidate was the 2x
				 * one, taken at dpr 1 and drawn at its
				 * natural size -- comic and banner twice as
				 * wide as their boxes (2026-09-11). Losing to
				 * src leaves *url NULL for step 3 below. */
				dom_string *src = NULL;
				double dpr = box_img_device_ratio(content);
				bool src_wins = (cand.density >= dpr) ?
						(1.0 >= dpr && cand.density > 1.0) :
						(cand.density < 1.0);

				if (src_wins && dom_element_get_attribute(n,
						corestring_dom_src, &src) ==
						DOM_NO_ERR && src != NULL) {
					if (box_img_src_is_empty(src))
						src_wins = false;
					dom_string_unref(src);
				} else {
					src_wins = false;
				}
				if (src_wins)
					picked = false;
			}
			if (picked) {
				if (!box_img_candidate_url(&cand, content,
						url)) {
					dom_string_unref(s);
					if (sizes != NULL)
						dom_string_unref(sizes);
					return false;
				}
				from = "srcset";
			}
			dom_string_unref(s);
			if (sizes != NULL)
				dom_string_unref(sizes);
		}
	}

	/* 3. plain src */
	if (*url == NULL) {
		err = dom_element_get_attribute(n, corestring_dom_src, &s);
		if (err == DOM_NO_ERR && s != NULL) {
			bool ok;

			/* An EMPTY src is not a relative URL. box_extract_link
			 * resolves it against the base -- correct for
			 * `<a href="">`, catastrophic here, because the
			 * document is then fetched as an image.
			 *
			 * thegoodocs.com ships 132 `<img class="owl-lazy"
			 * src="" data-srcset="...">`: owl carousel's lazy
			 * loader fills src in when the card scrolls up. Each
			 * of those asked for https://thegoodocs.com/ -- a
			 * 1.77 MB document, no-cache so never reused, and
			 * re-asked by every re-box. One load made 588 requests
			 * for the home page, 28 MB down the wire, ~650 MB of
			 * gzip output, and ended with nginx answering 403 to
			 * its own front page (2026-08-30). It is also what
			 * the 570 HLCBAD `eff=[text/html]` lines were: an
			 * image fetch handed an HTML document.
			 *
			 * The spec says so outright (update the image data,
			 * step 7): with no srcset, an empty src sets the
			 * request to broken and returns without fetching.
			 * Chrome and Firefox make no request at all. Leaving
			 * *url NULL takes the "no src at all" exit in
			 * box_image() below, which already holds the declared
			 * box open for exactly this lazy-loading idiom. */
			if (box_img_src_is_empty(s)) {
				dom_string_unref(s);
				from = "src-empty";
				s = NULL;
			} else {
				ok = box_extract_link(content, s,
						content->base_url, url);
				dom_string_unref(s);
				if (ok == false)
					return false;
				from = "src";
			}
		}
	}

	/*
	 * Which branch won, and what the selection was given to work with.
	 *
	 * abcnews.com fetched all 84 of its photographs twice: once full size
	 * from src, then again as a ?w=384 / ?w=1024 variant, the two waves
	 * strictly one after the other within a single navigation. That is
	 * ~54 MB of the page's 62 MB thrown away. The viewport was the prime
	 * suspect (it drives candidate selection), so it is logged next to
	 * the answer -- but it was innocent: this function gives the same
	 * answer every pass. The first wave never came from here at all. The
	 * page builds each <img> detached, assigns the master URL to `src`,
	 * and only then wraps it in its <picture> and inserts it, so the
	 * assignment started one fetch by hand (OBJSCRIPT) and the selection
	 * below started the real one (OBJFETCH). box_image() now stops the
	 * first when the second disagrees; see
	 * html_object_abandon_script_fetch().
	 */
	{
		/* One line per <img> per box build, replayed by every re-box:
		 * 1185 flushed writes on a seznam.cz load. Was a hot sink,
		 * but chasing images that get a fetch and then no box at all
		 * (Steam's header logo) needs it on by default -- IMGBOX in
		 * box_image() below only makes sense paired with this. */
		extern void nsk_log(const char *);
		char b[300];
		dom_string *ss = NULL;
		bool has_srcset = (dom_element_get_attribute(n,
				corestring_dom_srcset, &ss) == DOM_NO_ERR &&
				ss != NULL);

		if (ss != NULL)
			dom_string_unref(ss);

		snprintf(b, sizeof b,
			 "IMGPICK from=%s srcset=%d vw=%d dpr=%.2f %.220s\n",
			 from, has_srcset ? 1 : 0,
			 box_img_viewport(content),
			 box_img_device_ratio(content),
			 (*url != NULL) ? nsurl_access(*url) : "(none)");
		nsk_log(b);
	}

	return true;
}


/**
 * Embedded image [13.2].
 */
static bool
box_image(dom_node *n,
	  html_content *content,
	  struct box *box,
	  bool *convert_children)
{
	bool ok;
	dom_string *s;
	dom_exception err;
	nsurl *url;
	enum css_width_e wtype;
	enum css_height_e htype;
	css_fixed value = 0;
	css_unit wunit = CSS_UNIT_PX;
	css_unit hunit = CSS_UNIT_PX;
	bool declared_dims = false;

	/* Which exit this call took, reported as IMGBOX on the way out. An
	 * <img> can start a fetch here and still end up with no box in the
	 * tree at all (Steam's header logo), and IMGPICK alone cannot tell
	 * "never asked for a box" from "asked and lost it later". */
	const char *why = "?";

#define IMGBOX_RET(reason, rv)						\
	do {								\
		extern void nsk_log(const char *);			\
		char lb[160];						\
		why = (reason);						\
		snprintf(lb, sizeof lb,					\
			 "IMGBOX %s ret=%d disp=%d repl=%d dim=%d "	\
			 "text=%d\n",					\
			 why, (int) (rv),				\
			 box->style ? (int) ns_computed_display(box->style, \
					box_is_root(n)) : -1,		\
			 (box->flags & IS_REPLACED) ? 1 : 0,		\
			 (box->flags & REPLACE_DIM) ? 1 : 0,		\
			 (int) box->length);				\
		nsk_log(lb);						\
		return (rv);						\
	} while (0)

	if (box->style && ns_computed_display(box->style,
			box_is_root(n)) == CSS_DISPLAY_NONE)
		IMGBOX_RET("display-none", true);

	/* An <img> is a replaced element, and a replaced element has no INNER
	 * display type at all (css-display-3 2.7): `display: flex` on one
	 * makes it a block-level REPLACED box, not a flex container. We took
	 * box_map at face value and built a real BOX_FLEX, which then laid
	 * out the children it has none of -- so the image kept its declared
	 * width and came out ZERO high, i.e. invisible.
	 *
	 * imgur's upload dialog styles all three of its icons that way, and
	 * the icons above "Choose Photo/Video", "Meme Gen" and "My Uploads"
	 * were missing while their SVGs had fetched and parsed perfectly
	 * (`SVGPARSE code=0 32x32` for each). The same three boxes in the F8
	 * dump: `<IMG> FLEX (object ...icon-photo...svg) w32 h0`.
	 *
	 * Block-level here is also what a flex or grid PARENT wants: a
	 * replaced item is a BOX_BLOCK, which layout_flex sizes from the
	 * object's own dimensions (lh__box_is_object). */
	switch (box->type) {
	case BOX_FLEX:
	case BOX_GRID:
		box->type = BOX_BLOCK;
		break;
	case BOX_INLINE_FLEX:
	case BOX_INLINE_GRID:
		box->type = BOX_INLINE_BLOCK;
		break;
	default:
		break;
	}

	/* handle alt text */
	err = dom_element_get_attribute(n, corestring_dom_alt, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		char *alt = squash_whitespace(dom_string_data(s));
		dom_string_unref(s);
		if (alt == NULL)
			IMGBOX_RET("alt-oom", false);
		box->text = talloc_strdup(content->bctx, alt);
		free(alt);
		if (box->text == NULL)
			IMGBOX_RET("text-oom", false);
		box->length = strlen(box->text);
	}

	if (nsoption_bool(foreground_images) == false) {
		IMGBOX_RET("fg-images-off", true);
	}

	/* Are the used dimensions known before any object exists? Layout reads
	 * "this box is replaced" off box->object, so a declared size only holds
	 * a box open if REPLACE_DIM says so. Answered here rather than next to
	 * the fetch, because the src-less exit below needs it too. */
	if (box->style != NULL) {
		wtype = css_computed_width(box->style, &value, &wunit);
		htype = css_computed_height(box->style, &value, &hunit);

		declared_dims = (wtype == CSS_WIDTH_SET &&
				 nscss_len_is_relative_to_box(wunit) == false &&
				 htype == CSS_HEIGHT_SET &&
				 nscss_len_is_relative_to_box(hunit) == false);
	}

	/* imagemap associated with this image */
	if (!box_get_attribute(n, "usemap", content->bctx, &box->usemap))
		IMGBOX_RET("usemap-fail", false);
	if (box->usemap && box->usemap[0] == '#')
		box->usemap++;

	/* get image URL: <picture>/srcset aware, falling back to src */
	if (box_img_choose_url(n, content, &url) == false)
		IMGBOX_RET("choose-url-fail", false);

	if (url == NULL) {
		/* No src at all -- which is not the same as a src that failed.
		 * An <img> here represents its alt text, if it has any, and
		 * nothing at all if it does not (HTML rendering 15.5.1):
		 *
		 *   alt="" or no alt attribute: nothing to show, so the element
		 *     is a replaced box of the size it declared. This is the
		 *     lazy-loading idiom -- the src arrives from script later,
		 *     and the space has to be held until it does. Without the
		 *     flag the box laid out as a plain inline, measuring 0 wide
		 *     (CSS width does not apply to a non-replaced inline), so
		 *     anything sizing around it -- a script reading the box, a
		 *     table column, a flex track -- saw nothing there.
		 *
		 *   a non-empty alt: the element IS that text, and the declared
		 *     size does not apply to it at all. Measured in Chrome:
		 *     `<img width=200 height=200 alt="x">` with no src is 23x16,
		 *     the size of the text, and so is the same element sized by
		 *     CSS instead. Only once a src exists does the declared box
		 *     win over the alt text (a 404 with alt is still 200x200) --
		 *     which is the fetch path below, where the flag is set
		 *     unconditionally, as it always has been.
		 *
		 * So: reserve the box only when there is no text to be. */
		if (declared_dims && box->length == 0)
			box->flags |= REPLACE_DIM;

		IMGBOX_RET("no-url", true);
	}

	/* This element may already have a fetch of its own running: a script
	 * that assigns `src` to a DETACHED <img> starts one by hand, because
	 * box construction would never see the element to start it. Now that
	 * the element IS in the tree, the answer above is the one that counts,
	 * and on a <picture> it is nearly always a different, much smaller
	 * file -- the bare `src` was only ever the fallback. Letting both run
	 * meant the master image came down for nothing.
	 *
	 * That is the second wave the comment in box_img_choose_url() blames
	 * on the viewport: it is not this function answering differently on
	 * two passes, it is the assignment and the selection each fetching
	 * once. abcnews.go.com: 97 of 98 photographs fetched twice, 71.7 MB
	 * instead of 7.3 MB, and the page no longer finished inside a minute.
	 */
	html_object_abandon_script_fetch(content, n, url);

	/* start fetch */
	box->flags |= IS_REPLACED;
	ok = html_fetch_object(content, url, box, image_types, HTML_OBJECT_CONTENT);
	nsurl_unref(url);

	if (declared_dims) {
		/* We know the dimensions the image will be shown at
		 * before it's fetched. */
		box->flags |= REPLACE_DIM;
	}

	IMGBOX_RET(ok ? "fetched" : "fetch-fail", ok);
#undef IMGBOX_RET
}


/**
 * Does a media element carry real fallback content?
 *
 * `<source>` and `<track>` are the element's own plumbing, and the
 * whitespace between them is markup formatting; anything else -- an element
 * or actual text -- is something the author wrote to be shown when the video
 * cannot be.
 */
static bool box_video_has_fallback(dom_node *n)
{
	dom_node *child = NULL, *next = NULL;
	dom_exception err;
	bool found = false;

	err = dom_node_get_first_child(n, &child);
	if (err != DOM_NO_ERR)
		return false;

	while (child != NULL) {
		dom_node_type type;

		if (dom_node_get_node_type(child, &type) == DOM_NO_ERR) {
			if (type == DOM_ELEMENT_NODE) {
				dom_string *name = NULL;

				if (dom_node_get_node_name(child, &name) ==
						DOM_NO_ERR && name != NULL) {
					if (dom_string_caseless_lwc_isequal(
							name,
							corestring_lwc_source)
							== false &&
					    dom_string_caseless_lwc_isequal(
							name,
							corestring_lwc_track)
							== false)
						found = true;
					dom_string_unref(name);
				}
			} else if (type == DOM_TEXT_NODE) {
				dom_string *data = NULL;

				if (dom_characterdata_get_data(
						(dom_characterdata *)child,
						&data) == DOM_NO_ERR &&
						data != NULL) {
					const char *s = dom_string_data(data);
					size_t len =
						dom_string_byte_length(data);
					size_t i;

					for (i = 0; i < len; i++) {
						if (s[i] != ' ' &&
						    s[i] != '\t' &&
						    s[i] != '\n' &&
						    s[i] != '\r' &&
						    s[i] != '\f') {
							found = true;
							break;
						}
					}
					dom_string_unref(data);
				}
			}
		}

		if (found) {
			dom_node_unref(child);
			break;
		}

		err = dom_node_get_next_sibling(child, &next);
		dom_node_unref(child);
		if (err != DOM_NO_ERR)
			return false;
		child = next;
	}

	return found;
}


/**
 * The playable media URL of a <video>: its own `src`, or the first `<source>`
 * child this build has a decoder for.
 *
 * A `<source>` carries the container and the codec in `type`, which is exactly
 * what nsk_media_can_play() answers about -- so a page offering HEVC first and
 * webm second gets the right one rather than the first one. A `<source>` with no
 * type at all is taken on trust; the fetch's own Content-Type decides in the
 * end, and refusing it here would lose the many pages that omit it.
 *
 * \return Referenced URL, or NULL
 */
nsurl *box_media_source(dom_node *n, html_content *content)
{
	dom_string *src = NULL;
	dom_node *child = NULL;
	nsurl *url = NULL;
	dom_exception err;

	err = dom_element_get_attribute(n, corestring_dom_src, &src);
	if (err == DOM_NO_ERR && src != NULL) {
		/* Empty src is a failed load, not the document -- same rule
		 * (and the same 1.77 MB mistake) as the <img> src above. */
		if (box_img_src_is_empty(src) ||
		    box_extract_link(content, src, content->base_url,
				&url) == false) {
			url = NULL;
		}
		dom_string_unref(src);

		if (url != NULL) {
			return url;
		}
	}

	if (dom_node_get_first_child(n, &child) != DOM_NO_ERR) {
		return NULL;
	}

	while (child != NULL) {
		dom_node *next = NULL;
		dom_string *name = NULL;
		bool is_source = false;

		if (dom_node_get_node_name(child, &name) == DOM_NO_ERR &&
				name != NULL) {
			is_source = dom_string_caseless_lwc_isequal(name,
					corestring_lwc_source);
			dom_string_unref(name);
		}

		if (is_source) {
			dom_string *type = NULL;
			bool playable = true;

			if (dom_element_get_attribute(child, corestring_dom_type,
					&type) == DOM_NO_ERR && type != NULL) {
				/* The attribute is a full media type --
				 * `video/mp4; codecs="avc1.42E01E"` -- and
				 * the codecs parameter matters as much as the
				 * container: airbnb.com offers the same icon
				 * as `video/mp4; codecs="hvc1"` and then as
				 * `video/webm`, and only the second has a
				 * decoder here. Copied because dom_string
				 * data is not NUL terminated. */
				const char *s = dom_string_data(type);
				size_t len = dom_string_byte_length(type);
				char mime[128];

				if (len > sizeof(mime) - 1) {
					len = sizeof(mime) - 1;
				}
				memcpy(mime, s, len);
				mime[len] = '\0';

				playable = nsk_media_can_play(mime);
				dom_string_unref(type);
			}

			if (playable) {
				src = NULL;
				if (dom_element_get_attribute(child,
						corestring_dom_src,
						&src) == DOM_NO_ERR &&
						src != NULL) {
					if (box_img_src_is_empty(src) ||
					    box_extract_link(content, src,
							content->base_url,
							&url) == false) {
						url = NULL;
					}
					dom_string_unref(src);
				}
			}
		}

		if (url != NULL) {
			dom_node_unref(child);
			break;
		}

		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(child);
		child = next;
	}

	return url;
}


/**
 * The poster URL of a <video>, or NULL if it has none to show.
 *
 * \return false on memory exhaustion, poster or no poster
 */
static bool
box_video_poster_url(dom_node *n, html_content *content, nsurl **url)
{
	dom_string *poster = NULL;
	dom_exception err;

	*url = NULL;

	err = dom_element_get_attribute(n, corestring_dom_poster, &poster);
	/* `poster=""` has no poster frame (HTML: "if the attribute's value is
	 * the empty string ... there is no poster frame"), so treat it as the
	 * absent attribute rather than resolving it to the document. */
	if (poster != NULL && box_img_src_is_empty(poster)) {
		dom_string_unref(poster);
		poster = NULL;
	}
	if (err != DOM_NO_ERR || poster == NULL) {
		return true;
	}

	if (box_extract_link(content, poster, content->base_url, url) ==
			false) {
		dom_string_unref(poster);
		return false;
	}
	dom_string_unref(poster);

	return true;
}


/* Has this <video>'s media already been tried and failed?
 *
 * The mark lives on the DOM node rather than on the box, because the whole
 * point of setting it is that the box is about to be rebuilt: a box-local
 * flag would go out with the box it was written on. See
 * box_video_fallback_after_failure().
 */
static bool box_video_media_failed(dom_node *n)
{
	void *mark = NULL;

	return dom_node_get_user_data(n,
			corestring_dom___ns_key_video_media_failed,
			&mark) == DOM_NO_ERR && mark != NULL;
}

/* exported function documented in box_special.h */
bool box_video_fallback_after_failure(struct box *box, html_content *content)
{
	void *old = NULL;

	if (box == NULL || box->node == NULL || content == NULL) {
		return false;
	}

	/* Nothing to fall back TO is the case the placeholder exists for. */
	if (box_video_has_fallback(box->node) == false) {
		return false;
	}

	if (box_video_media_failed(box->node)) {
		return false;	/* already marked; the re-box is in flight */
	}

	if (dom_node_set_user_data(box->node,
			corestring_dom___ns_key_video_media_failed,
			(void *) (uintptr_t) 1, NULL, &old) != DOM_NO_ERR) {
		return false;
	}

	return true;
}

/* exported function documented in box_special.h */
bool box_video_poster_fetch(struct box *box, html_content *content)
{
	nsurl *url = NULL;
	bool ok;

	if (box == NULL || box->node == NULL || content == NULL) {
		return false;
	}

	if (box_video_poster_url(box->node, content, &url) == false ||
			url == NULL) {
		return false;
	}

	/* MEDIA, not CONTENT, though a poster is an ordinary image: the media
	 * it stands in for was not counted in the document's `active` tally
	 * (see html_object_kind_blocks()), and by the time this runs the page
	 * has usually finished loading already. Counting the replacement
	 * would put a settled document back into LOADING. */
	ok = html_fetch_object(content, url, box, image_types,
			HTML_OBJECT_MEDIA);
	nsurl_unref(url);

	return ok;
}


/**
 * Video [4.8.9].
 *
 * The media itself is the element's content when there is a decoder for it
 * (image/video.c over ffmpeg): the fetched video becomes an object on the box
 * exactly as an image does, so it lays out, scales and paints through the
 * replaced-element path already in place, and its first frame is what the
 * element shows until something plays it.
 *
 * Failing that -- an unsupported codec, video turned off, a `src` that 403s --
 * the fallbacks are, in order: the poster the author picked out, the element's
 * own fallback children, and the VIDEO_HOLDER placeholder. A media fetch that
 * was started and then failed comes back to the poster the same way, through
 * box_video_poster_fetch() -- the choice is only made later. HTML says fallback
 * content is for user agents that do not *support* the element, and the
 * distinction being drawn is between agents that can show the video and agents
 * that cannot; when we cannot, rendering the children is what the author wrote
 * them for. The placeholder covers the third case -- cnn.com's "Look of the
 * Week" card is an autoplaying mp4 whose only children are <source> tags, so
 * without it the box is a hole under a gradient meant to sit on footage.
 */
static bool
box_video(dom_node *n,
	  html_content *content,
	  struct box *box,
	  bool *convert_children)
{
	nsurl *url = NULL;
	bool ok;

	if (box->style && ns_computed_display(box->style,
			box_is_root(n)) == CSS_DISPLAY_NONE)
		return true;

	if (nsoption_bool(foreground_images) == false)
		return true;

	/* Once the media has failed, this element cannot show a video, and
	 * the ordering at the top of this comment applies from the start:
	 * poster, then the element's own children, then the placeholder.
	 * Skipping the fetch is what lets the fallback path below run --
	 * re-fetching would only set VIDEO_HOLDER again and fail again. */
	if (nsoption_fast_off(enable_video) && box_video_media_failed(n) == false) {
		url = box_media_source(n, content);
		if (url != NULL) {
			*convert_children = false;
			box->flags |= IS_REPLACED;
			/* image_types: the video content reports
			 * CONTENT_IMAGE for exactly this reason (see
			 * image/video.c).
			 *
			 * MEDIA, not CONTENT: the file is megabytes and the
			 * page must not sit in LOADING until all of it has
			 * arrived. See html_object_kind_blocks(). */
			ok = html_fetch_object(content, url, box, image_types,
					HTML_OBJECT_MEDIA);
			nsurl_unref(url);

			/* The poster is not fetched alongside it: the box
			 * holds one object and that object is the media.
			 * Should the media fail, html/object.c comes back
			 * for the poster then; until either happens, the
			 * placeholder is what the box paints. */
			box->flags |= VIDEO_HOLDER;

			return ok;
		}
	}

	if (box_video_poster_url(n, content, &url) == false) {
		return false;
	}

	if (url == NULL) {
		if (box_video_has_fallback(n) == false) {
			box->flags |= VIDEO_HOLDER;
			*convert_children = false;
		}
		return true;
	}

	/* The poster replaces the element, so the fallback content it may
	 * also carry is not converted -- that is the one case where the spec's
	 * rule and ours agree. */
	*convert_children = false;

	box->flags |= IS_REPLACED;
	ok = html_fetch_object(content, url, box, image_types,
			HTML_OBJECT_CONTENT);
	nsurl_unref(url);

	return ok;
}


/**
 * ColibriOS <kosicon n=X> element: render system icon X (18x18) inline.
 *
 * Rendered like an inline image whose source is the internal "kosicon:X"
 * scheme (served from the ICONS18 shared memory by the kosicon fetcher),
 * mirroring the ColibriOS WebView browser's <kosicon> tag.
 */
static bool
box_kosicon(dom_node *n,
	    html_content *content,
	    struct box *box,
	    bool *convert_children)
{
	char *num = NULL;
	char urlbuf[32];
	nsurl *url;
	bool ok;

	if (box->style && ns_computed_display(box->style,
			box_is_root(n)) == CSS_DISPLAY_NONE)
		return true;

	if (nsoption_bool(foreground_images) == false)
		return true;

	/* icon number from the n="" attribute (default 0) */
	if (box_get_attribute(n, "n", content->bctx, &num) == false)
		return false;

	snprintf(urlbuf, sizeof(urlbuf), "kosicon:%d",
		 (num != NULL) ? atoi(num) : 0);

	if (nsurl_create(urlbuf, &url) != NSERROR_OK)
		return false;

	/* System icons are always 18x18 and the UA stylesheet says so, so the
	 * dimensions are known before the fetch completes: no reflow. */
	box->flags |= IS_REPLACED | REPLACE_DIM;
	ok = html_fetch_object(content, url, box, image_types, HTML_OBJECT_CONTENT);
	nsurl_unref(url);

	return ok;
}


/**
 * Form control [17.4].
 */
static bool
box_input(dom_node *n,
	  html_content *content,
	  struct box *box,
	  bool *convert_children)
{
	struct form_control *gadget;
	dom_string *type = NULL;
	dom_exception err;
	nsurl *url;
	nserror error;

	gadget = html_forms_get_control_for_node(content, n);
	if (gadget == NULL) {
		return false;
	}

	box->gadget = gadget;
	box->flags |= IS_REPLACED;
	gadget->box = box;
	gadget->html = content;

	/* get entry type */
	err = dom_element_get_attribute(n, corestring_dom_type, &type);
	if ((err != DOM_NO_ERR) || (type == NULL)) {
		/* no type so "text" is assumed */
		if (box_input_text(content, box, n) == false) {
			return false;
		}
		*convert_children = false;
		return true;
	}

	if (dom_string_caseless_lwc_isequal(type, corestring_lwc_password)) {
		if (box_input_text(content, box, n) == false)
			goto no_memory;

	} else if (dom_string_caseless_lwc_isequal(type, corestring_lwc_file)) {
		if (box_is_blockified_flex_item(box) == false)
			box->type = BOX_INLINE_BLOCK;

	} else if (dom_string_caseless_lwc_isequal(type,
			corestring_lwc_hidden)) {
		/* no box for hidden inputs */
		box->type = BOX_NONE;

	} else if ((dom_string_caseless_lwc_isequal(type,
				corestring_lwc_checkbox) ||
			dom_string_caseless_lwc_isequal(type,
				corestring_lwc_radio))) {
		/* `appearance: none` is the author saying they are drawing
		 * this control themselves, and a control they draw is not a
		 * replaced element: it takes its own background and border
		 * (html_redraw_is_themed_widget()) and, above all, it
		 * GENERATES CONTENT. The IS_REPLACED gates in box_construct.c
		 * are what suppressed that, so an input whose whole visible
		 * form is a ::before was an empty square.
		 *
		 * browserscore.dev's light/dark switch is exactly that: an
		 * `appearance: none` checkbox whose sun is
		 * `.icon-before::before { content:''; mask: var(--icon) }`.
		 */
		if (box_appearance_is_none(box)) {
			box->flags &= ~IS_REPLACED;
		}
	} else if (dom_string_caseless_lwc_isequal(type,
				corestring_lwc_submit) ||
			dom_string_caseless_lwc_isequal(type,
				corestring_lwc_reset) ||
			dom_string_caseless_lwc_isequal(type,
				corestring_lwc_button)) {
		struct box *inline_container, *inline_box;

		if (box_button(n, content, box, 0) == false)
			goto no_memory;

		inline_container = box_create(NULL, 0, false, 0, 0, 0, 0,
				content->bctx);
		if (inline_container == NULL)
			goto no_memory;

		inline_container->type = BOX_INLINE_CONTAINER;

		inline_box = box_create(NULL, box->style, false, 0, 0,
				box->title, 0, content->bctx);
		if (inline_box == NULL)
			goto no_memory;

		inline_box->type = BOX_TEXT;

		if (box->gadget->value != NULL)
			inline_box->text = talloc_strdup(content->bctx,
					box->gadget->value);
		else if (box->gadget->type == GADGET_SUBMIT)
			inline_box->text = talloc_strdup(content->bctx,
					messages_get("Form_Submit"));
		else if (box->gadget->type == GADGET_RESET)
			inline_box->text = talloc_strdup(content->bctx,
					messages_get("Form_Reset"));
		else
			inline_box->text = talloc_strdup(content->bctx,
							 "Button");

		if (inline_box->text == NULL)
			goto no_memory;

		inline_box->length = strlen(inline_box->text);

		box_add_child(inline_container, inline_box);

		box_add_child(box, inline_container);

	} else if (dom_string_caseless_lwc_isequal(type,
						   corestring_lwc_range)) {
		/* A slider: no children, painted by html_redraw_range() at
		 * the size default.css gives it. An inline-block, as text
		 * fields are: a plain replaced INLINE never had its own
		 * background and border painted, so a page's
		 * `appearance:none` track (websdr.org's v2 skin) vanished. */
		if (box_is_blockified_flex_item(box) == false)
			box->type = BOX_INLINE_BLOCK;
	} else if (dom_string_caseless_lwc_isequal(type,
						   corestring_lwc_image)) {
		gadget->type = GADGET_IMAGE;

		if (box->style && ns_computed_display(box->style,
				box_is_root(n)) != CSS_DISPLAY_NONE &&
				nsoption_bool(foreground_images) == true) {
			dom_string *s;

			err = dom_element_get_attribute(n, corestring_dom_src, &s);
			if (err == DOM_NO_ERR && s != NULL) {
				error = nsurl_join(content->base_url,
						dom_string_data(s), &url);
				dom_string_unref(s);
				if (error != NSERROR_OK)
					goto no_memory;

				/* if url is equivalent to the parent's url,
				 * we've got infinite inclusion. stop it here
				 */
				if (nsurl_compare(url, content->base_url,
						NSURL_COMPLETE) == false) {
					if (!html_fetch_object(content,
							       url,
							       box,
							       image_types,
							       HTML_OBJECT_CONTENT)) {
						nsurl_unref(url);
						goto no_memory;
					}
				}
				nsurl_unref(url);
			}
		}
	} else {
		/* unhandled type the default is "text" */
		if (box_input_text(content, box, n) == false)
			goto no_memory;
	}

	dom_string_unref(type);

	*convert_children = false;

	return true;

no_memory:
	dom_string_unref(type);

	return false;
}


/**
 * Metadata elements: <style>, <script>, <title>.
 *
 * These never render, anywhere. default.css says as much
 * (`noembed, script, style, title { display: none; }`), but that rule is only
 * as good as the cascade: it is UA origin, so any author rule outranks it, and
 * on www.redhat.com it does not reach the copies inside a component's shadow
 * tree at all -- which put the CSS source text of every `<rh-cta>` on the page
 * as body copy. Since there is no styling that could legitimately make these
 * render, do not leave it to selection.
 */
static bool
box_metadata(dom_node *n,
	     html_content *content,
	     struct box *box,
	     bool *convert_children)
{
	(void) n;
	(void) content;

	box->type = BOX_NONE;
	*convert_children = false;

	return true;
}


/**
 * Template element.
 *
 * <template> contents are inert: they are a declarative fragment a script
 * stamps out later, and the spec keeps them in a separate content document
 * that is never part of the rendered tree. libdom has no template support, so
 * the children land in the ordinary document instead and we must refuse to box
 * them here -- a UA `template { display: none; }` rule is not enough, because
 * any author sheet can outrank it (this is not a style, it is a parser fact).
 *
 * Left unhandled, every web-components page dumps its component markup into
 * the viewport: www.redhat.com rendered the `<style>` text of each `<rh-cta>`
 * template as page copy and stretched the layout to 13393px wide.
 */
static bool
box_template(dom_node *n,
	     html_content *content,
	     struct box *box,
	     bool *convert_children)
{
	(void) n;
	(void) content;

	box->type = BOX_NONE;
	*convert_children = false;

	return true;
}


/**
 * <progress> and <meter>.
 *
 * Both are replaced elements whose children are fallback content for browsers
 * that do not know the tag -- so they must not be laid out here, or the page
 * shows the bar AND the "50%" text that was only ever a substitute for it.
 * The bar itself is painted from the flag in redraw.c, off the same
 * attributes the DOM accessors read.
 */
static bool
box_progress(dom_node *n,
	     html_content *content,
	     struct box *box,
	     bool *convert_children)
{
	(void) n;
	(void) content;

	box->flags |= IS_REPLACED | PROGRESS_BAR;
	*convert_children = false;

	return true;
}

static bool
box_meter(dom_node *n,
	  html_content *content,
	  struct box *box,
	  bool *convert_children)
{
	(void) n;
	(void) content;

	box->flags |= IS_REPLACED | METER_BAR;
	*convert_children = false;

	return true;
}


/**
 * <legend>.
 *
 * A fieldset's first legend is not laid out inside it: it straddles the
 * fieldset's block-start border, and the border is drawn with a gap behind
 * it (HTML rendering, "The fieldset and legend elements"). All that is done
 * here is to say WHICH legend that is -- the geometry belongs to layout and
 * redraw, which is where the fieldset's border edge is known.
 *
 * The rule is the same one form.c's form_is_first_legend() applies for
 * `<fieldset disabled>`: only a direct child of a fieldset counts, and only
 * the first of them. A second legend, or one nested inside something else,
 * is an ordinary block.
 */
static bool
box_legend(dom_node *n,
	   html_content *content,
	   struct box *box,
	   bool *convert_children)
{
	dom_node *parent = NULL;
	dom_node *sib = NULL;
	dom_string *name = NULL;
	dom_node_type type;
	bool first = true;

	(void) content;
	(void) convert_children;

	if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR ||
			parent == NULL) {
		return true;
	}

	if (dom_node_get_node_type(parent, &type) != DOM_NO_ERR ||
			type != DOM_ELEMENT_NODE ||
			dom_node_get_node_name(parent, &name) != DOM_NO_ERR ||
			name == NULL) {
		dom_node_unref(parent);
		return true;
	}

	if (dom_string_caseless_lwc_isequal(name,
			corestring_lwc_fieldset) == false) {
		dom_string_unref(name);
		dom_node_unref(parent);
		return true;
	}

	dom_string_unref(name);
	dom_node_unref(parent);

	/* Any earlier legend sibling means this one is not the rendered one. */
	if (dom_node_get_previous_sibling(n, &sib) != DOM_NO_ERR) {
		return true;
	}

	while (sib != NULL) {
		dom_node *prev = NULL;

		name = NULL;
		if (dom_node_get_node_type(sib, &type) == DOM_NO_ERR &&
				type == DOM_ELEMENT_NODE &&
				dom_node_get_node_name(sib, &name) ==
					DOM_NO_ERR && name != NULL) {
			if (dom_string_caseless_lwc_isequal(name,
					corestring_lwc_legend)) {
				first = false;
			}
			dom_string_unref(name);
		}

		if (first == false) {
			dom_node_unref(sib);
			break;
		}

		if (dom_node_get_previous_sibling(sib, &prev) != DOM_NO_ERR) {
			prev = NULL;
		}
		dom_node_unref(sib);
		sib = prev;
	}

	if (first) {
		box->flags |= IS_LEGEND;
	}

	return true;
}


/**
 * Noscript element
 */
static bool
box_noscript(dom_node *n,
	     html_content *content,
	     struct box *box,
	     bool *convert_children)
{
	/* With scripting enabled the element is not rendered AT ALL -- not
	 * merely emptied. HTML's "elements that are not rendered" is a
	 * rendering rule rather than a CSS declaration, so an author sheet
	 * cannot bring it back and getComputedStyle still reports whatever the
	 * author asked for. Chrome answers `display: grid` for the rule below
	 * and lays the element out at height 0.
	 *
	 * Skipping only the children left a childless box that still took its
	 * author styling, and web.telegram.org styles its please-enable-JS
	 * panel as a full viewport:
	 *
	 *     noscript { display: grid; width: 100%; height: 100% }
	 *
	 * -- so the whole application was laid out one screenful BELOW the
	 * fold, behind an empty green rectangle. The app had loaded, run, and
	 * built its auth screen at y=637 of a 637px viewport.
	 */
	if (content->enable_scripting) {
		*convert_children = false;
		box->type = BOX_NONE;
	}

	return true;
}


/**
 * Generic embedded object [13.3].
 */
static bool
box_object(dom_node *n,
	   html_content *content,
	   struct box *box,
	   bool *convert_children)
{
	struct object_params *params;
	struct object_param *param;
	dom_string *codebase, *classid, *data;
	dom_node *c;
	dom_exception err;

	if (box->style && ns_computed_display(box->style,
			box_is_root(n)) == CSS_DISPLAY_NONE)
		return true;

	if (box_get_attribute(n, "usemap", content->bctx, &box->usemap) ==
			false)
		return false;
	if (box->usemap && box->usemap[0] == '#')
		box->usemap++;

	params = talloc(content->bctx, struct object_params);
	if (params == NULL)
		return false;

	talloc_set_destructor(params, box_object_talloc_destructor);

	params->data = NULL;
	params->type = NULL;
	params->codetype = NULL;
	params->codebase = NULL;
	params->classid = NULL;
	params->params = NULL;

	/* codebase, classid, and data are URLs
	 * (codebase is the base for the other two) */
	err = dom_element_get_attribute(n, corestring_dom_codebase, &codebase);
	if (err == DOM_NO_ERR && codebase != NULL) {
		if (box_extract_link(content, codebase,	content->base_url,
				&params->codebase) == false) {
			dom_string_unref(codebase);
			return false;
		}
		dom_string_unref(codebase);
	}
	if (params->codebase == NULL)
		params->codebase = nsurl_ref(content->base_url);

	err = dom_element_get_attribute(n, corestring_dom_classid, &classid);
	if (err == DOM_NO_ERR && classid != NULL) {
		if (box_extract_link(content, classid,
				params->codebase, &params->classid) == false) {
			dom_string_unref(classid);
			return false;
		}
		dom_string_unref(classid);
	}

	err = dom_element_get_attribute(n, corestring_dom_data, &data);
	if (err == DOM_NO_ERR && data != NULL) {
		if (box_extract_link(content, data,
				params->codebase, &params->data) == false) {
			dom_string_unref(data);
			return false;
		}
		dom_string_unref(data);
	}

	if (params->classid == NULL && params->data == NULL)
		/* nothing to embed; ignore */
		return true;

	/* Don't include ourself */
	if (params->classid != NULL && nsurl_compare(content->base_url,
			params->classid, NSURL_COMPLETE))
		return true;

	if (params->data != NULL && nsurl_compare(content->base_url,
			params->data, NSURL_COMPLETE))
		return true;

	/* codetype and type are MIME types */
	if (box_get_attribute(n, "codetype", params,
			&params->codetype) == false)
		return false;
	if (box_get_attribute(n, "type", params, &params->type) == false)
		return false;

	/* classid && !data => classid is used (consult codetype)
	 * (classid || !classid) && data => data is used (consult type)
	 * !classid && !data => invalid; ignored */

	if (params->classid != NULL && params->data == NULL &&
			params->codetype != NULL) {
		lwc_string *icodetype;
		lwc_error lerror;

		lerror = lwc_intern_string(params->codetype,
				strlen(params->codetype), &icodetype);
		if (lerror != lwc_error_ok)
			return false;

		if (content_factory_type_from_mime_type(icodetype) ==
				CONTENT_NONE) {
			/* can't handle this MIME type */
			lwc_string_unref(icodetype);
			return true;
		}

		lwc_string_unref(icodetype);
	}

	if (params->data != NULL && params->type != NULL) {
		lwc_string *itype;
		lwc_error lerror;

		lerror = lwc_intern_string(params->type, strlen(params->type),
				&itype);
		if (lerror != lwc_error_ok)
			return false;

		if (content_factory_type_from_mime_type(itype) ==
				CONTENT_NONE) {
			/* can't handle this MIME type */
			lwc_string_unref(itype);
			return true;
		}

		lwc_string_unref(itype);
	}

	/* add parameters to linked list */
	err = dom_node_get_first_child(n, &c);
	if (err != DOM_NO_ERR)
		return false;

	while (c != NULL) {
		dom_node *next;
		dom_node_type type;

		err = dom_node_get_node_type(c, &type);
		if (err != DOM_NO_ERR) {
			dom_node_unref(c);
			return false;
		}

		if (type == DOM_ELEMENT_NODE) {
			dom_string *name;

			err = dom_node_get_node_name(c, &name);
			if (err != DOM_NO_ERR) {
				dom_node_unref(c);
				return false;
			}

			if (!dom_string_caseless_lwc_isequal(name,
					corestring_lwc_param)) {
				/* The first non-param child is the start of
				 * the alt html. Therefore, we should break
				 * out of this loop. */
				dom_string_unref(name);
				dom_node_unref(c);
				break;
			}
			dom_string_unref(name);

			param = talloc(params, struct object_param);
			if (param == NULL) {
				dom_node_unref(c);
				return false;
			}
			param->name = NULL;
			param->value = NULL;
			param->type = NULL;
			param->valuetype = NULL;
			param->next = NULL;

			if (box_get_attribute(c, "name", param,
					&param->name) == false) {
				dom_node_unref(c);
				return false;
			}

			if (box_get_attribute(c, "value", param,
					&param->value) == false) {
				dom_node_unref(c);
				return false;
			}

			if (box_get_attribute(c, "type", param,
					&param->type) == false) {
				dom_node_unref(c);
				return false;
			}

			if (box_get_attribute(c, "valuetype", param,
					&param->valuetype) == false) {
				dom_node_unref(c);
				return false;
			}

			if (param->valuetype == NULL) {
				param->valuetype = talloc_strdup(param, "data");
				if (param->valuetype == NULL) {
					dom_node_unref(c);
					return false;
				}
			}

			param->next = params->params;
			params->params = param;
		}

		err = dom_node_get_next_sibling(c, &next);
		if (err != DOM_NO_ERR) {
			dom_node_unref(c);
			return false;
		}

		dom_node_unref(c);
		c = next;
	}

	box->object_params = params;

	/* start fetch (MIME type is ok or not specified) */
	box->flags |= IS_REPLACED;
	if (!html_fetch_object(content,
			       params->data ? params->data : params->classid,
			       box,
			       CONTENT_ANY, HTML_OBJECT_CONTENT))
		return false;

	*convert_children = false;
	return true;
}


/**
 * Preformatted text [9.3.4].
 */
static bool
box_pre(dom_node *n,
	html_content *content,
	struct box *box,
	bool *convert_children)
{
	box->flags |= PRE_STRIP;
	return true;
}


/**
 * Option selector [17.6].
 */
static bool
box_select(dom_node *n,
	   html_content *content,
	   struct box *box,
	   bool *convert_children)
{
	struct box *inline_container;
	struct box *inline_box;
	struct form_control *gadget;
	dom_node *c, *c2;
	dom_node *next, *next2;
	dom_exception err;

	gadget = html_forms_get_control_for_node(content, n);
	if (gadget == NULL)
		return false;

	gadget->html = content;

	/* A re-box gets the gadget built by the previous conversion, options
	 * and all; appending the markup's options again on top of them is how
	 * a two-entry menu turned into a hundred-entry one. Start from empty
	 * and let the walk below rebuild the list from the DOM, which is also
	 * what picks up options a script has added or removed since. */
	form_select_clear_options(gadget);

	err = dom_node_get_first_child(n, &c);
	if (err != DOM_NO_ERR) {
		form_free_control(gadget);
		return false;
	}

	while (c != NULL) {
		dom_string *name;

		err = dom_node_get_node_name(c, &name);
		if (err != DOM_NO_ERR) {
			dom_node_unref(c);
			form_free_control(gadget);
			return false;
		}

		if (dom_string_caseless_lwc_isequal(name,
				corestring_lwc_option)) {
			dom_string_unref(name);

			if (box_select_add_option(gadget, c) == false) {
				dom_node_unref(c);
				form_free_control(gadget);
				return false;
			}
		} else if (dom_string_caseless_lwc_isequal(name,
				corestring_lwc_optgroup)) {
			dom_string_unref(name);

			err = dom_node_get_first_child(c, &c2);
			if (err != DOM_NO_ERR) {
				dom_node_unref(c);
				form_free_control(gadget);
				return false;
			}

			while (c2 != NULL) {
				dom_string *c2_name;

				err = dom_node_get_node_name(c2, &c2_name);
				if (err != DOM_NO_ERR) {
					dom_node_unref(c2);
					dom_node_unref(c);
					form_free_control(gadget);
					return false;
				}

				if (dom_string_caseless_lwc_isequal(c2_name,
						corestring_lwc_option)) {
					dom_string_unref(c2_name);

					if (box_select_add_option(gadget,
							c2) == false) {
						dom_node_unref(c2);
						dom_node_unref(c);
						form_free_control(gadget);
						return false;
					}
				} else {
					dom_string_unref(c2_name);
				}

				err = dom_node_get_next_sibling(c2, &next2);
				if (err != DOM_NO_ERR) {
					dom_node_unref(c2);
					dom_node_unref(c);
					form_free_control(gadget);
					return false;
				}

				dom_node_unref(c2);
				c2 = next2;
			}
		} else {
			dom_string_unref(name);
		}

		err = dom_node_get_next_sibling(c, &next);
		if (err != DOM_NO_ERR) {
			dom_node_unref(c);
			form_free_control(gadget);
			return false;
		}

		dom_node_unref(c);
		c = next;
	}

	if (gadget->data.select.num_items == 0) {
		/* no options: ignore entire select */
		form_free_control(gadget);
		return true;
	}

	/* A list box shows its options in place rather than behind a menu, so
	 * it is not a replaced element at all: every option is a line of its
	 * own inside the box, the UA stylesheet gives it `overflow-y: auto`
	 * and the ordinary block machinery scrolls it. The height comes from
	 * the size= hint (css/hints.c), so the box shows exactly the rows the
	 * markup asked for and the rest scroll.
	 *
	 * Nothing is auto-selected here: that rule belongs to the dropdown
	 * ("If display size is 1 and multiple is absent...", HTML 4.10.7), and
	 * a list box that nothing has picked in shows nothing highlighted --
	 * which is what a language picker looks like before you choose. */
	if (form_control_is_listbox(gadget)) {
		struct form_option *option;

		if (box_is_blockified_flex_item(box) == false)
			box->type = BOX_INLINE_BLOCK;
		box->gadget = gadget;
		gadget->box = box;

		for (option = gadget->data.select.items; option != NULL;
				option = option->next) {
			inline_container = box_create(NULL, 0, false, 0, 0, 0,
					0, content->bctx);
			if (inline_container == NULL)
				goto no_memory;
			inline_container->type = BOX_INLINE_CONTAINER;

			inline_box = box_create(NULL, box->style, false, 0, 0,
					box->title, 0, content->bctx);
			if (inline_box == NULL)
				goto no_memory;
			inline_box->type = BOX_TEXT;
			inline_box->text = talloc_strdup(content->bctx,
					option->text);
			if (inline_box->text == NULL)
				goto no_memory;
			inline_box->length = strlen(inline_box->text);

			box_add_child(inline_container, inline_box);
			box_add_child(box, inline_container);
		}

		*convert_children = false;
		return true;
	}

	if (box_is_blockified_flex_item(box) == false)
		box->type = BOX_INLINE_BLOCK;
	box->gadget = gadget;
	box->flags |= IS_REPLACED;
	gadget->box = box;

	inline_container = box_create(NULL, 0, false, 0, 0, 0, 0, content->bctx);
	if (inline_container == NULL)
		goto no_memory;
	inline_container->type = BOX_INLINE_CONTAINER;
	inline_box = box_create(NULL, box->style, false, 0, 0, box->title, 0,
			content->bctx);
	if (inline_box == NULL)
		goto no_memory;
	inline_box->type = BOX_TEXT;
	box_add_child(inline_container, inline_box);
	box_add_child(box, inline_container);

	if (gadget->data.select.multiple == false &&
			gadget->data.select.num_selected == 0) {
		/* Nothing marked: a single-choice select still displays --
		 * and submits -- its first option.  Only the selectedness
		 * moves; initial_selected stays with the markup, so a reset
		 * lands back here rather than treating this as the default. */
		gadget->data.select.current = gadget->data.select.items;
		gadget->data.select.current->selected = true;
		gadget->data.select.num_selected = 1;
		dom_html_option_element_set_selected(
				gadget->data.select.current->node, true);
	}

	if (gadget->data.select.num_selected == 0)
		inline_box->text = talloc_strdup(content->bctx,
				messages_get("Form_None"));
	else if (gadget->data.select.num_selected == 1)
		inline_box->text = talloc_strdup(content->bctx,
				gadget->data.select.current->text);
	else
		inline_box->text = talloc_strdup(content->bctx,
				messages_get("Form_Many"));
	if (inline_box->text == NULL)
		goto no_memory;

	inline_box->length = strlen(inline_box->text);

	*convert_children = false;
	return true;

no_memory:
	return false;
}


/**
 * Multi-line text field [17.7].
 */
static bool box_textarea(dom_node *n,
			html_content *content,
			struct box *box,
			bool *convert_children)
{
	/* Get the form_control for the DOM node */
	box->gadget = html_forms_get_control_for_node(content, n);
	if (box->gadget == NULL)
		return false;

	box->flags |= IS_REPLACED;
	box->gadget->html = content;
	box->gadget->box = box;

	if (!box_input_text(content, box, n))
		return false;

	*convert_children = false;
	return true;
}


/**
 * \}
 */


/* exported interface documented in html/box_special.h */
bool
convert_special_elements(dom_node *node,
			 html_content *content,
			 struct box *box,
			 bool *convert_children)
{
	dom_exception exc;
	dom_html_element_type tag_type;
	bool res;

	exc = dom_html_element_get_tag_type(node, &tag_type);
	if (exc != DOM_NO_ERR) {
		tag_type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
	}

	switch (tag_type) {
	case DOM_HTML_ELEMENT_TYPE_A:
		res =  box_a(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_BODY:
		res = box_body(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_BR:
		res = box_br(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_BUTTON:
		res = box_button(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_CANVAS:
		res = box_canvas(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_EMBED:
		res = box_embed(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_FRAMESET:
		res = box_frameset(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_IFRAME:
		res = box_iframe(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_IMG:
		res = box_image(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_INPUT:
		res = box_input(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_VIDEO:
	case DOM_HTML_ELEMENT_TYPE_AUDIO:
		/* <audio controls> is the same element to the box tree: a
		 * replaced box whose object is the media, painted by
		 * image/video.c as a control bar rather than a picture.
		 * Without `controls` default.css gives it no box, and playback
		 * is script's business (HTMLMediaElement.bnd). */
		res = box_video(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_NOSCRIPT:
		res = box_noscript(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_PROGRESS:
		res = box_progress(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_METER:
		res = box_meter(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_LEGEND:
		res = box_legend(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_STYLE:
	case DOM_HTML_ELEMENT_TYPE_SCRIPT:
	case DOM_HTML_ELEMENT_TYPE_TITLE:
		res = box_metadata(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_OBJECT:
		res = box_object(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_PRE:
		res = box_pre(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_SELECT:
		res = box_select(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_TEXTAREA:
		res = box_textarea(node, content, box, convert_children);
		break;

	default:
		/* Unknown element: handle the ColibriOS <kosicon> extension,
		 * otherwise nothing special. */
		res = true;
		{
			dom_string *nname = NULL;
			if (dom_node_get_node_name(node, &nname) == DOM_NO_ERR &&
			    nname != NULL) {
				/* HTML uppercases its element names in the DOM;
				 * foreign (SVG) elements keep their case. */
				if (strcmp(dom_string_data(nname),
						"TEMPLATE") == 0)
					res = box_template(node, content, box,
							   convert_children);
				else if (strcmp(dom_string_data(nname),
						"KOSICON") == 0)
					res = box_kosicon(node, content, box,
							  convert_children);
				else if (strcasecmp(dom_string_data(nname),
						"svg") == 0)
					res = nsk_box_svg(node, content, box,
							  convert_children);
				dom_string_unref(nname);
			}
		}
	}

	return res;
}
