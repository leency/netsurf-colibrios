/*
 * Copyright 2011 Vincent Sanders <vince@netsurf-browser.org>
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
 * HTML form handling implementation
 */

#include <string.h>

#include "utils/config.h"
#include "utils/corestrings.h"
#include "utils/log.h"
#include "utils/nsurl.h"

#include "content/content_protected.h"

#include "html/box.h"
#include "html/form_internal.h"
#include "html/private.h"

/**
 * process form element from dom
 */
static struct form *
parse_form_element(const char *docenc, dom_node *node)
{
	dom_string *ds_action = NULL;
	dom_string *ds_charset = NULL;
	dom_string *ds_target = NULL;
	dom_string *ds_method = NULL;
	dom_string *ds_enctype = NULL;
	char *action = NULL, *charset = NULL, *target = NULL;
	form_method method;
	dom_html_form_element *formele = (dom_html_form_element *)(node);
	struct form * ret = NULL;

	/* Retrieve the attributes from the node */
	if (dom_html_form_element_get_action(formele,
			&ds_action) != DOM_NO_ERR)
		goto out;

	if (dom_html_form_element_get_accept_charset(formele,
			&ds_charset) != DOM_NO_ERR)
		goto out;

	if (dom_html_form_element_get_target(formele,
			&ds_target) != DOM_NO_ERR)
		goto out;

	if (dom_html_form_element_get_method(formele,
			&ds_method) != DOM_NO_ERR)
		goto out;

	if (dom_html_form_element_get_enctype(formele,
			&ds_enctype) != DOM_NO_ERR)
		goto out;

	/* Extract the plain attributes ready for use.  We have to do this
	 * because we cannot guarantee that the dom_strings are NULL terminated
	 * and thus we copy them.
	 */
	if (ds_action != NULL)
		action = strndup(dom_string_data(ds_action),
				 dom_string_byte_length(ds_action));

	if (ds_charset != NULL)
		charset = strndup(dom_string_data(ds_charset),
				  dom_string_byte_length(ds_charset));

	if (ds_target != NULL)
		target = strndup(dom_string_data(ds_target),
				 dom_string_byte_length(ds_target));

	/* Determine the method */
	method = method_GET;
	if (ds_method != NULL) {
		if (dom_string_caseless_lwc_isequal(ds_method,
				corestring_lwc_post)) {
			method = method_POST_URLENC;
			if (ds_enctype != NULL) {
				if (dom_string_caseless_lwc_isequal(ds_enctype,
					corestring_lwc_multipart_form_data)) {

					method = method_POST_MULTIPART;
				}
			}
		}
	}

	/* Construct the form object */
	ret = form_new(node, action, target, method, charset, docenc);

out:
	if (ds_action != NULL)
		dom_string_unref(ds_action);
	if (ds_charset != NULL)
		dom_string_unref(ds_charset);
	if (ds_target != NULL)
		dom_string_unref(ds_target);
	if (ds_method != NULL)
		dom_string_unref(ds_method);
	if (ds_enctype != NULL)
		dom_string_unref(ds_enctype);
	if (action != NULL)
		free(action);
	if (charset != NULL)
		free(charset);
	if (target != NULL)
		free(target);
	return ret;
}

/* documented in html_internal.h */
struct form *html_forms_get_forms(const char *docenc, dom_html_document *doc)
{
	dom_html_collection *forms;
	struct form *ret = NULL, *newf;
	dom_node *node;
	unsigned long n;
	uint32_t nforms;

	if (doc == NULL)
		return NULL;

	/* Attempt to build a set of all the forms */
	if (dom_html_document_get_forms(doc, &forms) != DOM_NO_ERR)
		return NULL;

	/* Count the number of forms so we can iterate */
	if (dom_html_collection_get_length(forms, &nforms) != DOM_NO_ERR)
		goto out;

	/* Iterate the forms collection, making form structs for returning */
	for (n = 0; n < nforms; ++n) {
		if (dom_html_collection_item(forms, n, &node) != DOM_NO_ERR) {
			goto out;
		}
		newf = parse_form_element(docenc, node);
		dom_node_unref(node);
		if (newf == NULL) {
			goto err;
		}
		newf->prev = ret;
		ret = newf;
	}

