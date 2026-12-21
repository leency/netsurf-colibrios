/*
 * Copyright 2004 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2003 Phil Mellor <monkeyson@users.sourceforge.net>
 * Copyright 2004 John Tytgat <joty@netsurf-browser.org>
 * Copyright 2005-9 John-Mark Bell <jmb@netsurf-browser.org>
 * Copyright 2009 Paul Blokus <paul_pl@users.sourceforge.net>
 * Copyright 2010 Michael Drake <tlsa@netsurf-browser.org>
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
 * Form handling functions (implementation).
 */

#include <assert.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dom/dom.h>

#include "utils/corestrings.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "utils/talloc.h"
#include "utils/url.h"
#include "utils/utf8.h"
#include "utils/ascii.h"
#include "netsurf/browser_window.h"
#include "netsurf/inttypes.h"
#include "netsurf/mouse.h"
#include "netsurf/plotters.h"
#include "netsurf/misc.h"
#include "content/fetch.h"
#include "content/hlcache.h"
#include "css/utils.h"
#include "css/select.h"
#include "desktop/knockout.h"
#include "desktop/scrollbar.h"
#include "desktop/textarea.h"

#include "javascript/js.h"

#include "html/html.h"
#include "html/private.h"
#include "html/dom_event.h"
#include "html/style_features.h"
#include "html/layout.h"
#include "html/box.h"
#include "html/box_construct.h"
#include "html/box_inspect.h"
#include "html/font.h"
#include "html/form_internal.h"
#include "kolibrios/kolibri_debug.h"

#define MAX_SELECT_HEIGHT 210
#define SELECT_LINE_SPACING 0.2
#define SELECT_BORDER_WIDTH 1
#define SELECT_SELECTED_COLOUR 0xDB9370

struct form_select_menu {
	int line_height;
	int width, height;
	struct scrollbar *scrollbar;
	int f_size;
	bool scroll_capture;
	select_menu_redraw_callback callback;
	void *client_data;
	struct content *c;
};

static plot_style_t plot_style_fill_selected = {
	.fill_type = PLOT_OP_TYPE_SOLID,
	.fill_colour = SELECT_SELECTED_COLOUR,
};

static plot_font_style_t plot_fstyle_entry = {
	.family = PLOT_FONT_FAMILY_SANS_SERIF,
	.weight = 400,
	.flags = FONTF_NONE,
	.background = 0xffffff,
	.foreground = 0x000000,
};


/**
 * Convert a string character by character, sending the characters the
 * charset cannot hold as decimal character references -- what every browser
 * submits for them (HTML, "encoding" a form entry list).
 *
 * The whole-string conversion cannot do this: GNU libiconv answers EILSEQ
 * for a character with no mapping even under //TRANSLIT, and utf8_to_enc()
 * reports that as NSERROR_NOMEM. about:welcome declared no charset, so its
 * form was Windows-1252, and a Cyrillic query failed the submission with
 * "NetSurf is running out of memory" (Enter: silently) -- while the same
 * query typed into the address bar went out fine.
 *
 * \param item  NUL-terminated UTF-8 string
 * \param len   its length in bytes
 * \param cset  destination charset, as passed to utf8_to_enc()
 * \return converted string (on heap, caller frees), or NULL
 */
static char *
form_encode_item_ncr(const char *item, size_t len, const char *cset)
{
	/* Worst case: every byte a character of its own, each going out as
	 * a reference no longer than "&#1114111;". */
	char *ret = malloc(len * 10 + 1);
	size_t off = 0, n = 0;

	if (ret == NULL)
		return NULL;

	while (off < len) {
		size_t next = utf8_next(item, len, off);
		char *enc = NULL;

		if (next <= off)
			next = off + 1;	/* malformed tail: never loop */

		if (utf8_to_enc(item + off, cset, next - off, &enc) ==
				NSERROR_OK && enc != NULL) {
			size_t el = strlen(enc);

			/* Only a stateful charset writes more than
			 * this per character; keep to the reference. */
			if (el <= 10) {
				memcpy(ret + n, enc, el);
				n += el;
				free(enc);
				off = next;
				continue;
			}
		}
		free(enc);
		{
			uint32_t cp = utf8_to_ucs4(item + off, next - off);

			if (cp == 0 || cp > 0x10FFFF)
				cp = 0xFFFD;	/* keeps the 10-byte bound */
			n += sprintf(ret + n, "&#%u;", (unsigned) cp);
		}
		off = next;
	}
	ret[n] = '\0';

	return ret;
}


/**
 * Convert a string from UTF-8 to the specified charset
 * As a final fallback, this will attempt to convert to ISO-8859-1.
 *
 * \todo Return charset used?
 *
 * \param item String to convert
 * \param len Length of string to convert
 * \param charset Destination charset
 * \param fallback Fallback charset (may be NULL),
 *                 used iff converting to charset fails
 * \return Pointer to converted string (on heap, caller frees), or NULL
 */
static char *
form_encode_item(const char *item,
		 uint32_t len,
		 const char *charset,
		 const char *fallback)
{
	nserror err;
	char *ret = NULL;
	char cset[256];

	if (!item || !charset)
		return NULL;

	snprintf(cset, sizeof cset, "%s//TRANSLIT", charset);

	err = utf8_to_enc(item, cset, 0, &ret);
	if (err == NSERROR_BAD_ENCODING) {
		/* charset not understood, try without transliteration */
		snprintf(cset, sizeof cset, "%s", charset);
		err = utf8_to_enc(item, cset, len, &ret);

		if (err == NSERROR_BAD_ENCODING) {
			/* nope, try fallback charset (if any) */
			if (fallback) {
				snprintf(cset, sizeof cset,
						"%s//TRANSLIT", fallback);
				err = utf8_to_enc(item, cset, 0, &ret);

				if (err == NSERROR_BAD_ENCODING) {
					/* and without transliteration */
					snprintf(cset, sizeof cset,
							"%s", fallback);
					err = utf8_to_enc(item, cset, 0, &ret);
				}
			}

			if (err == NSERROR_BAD_ENCODING) {
				/* that also failed, use 8859-1 (named in cset
				 * too: the per-character pass below uses it) */
				snprintf(cset, sizeof cset,
						"ISO-8859-1//TRANSLIT");
				err = utf8_to_enc(item, cset, 0, &ret);
				if (err == NSERROR_BAD_ENCODING) {
					/* and without transliteration */
					snprintf(cset, sizeof cset,
							"ISO-8859-1");
					err = utf8_to_enc(item, cset, 0, &ret);
				}
			}
		}
	}
	if (err == NSERROR_NOMEM && ret == NULL) {
		/* A character the charset lacks (see above), or a real
		 * allocation failure, which the per-character pass reports
		 * by failing the same way. */
		return form_encode_item_ncr(item, len != 0 ? len :
					    strlen(item), cset);
	}

	return ret;
}


/**
 * string allocation size for numeric values in multipart data
 */
#define FETCH_DATA_INT_VALUE_SIZE 20


/**
 * append split key name and integer value to a multipart data list
 *
 * \param name key name
 * \param ksfx key name suffix
 * \param value The value to encode
 * \param fetch_data_next_ptr The multipart data list to append to.
 */
static nserror
fetch_data_list_add_sname(const char *name,
			  const char *ksfx,
			  int value,
			  struct fetch_multipart_data ***fetch_data_next_ptr)
{
	struct fetch_multipart_data *fetch_data;
	int keysize;

	fetch_data = calloc(1, sizeof(*fetch_data));
	if (fetch_data == NULL) {
		NSLOG(netsurf, INFO, "failed allocation for fetch data");
		return NSERROR_NOMEM;
	}

	/* key name */
	keysize = snprintf(fetch_data->name, 0, "%s%s", name, ksfx);
	fetch_data->name = malloc(keysize + 1); /* allow for null */
	if (fetch_data->name == NULL) {
		free(fetch_data);
		NSLOG(netsurf, INFO,
		      "keyname allocation failure for %s%s", name, ksfx);
		return NSERROR_NOMEM;
	}
	snprintf(fetch_data->name, keysize + 1, "%s%s", name, ksfx);

	/* value */
	fetch_data->value = malloc(FETCH_DATA_INT_VALUE_SIZE);
	if (fetch_data->value == NULL) {
		free(fetch_data->name);
		free(fetch_data);
		NSLOG(netsurf, INFO, "value allocation failure");
		return NSERROR_NOMEM;
	}
	snprintf(fetch_data->value, FETCH_DATA_INT_VALUE_SIZE, "%d", value);

	/* link into list */
	**fetch_data_next_ptr = fetch_data;
	*fetch_data_next_ptr = &fetch_data->next;

	return NSERROR_OK;
}


/**
 * append DOM string name/value pair to a multipart data list
 *
 * \param name key name
 * \param value the value to associate with the key
 * \param rawfile the raw file value to associate with the key.
 * \param form_charset The form character set
 * \param docu_charset The document character set for fallback
 * \param fetch_data_next_ptr The multipart data list being constructed.
 * \return NSERROR_OK on success or appropriate error code.
 */
static nserror
fetch_data_list_add(dom_string *name,
		    dom_string *value,
		    const char *rawfile,
		    const char *form_charset,
		    const char *docu_charset,
		    struct fetch_multipart_data ***fetch_data_next_ptr)
{
	struct fetch_multipart_data *fetch_data;

	assert(name != NULL);

	fetch_data = calloc(1, sizeof(*fetch_data));
	if (fetch_data == NULL) {
		NSLOG(netsurf, INFO, "failed allocation for fetch data");
		return NSERROR_NOMEM;
	}

	fetch_data->name = form_encode_item(dom_string_data(name),
					    dom_string_byte_length(name),
					    form_charset,
					    docu_charset);
	if (fetch_data->name == NULL) {
		NSLOG(netsurf, INFO, "Could not encode name for fetch data");
		free(fetch_data);
		return NSERROR_NOMEM;
	}

	if (value == NULL) {
		fetch_data->value = strdup("");
	} else {
		fetch_data->value = form_encode_item(dom_string_data(value),
						     dom_string_byte_length(value),
						     form_charset,
						     docu_charset);
	}
	if (fetch_data->value == NULL) {
		NSLOG(netsurf, INFO, "Could not encode value for fetch data");
		free(fetch_data->name);
		free(fetch_data);
		return NSERROR_NOMEM;
	}

	/* deal with raw file name */
	if (rawfile != NULL) {
		fetch_data->file = true;
		fetch_data->rawfile = strdup(rawfile);
		if (fetch_data->rawfile == NULL) {
			NSLOG(netsurf, INFO,
			      "Could not encode rawfile value for fetch data");
			free(fetch_data->value);
			free(fetch_data->name);
			free(fetch_data);
			return NSERROR_NOMEM;
		}
	}

	/* link into list */
	**fetch_data_next_ptr = fetch_data;
	*fetch_data_next_ptr = &fetch_data->next;

	return NSERROR_OK;
}


/* The html_content a form belongs to, or NULL: the route to its JS thread,
 * which is where a form-associated custom element's submission value lives. */
static html_content *form_html_content(struct form *form)
{
	dom_document *owner = NULL;
	html_content *htmlc = NULL;

	if (form == NULL || form->node == NULL) {
		return NULL;
	}
	if (dom_node_get_owner_document((dom_node *) form->node,
					&owner) != DOM_NO_ERR ||
	    owner == NULL) {
		return NULL;
	}
	if (dom_node_get_user_data((dom_node *) owner,
			corestring_dom___ns_key_html_content_data,
			&htmlc) != DOM_NO_ERR) {
		htmlc = NULL;
	}
	dom_node_unref((dom_node *) owner);

	return htmlc;
}