	/* All went well */
	goto out;
err:
	while (ret != NULL) {
		struct form *prev = ret->prev;
		/* Destroy ret */
		free(ret);
		ret = prev;
	}
out:
	/* Finished with the collection, return it */
	dom_html_collection_unref(forms);

	return ret;
}

static struct form *
find_form(struct form *forms, dom_html_form_element *form)
{
	while (forms != NULL) {
		if (forms->node == form)
			break;
		forms = forms->prev;
	}

	return forms;
}


/**
 * The form struct for a form element, made on demand if there is none.
 *
 * html_forms_get_forms() runs once, during conversion, so the only forms in
 * html_content::forms are the ones the parser produced. An application that
 * builds its login form in script -- Telegram Web, and every framework-driven
 * page like it -- creates the <form> long after that, and its controls then
 * had no owning form: clicking the submit button set no ACTION_SUBMIT, so the
 * `submit` event the page listens for was never fired and the button did
 * nothing at all. Register such a form the first time a control inside it is
 * built, with the same absolute action and document charset that conversion
 * would have given it.
 *
 * \param htmlc  the content the form belongs to
 * \param node   the form element
 * eturn the form, or NULL on error
 */
/**
 * The form element a control belongs to, when libdom does not know.
 *
 * libdom only ever fills in a control's form owner from the HTML parser
 * (bindings/hubbub/parser.c), so a control that script created --
 * document.createElement("button") appended into a <form> -- reports no form
 * at all, however deep inside one it sits. Recover the owner the way the spec
 * defines it: the `form` attribute names one by id, otherwise it is the
 * nearest ancestor form element.
 *
 * \param node  the control element
 * eturn the owning form element, referenced, or NULL if there is none
 */
static dom_html_form_element *nsk_owner_form(dom_node *node)
{
	dom_html_form_element *form = NULL;
	dom_string *ds_id = NULL;
	dom_node *n;

	/* form="<id>" wins over the tree position, and an id that names no
	 * form (or names something that is not one) means the control has no
	 * owner rather than falling back to an ancestor. */
	if (dom_element_get_attribute(node, corestring_dom_form,
				      &ds_id) == DOM_NO_ERR && ds_id != NULL) {
		dom_document *doc = NULL;
		dom_element *ele = NULL;

		if (dom_string_length(ds_id) > 0 &&
		    dom_node_get_owner_document(node, &doc) == DOM_NO_ERR &&
		    doc != NULL) {
			if (dom_document_get_element_by_id(doc, ds_id,
							   &ele) != DOM_NO_ERR) {
				ele = NULL;
			}
			dom_node_unref(doc);
		}
		dom_string_unref(ds_id);

		if (ele != NULL) {
			dom_string *tag = NULL;

			if (dom_element_get_tag_name(ele,
					&tag) == DOM_NO_ERR && tag != NULL) {
				if (dom_string_caseless_lwc_isequal(tag,
						corestring_lwc_form)) {
					form = (dom_html_form_element *) ele;
					ele = NULL;
				}
				dom_string_unref(tag);
			}
			if (ele != NULL) {
				dom_node_unref(ele);
			}
		}

		return form;
	}

	if (dom_node_get_parent_node(node, &n) != DOM_NO_ERR) {
		return NULL;
	}

	while (n != NULL) {
		dom_node_type type = DOM_ELEMENT_NODE;
		dom_string *tag = NULL;
		dom_node *parent = NULL;

		if (dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE &&
		    dom_element_get_tag_name(n, &tag) == DOM_NO_ERR &&
		    tag != NULL) {
			bool is_form = dom_string_caseless_lwc_isequal(tag,
					corestring_lwc_form);

			dom_string_unref(tag);
			if (is_form) {
				return (dom_html_form_element *) n;
			}
		}

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
			parent = NULL;
		}
		dom_node_unref(n);
		n = parent;
	}

	return NULL;
}


/* documented in html/private.h */
struct form *
nsk_form_for_node(struct html_content *htmlc, dom_html_form_element *node)
{
	struct form *f = find_form(htmlc->forms, node);
	nsurl *action = NULL;
	char *abs;

	if (f != NULL) {
		return f;
	}

	f = parse_form_element(htmlc->encoding, (dom_node *) node);
	if (f == NULL) {
		return NULL;
	}

	/* HTML5 4.10.22.3 step 9: an empty action is the document's own
	 * address. */
	if (f->action == NULL || f->action[0] == '\0') {
		nsurl *doc_addr = content_get_url(&htmlc->base);

		if (nsurl_join(htmlc->base_url, nsurl_access(doc_addr),
			       &action) != NSERROR_OK) {
			action = NULL;
		}
	} else if (nsurl_join(htmlc->base_url, f->action,
			      &action) != NSERROR_OK) {
		action = NULL;
	}

	if (action != NULL) {
		abs = strdup(nsurl_access(action));
		nsurl_unref(action);
		if (abs != NULL) {
			free(f->action);
			f->action = abs;
		}
	}

	if (f->document_charset == NULL && htmlc->encoding != NULL) {
		f->document_charset = strdup(htmlc->encoding);
	}

	/* The form outlives whatever script does to the tree next, so it has
	 * to hold the node itself: taking the element out of the document
	 * would otherwise drop the last reference and leave form->node
	 * dangling for the submit event to fire at. */
	dom_node_ref(node);
	f->script_owned = true;

	f->prev = htmlc->forms;
	htmlc->forms = f;

	return f;
}


/**
 * Undirty one control, so it reads through to its markup again.
 *
 * The value, checkedness and selectedness a script or the user set are states
 * of their own, kept beside the content attribute rather than in it; resetting
 * a control is undirtying those states, and nothing else.  Options are done
 * one by one because the select's own selectedness is only ever their sum.
 */
static void nsk_form_reset_node_dom(dom_node *n)
{
	dom_string *name = NULL;

	if (dom_node_get_node_name(n, &name) != DOM_NO_ERR || name == NULL) {
		return;
	}

	if (dom_string_caseless_lwc_isequal(name, corestring_lwc_input)) {
		dom_html_input_element_reset_value(
			(dom_html_input_element *) n);
		dom_html_input_element_reset_checked(
			(dom_html_input_element *) n);
	} else if (dom_string_caseless_lwc_isequal(name,
						   corestring_lwc_textarea)) {
		dom_html_text_area_element_reset_value(
			(dom_html_text_area_element *) n);
	} else if (dom_string_caseless_lwc_isequal(name,
						   corestring_lwc_select)) {
		dom_html_options_collection *opts = NULL;
		uint32_t i, len = 0;

		if (dom_html_select_element_get_options(
			    (dom_html_select_element *) n,
			    &opts) != DOM_NO_ERR || opts == NULL) {
			goto out;
		}

		if (dom_html_options_collection_get_length(opts, &len) !=
		    DOM_NO_ERR) {
			len = 0;
		}

		for (i = 0; i < len; i++) {
			dom_node *opt = NULL;

			if (dom_html_options_collection_item(opts, i, &opt) !=
			    DOM_NO_ERR || opt == NULL) {
				continue;
			}
			dom_html_option_element_reset_selected(
				(dom_html_option_element *) opt);
			dom_node_unref(opt);
		}

		dom_html_options_collection_unref(opts);
	}

out:
	dom_string_unref(name);
}


/* documented in html/private.h */
void nsk_form_reset_dom(dom_node *node)
{
	dom_html_collection *coll = NULL;
	uint32_t i, len = 0;

	if (dom_html_form_element_get_elements((dom_html_form_element *) node,
					       &coll) != DOM_NO_ERR ||
	    coll == NULL) {
		return;
	}

	if (dom_html_collection_get_length(coll, &len) != DOM_NO_ERR) {
		len = 0;
	}

	for (i = 0; i < len; i++) {
		dom_node *el = NULL;

		if (dom_html_collection_item(coll, i, &el) != DOM_NO_ERR ||
		    el == NULL) {
			continue;
		}
		nsk_form_reset_node_dom(el);
		dom_node_unref(el);
	}

	dom_html_collection_unref(coll);
}