/**
 * append the form-associated custom elements' entries to the submission.
 *
 * Their values were set through ElementInternals.setFormValue() and are held
 * by the JS registry: libdom's `form.elements` is the listed elements only,
 * so the walk above cannot see them however associated they are. They land
 * after the built-in controls rather than in tree order -- see
 * ceFormValuesFor() in generics.js.
 *
 * \param form The form being submitted.
 * \param form_charset The form character set
 * \param doc_charset The document character set for fallback
 * \param fetch_data_next_ptr The multipart data list being constructed.
 * \return NSERROR_OK on success or appropriate error code.
 */
static nserror
form_dom_to_data_custom(struct form *form,
			const char *form_charset,
			const char *doc_charset,
			struct fetch_multipart_data ***fetch_data_next_ptr)
{
	html_content *htmlc = form_html_content(form);
	char **values = NULL;
	size_t pairs, i;
	nserror res = NSERROR_OK;

	if (htmlc == NULL || htmlc->jsthread == NULL) {
		return NSERROR_OK;
	}

	pairs = js_form_custom_values(htmlc->jsthread,
				      (dom_node *) form->node, &values);
	if (pairs == 0) {
		return NSERROR_OK;
	}

	for (i = 0; i < pairs; i++) {
		dom_string *name = NULL, *value = NULL;

		if (res == NSERROR_OK &&
		    dom_string_create((const uint8_t *) values[i * 2],
				      strlen(values[i * 2]),
				      &name) == DOM_NO_ERR &&
		    dom_string_create((const uint8_t *) values[i * 2 + 1],
				      strlen(values[i * 2 + 1]),
				      &value) == DOM_NO_ERR) {
			res = fetch_data_list_add(name, value, NULL,
						  form_charset, doc_charset,
						  fetch_data_next_ptr);
		}
		if (name != NULL) {
			dom_string_unref(name);
		}
		if (value != NULL) {
			dom_string_unref(value);
		}
		free(values[i * 2]);
		free(values[i * 2 + 1]);
	}
	free(values);

	return res;
}

/**
 * process form HTMLTextAreaElement into multipart data.
 *
 * \param text_area_element The form select DOM element to convert.
 * \param form_charset The form character set
 * \param doc_charset The document character set for fallback
 * \param fetch_data_next_ptr The multipart data list being constructed.
 * \return NSERROR_OK on success or appropriate error code.
 */
static nserror
form_dom_to_data_textarea(dom_html_text_area_element *text_area_element,
			  const char *form_charset,
			  const char *doc_charset,
			  struct fetch_multipart_data ***fetch_data_next_ptr)
{
	dom_exception exp; /* the result from DOM operations */
	bool element_disabled;
	dom_string *inputname;
	dom_string *inputvalue;
	nserror res;

	/* check if element is disabled */
	exp = dom_html_text_area_element_get_disabled(text_area_element,
						      &element_disabled);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO,
		      "Could not get text area disabled property. exp %d", exp);
		return NSERROR_DOM;
	}

	if (element_disabled) {
		/* allow enumeration to continue after disabled element */
		return NSERROR_OK;
	}

	/* obtain name property */
	exp = dom_html_text_area_element_get_name(text_area_element,
						  &inputname);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO,
		      "Could not get text area name property. exp %d", exp);
		return NSERROR_DOM;
	}

	if (inputname == NULL) {
		/* allow enumeration to continue after element with no name */
		return NSERROR_OK;
	}

	/* obtain text area value */
	exp = dom_html_text_area_element_get_value(text_area_element,
						   &inputvalue);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO,
		      "Could not get text area content. exp %d", exp);
		dom_string_unref(inputname);
		return NSERROR_DOM;
	}

	/* add key/value pair to fetch data list */
	res = fetch_data_list_add(inputname,
				  inputvalue,
				  NULL,
				  form_charset,
				  doc_charset,
				  fetch_data_next_ptr);

	dom_string_unref(inputvalue);
	dom_string_unref(inputname);

	return res;
}


static nserror
form_dom_to_data_select_option(dom_html_option_element *option_element,
			      dom_string *keyname,
			      const char *form_charset,
			      const char *docu_charset,
			      struct fetch_multipart_data ***fetch_data_next_ptr)
{
	nserror res;
	dom_exception exp; /* the result from DOM operations */
	dom_string *value;
	bool selected;

	exp = dom_html_option_element_get_selected(option_element, &selected);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO, "Could not get option selected property");
		return NSERROR_DOM;
	}

	if (!selected) {
		/* unselected options do not add fetch data entries */
		return NSERROR_OK;
	}

	exp = dom_html_option_element_get_value(option_element, &value);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO, "Could not get option value");
		return NSERROR_DOM;
	}

	/* add key/value pair to fetch data list */
	res = fetch_data_list_add(keyname,
				  value,
				  NULL,
				  form_charset,
				  docu_charset,
				  fetch_data_next_ptr);

	dom_string_unref(value);

	return res;
}


/**
 * process form HTMLSelectElement into multipart data.
 *
 * \param select_element The form select DOM element to convert.
 * \param form_charset The form character set
 * \param doc_charset The document character set for fallback
 * \param fetch_data_next_ptr The multipart data list being constructed.
 * \return NSERROR_OK on success or appropriate error code.
 */
static nserror
form_dom_to_data_select(dom_html_select_element *select_element,
			const char *form_charset,
			const char *doc_charset,
			struct fetch_multipart_data ***fetch_data_next_ptr)
{
	nserror res = NSERROR_OK;
	dom_exception exp; /* the result from DOM operations */
	bool element_disabled;
	dom_string *inputname;
	dom_html_options_collection *options = NULL;
	uint32_t options_count;
	uint32_t option_index;
	dom_node *option_element = NULL;

	/* check if element is disabled */
	exp = dom_html_select_element_get_disabled(select_element,
						   &element_disabled);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO,
		      "Could not get select disabled property. exp %d", exp);
		return NSERROR_DOM;
	}

	if (element_disabled) {
		/* allow enumeration to continue after disabled element */
		return NSERROR_OK;
	}

	/* obtain name property */
	exp = dom_html_select_element_get_name(select_element, &inputname);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO,
		      "Could not get select name property. exp %d", exp);
		return NSERROR_DOM;
	}

	if (inputname == NULL) {
		/* allow enumeration to continue after element with no name */
		return NSERROR_OK;
	}

	/* get options collection */
	exp = dom_html_select_element_get_options(select_element, &options);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO,
		      "Could not get select options collection");
		dom_string_unref(inputname);
		return NSERROR_DOM;
	}

	/* get options collection length */
	exp = dom_html_options_collection_get_length(options, &options_count);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO,
		      "Could not get select options collection length");
		dom_html_options_collection_unref(options);
		dom_string_unref(inputname);
		return NSERROR_DOM;
	}

	/* iterate over options collection */
	for (option_index = 0; option_index < options_count; ++option_index) {
		exp = dom_html_options_collection_item(options,
						       option_index,
						       &option_element);
		if (exp != DOM_NO_ERR) {
			NSLOG(netsurf, INFO,
			      "Could not get options item %"PRId32, option_index);
			res = NSERROR_DOM;
		} else {
			res = form_dom_to_data_select_option(
				(dom_html_option_element *)option_element,
				inputname,
				form_charset,
				doc_charset,
				fetch_data_next_ptr);

			dom_node_unref(option_element);
		}

		if (res != NSERROR_OK) {
			break;
		}
	}

	dom_html_options_collection_unref(options);
	dom_string_unref(inputname);

	return res;
}


static nserror
form_dom_to_data_input_submit(dom_html_input_element *input_element,
			      dom_string *inputname,
			      const char *charset,
			      const char *document_charset,
			      dom_html_element **submit_button,
			      struct fetch_multipart_data ***fetch_data_next_ptr)
{
	dom_exception exp; /* the result from DOM operations */
	dom_string *inputvalue;
	nserror res;

	if (*submit_button == NULL) {
		/* caller specified no button so use this one */
		*submit_button = (dom_html_element *)input_element;
	} else if (*submit_button != (dom_html_element *)input_element) {
		return NSERROR_OK;
	}

	/* matched button used to submit form */
	exp = dom_html_input_element_get_value(input_element, &inputvalue);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO, "Could not get submit button value");
		return NSERROR_DOM;
	}

	/* add key/value pair to fetch data list */
	res = fetch_data_list_add(inputname,
				  inputvalue,
				  NULL,
				  charset,
				  document_charset,
				  fetch_data_next_ptr);

	dom_string_unref(inputvalue);

	return res;
}


static nserror
form_dom_to_data_input_image(dom_html_input_element *input_element,
			     dom_string *inputname,
			     const char *charset,
			     const char *document_charset,
			     dom_html_element **submit_button,
			     struct fetch_multipart_data ***fetch_data_next_ptr)
{
	nserror res;
	dom_exception exp; /* the result from DOM operations */
	struct image_input_coords *coords;
	char *basename;

	/* Only use an image input if it was the thing which activated us */
	if (*submit_button != (dom_html_element *)input_element) {
		return NSERROR_OK;
	}

	exp = dom_node_get_user_data((dom_node *)input_element,
				     corestring_dom___ns_key_image_coords_node_data,
				     &coords);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO, "Could not get image XY data");
		return NSERROR_DOM;
	}

	if (coords == NULL) {
		NSLOG(netsurf, INFO, "No XY data on the image input");
		return NSERROR_DOM;
	}

	/* encode input name once */
	basename = form_encode_item(dom_string_data(inputname),
				    dom_string_byte_length(inputname),
				    charset,
				    document_charset);
	if (basename == NULL) {
		NSLOG(netsurf, INFO, "Could not encode basename");
		return NSERROR_NOMEM;
	}

	res = fetch_data_list_add_sname(basename, ".x",
					coords->x,
					fetch_data_next_ptr);

	if (res == NSERROR_OK) {
		res = fetch_data_list_add_sname(basename, ".y",
						coords->y,
						fetch_data_next_ptr);
	}

	free(basename);

	return res;
}


static nserror
form_dom_to_data_input_checkbox(dom_html_input_element *input_element,
				dom_string *inputname,
				const char *charset,
				const char *document_charset,
				struct fetch_multipart_data ***fetch_data_next_ptr)
{
	nserror res;
	dom_exception exp; /* the result from DOM operations */
	bool checked;
	dom_string *inputvalue;

	exp = dom_html_input_element_get_checked(input_element, &checked);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO,
		      "Could not get input element checked");
		return NSERROR_DOM;
	}

	if (!checked) {
		/* unchecked items do not generate a data entry */
		return NSERROR_OK;
	}

	exp = dom_html_input_element_get_value(input_element, &inputvalue);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO,
		      "Could not get input element value");
		return NSERROR_DOM;
	}

	/* ensure a default value */
	if (inputvalue == NULL) {
		inputvalue = dom_string_ref(corestring_dom_on);
	}

	/* add key/value pair to fetch data list */
	res = fetch_data_list_add(inputname,
				  inputvalue,
				  NULL,
				  charset,
				  document_charset,
				  fetch_data_next_ptr);

	dom_string_unref(inputvalue);

	return res;
}


static nserror
form_dom_to_data_input_file(dom_html_input_element *input_element,
			    dom_string *inputname,
			    const char *charset,
			    const char *document_charset,
			    struct fetch_multipart_data ***fetch_data_next_ptr)
{
	nserror res;
	dom_exception exp; /* the result from DOM operations */
	dom_string *inputvalue;
	const char *rawfile = NULL;

	exp = dom_html_input_element_get_value(input_element, &inputvalue);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO, "Could not get file value");
		return NSERROR_DOM;
	}

	exp = dom_node_get_user_data((dom_node *)input_element,
				     corestring_dom___ns_key_file_name_node_data,
				     &rawfile);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO, "Could not get file rawname");
		return NSERROR_DOM;
	}

	if (rawfile == NULL) {
		rawfile = "";
	}

	/* add key/value pair to fetch data list */
	res = fetch_data_list_add(inputname,
				  inputvalue,
				  rawfile,
				  charset,
				  document_charset,
				  fetch_data_next_ptr);

	dom_string_unref(inputvalue);

	return res;
}


static nserror
form_dom_to_data_input_text(dom_html_input_element *input_element,
			    dom_string *inputname,
			    const char *charset,
			    const char *document_charset,
			    struct fetch_multipart_data ***fetch_data_next_ptr)
{
	nserror res;
	dom_exception exp; /* the result from DOM operations */
	dom_string *inputvalue;

	exp = dom_html_input_element_get_value(input_element, &inputvalue);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO, "Could not get input value");
		return NSERROR_DOM;
	}

	/* add key/value pair to fetch data list */
	res = fetch_data_list_add(inputname,
				  inputvalue,
				  NULL,
				  charset,
				  document_charset,
				  fetch_data_next_ptr);

	dom_string_unref(inputvalue);

	return res;
}


/**
 * process form input element into multipart data.
 *
 * \param input_element The form input DOM element to convert.
 * \param charset The form character set
 * \param document_charset The document character set for fallback
 * \param submit_button The DOM element of the button submitting the form
 * \param had_submit A boolean value indicating if the submit button
 *                   has already been processed in the form element enumeration.
 * \param fetch_data_next_ptr The multipart data list being constructed.
 * \return NSERROR_OK on success or appropriate error code.
 */
static nserror
form_dom_to_data_input(dom_html_input_element *input_element,
		       const char *charset,
		       const char *document_charset,
		       dom_html_element **submit_button,
		       struct fetch_multipart_data ***fetch_data_next_ptr)
{
	dom_exception exp; /* the result from DOM operations */
	bool element_disabled;
	dom_string *inputname;
	dom_string *inputtype;
	nserror res;

	/* check if element is disabled */
	exp = dom_html_input_element_get_disabled(input_element,
						  &element_disabled);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO,
		      "Could not get input disabled property. exp %d", exp);
		return NSERROR_DOM;
	}

	if (element_disabled) {
		/* disabled element requires no more processing */
		return NSERROR_OK;
	}

	/* obtain name property */
	exp = dom_html_input_element_get_name(input_element, &inputname);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO,
		      "Could not get input name property. exp %d", exp);
		return NSERROR_DOM;
	}

	if (inputname == NULL) {
		/* element with no name is not converted */
		return NSERROR_OK;
	}

	/* get input type */
	exp = dom_html_input_element_get_type(input_element, &inputtype);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO, "Could not get input element type");
		dom_string_unref(inputname);
		return NSERROR_DOM;
	}

	/* process according to input element type */
	if (dom_string_caseless_isequal(inputtype, corestring_dom_submit)) {

		res = form_dom_to_data_input_submit(input_element,
						    inputname,
						    charset,
						    document_charset,
						    submit_button,
						    fetch_data_next_ptr);

	} else if (dom_string_caseless_isequal(inputtype,
					       corestring_dom_image)) {

		res = form_dom_to_data_input_image(input_element,
						   inputname,
						   charset,
						   document_charset,
						   submit_button,
						   fetch_data_next_ptr);

	} else if (dom_string_caseless_isequal(inputtype,
					       corestring_dom_radio) ||
		   dom_string_caseless_isequal(inputtype,
					       corestring_dom_checkbox)) {

		res = form_dom_to_data_input_checkbox(input_element,
						      inputname,
						      charset,
						      document_charset,
						      fetch_data_next_ptr);

	} else if (dom_string_caseless_isequal(inputtype,
					       corestring_dom_file)) {

		res = form_dom_to_data_input_file(input_element,
						  inputname,
						  charset,
						  document_charset,
						  fetch_data_next_ptr);

	} else if (dom_string_caseless_isequal(inputtype,
					       corestring_dom_reset) ||
		   dom_string_caseless_isequal(inputtype,
					       corestring_dom_button)) {
		/* Skip these */
		NSLOG(netsurf, INFO, "Skipping RESET and BUTTON");
		res = NSERROR_OK;

	} else {
		/* Everything else is treated as text values */
		res = form_dom_to_data_input_text(input_element,
						  inputname,
						  charset,
						  document_charset,
						  fetch_data_next_ptr);

	}

	dom_string_unref(inputtype);
	dom_string_unref(inputname);

	return res;
}


/**
 * process form HTMLButtonElement into multipart data.
 *
 * https://html.spec.whatwg.org/multipage/form-elements.html#the-button-element
 *
 * \param button_element The form button DOM element to convert.
 * \param form_charset The form character set
 * \param doc_charset The document character set for fallback
 * \param submit_button The DOM element of the button submitting the form
 * \param fetch_data_next_ptr The multipart data list being constructed.
 * \return NSERROR_OK on success or appropriate error code.
 */
static nserror
form_dom_to_data_button(dom_html_button_element *button_element,
			const char *form_charset,
			const char *doc_charset,
			dom_html_element **submit_button,
			struct fetch_multipart_data ***fetch_data_next_ptr)
{
	dom_exception exp; /* the result from DOM operations */
	bool element_disabled;
	dom_string *inputname;
	dom_string *inputvalue;
	dom_string *inputtype;
	nserror res = NSERROR_OK;

	/* check if element is disabled */
	exp = dom_html_button_element_get_disabled(button_element,
						   &element_disabled);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO,
		      "Unable to get disabled property. exp %d", exp);
		return NSERROR_DOM;
	}

	if (element_disabled) {
		/* allow enumeration to continue after disabled element */
		return NSERROR_OK;
	}

	/* get the type attribute */
	exp = dom_html_button_element_get_type(button_element, &inputtype);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO, "Could not get button element type");
		return NSERROR_DOM;
	}

	/* If the type attribute is "reset" or "button" the element is
	 *  barred from constraint validation. Specification says
	 *  default and invalid values result in submit which will
	 *  be considered.
	 */
	if (dom_string_caseless_isequal(inputtype, corestring_dom_reset)) {
		/* multipart data entry not required for reset type */
		dom_string_unref(inputtype);
		return NSERROR_OK;
	}
	if (dom_string_caseless_isequal(inputtype, corestring_dom_button)) {
		/* multipart data entry not required for button type */
		dom_string_unref(inputtype);
		return NSERROR_OK;
	}
	dom_string_unref(inputtype);

	/* only submision button generates an element */
	if (*submit_button == NULL) {
		/* no submission button selected yet so use this one */
		*submit_button = (dom_html_element *)button_element;
	}
	if (*submit_button != (dom_html_element *)button_element) {
		return NSERROR_OK;
	}

	/* obtain name property */
	exp = dom_html_button_element_get_name(button_element, &inputname);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO,
		      "Could not get button name property. exp %d", exp);
		return NSERROR_DOM;
	}

	if (inputname == NULL) {
		/* allow enumeration to continue after element with no name */
		return NSERROR_OK;
	}

	/* get button value and add to fetch data list */
	exp = dom_html_button_element_get_value(button_element, &inputvalue);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO, "Could not get submit button value");
		res = NSERROR_DOM;
	} else {
		res = fetch_data_list_add(inputname,
					  inputvalue,
					  NULL,
					  form_charset,
					  doc_charset,
					  fetch_data_next_ptr);

		dom_string_unref(inputvalue);
	}

	dom_string_unref(inputname);

	return res;
}


/**
 * Find an acceptable character set encoding with which to submit the form
 *
 * \param form  The form
 * \return Pointer to charset name (on heap, caller should free) or NULL
 */
static char *form_acceptable_charset(struct form *form)
{
	char *temp, *c;

	if (!form->accept_charsets) {
		/* no accept-charsets attribute for this form */
		if (form->document_charset) {
			/* document charset present, so use it */
			return strdup(form->document_charset);
		} else {
			/* no document charset, so default to 8859-1 */
			return strdup("ISO-8859-1");
		}
	}

	/* make temporary copy of accept-charsets attribute */
	temp = strdup(form->accept_charsets);
	if (!temp)
		return NULL;

	/* make it upper case */
	for (c = temp; *c; c++) {
		*c = ascii_to_upper(*c);
	}

	/* is UTF-8 specified? */
	c = strstr(temp, "UTF-8");
	if (c) {
		free(temp);
		return strdup("UTF-8");
	}

	/* dispense with temporary copy */
	free(temp);

	/* according to RFC2070, the accept-charsets attribute of the
	 * form element contains a space and/or comma separated list */
	c = form->accept_charsets;

	/** \todo an improvement would be to choose an encoding
	 * acceptable to the server which covers as much of the input
	 * values as possible. Additionally, we need to handle the
	 * case where none of the acceptable encodings cover all the
	 * textual input values.  For now, we just extract the first
	 * element of the charset list
	 */
	while (*c && !ascii_is_space(*c)) {
		if (*c == ',')
			break;
		c++;
	}

	return strndup(form->accept_charsets, c - form->accept_charsets);
}


/**
 * Construct multipart data list from 'successful' controls via the DOM.
 *
 * All text strings in the successful controls list will be in the charset most
 * appropriate for submission. Therefore, no utf8_to_* processing should be
 * performed upon them.
 *
 * \todo The chosen charset needs to be made available such that it can be
 * included in the submission request (e.g. in the fetch's Content-Type header)
 *
 * See HTML 4.01 section 17.13.2.
 *
 * \note care is taken to abort even if the error is recoverable as it
 *       is not desirable to submit incomplete form data.
 *
 * \param[in] form form to search for successful controls
 * \param[in] submit_button control used to submit the form, if any
 * \param[out] fetch_data_out updated to point to linked list of
 *                             fetch_multipart_data, NULL if no controls
 * \return NSERROR_OK on success or appropriate error code
 */
static nserror
form_dom_to_data(struct form *form,
		 struct form_control *submit_control,
		 struct fetch_multipart_data **fetch_data_out)
{
	nserror res = NSERROR_OK;
	char *charset; /* form characterset */
	dom_exception exp; /* the result from DOM operations */
	dom_html_collection *elements = NULL; /* the dom form elements */
	uint32_t element_count; /* the number of elements in the DOM form */
	uint32_t element_idx; /* the index of thr enumerated element */
	dom_node *element = NULL; /* the DOM form element */
	dom_string *nodename = NULL; /* the DOM node name of the element */
	struct fetch_multipart_data *fetch_data = NULL; /* fetch data list */
	struct fetch_multipart_data **fetch_data_next = &fetch_data;
	dom_html_element *submit_button;

	/* obtain the submit_button DOM node from the control */
	if (submit_control != NULL) {
		submit_button = submit_control->node;
	} else {
		submit_button = NULL;
	}

	/** \todo Replace this call with something DOMish */
	charset = form_acceptable_charset(form);
	if (charset == NULL) {
		NSLOG(netsurf, INFO, "failed to find charset");
		return NSERROR_NOMEM;
	}