static struct form_control *
parse_button_element(struct html_content *htmlc,
		     dom_html_button_element *button)
{
	struct form_control *control = NULL;
	dom_exception err;
	dom_html_form_element *form = NULL;
	dom_string *ds_type = NULL;
	dom_string *ds_value = NULL;
	dom_string *ds_name = NULL;

	err = dom_html_button_element_get_form(button, &form);
	if (err != DOM_NO_ERR)
		goto out;

	if (form == NULL)
		form = nsk_owner_form((dom_node *) button);

	err = dom_html_button_element_get_type(button, &ds_type);
	if (err != DOM_NO_ERR)
		goto out;

	if (ds_type == NULL) {
		control = form_new_control(button, GADGET_SUBMIT);
	} else {
		if (dom_string_caseless_lwc_isequal(ds_type,
				corestring_lwc_submit)) {
			control = form_new_control(button, GADGET_SUBMIT);
		} else if (dom_string_caseless_lwc_isequal(ds_type,
				corestring_lwc_reset)) {
			control = form_new_control(button, GADGET_RESET);
		} else {
			control = form_new_control(button, GADGET_BUTTON);
		}
	}

	if (control == NULL)
		goto out;

	err = dom_html_button_element_get_value(button, &ds_value);
	if (err != DOM_NO_ERR)
		goto out;
	err = dom_html_button_element_get_name(button, &ds_name);
	if (err != DOM_NO_ERR)
		goto out;

	if (ds_value != NULL) {
		control->value = strndup(
			dom_string_data(ds_value),
			dom_string_byte_length(ds_value));

		if (control->value == NULL) {
			form_free_control(control);
			control = NULL;
			goto out;
		}
	}

	if (ds_name != NULL) {
		control->name = strndup(
			dom_string_data(ds_name),
			dom_string_byte_length(ds_name));

		if (control->name == NULL) {
			form_free_control(control);
			control = NULL;
			goto out;
		}
	}

	if (form != NULL && control != NULL)
		form_add_control(nsk_form_for_node(htmlc, form), control);

out:
	if (form != NULL)
		dom_node_unref(form);
	if (ds_type != NULL)
		dom_string_unref(ds_type);
	if (ds_value != NULL)
		dom_string_unref(ds_value);
	if (ds_name != NULL)
		dom_string_unref(ds_name);

	return control;
}

static form_control_type nsk_input_gadget_type(dom_node *node);

static struct form_control *
parse_input_element(struct html_content *htmlc,
		    dom_html_input_element *input)
{
	struct form_control *control = NULL;
	dom_html_form_element *form = NULL;
	dom_string *ds_name = NULL;
	dom_string *ds_value = NULL;

	char *name = NULL;

	if (dom_html_input_element_get_form(input, &form) != DOM_NO_ERR)
		goto out;

	if (form == NULL)
		form = nsk_owner_form((dom_node *) input);

	if (dom_html_input_element_get_name(input, &ds_name) != DOM_NO_ERR)
		goto out;

	if (ds_name != NULL)
		name = strndup(dom_string_data(ds_name),
			       dom_string_byte_length(ds_name));

	control = form_new_control(input,
			nsk_input_gadget_type((dom_node *) input));

	if (control == NULL)
		goto out;

	if (name != NULL) {
		/* Hand the name string over */
		control->name = name;
		name = NULL;
	}

	if (control->type == GADGET_CHECKBOX || control->type == GADGET_RADIO) {
		bool selected;
		if (dom_html_input_element_get_checked(
			    input, &selected) == DOM_NO_ERR) {
			control->selected = selected;
		}
	}

	if (control->type == GADGET_CHECKBOX) {
		/* The third state lives on the node rather than in the DOM
		 * element, so a re-box has to fetch it back from there. */
		control->indeterminate =
				form_node_get_indeterminate((dom_node *) input);
	}

	if (control->type == GADGET_PASSWORD ||
	    control->type == GADGET_TEXTBOX) {
		int32_t maxlength;
		if (dom_html_input_element_get_max_length(
			    input, &maxlength) != DOM_NO_ERR) {
			maxlength = -1;
		}

		if (maxlength >= 0) {
			/* Got valid maxlength */
			control->maxlength = maxlength;
		} else {
			/* Input has no maxlength attr, or
			 * dom_html_input_element_get_max_length failed.
			 *
			 * Set it to something insane. */
			control->maxlength = UINT_MAX;
		}
	}

	if (control->type != GADGET_FILE && control->type != GADGET_IMAGE) {
		if (dom_html_input_element_get_value(
			    input, &ds_value) == DOM_NO_ERR) {
			if (ds_value != NULL) {
				control->value = strndup(
					dom_string_data(ds_value),
					dom_string_byte_length(ds_value));
				if (control->value == NULL) {
					form_free_control(control);
					control = NULL;
					goto out;
				}
				control->length = strlen(control->value);
			}
		}

		if (control->type == GADGET_TEXTBOX ||
				control->type == GADGET_PASSWORD) {
			if (control->value == NULL) {
				control->value = strdup("");
				if (control->value == NULL) {
					form_free_control(control);
					control = NULL;
					goto out;
				}

				control->length = 0;
			}

			control->initial_value = strdup(control->value);
			if (control->initial_value == NULL) {
				form_free_control(control);
				control = NULL;
				goto out;
			}

			control->last_synced_value = strdup(control->value);
			if (control->last_synced_value == NULL) {
				form_free_control(control);
				control = NULL;
				goto out;
			}

			control->node_value = dom_string_ref(ds_value);
		}
		/* Force the gadget and DOM to be in sync */
		form_gadget_sync_with_dom(control);
	}

	if (form != NULL && control != NULL)
		form_add_control(nsk_form_for_node(htmlc, form), control);

out:
	if (form != NULL)
		dom_node_unref(form);
	if (ds_name != NULL)
		dom_string_unref(ds_name);
	if (ds_value != NULL)
		dom_string_unref(ds_value);

	if (name != NULL)
		free(name);

	return control;
}