	/* obtain the form elements and count */
	exp = dom_html_form_element_get_elements(form->node, &elements);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO, "Could not get form elements");
		free(charset);
		return NSERROR_DOM;
	}

	exp = dom_html_collection_get_length(elements, &element_count);
	if (exp != DOM_NO_ERR) {
		NSLOG(netsurf, INFO, "Could not get form element count");
		res = NSERROR_DOM;
		goto form_dom_to_data_error;
	}

	for (element_idx = 0; element_idx < element_count; element_idx++) {
		/* obtain a form element */
		exp = dom_html_collection_item(elements, element_idx, &element);
		if (exp != DOM_NO_ERR) {
			NSLOG(netsurf, INFO,
			      "retrieving form element %"PRIu32" failed with %d",
			      element_idx, exp);
			res = NSERROR_DOM;
			goto form_dom_to_data_error;
		}

		/* node name from element */
		exp = dom_node_get_node_name(element, &nodename);
		if (exp != DOM_NO_ERR) {
			NSLOG(netsurf, INFO,
			      "getting element node name %"PRIu32" failed with %d",
			      element_idx, exp);
			dom_node_unref(element);
			res = NSERROR_DOM;
			goto form_dom_to_data_error;
		}

		if (dom_string_isequal(nodename, corestring_dom_TEXTAREA)) {
			/* Form element is HTMLTextAreaElement */
			res = form_dom_to_data_textarea(
				(dom_html_text_area_element *)element,
				charset,
				form->document_charset,
				&fetch_data_next);

		} else if (dom_string_isequal(nodename, corestring_dom_SELECT)) {
			/* Form element is HTMLSelectElement */
			res = form_dom_to_data_select(
				(dom_html_select_element *)element,
				charset,
				form->document_charset,
				&fetch_data_next);

		} else if (dom_string_isequal(nodename, corestring_dom_INPUT)) {
			/* Form element is HTMLInputElement */
			res = form_dom_to_data_input(
				(dom_html_input_element *)element,
				charset,
				form->document_charset,
				&submit_button,
				&fetch_data_next);

		} else if (dom_string_isequal(nodename, corestring_dom_BUTTON)) {
			/* Form element is HTMLButtonElement */
			res = form_dom_to_data_button(
				(dom_html_button_element *)element,
				charset,
				form->document_charset,
				&submit_button,
				&fetch_data_next);

		} else {
			/* Form element is not handled */
			NSLOG(netsurf, INFO,
			      "Unhandled element type: %.*s",
			      (int)dom_string_byte_length(nodename),
			      dom_string_data(nodename));
			res = NSERROR_DOM;

		}

		dom_string_unref(nodename);
		dom_node_unref(element);

		/* abort form element enumeration on error */
		if (res != NSERROR_OK) {
			goto form_dom_to_data_error;
		}
	}

	res = form_dom_to_data_custom(form, charset, form->document_charset,
				      &fetch_data_next);
	if (res != NSERROR_OK) {
		goto form_dom_to_data_error;
	}

	*fetch_data_out = fetch_data;
	dom_html_collection_unref(elements);
	free(charset);

	return NSERROR_OK;

form_dom_to_data_error:
	fetch_multipart_data_destroy(fetch_data);
	dom_html_collection_unref(elements);
	free(charset);

	return res;
}

/**
 * Encode controls using application/x-www-form-urlencoded.
 *
 * \param[in] form form to which successful controls relate
 * \param[in] control linked list of fetch_multipart_data
 * \param[out] encoded_out URL-encoded form data
 * \return NSERROR_OK on success and \a encoded_out updated else appropriate error code
 */
static nserror
form_url_encode(struct form *form,
		struct fetch_multipart_data *control,
		char **encoded_out)
{
	char *name, *value;
	char *s, *s2;
	unsigned int len, len1, len_init;
	nserror res;

	s = malloc(1);

	if (s == NULL) {
		return NSERROR_NOMEM;
	}

	s[0] = '\0';
	len_init = len = 0;

	for (; control; control = control->next) {
		res = url_escape(control->name, true, NULL, &name);
		if (res != NSERROR_OK) {
			free(s);
			return res;
		}

		res = url_escape(control->value, true, NULL, &value);
		if (res != NSERROR_OK) {
			free(name);
			free(s);
			return res;
		}

		/* resize string to allow for new key/value pair,
		 *  equals, amphersand and terminator
		 */
		len1 = len + strlen(name) + strlen(value) + 2;
		s2 = realloc(s, len1 + 1);
		if (s2 == NULL) {
			free(value);
			free(name);
			free(s);
			return NSERROR_NOMEM;
		}
		s = s2;

		snprintf(s + len, (len1 + 1) - len, "%s=%s&", name, value);
		len = len1;
		free(name);
		free(value);
	}

	if (len > len_init) {
		/* Replace trailing '&' */
		s[len - 1] = '\0';
	}

	*encoded_out = s;

	return NSERROR_OK;
}


/**
 * Callback for the select menus scroll
 */
static void
form_select_menu_scroll_callback(void *client_data,
				 struct scrollbar_msg_data *scrollbar_data)
{
	struct form_control *control = client_data;
	struct form_select_menu *menu = control->data.select.menu;
	html_content *html = (html_content *)menu->c;

	switch (scrollbar_data->msg) {
		case SCROLLBAR_MSG_MOVED:
			menu->callback(menu->client_data,
					0, 0,
					menu->width,
					menu->height);
			break;
		case SCROLLBAR_MSG_SCROLL_START:
		{
			struct rect rect = {
				.x0 = scrollbar_data->x0,
				.y0 = scrollbar_data->y0,
				.x1 = scrollbar_data->x1,
				.y1 = scrollbar_data->y1
			};

			browser_window_set_drag_type(html->bw,
					DRAGGING_CONTENT_SCROLLBAR, &rect);

			menu->scroll_capture = true;
		}
			break;
		case SCROLLBAR_MSG_SCROLL_FINISHED:
			menu->scroll_capture = false;

			browser_window_set_drag_type(html->bw,
					DRAGGING_NONE, NULL);
			break;
		default:
			break;
	}
}


/* Exported interface documented in html/form_internal.h */
void form_gadget_fire_input(struct form_control *control)
{
	if (control == NULL || control->node == NULL || control->html == NULL) {
		return;
	}

	fire_generic_dom_event(corestring_dom_input,
			(dom_node *)control->node, true, false);
}


/* Exported interface documented in html/form_internal.h */
void form_gadget_fire_change(struct form_control *control)
{
	if (control == NULL || control->node == NULL || control->html == NULL) {
		return;
	}

	fire_generic_dom_event(corestring_dom_change,
			(dom_node *)control->node, true, false);
}


/**
 * Redraw a select gadget's box with the text of its current selection.
 *
 * \param  html     The html content handle for the form
 * \param  control  select form control whose selection just changed
 * \return NSERROR_OK or appropriate error code.
 */
static nserror
form__select_refresh_text(html_content *html, struct form_control *control)
{
	struct box *inline_box;
	nserror ret = NSERROR_OK;

	/* A list box has no summary line to rewrite -- its children ARE the
	 * options, one line each, and the selection shows as a highlight
	 * behind them (html_redraw_select_listbox()). Rewriting children[0]
	 * here would overwrite the first option's text with the selected
	 * one's. */
	if (form_control_is_listbox(control)) {
		html__redraw_a_box(html, control->box);
		return NSERROR_OK;
	}

	inline_box = control->box->children->children;

	talloc_free(inline_box->text);
	inline_box->text = 0;

	if (control->data.select.num_selected == 0) {
		inline_box->text = talloc_strdup(html->bctx,
				messages_get("Form_None"));
	} else if (control->data.select.num_selected == 1) {
		inline_box->text = talloc_strdup(html->bctx,
				control->data.select.current->text);
	} else {
		inline_box->text = talloc_strdup(html->bctx,
				messages_get("Form_Many"));
	}

	if (!inline_box->text) {
		ret = NSERROR_NOMEM;
		inline_box->length = 0;
	} else {
		inline_box->length = strlen(inline_box->text);
	}
	inline_box->width = control->box->width;

	html__redraw_a_box(html, control->box);

	return ret;
}


/**
 * Process a selection from a form select menu.
 *
 * \param  html The html content handle for the form
 * \param  control  form control with menu
 * \param  item	    index of item selected from the menu, or -1 to select
 *                  nothing at all (a script assigning a .value no option
 *                  carries)
 * \param  user_originated  whether this is the user picking an item, in
 *                  which case input/change events are due; a script
 *                  assigning to .selectedIndex must not fire them.
 * \return NSERROR_OK or appropriate error code.
 */
static nserror
form__select_process_selection(html_content *html,
			       struct form_control *control,
			       int item,
			       bool user_originated)
{
	struct form_option *o;
	int count;
	bool changed = false;
	nserror ret = NSERROR_OK;

	assert(control != NULL);
	assert(html != NULL);

	/**
	 * \todo Even though the form code is effectively part of the html
	 *        content handler, poking around inside contents is not good
	 */

	/* Recounted below: the single-choice path clears whatever was
	 * selected as it goes, so a stale count would survive a selection
	 * that lands on no option at all. */
	if (!control->data.select.multiple) {
		control->data.select.num_selected = 0;
		control->data.select.current = NULL;
	}

	for (count = 0, o = control->data.select.items;
			o != NULL;
			count++, o = o->next) {
		bool was_selected = o->selected;

		if (!control->data.select.multiple && o->selected) {
			o->selected = false;
			dom_html_option_element_set_selected(o->node, false);
		}

		if (count == item) {
			if (control->data.select.multiple) {
				if (o->selected) {
					o->selected = false;
					dom_html_option_element_set_selected(
							o->node, false);
					control->data.select.num_selected--;
				} else {
					o->selected = true;
					dom_html_option_element_set_selected(
							o->node, true);
					control->data.select.num_selected++;
				}
				changed = true;
			} else {
				dom_html_option_element_set_selected(
						o->node, true);
				o->selected = true;
				control->data.select.num_selected = 1;
				if (!was_selected) {
					changed = true;
				}
			}
		}

		if (o->selected) {
			control->data.select.current = o;
		}
	}

	ret = form__select_refresh_text(html, control);

	if (changed && user_originated) {
		form_gadget_fire_input(control);
		form_gadget_fire_change(control);
	}

	return ret;
}


/* exported interface documented in html/form_internal.h */
nserror form_select_listbox_click(struct form_control *control, int y)
{
	struct box *line;
	int item = 0;

	assert(control != NULL);
	assert(form_control_is_listbox(control));

	if (control->box == NULL || control->html == NULL) {
		return NSERROR_OK;
	}

	/* One child box per option, in order, so the line the click landed in
	 * IS the option -- no line-height arithmetic, and it stays right when
	 * an option wraps or a page styles the rows to different heights.
	 * `y` is already relative to the box's scrolled content origin. */
	for (line = control->box->children; line != NULL; line = line->next) {
		if (y >= line->y && y < line->y + line->height) {
			return form__select_process_selection(control->html,
					control, item, true);
		}
		item++;
	}

	return NSERROR_OK;
}


/**
 * Handle a click on the area of the currently opened select menu.
 *
 * \param control the select menu which received the click
 * \param x X coordinate of click
 * \param y Y coordinate of click
 */
static void form_select_menu_clicked(struct form_control *control, int x, int y)
{
	struct form_select_menu *menu = control->data.select.menu;
	struct form_option *option;
	html_content *html = (html_content *)menu->c;
	int line_height, line_height_with_spacing;
	int item_bottom_y;
	int scroll, i;

	scroll = scrollbar_get_offset(menu->scrollbar);

	line_height = menu->line_height;
	line_height_with_spacing = line_height +
			line_height * SELECT_LINE_SPACING;

	option = control->data.select.items;
	item_bottom_y = line_height_with_spacing;
	i = 0;
	while (option && item_bottom_y < scroll + y) {
		item_bottom_y += line_height_with_spacing;
		option = option->next;
		i++;
	}

	if (option != NULL) {
		form__select_process_selection(html, control, i, true);
	}

	menu->callback(menu->client_data, 0, 0, menu->width, menu->height);
}


/* exported interface documented in html/form_internal.h */
void form_add_control(struct form *form, struct form_control *control)
{
	if (form == NULL) {
		return;
	}

	control->form = form;

	if (form->controls != NULL) {
		assert(form->last_control);

		form->last_control->next = control;
		control->prev = form->last_control;
		control->next = NULL;
		form->last_control = control;
	} else {
		form->controls = form->last_control = control;
	}
}