static struct form_control *
parse_textarea_element(struct html_content *htmlc,
		       dom_html_text_area_element *ta)
{
	struct form_control *control = NULL;
	dom_html_form_element *form = NULL;
	dom_string *ds_name = NULL;

	char *name = NULL;

	if (dom_html_text_area_element_get_form(ta, &form) != DOM_NO_ERR)
		goto out;

	if (form == NULL)
		form = nsk_owner_form((dom_node *) ta);

	if (dom_html_text_area_element_get_name(ta, &ds_name) != DOM_NO_ERR)
		goto out;

	if (ds_name != NULL)
		name = strndup(dom_string_data(ds_name),
			       dom_string_byte_length(ds_name));

	control = form_new_control(ta, GADGET_TEXTAREA);

	if (control == NULL)
		goto out;

	if (name != NULL) {
		/* Hand the name string over */
		control->name = name;
		name = NULL;
	}

	if (form != NULL && control != NULL)
		form_add_control(nsk_form_for_node(htmlc, form), control);

out:
	if (form != NULL)
		dom_node_unref(form);
	if (ds_name != NULL)
		dom_string_unref(ds_name);

	if (name != NULL)
		free(name);


	return control;
}

static struct form_control *
parse_select_element(struct html_content *htmlc,
		     dom_html_select_element *select)
{
	struct form_control *control = NULL;
	dom_html_form_element *form = NULL;
	dom_string *ds_name = NULL;

	char *name = NULL;

	if (dom_html_select_element_get_form(select, &form) != DOM_NO_ERR)
		goto out;

	if (form == NULL)
		form = nsk_owner_form((dom_node *) select);

	if (dom_html_select_element_get_name(select, &ds_name) != DOM_NO_ERR)
		goto out;

	if (ds_name != NULL)
		name = strndup(dom_string_data(ds_name),
			       dom_string_byte_length(ds_name));

	control = form_new_control(select, GADGET_SELECT);

	if (control == NULL)
		goto out;

	if (name != NULL) {
		/* Hand the name string over */
		control->name = name;
		name = NULL;
	}

	dom_html_select_element_get_multiple(select,
			&(control->data.select.multiple));

	/* Display size: what turns a dropdown into a list box (HTML "the
	 * select element", 4.10.7). `size` wins when it is greater than one;
	 * `multiple` on its own shows four rows. Anything else -- absent,
	 * zero, size="1" -- is the dropdown, which is 0 here. */
	{
		int32_t size = 0;

		if (dom_html_select_element_get_size(select, &size) !=
				DOM_NO_ERR) {
			size = 0;
		}

		if (size > 1) {
			control->rows = size;
		} else if (control->data.select.multiple) {
			control->rows = 4;
		} else {
			control->rows = 0;
		}
	}

	if (form != NULL && control != NULL)
		form_add_control(nsk_form_for_node(htmlc, form), control);

out:
	if (form != NULL)
		dom_node_unref(form);
	if (ds_name != NULL)
		dom_string_unref(ds_name);

	if (name != NULL)
		free(name);


	return control;
}