/* exported interface documented in html/form_internal.h */
void form_free_control(struct form_control *control)
{
	struct form_control *c;
	assert(control != NULL);

	NSLOG(netsurf, INFO, "Control:%p name:%p value:%p initial:%p",
	      control, control->name, control->value, control->initial_value);
	free(control->name);
	free(control->value);
	free(control->initial_value);
	if (control->last_synced_value != NULL) {
		free(control->last_synced_value);
	}

	if (control->type == GADGET_SELECT) {
		struct form_option *option, *next;

		for (option = control->data.select.items; option;
				option = next) {
			next = option->next;
			NSLOG(netsurf, INFO,
			      "select option:%p text:%p value:%p", option,
			      option->text, option->value);
			free(option->text);
			free(option->value);
			free(option);
		}
		if (control->data.select.menu != NULL) {
			form_free_select_menu(control);
		}
	}

	if (control->type == GADGET_TEXTAREA ||
			control->type == GADGET_TEXTBOX ||
			control->type == GADGET_PASSWORD) {

		if (control->data.text.initial != NULL) {
			dom_string_unref(control->data.text.initial);
		}

		if (control->data.text.ta != NULL) {
			textarea_destroy(control->data.text.ta);
		}
	}

	/* A control whose element is in no <form> is held by
	 * html_content::formless_controls instead, and the loop below would
	 * never touch that list -- so freeing one used to leave a dangling
	 * pointer there, and the next html_forms_get_control_for_node() walked
	 * it into freed memory. vimeo.com died that way on every load
	 * (2026-08-27): a formless <select> with no <option> children is
	 * dropped by box_select()'s "no options: ignore entire select" path,
	 * which frees the gadget the same function had just published. */
	if (control->form == NULL && control->html != NULL) {
		struct form_control **link = &control->html->formless_controls;

		while (*link != NULL && *link != control)
			link = &(*link)->next;

		if (*link == control) {
			*link = control->next;
			if (control->next != NULL)
				control->next->prev = control->prev;
		}
	}

	/* unlink the control from the form */
	if (control->form != NULL) {
		for (c = control->form->controls; c != NULL; c = c->next) {
			if (c->next == control) {
				c->next = control->next;
				if (control->form->last_control == control)
					control->form->last_control = c;
				break;
			}
			if (c == control) {
				/* can only happen if control was first control */
				control->form->controls = control->next;
				if (control->form->last_control == control)
					control->form->controls =
						control->form->last_control = NULL;
				break;
			}
		}
	}

	if (control->node_value != NULL) {
		dom_string_unref(control->node_value);
	}

	free(control);
}


/* exported interface documented in html/form_internal.h */
void form_select_clear_options(struct form_control *control)
{
	struct form_option *option, *next;

	assert(control);
	assert(control->type == GADGET_SELECT);

	for (option = control->data.select.items; option != NULL;
	     option = next) {
		next = option->next;
		free(option->text);
		free(option->value);
		free(option);
	}

	control->data.select.items = NULL;
	control->data.select.last_item = NULL;
	control->data.select.current = NULL;
	control->data.select.num_items = 0;
	control->data.select.num_selected = 0;

	/* The menu caches its height from the item count at the moment it was
	 * first opened, so it cannot outlive the list it describes. Dropping
	 * it here just makes the next open build a fresh one. */
	if (control->data.select.menu != NULL) {
		html_content *html = control->html;

		if (html != NULL && html->visible_select_menu == control) {
			html->visible_select_menu = NULL;
		}
		form_free_select_menu(control);
	}
}


/* exported interface documented in html/form_internal.h */
bool form_add_option(struct form_control *control, char *value, char *text,
		     bool selected, bool initial, void *node)
{
	struct form_option *option;

	assert(control);
	assert(control->type == GADGET_SELECT);

	option = calloc(1, sizeof *option);
	if (!option)
		return false;

	option->value = value;
	option->text = text;

	/* add to linked list */
	if (control->data.select.items == 0)
		control->data.select.items = option;
	else
		control->data.select.last_item->next = option;
	control->data.select.last_item = option;

	/* What a reset goes back to is the markup, not what is selected now:
	 * a script that moved the selection while the page was still parsing
	 * must not redefine the default. */
	option->initial_selected = initial;

	/* set selected */
	if (selected && (control->data.select.num_selected == 0 ||
			control->data.select.multiple)) {
		option->selected = true;
		control->data.select.num_selected++;
		control->data.select.current = option;
	}

	control->data.select.num_items++;

	option->node = node;

	return true;
}


/* exported interface documented in html/form_internal.h */
nserror
form_open_select_menu(void *client_data,
		      struct form_control *control,
		      select_menu_redraw_callback callback,
		      struct content *c)
{
	int line_height_with_spacing;
	struct box *box;
	plot_font_style_t fstyle;
	int total_height;
	struct form_select_menu *menu;
	html_content *html = (html_content *)c;
	nserror res;

	/* if the menu is opened for the first time */
	if (control->data.select.menu == NULL) {

		menu = calloc(1, sizeof (struct form_select_menu));
		if (menu == NULL) {
			return NSERROR_NOMEM;
		}

		control->data.select.menu = menu;

		box = control->box;

		menu->width = box->width +
			box->border[RIGHT].width + box->padding[RIGHT] +
			box->border[LEFT].width + box->padding[LEFT];

		font_plot_style_from_css(&html->unit_len_ctx,
				control->box->style, &fstyle);
		menu->f_size = fstyle.size;

		menu->line_height = FIXTOINT(FDIV((FMUL(FLTTOFIX(1.2),
				FMUL(html->unit_len_ctx.device_dpi,
				INTTOFIX(fstyle.size / PLOT_STYLE_SCALE)))),
				F_72));

		line_height_with_spacing = menu->line_height +
				menu->line_height *
				SELECT_LINE_SPACING;

		total_height = control->data.select.num_items *
				line_height_with_spacing;
		menu->height = total_height;

		if (menu->height > MAX_SELECT_HEIGHT) {
			menu->height = MAX_SELECT_HEIGHT;
		}

		menu->client_data = client_data;
		menu->callback = callback;
		res = scrollbar_create(false,
				       menu->height,
				       total_height,
				       menu->height,
				       control,
				       form_select_menu_scroll_callback,
				       &(menu->scrollbar));
		if (res != NSERROR_OK) {
			control->data.select.menu = NULL;
			free(menu);
			return res;
		}
		menu->c = c;
	} else {
		menu = control->data.select.menu;
	}

	menu->callback(client_data, 0, 0, menu->width, menu->height);

	return NSERROR_OK;
}


/* exported interface documented in html/form_internal.h */
void form_free_select_menu(struct form_control *control)
{
	if (control->data.select.menu->scrollbar != NULL)
		scrollbar_destroy(control->data.select.menu->scrollbar);
	free(control->data.select.menu);
	control->data.select.menu = NULL;
}


/* exported interface documented in html/form_internal.h */
bool
form_redraw_select_menu(struct form_control *control,
			int x, int y,
			float scale,
			const struct rect *clip,
			const struct redraw_context *ctx)
{
	struct box *box;
	struct form_select_menu *menu = control->data.select.menu;
	struct form_option *option;
	int line_height, line_height_with_spacing;
	int width, height;
	int x0, y0, x1, scrollbar_x, y1, y2, y3;
	int item_y;
	int text_pos_offset, text_x;
	int scrollbar_width = SCROLLBAR_WIDTH;
	int i;
	int scroll;
	int x_cp, y_cp;
	struct rect r;
	struct rect rect;
	nserror res;

	box = control->box;

	x_cp = x;
	y_cp = y;
	width = menu->width;
	height = menu->height;
	line_height = menu->line_height;

	line_height_with_spacing = line_height +
			line_height * SELECT_LINE_SPACING;
	scroll = scrollbar_get_offset(menu->scrollbar);

	if (scale != 1.0) {
		x *= scale;
		y *= scale;
		width *= scale;
		height *= scale;
		scrollbar_width *= scale;

		i = scroll / line_height_with_spacing;
		scroll -= i * line_height_with_spacing;
		line_height *= scale;
		line_height_with_spacing *= scale;
		scroll *= scale;
		scroll += i * line_height_with_spacing;
	}


	x0 = x;
	y0 = y;
	x1 = x + width - 1;
	y1 = y + height - 1;
	scrollbar_x = x1 - scrollbar_width;

	r.x0 = x0;
	r.y0 = y0;
	r.x1 = x1 + 1;
	r.y1 = y1 + 1;
	res = ctx->plot->clip(ctx, &r);
	if (res != NSERROR_OK) {
		return false;
	}

	rect.x0 = x0;
	rect.y0 = y0;
	rect.x1 = x1;
	rect.y1 = y1;
	res = ctx->plot->rectangle(ctx, plot_style_stroke_darkwbasec, &rect);
	if (res != NSERROR_OK) {
		return false;
	}

	x0 = x0 + SELECT_BORDER_WIDTH;
	y0 = y0 + SELECT_BORDER_WIDTH;
	x1 = x1 - SELECT_BORDER_WIDTH;
	y1 = y1 - SELECT_BORDER_WIDTH;
	height = height - 2 * SELECT_BORDER_WIDTH;

	r.x0 = x0;
	r.y0 = y0;
	r.x1 = x1 + 1;
	r.y1 = y1 + 1;
	res = ctx->plot->clip(ctx, &r);
	if (res != NSERROR_OK) {
		return false;
	}

	res = ctx->plot->rectangle(ctx, plot_style_fill_lightwbasec, &r);
	if (res != NSERROR_OK) {
		return false;
	}

	option = control->data.select.items;
	item_y = line_height_with_spacing;

	while (item_y < scroll) {
		option = option->next;
		item_y += line_height_with_spacing;
	}
	item_y -= line_height_with_spacing;
	text_pos_offset = y - scroll +
			(int) (line_height * (0.75 + SELECT_LINE_SPACING));
	text_x = x + (box->border[LEFT].width + box->padding[LEFT]) * scale;

	plot_fstyle_entry.size = menu->f_size;

	while (option && item_y - scroll < height) {

		if (option->selected) {
			y2 = y + item_y - scroll;
			y3 = y + item_y + line_height_with_spacing - scroll;

			rect.x0 = x0;
			rect.y0 = y0 > y2 ? y0 : y2;
			rect.x1 = scrollbar_x + 1;
			rect.y1 = y3 < y1 + 1 ? y3 : y1 + 1;
			res = ctx->plot->rectangle(ctx, &plot_style_fill_selected, &rect);
			if (res != NSERROR_OK) {
				return false;
			}
		}

		y2 = text_pos_offset + item_y;
		res = ctx->plot->text(ctx,
				      &plot_fstyle_entry,
				      text_x, y2,
				      option->text, strlen(option->text));
		if (res != NSERROR_OK) {
			return false;
		}

		item_y += line_height_with_spacing;
		option = option->next;
	}

	res = scrollbar_redraw(menu->scrollbar,
			       x_cp + menu->width - SCROLLBAR_WIDTH,
			       y_cp,
			       clip, scale, ctx);
	if (res != NSERROR_OK) {
		return false;
	}

	return true;
}


/* private interface described in html/form_internal.h */
bool
form_clip_inside_select_menu(struct form_control *control,
			     float scale,
			     const struct rect *clip)
{
	struct form_select_menu *menu = control->data.select.menu;
	int width, height;


	width = menu->width;
	height = menu->height;

	if (scale != 1.0) {
		width *= scale;
		height *= scale;
	}

	if (clip->x0 >= 0 &&
	    clip->x1 <= width &&
	    clip->y0 >= 0 &&
	    clip->y1 <= height)
		return true;

	return false;
}


/* exported interface documented in netsurf/form.h */
nserror form_select_process_selection(struct form_control *control, int item)
{
	assert(control != NULL);

	/* Only the front ends call this, and only to report the user having
	 * picked an item from a native select menu.
	 */
	return form__select_process_selection(control->html, control, item,
					      true);
}


/* exported interface documented in html/form_internal.h */
nserror form_select_set_index(struct form_control *control, int item)
{
	assert(control != NULL);

	return form__select_process_selection(control->html, control, item,
					      false);
}


/* exported interface documented in html/form_internal.h */
nserror form_select_sync_from_dom(struct form_control *control)
{
	struct form_option *o;

	assert(control != NULL);

	if (control->type != GADGET_SELECT || control->html == NULL) {
		return NSERROR_OK;
	}

	control->data.select.num_selected = 0;
	control->data.select.current = NULL;

	for (o = control->data.select.items; o != NULL; o = o->next) {
		bool selected = false;

		if (dom_html_option_element_get_selected(o->node,
							 &selected) !=
		    DOM_NO_ERR) {
			selected = o->selected;
		}

		/* A single-choice select takes the first one it finds and
		 * drops the rest, however many the DOM says are selected. */
		if (selected && control->data.select.num_selected > 0 &&
		    control->data.select.multiple == false) {
			selected = false;
			dom_html_option_element_set_selected(o->node, false);
		}

		o->selected = selected;

		if (selected) {
			control->data.select.current = o;
			control->data.select.num_selected++;
		}
	}

	if (control->box == NULL) {
		return NSERROR_OK;
	}

	return form__select_refresh_text(control->html, control);
}


/* exported interface documented in netsurf/form.h */
struct form_option *
form_select_get_option(struct form_control *control, int item)
{
	struct form_option *opt;

	opt = control->data.select.items;
	while ((opt != NULL) && (item > 0)) {
		opt = opt->next;
		item--;
	}
	return opt;
}


/* exported interface documented in netsurf/form.h */
char *form_control_get_name(struct form_control *control)
{
	return control->name;
}


/* exported interface documented in netsurf/form.h */
nserror form_control_bounding_rect(struct form_control *control, struct rect *r)
{
	box_bounds( control->box, r );
	return NSERROR_OK;
}


/* private interface described in html/form_internal.h */
const char *
form_select_mouse_action(struct form_control *control,
			 browser_mouse_state mouse,
			 int x, int y)
{
	struct form_select_menu *menu = control->data.select.menu;
	int x0, y0, x1, y1, scrollbar_x;
	const char *status = NULL;
	bool multiple = control->data.select.multiple;

	x0 = 0;
	y0 = 0;
	x1 = menu->width;
	y1 = menu->height;
	scrollbar_x = x1 - SCROLLBAR_WIDTH;

	if (menu->scroll_capture ||
			(x > scrollbar_x && x < x1 && y > y0 && y < y1)) {
		/* The scroll is currently capturing all events or the mouse
		 * event is taking place on the scrollbar widget area
		 */
		x -= scrollbar_x;
		return scrollbar_mouse_status_to_message(
				scrollbar_mouse_action(menu->scrollbar,
						mouse, x, y));
	}


	if (x > x0 && x < scrollbar_x && y > y0 && y < y1) {
		/* over option area */

		if (mouse & (BROWSER_MOUSE_CLICK_1 | BROWSER_MOUSE_CLICK_2))
			/* button 1 or 2 click */
			form_select_menu_clicked(control, x, y);

		if (!(mouse & BROWSER_MOUSE_CLICK_1 && !multiple))
			/* anything but a button 1 click over a single select
			   menu */
			status = messages_get(control->data.select.multiple ?
					"SelectMClick" : "SelectClick");

	} else if (!(mouse & (BROWSER_MOUSE_CLICK_1 | BROWSER_MOUSE_CLICK_2)))
		/* if not a button 1 or 2 click*/
		status = messages_get("SelectClose");

	return status;
}


/* private interface described in html/form_internal.h */
void
form_select_mouse_drag_end(struct form_control *control,
			   browser_mouse_state mouse,
			   int x, int y)
{
	int x0, y0, x1, y1;
	int box_x, box_y;
	struct box *box;
	struct form_select_menu *menu = control->data.select.menu;

	box = control->box;

	/* Get global coords of scrollbar */
	box_coords(box, &box_x, &box_y);
	box_x -= box->border[LEFT].width;
	box_y += box->height + box->border[BOTTOM].width +
			box->padding[BOTTOM] + box->padding[TOP];

	/* Get drag end coords relative to scrollbar */
	x = x - box_x;
	y = y - box_y;

	if (menu->scroll_capture) {
		x -= menu->width - SCROLLBAR_WIDTH;
		scrollbar_mouse_drag_end(menu->scrollbar, mouse, x, y);
		return;
	}

	x0 = 0;
	y0 = 0;
	x1 = menu->width;
	y1 = menu->height;


	if (x > x0 && x < x1 - SCROLLBAR_WIDTH && y >  y0 && y < y1) {
		/* handle drag end above the option area like a regular click */
		form_select_menu_clicked(control, x, y);
	}
}


/* private interface described in html/form_internal.h */
void form_select_get_dimensions(struct form_control *control,
		int *width, int *height)
{
	*width = control->data.select.menu->width;
	*height = control->data.select.menu->height;
}


/* private interface described in html/form_internal.h */
void form_select_menu_callback(void *client_data,
		int x, int y, int width, int height)
{
	html_content *html = client_data;
	int menu_x, menu_y;
	struct box *box;

	box = html->visible_select_menu->box;
	box_coords(box, &menu_x, &menu_y);

	menu_x -= box->border[LEFT].width;
	menu_y += box->height + box->border[BOTTOM].width +
			box->padding[BOTTOM] +
			box->padding[TOP];
	content__request_redraw((struct content *)html, menu_x + x, menu_y + y,
			width, height);
}


/* private interface described in html/form_internal.h */
void form_radio_set(struct form_control *radio)
{
	struct form_control *control;

	assert(radio);

	if (radio->selected)
		return;

	/* The group to clear is the owning form's control list -- or, for a
	 * radio with no form owner, the document's formless controls, which
	 * chain through the same `next`. There used to be an early return on
	 * a NULL form here, which made every radio outside a <form> inert:
	 * clicking one neither checked it nor unchecked its group. A radio
	 * needs no form at all, and the markup-only tab and accordion
	 * patterns (`input:checked ~ .panel`) put them straight in the page.
	 */
	if (radio->form != NULL) {
		control = radio->form->controls;
	} else if (radio->html != NULL) {
		control = radio->html->formless_controls;
	} else {
		control = NULL;
	}

	for (; control != NULL; control = control->next) {
		if (control->type != GADGET_RADIO)
			continue;
		if (control == radio)
			continue;
		/* The formless list is not name-filtered on the way in, so
		 * unlike a form's controls it can hold a nameless radio. */
		if (control->name == NULL || radio->name == NULL)
			continue;
		if (strcmp(control->name, radio->name) != 0)
			continue;

		if (control->selected) {
			control->selected = false;
			dom_html_input_element_set_checked(control->node, false);
			if (control->box != NULL)
				html__redraw_a_box(radio->html, control->box);
		}
	}

	radio->selected = true;
	dom_html_input_element_set_checked(radio->node, true);
	if (radio->box != NULL)
		html__redraw_a_box(radio->html, radio->box);

	/* The early return above means we only get here when the checked
	 * state actually changed, which is exactly when input/change are
	 * due at the newly checked control (and only at that one).
	 */
	form_gadget_fire_input(radio);
	form_gadget_fire_change(radio);
}


/* exported interface documented in html/form_internal.h */
void form_reset(struct form *form)
{
	struct form_control *control;
	html_content *htmlc;

	assert(form != NULL);

	/* The form-associated custom elements first: their state is theirs,
	 * not a form_control's, and formResetCallback() may put values back
	 * into the controls below. */
	htmlc = form_html_content(form);
	if (htmlc != NULL && htmlc->jsthread != NULL) {
		js_form_custom_reset(htmlc->jsthread, (dom_node *) form->node);
	}

	/* Then the DOM, for every element the form lists rather than only the
	 * ones with a box.  form->controls is built by the box builder, so a
	 * form reset by a script running during the page's own parse walks an
	 * empty list -- there is a struct form, made on demand for submit(),
	 * but nothing is in it yet -- and `.value` / `.selectedIndex`, which
	 * read the DOM, kept the edit the reset was meant to discard.  The
	 * loop below undirties again as it puts the widgets back.
	 */
	nsk_form_reset_dom((dom_node *) form->node);

	for (control = form->controls; control != NULL;
	     control = control->next) {
		switch (control->type) {
		case GADGET_HIDDEN:
		case GADGET_TEXTBOX:
		case GADGET_TEXTAREA:
		case GADGET_PASSWORD:
		case GADGET_FILE:
		{
			char *initial;

			if (control->initial_value == NULL) {
				break;
			}
			initial = strdup(control->initial_value);
			if (initial == NULL) {
				break;
			}
			free(control->value);
			control->value = initial;

			/* The widget holds the text the user sees, and is
			 * what a later submit reads back through
			 * TEXTAREA_MSG_TEXT_MODIFIED, so it has to be put
			 * back too -- not just the gadget and the DOM.
			 */
			if (control->type != GADGET_HIDDEN &&
			    control->data.text.ta != NULL) {
				textarea_set_text(control->data.text.ta,
						  control->value);
			}

			/* Undirty the DOM side first.  A script assigning to
			 * .value never told the gadget, so sync_with_dom
			 * would find the DOM newer than anything it knows
			 * about and pull the discarded edit straight back in.
			 */
			if (control->type == GADGET_TEXTAREA) {
				dom_html_text_area_element_reset_value(
					control->node);
			} else {
				dom_html_input_element_reset_value(
					control->node);
			}

			form_gadget_sync_with_dom(control);

			/* A reset discards the edit, so no change event is
			 * owed at the next blur.
			 */
			control->change_pending = false;
			break;
		}

		case GADGET_CHECKBOX:
		case GADGET_RADIO:
		{
			bool initial = false;

			if (dom_html_input_element_get_default_checked(
				    (dom_html_input_element *)(control->node),
				    &initial) != DOM_NO_ERR) {
				break;
			}

			/* Undirty it, so the checkedness follows the checked
			 * attribute again rather than the click that is being
			 * discarded. */
			dom_html_input_element_reset_checked(
				(dom_html_input_element *)(control->node));

			if (control->selected == initial) {
				break;
			}
			control->selected = initial;
			dom_html_input_element_set_checked(
				(dom_html_input_element *)(control->node),
				initial);
			if (control->html != NULL && control->box != NULL) {
				html__redraw_a_box(control->html,
						   control->box);
			}
			break;
		}

		case GADGET_SELECT:
		{
			struct form_option *o;

			control->data.select.num_selected = 0;
			control->data.select.current = NULL;

			for (o = control->data.select.items; o != NULL;
			     o = o->next) {
				o->selected = o->initial_selected;

				/* Two options marked selected in the markup
				 * of a single-choice select is legal HTML;
				 * the last one wins, and only one of them may
				 * come out of the reset selected. */
				if (o->selected &&
				    control->data.select.multiple == false &&
				    control->data.select.num_selected > 0) {
					o->selected = false;
				}

				/* Undirty rather than assign, so the option
				 * follows its selected= attribute again --
				 * that is what "back to the markup" means. */
				dom_html_option_element_reset_selected(o->node);
				if (o->selected != o->initial_selected) {
					dom_html_option_element_set_selected(
						o->node, o->selected);
				}

				if (o->selected) {
					control->data.select.current = o;
					control->data.select.num_selected++;
				}
			}

			/* A single-choice select always shows something: with
			 * nothing marked in the markup that is its first
			 * option, exactly as at box construction. */
			if (control->data.select.multiple == false &&
			    control->data.select.num_selected == 0 &&
			    control->data.select.items != NULL) {
				o = control->data.select.items;
				o->selected = true;
				dom_html_option_element_set_selected(o->node,
								     true);
				control->data.select.current = o;
				control->data.select.num_selected = 1;
			}

			if (control->html != NULL && control->box != NULL) {
				form__select_refresh_text(control->html,
							  control);
			}
			break;
		}

		default:
			break;
		}
	}
}