static struct form_control *
invent_fake_gadget(dom_node *node)
{
	struct form_control *ctl = form_new_control(node, GADGET_HIDDEN);
	if (ctl != NULL) {
		ctl->value = strdup("");
		ctl->initial_value = strdup("");
		ctl->name = strdup("foo");

		if (ctl->value == NULL || ctl->initial_value == NULL ||
				ctl->name == NULL) {
			form_free_control(ctl);
			ctl = NULL;
		}
	}
	return ctl;
}

/**
 * Which gadget an <input> is built as: parse_input_element() makes it from
 * this, and a type change is checked against it.
 */
static form_control_type nsk_input_gadget_type(dom_node *node)
{
	static const struct {
		lwc_string **name;
		form_control_type type;
	} map[] = {
		{ &corestring_lwc_password, GADGET_PASSWORD },
		{ &corestring_lwc_file,     GADGET_FILE     },
		{ &corestring_lwc_hidden,   GADGET_HIDDEN   },
		{ &corestring_lwc_checkbox, GADGET_CHECKBOX },
		{ &corestring_lwc_radio,    GADGET_RADIO    },
		{ &corestring_lwc_submit,   GADGET_SUBMIT   },
		{ &corestring_lwc_reset,    GADGET_RESET    },
		{ &corestring_lwc_button,   GADGET_BUTTON   },
		{ &corestring_lwc_image,    GADGET_IMAGE    },
		{ &corestring_lwc_range,    GADGET_RANGE    },
	};
	form_control_type type = GADGET_TEXTBOX;
	dom_string *ds_type = NULL;
	size_t i;

	if (dom_html_input_element_get_type((dom_html_input_element *) node,
			&ds_type) != DOM_NO_ERR || ds_type == NULL) {
		return type;
	}

	for (i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
		if (dom_string_caseless_lwc_isequal(ds_type, *map[i].name)) {
			type = map[i].type;
			break;
		}
	}

	dom_string_unref(ds_type);

	return type;
}


/**
 * Unlink a control from whichever list holds it, and free it.
 */
static void nsk_forms_drop_control(struct html_content *htmlc,
		struct form_control *ctl)
{
	if (ctl->prev != NULL) {
		ctl->prev->next = ctl->next;
	} else if (ctl->form != NULL) {
		ctl->form->controls = ctl->next;
	} else {
		htmlc->formless_controls = ctl->next;
	}

	if (ctl->next != NULL)
		ctl->next->prev = ctl->prev;

	if (ctl->form != NULL && ctl->form->last_control == ctl)
		ctl->form->last_control = ctl->prev;

	/* form_free_control() unlinks from the FORM's list (and knows nothing
	 * about the formless one, which is why the code above exists), but it
	 * never touches the box. The box tree being replaced is still the one
	 * laid out until the re-box completes, so leaving box->gadget pointing
	 * at freed memory is a use-after-free waiting for anything that paints
	 * or hit-tests in between. */
	if (ctl->box != NULL) {
		ctl->box->gadget = NULL;
		ctl->box = NULL;
	}

	form_free_control(ctl);
}