/* private interface described in html/form_internal.h */
nserror
form_submit(nsurl *page_url,
	    struct browser_window *target,
	    struct form *form,
	    struct form_control *submit_button)
{
	nserror res;
	char *data = NULL; /* encoded form data */
	struct fetch_multipart_data *success = NULL; /* gcc is incapable of correctly reasoning about use and generates "maybe used uninitialised" warnings */
	nsurl *action_url;
	nsurl *query_url;

	assert(form != NULL);

	{
		/* See nsk_log_navsrc() in Location.bnd: the fetch log alone
		 * cannot say whether a request came from a form or from a
		 * script navigating to the same address. */
		char b[512];

		snprintf(b, sizeof(b), "NAVSRC form.submit %s\n",
			 form->action != NULL ? form->action : "(null)");
		nsk_log(b);
	}

	/* The form is locked for submission while its submit event is being
	 * dispatched, so a handler calling form.submit() is a no-op rather
	 * than a second navigation for the same activation. */
	if (form->submitting) {
		return NSERROR_OK;
	}

	/* obtain list of controls from DOM */
	res = form_dom_to_data(form, submit_button, &success);
	if (res != NSERROR_OK) {
		return res;
	}

	/* Decompose action */
	res = nsurl_create(form->action, &action_url);
	if (res != NSERROR_OK) {
		fetch_multipart_data_destroy(success);
		return res;
	}

	switch (form->method) {
	case method_GET:
		res = form_url_encode(form, success, &data);
		if (res == NSERROR_OK) {
			/* Replace query segment */
			res = nsurl_replace_query(action_url, data, &query_url);
			if (res == NSERROR_OK) {
				res = browser_window_navigate(target,
							      query_url,
							      page_url,
							      BW_NAVIGATE_HISTORY,
							      NULL,
							      NULL,
							      NULL);

				nsurl_unref(query_url);
			}
			free(data);
		}
		break;

	case method_POST_URLENC:
		res = form_url_encode(form, success, &data);
		if (res == NSERROR_OK) {
			res = browser_window_navigate(target,
						      action_url,
						      page_url,
						      BW_NAVIGATE_HISTORY,
						      data,
						      NULL,
						      NULL);
			free(data);
		}
		break;

	case method_POST_MULTIPART:
		res = browser_window_navigate(target,
					      action_url,
					      page_url,
					      BW_NAVIGATE_HISTORY,
					      NULL,
					      success,
					      NULL);

		break;
	}

	nsurl_unref(action_url);
	fetch_multipart_data_destroy(success);

	return res;
}


/* private interface described in html/form_internal.h */
nserror
form_submit_activated(nsurl *page_url,
		      struct browser_window *target,
		      struct form *form,
		      struct form_control *submit_button)
{
	bool proceed = true;

	assert(form != NULL);

	if (form->submitting) {
		return NSERROR_OK;
	}

	/* Fire the submit event before doing anything else. Scripted search
	 * boxes -- Google's among them -- listen for it, do their own
	 * navigation and cancel ours. Submitting regardless meant one click
	 * produced two identical requests back to back, which is precisely
	 * the pattern rate limiters treat as a bot. */
	if (form->node != NULL) {
		form->submitting = true;
		proceed = fire_generic_dom_event(corestring_dom_submit,
						 (dom_node *)form->node,
						 true, true);
		form->submitting = false;
	}

	if (proceed == false) {
		return NSERROR_OK;
	}

	return form_submit(page_url, target, form, submit_button);
}


/* The value stored under __ns_key_user_edited: only its address matters, the
 * key is a flag rather than a payload. */
static const char form_user_edited;

/* Likewise for __ns_key_indeterminate. */
static const char form_indeterminate;


/**
 * Is this node the first `<legend>` child of \a fieldset?
 *
 * The controls inside it are the fieldset's own label and stay usable, which
 * is what lets a `<fieldset disabled>` carry an enable checkbox in its legend.
 */
static bool form_is_first_legend(dom_node *fieldset, dom_node *node)
{
	dom_node *child = NULL;
	bool ret = false;

	if (dom_node_get_first_child(fieldset, &child) != DOM_NO_ERR) {
		return false;
	}

	while (child != NULL) {
		dom_node *next = NULL;
		dom_node_type type = DOM_ELEMENT_NODE;

		if (dom_node_get_node_type(child, &type) == DOM_NO_ERR &&
				type == DOM_ELEMENT_NODE) {
			dom_string *name = NULL;

			if (dom_node_get_node_name(child, &name) == DOM_NO_ERR &&
					name != NULL) {
				bool is_legend = dom_string_caseless_lwc_isequal(
						name, corestring_lwc_legend);

				dom_string_unref(name);

				/* The FIRST legend only: a second one is an
				 * ordinary descendant. */
				if (is_legend) {
					ret = (child == node);
					dom_node_unref(child);
					return ret;
				}
			}
		}

		(void) dom_node_get_next_sibling(child, &next);
		dom_node_unref(child);
		child = next;
	}

	return false;
}


/* exported interface documented in html/form_internal.h */
bool form_node_is_disabled(struct dom_node *node)
{
	dom_node *n;
	bool disabled = false;

	if (node == NULL) {
		return false;
	}

	/* The element's own attribute settles it. */
	if (dom_element_has_attribute(node, corestring_dom_disabled,
			&disabled) == DOM_NO_ERR && disabled) {
		return true;
	}

	/* Otherwise it is disabled if it descends from a disabled
	 * `<fieldset>`, other than through that fieldset's first `<legend>`.
	 * This is the spec's "actually disabled" state, and the only reason
	 * `<fieldset disabled>` does anything at all. */
	n = node;
	dom_node_ref(n);

	while (n != NULL) {
		dom_node *parent = NULL;
		dom_string *name = NULL;

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR ||
				parent == NULL) {
			dom_node_unref(n);
			break;
		}

		if (dom_node_get_node_name(parent, &name) == DOM_NO_ERR &&
				name != NULL) {
			bool is_fieldset = dom_string_caseless_lwc_isequal(
					name, corestring_lwc_fieldset);
			bool has = false;

			dom_string_unref(name);

			if (is_fieldset &&
			    dom_element_has_attribute(parent,
					corestring_dom_disabled,
					&has) == DOM_NO_ERR && has &&
			    form_is_first_legend(parent, n) == false) {
				dom_node_unref(n);
				dom_node_unref(parent);
				return true;
			}
		}

		dom_node_unref(n);
		n = parent;
	}

	return false;
}


/* exported interface documented in html/form_internal.h */
bool form_node_get_indeterminate(struct dom_node *node)
{
	void *flag = NULL;

	if (node == NULL) {
		return false;
	}

	if (dom_node_get_user_data(node, corestring_dom___ns_key_indeterminate,
				   &flag) != DOM_NO_ERR) {
		return false;
	}

	return flag != NULL;
}


/* exported interface documented in html/form_internal.h */
void form_node_set_indeterminate(struct dom_node *node, bool value)
{
	struct box *box;
	void *old = NULL;

	if (node == NULL) {
		return;
	}

	/* The node is the durable copy: `indeterminate` is state rather than
	 * an attribute, so the element itself has nowhere to keep it, and a
	 * re-box would otherwise drop it on the floor. */
	(void) dom_node_set_user_data(node,
			corestring_dom___ns_key_indeterminate,
			value ? (void *) &form_indeterminate : NULL,
			NULL, &old);

	/* And the gadget is the copy redraw reads, so it has to follow now --
	 * there is no re-box between a script setting this and the next paint
	 * unless something else asks for one. */
	box = box_for_node(node);
	if (box != NULL && box->gadget != NULL &&
			box->gadget->type == GADGET_CHECKBOX &&
			box->gadget->indeterminate != value) {
		box->gadget->indeterminate = value;

		if (box->gadget->html != NULL) {
			html__redraw_a_box(box->gadget->html, box);

			/* `:indeterminate` reads this and no mutation event
			 * announces it, the same hole `:checked` has -- and
			 * the same gate, since the widget paints its own
			 * third state either way. */
			if (html_style_features_checked(box->gadget->html)) {
				html_kos_state_change_noted(
						box->gadget->html, node,
						false);
			}
		}
	}
}

/**
 * Re-select the styles a keystroke can have changed.
 *
 * `:valid`, `:placeholder-shown` and their neighbours read the live value, so
 * an edit changes what they match with no DOM mutation to announce it -- the
 * same hole `:checked` has, and the same fix. The scope is the enclosing form
 * rather than the control, because a `<form>` or `<fieldset>` takes the state
 * of the controls inside it and would otherwise keep the answer it had.
 *
 * Gated on the sheets actually using one of those pseudo-classes: without the
 * gate this would be a style pass per character typed.
 */
static void form_value_state_invalidate(struct form_control *control)
{
	dom_node *scope = (dom_node *) control->node;
	dom_node *form = NULL;
	unsigned int state;

	if (control->html == NULL ||
			html_style_features_value_state(control->html) == false)
		return;

	/* Typing a character changes the value, but it only rarely changes
	 * what any of these pseudo-classes match: "abcdefgh" flips
	 * :placeholder-shown on the first character and then nothing for the
	 * other seven.  Re-selecting the whole enclosing form regardless cost
	 * ~100 ms per keystroke on facebook.com's login box -- the typed
	 * character appeared visibly after the key.  Take the states, and only
	 * pay for the restyle when one of them actually moved. */
	state = nscss_value_state_signature((dom_node *) control->node);
	if (control->value_state_valid && control->value_state == state)
		return;
	control->value_state = state;
	control->value_state_valid = true;

	if (control->form != NULL && control->form->node != NULL)
		form = (dom_node *) control->form->node;

	html_style_cache_invalidate_scope(control->html,
			form != NULL ? form : scope);
	html_kos_schedule_style_reconvert_noted(control->html,
			form != NULL ? form : scope, NULL);
}

/* exported interface documented in html/form_internal.h */
void form_gadget_update_value(struct form_control *control, char *value)
{

	/* The textarea widget reports its text as "modified" whenever it is
	 * (re)filled, which includes every re-layout and re-box, not just the
	 * user typing.  Comparing against the value we already hold is what
	 * separates a real edit from that noise -- without it every reflow
	 * fires an input event at every text field on the page.
	 */
	bool value_changed = (control->value == NULL) || (value == NULL) ||
			     (strcmp(control->value, value) != 0);
	bool echo;

	/* A widget being seeded from the DOM -- the fill when its box is
	 * built, or the re-seed on a re-box after a script wrote .value
	 * while the element had no box to sync through -- reports the same
	 * TEXT_MODIFIED as typing does, and the value it carries is new to
	 * us by construction. That is not a user edit and must not fire
	 * `input`: Monaco mirrors the current line into its hidden textarea
	 * on every cursor move, took each such `input` for the user typing
	 * that line, and "typed" it into the document -- 291 edits and a
	 * dirty file from opening it (tests/vscode, 2026-09-05). */
	if (control->seeding) {
		value_changed = false;
	}

	/* So is the echo of form_gadget_sync_with_dom() filling the widget
	 * FROM the DOM -- and that one must not be written back either.
	 * set_value() dirties the element with whatever the DOM held at that
	 * instant: form.reset() swaps a textarea's text node, the sync between
	 * the removal and the append saw no text, and the echo pinned .value
	 * to "" over the markup that was just put back (tests/jscheck). */
	echo = control->syncing;
	if (echo) {
		value_changed = false;
	}

	switch (control->type) {
	case GADGET_HIDDEN:
	case GADGET_TEXTBOX:
	case GADGET_TEXTAREA:
	case GADGET_PASSWORD:
	case GADGET_FILE:
		if (control->value != NULL) {
			free(control->value);
		}
		control->value = value;
		if (control->node != NULL && !echo) {
			dom_exception err;
			dom_string *str;
			err = dom_string_create((uint8_t *)value,
						strlen(value), &str);
			if (err == DOM_NO_ERR) {
				if (control->type == GADGET_TEXTAREA)
					err = dom_html_text_area_element_set_value(
						(dom_html_text_area_element *)(control->node),
						str);
				else
					err = dom_html_input_element_set_value(
						(dom_html_input_element *)(control->node),
						str);
				dom_string_unref(str);
			}
		}
		break;
	default:
		/* Do nothing */
		break;
	}

	/* Finally, sync this with the DOM */
	form_gadget_sync_with_dom(control);

	/* The user typed into (or dropped a file on) the control, so an
	 * "input" event is due now and a "change" event once it loses focus.
	 * Only the user-driven paths reach here -- a script assigning to
	 * .value goes through the DOM and must not fire either event.
	 */
	if (!value_changed) {
		return;
	}

	switch (control->type) {
	case GADGET_TEXTBOX:
	case GADGET_TEXTAREA:
	case GADGET_PASSWORD:
	case GADGET_FILE:
		control->change_pending = true;

		/* The value is now dirty in the spec's sense: edited by the
		 * user rather than written by the markup or by a script. That
		 * is what `minlength` and `maxlength` are gated on, and this
		 * is the only path that can tell the difference, so the answer
		 * is left on the node for the CSS and script sides to read.
		 */
		if (control->node != NULL) {
			void *old = NULL;

			(void) dom_node_set_user_data(
					(dom_node *) control->node,
					corestring_dom___ns_key_user_edited,
					(void *) &form_user_edited,
					NULL, &old);

			form_value_state_invalidate(control);
		}

		form_gadget_fire_input(control);
		break;
	default:
		break;
	}
}