/* documented in html/private.h */
struct form_control *
html_forms_get_control_for_node(struct html_content *htmlc, dom_node *node)
{
	struct form *forms = htmlc->forms;
	struct form *f;
	struct form_control *ctl = NULL;
	struct form_control *stale = NULL;
	char *carried_value = NULL;
	dom_exception err;
	dom_string *ds_name = NULL;

	/* Step one, see if we already have a control */
	for (f = forms; f != NULL && stale == NULL; f = f->prev) {
		for (ctl = f->controls; ctl != NULL; ctl = ctl->next) {
			if (ctl->node == node) {
				stale = ctl;
				break;
			}
		}
	}
	if (stale == NULL) {
		for (ctl = htmlc->formless_controls; ctl != NULL;
				ctl = ctl->next) {
			if (ctl->node == node) {
				stale = ctl;
				break;
			}
		}
	}

	if (stale != NULL) {
		/* The gadget kind was decided by the element's `type` when
		 * the control was built, and a script may have changed it
		 * since -- `input.type = "text"` on a radio, which is what
		 * Acid3's test 43 does. Handing box_input() a radio gadget
		 * for a text field makes the text-widget setup refuse it, and
		 * the element then generates no box at all: it goes on
		 * wearing the box, and the computed style, it had as a radio.
		 * Only <input> can change kind; a <select> cannot become a
		 * <textarea>. */
		dom_string *tag = NULL;
		bool is_input = false;

		if (dom_element_get_tag_name(node, &tag) == DOM_NO_ERR &&
				tag != NULL) {
			is_input = dom_string_caseless_lwc_isequal(tag,
					corestring_lwc_input);
			dom_string_unref(tag);
		}

		if (is_input == false ||
		    nsk_input_gadget_type(node) == stale->type) {
			return stale;
		}

		/* The value is element state, not a property of the gadget
		 * kind: retyping password<->text (every "show password"
		 * toggle) must keep what the user typed. Carry the string
		 * across to the replacement; switching through file drops it,
		 * as the spec's value sanitization does. */
		if (stale->type == GADGET_TEXTBOX ||
		    stale->type == GADGET_PASSWORD) {
			carried_value = stale->value;
			stale->value = NULL;
		}

		nsk_forms_drop_control(htmlc, stale);
	}

	/* The search left `ctl` pointing at the control just retired. */
	ctl = NULL;

	/* Step two, extract the node's name so we can construct a gadget. */
	err = dom_element_get_tag_name(node, &ds_name);
	if (err == DOM_NO_ERR && ds_name != NULL) {

		/* Step three, attempt to work out what gadget to make */
		if (dom_string_caseless_lwc_isequal(ds_name,
				corestring_lwc_button)) {
			ctl = parse_button_element(htmlc,
					(dom_html_button_element *) node);
		} else if (dom_string_caseless_lwc_isequal(ds_name,
				corestring_lwc_input)) {
			ctl = parse_input_element(htmlc,
					(dom_html_input_element *) node);
		} else if (dom_string_caseless_lwc_isequal(ds_name,
				corestring_lwc_textarea)) {
			ctl = parse_textarea_element(htmlc,
					(dom_html_text_area_element *) node);
		} else if (dom_string_caseless_lwc_isequal(ds_name,
				corestring_lwc_select)) {
			ctl = parse_select_element(htmlc,
					(dom_html_select_element *) node);
		}
	}

	/* If all else fails, fake gadget time */
	if (ctl == NULL)
		ctl = invent_fake_gadget(node);

	if (carried_value != NULL) {
		if (ctl != NULL && ctl->value == NULL &&
		    (ctl->type == GADGET_TEXTBOX ||
		     ctl->type == GADGET_PASSWORD)) {
			ctl->value = carried_value;
		} else {
			free(carried_value);
		}
	}

	/* A control whose element is not in a <form> joined no control list
	 * above, so keep it here -- otherwise the next re-box would not find
	 * it and would build another one, along with another textarea widget:
	 * a leak per keystroke, an `input` event fired at every text field on
	 * the page each time (a fresh control's value starts NULL, which reads
	 * as "the value changed"), and a caret that lives on a widget no
	 * longer in the box tree. Formless inputs are ordinary on modern
	 * pages -- a search box wired up in script needs no form at all. */
	if (ctl != NULL && ctl->form == NULL) {
		/* form_free_control() unlinks a formless control through this
		 * back-pointer, so it has to be set before publishing, not
		 * later by whichever box_* function happens to run. */
		ctl->html = htmlc;
		ctl->prev = NULL;
		ctl->next = htmlc->formless_controls;
		if (ctl->next != NULL)
			ctl->next->prev = ctl;
		htmlc->formless_controls = ctl;
	}

	if (ds_name != NULL)
		dom_string_unref(ds_name);

	return ctl;
}