/* exported interface documented in html/form_internal.h */
void form_gadget_blur(struct form_control *control)
{
	if (control == NULL || !control->change_pending) {
		return;
	}

	control->change_pending = false;
	form_gadget_fire_change(control);
}


/* Exported API, see html/form_internal.h */
void
form_gadget_sync_with_dom(struct form_control *control)
{
	dom_exception exc;
	dom_string *value = NULL;
	bool changed_dom = false;

	/* A slider keeps its value in the DOM and paints from it, so a
	 * scripted `.value` only needs the repaint. */
	if (control->type == GADGET_RANGE) {
		if (control->box != NULL && control->html != NULL) {
			html__redraw_a_box(control->html, control->box);
		}
		return;
	}

	if (control->syncing ||
	    (control->type != GADGET_TEXTBOX &&
	     control->type != GADGET_PASSWORD &&
	     control->type != GADGET_HIDDEN &&
	     control->type != GADGET_TEXTAREA)) {
		/* Not a control we support, or the control is already
		 * mid-sync so we don't want to disrupt that
		 */
		return;
	}

	control->syncing = true;

	/* If we've changed value, sync that toward the DOM */
	if ((control->last_synced_value == NULL &&
	     control->value != NULL &&
	     control->value[0] != '\0') ||
	    (control->last_synced_value != NULL &&
	     control->value != NULL &&
	     strcmp(control->value, control->last_synced_value) != 0)) {
		char *dup = strdup(control->value);
		if (dup == NULL) {
			goto out;
		}
		if (control->last_synced_value != NULL) {
			free(control->last_synced_value);
		}
		control->last_synced_value = dup;
		exc = dom_string_create((uint8_t *)(control->value),
					strlen(control->value), &value);
		if (exc != DOM_NO_ERR) {
			goto out;
		}
		if (control->node_value != NULL) {
			dom_string_unref(control->node_value);
		}
		control->node_value = value;
		value = NULL;
		if (control->type == GADGET_TEXTAREA) {
			exc = dom_html_text_area_element_set_value(control->node, control->node_value);
		} else {
			exc = dom_html_input_element_set_value(control->node, control->node_value);
		}
		if (exc != DOM_NO_ERR) {
			goto out;
		}
		changed_dom = true;
	}

	/* Now check if the DOM has changed since our last go */
	if (control->type == GADGET_TEXTAREA) {
		exc = dom_html_text_area_element_get_value(control->node, &value);
	} else {
		exc = dom_html_input_element_get_value(control->node, &value);
	}

	if (exc != DOM_NO_ERR) {
		/* Nothing much we can do here */
		goto out;
	}

	if (!dom_string_isequal(control->node_value, value)) {
		/* The DOM has changed */
		if (!changed_dom) {
			/* And it wasn't us */
			/* An emptied textarea reads back as NULL (a reset
			 * removing its text node fires this mid-way). */
			char *value_s = (value == NULL) ? strdup("") :
				strndup(dom_string_data(value),
					dom_string_byte_length(value));
			char *dup = NULL;
			if (value_s == NULL) {
				goto out;
			}
			dup = strdup(value_s);
			if (dup == NULL) {
				free(value_s);
				goto out;
			}
			free(control->value);
			control->value = value_s;
			free(control->last_synced_value);
			control->last_synced_value = dup;
			if (control->type != GADGET_HIDDEN &&
			    control->data.text.ta != NULL) {
				textarea_set_text(control->data.text.ta,
						  value_s);
			}
		}
		control->node_value = value;
		value = NULL;
	}

out:
	if (value != NULL)
		dom_string_unref(value);
	control->syncing = false;
}


/* exported interface documented in html/form_internal.h */
struct form *
form_new(void *node,
	 const char *action,
	 const char *target,
	 form_method method,
	 const char *charset,
	 const char *doc_charset)
{
	struct form *form;

	form = calloc(1, sizeof *form);
	if (!form)
		return NULL;

	form->action = strdup(action != NULL ? action : "");
	if (form->action == NULL) {
		free(form);
		return NULL;
	}

	form->target = target != NULL ? strdup(target) : NULL;
	if (target != NULL && form->target == NULL) {
		free(form->action);
		free(form);
		return NULL;
	}

	form->method = method;

	form->accept_charsets = charset != NULL ? strdup(charset) : NULL;
	if (charset != NULL && form->accept_charsets == NULL) {
		free(form->target);
		free(form->action);
		free(form);
		return NULL;
	}

	form->document_charset = doc_charset != NULL ? strdup(doc_charset)
						     : NULL;
	if (doc_charset && form->document_charset == NULL) {
		free(form->accept_charsets);
		free(form->target);
		free(form->action);
		free(form);
		return NULL;
	}

	form->node = node;

	return form;
}


/* exported interface documented in html/form_internal.h */
void form_free(struct form *form)
{
	struct form_control *c, *d;

	for (c = form->controls; c != NULL; c = d) {
		d = c->next;

		form_free_control(c);
	}

	free(form->action);
	free(form->target);
	free(form->accept_charsets);
	free(form->document_charset);

	/* A form built on demand for a script-created element keeps that
	 * element alive; one that came from the parser does not own its
	 * node at all. */
	if (form->script_owned && form->node != NULL) {
		dom_node_unref((dom_node *) form->node);
	}

	free(form);
}


/* exported interface documented in html/form_internal.h */
struct form_control *form_new_control(void *node, form_control_type type)
{
	struct form_control *control;

	control = calloc(1, sizeof *control);
	if (control == NULL)
		return NULL;

	control->node = node;
	control->type = type;
	/* Nothing used to fill this in -- submission asks the DOM directly --
	 * so every gadget claimed to be enabled, which is why a disabled
	 * checkbox drew and behaved exactly like a live one. Only the value at
	 * construction, though: see form_control_disabled(). */
	control->disabled = form_node_is_disabled((dom_node *) node);

	return control;
}


/* exported interface documented in html/form_internal.h */
bool form_control_disabled(struct form_control *control)
{
	if (control == NULL) {
		return false;
	}

	/* Re-read rather than trust the cached flag. `disabled` is a property
	 * script toggles constantly -- every framework button that guards a
	 * pending action does -- and the flag was only ever written when the
	 * box was constructed, so a control born disabled stayed disabled to
	 * everything that asks here even after the attribute was gone.
	 *
	 * compressor.io's per-file Download button is exactly that: rendered
	 * `disabled` while the upload is in flight, enabled when the result
	 * arrives. The CSS side follows the DOM (`:disabled` stopped matching,
	 * so it painted as a live button), but this flag did not, so the
	 * pointer stayed an arrow over it and the native click was dropped --
	 * only the page's own JS handler still ran, which is why it looked
	 * dead but still fetched.
	 *
	 * The cache is refreshed on the way past, so anything still reading
	 * the field directly at least gets a value this fresh. */
	control->disabled = form_node_is_disabled(control->node);

	return control->disabled;
}


/* A whole dom_string as a finite number, or `dflt`. Takes the string. */
static double form_range_num(dom_string *s, double dflt)
{
	char buf[48];
	char *end;
	double v;
	size_t len;

	if (s == NULL) {
		return dflt;
	}
	len = dom_string_byte_length(s);
	if (len == 0 || len >= sizeof(buf)) {
		dom_string_unref(s);
		return dflt;
	}
	memcpy(buf, dom_string_data(s), len);
	buf[len] = '\0';
	dom_string_unref(s);
	v = strtod(buf, &end);
	return (*end != '\0' || v != v) ? dflt : v;
}

/* An attribute of a range control, as a string (NULL if absent). */
static dom_string *form_range_attr(struct form_control *control,
		dom_string *name)
{
	dom_string *s = NULL;

	if (dom_element_get_attribute(control->node, name, &s) != DOM_NO_ERR)
		return NULL;
	return s;
}

/* min, max (never below min) and the value clamped between them; a bad or
 * missing value is the spec's default, midway. */
static double form_range_state(struct form_control *control,
		double *min, double *max)
{
	dom_string *s = NULL;
	double v;

	*min = form_range_num(form_range_attr(control, corestring_dom_min), 0.0);
	*max = form_range_num(form_range_attr(control, corestring_dom_max),
			100.0);
	if (*max < *min) {
		*max = *min;
	}
	if (dom_html_input_element_get_value(
			(dom_html_input_element *) control->node, &s) !=
			DOM_NO_ERR) {
		s = NULL;
	}
	v = form_range_num(s, *min + (*max - *min) / 2.0);
	return (v < *min) ? *min : (v > *max) ? *max : v;
}

/* Exported interface documented in html/form_internal.h */
float form_range_thumb_radius(int height, bool themed)
{
	if (!themed) {
		return 7.5f;
	}
	return ((height < 16) ? height : 16) * 0.5f - 0.5f;
}

/* Exported interface documented in html/form_internal.h */
double form_range_fraction(struct form_control *control)
{
	double min, max, v;

	if (control == NULL || control->node == NULL) {
		return 0.5;
	}
	v = form_range_state(control, &min, &max);
	return (max > min) ? (v - min) / (max - min) : 0.0;
}

/* Exported interface documented in html/form_internal.h */
bool form_range_set_fraction(struct form_control *control, double frac)
{
	double min, max, step, old, v;
	dom_string *s, *st;
	char buf[48];
	bool any_step;

	if (control == NULL || control->node == NULL) {
		return false;
	}
	old = form_range_state(control, &min, &max);

	/* step="any" leaves the value unsnapped; a bad or absent step is 1. */
	st = form_range_attr(control, corestring_dom_step);
	any_step = st != NULL && dom_string_byte_length(st) == 3 &&
			strncasecmp(dom_string_data(st), "any", 3) == 0;
	step = form_range_num(st, 1.0);
	if (step <= 0.0) {
		step = 1.0;
	}

	if (frac < 0.0) {
		frac = 0.0;
	} else if (frac > 1.0) {
		frac = 1.0;
	}
	v = min + frac * (max - min);
	if (!any_step) {
		v = min + step * (double)(long long)((v - min) / step + 0.5);
		if (v > max) {
			v -= step;
		}
	}
	if (v < min) {
		v = min;
	}
	if (v == old) {
		return false;
	}

	snprintf(buf, sizeof(buf), "%.10g", v);
	if (dom_string_create((const uint8_t *) buf, strlen(buf), &s) !=
			DOM_NO_ERR) {
		return false;
	}
	dom_html_input_element_set_value(
			(dom_html_input_element *) control->node, s);
	dom_string_unref(s);
	return true;
}
