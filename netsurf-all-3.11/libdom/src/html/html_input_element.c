/*
 * This file is part of libdom.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2012 Daniel Silverstone <dsilvers@netsurf-browser.org>
 */

#include <assert.h>
#include <stdlib.h>

#include <dom/html/html_input_element.h>

#include "html/html_document.h"
#include "html/html_input_element.h"

#include "core/node.h"
#include "core/attr.h"
#include "utils/utils.h"

static const struct dom_element_protected_vtable _protect_vtable = {
	{
		DOM_NODE_PROTECT_VTABLE_HTML_INPUT_ELEMENT
	},
	DOM_HTML_INPUT_ELEMENT_PROTECT_VTABLE
};

/**
 * Create a dom_html_input_element object
 *
 * \param params  The html element creation parameters
 * \param ele     The returned element object
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_html_input_element_create(
		struct dom_html_element_create_params *params,
		struct dom_html_input_element **ele)
{
	struct dom_node_internal *node;

	*ele = malloc(sizeof(dom_html_input_element));
	if (*ele == NULL)
		return DOM_NO_MEM_ERR;

	/* Set up vtables */
	node = (struct dom_node_internal *) *ele;
	node->base.vtable = &_dom_html_element_vtable;
	node->vtable = &_protect_vtable;

	return _dom_html_input_element_initialise(params, *ele);
}

/**
 * Initialise a dom_html_input_element object
 *
 * \param params  The html element creation parameters
 * \param ele     The dom_html_input_element object
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_html_input_element_initialise(
		struct dom_html_element_create_params *params,
		struct dom_html_input_element *ele)
{
	ele->form = NULL;
	ele->default_checked = false;
	ele->default_checked_set = false;
	ele->default_value = NULL;
	ele->default_value_set = false;
	ele->checked = false;
	ele->checked_set = false;
	ele->value = NULL;
	ele->value_set = false;

	return _dom_html_element_initialise(params, &ele->base);
}

/**
 * Finalise a dom_html_input_element object
 *
 * \param ele  The dom_html_input_element object
 */
void _dom_html_input_element_finalise(struct dom_html_input_element *ele)
{
	if (ele->default_value != NULL) {
		dom_string_unref(ele->default_value);
		ele->default_value = NULL;
	}

	if (ele->value != NULL) {
		dom_string_unref(ele->value);
		ele->value = NULL;
	}

	_dom_html_element_finalise(&ele->base);
}

/**
 * Destroy a dom_html_input_element object
 *
 * \param ele  The dom_html_input_element object
 */
void _dom_html_input_element_destroy(struct dom_html_input_element *ele)
{
	_dom_html_input_element_finalise(ele);
	free(ele);
}

/*-----------------------------------------------------------------------*/
/* Public APIs */

/**
 * Get the disabled property
 *
 * \param ele       The dom_html_input_element object
 * \param disabled  The returned status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_get_disabled(dom_html_input_element *ele,
		bool *disabled)
{
	return dom_html_element_get_bool_property(&ele->base, "disabled",
			SLEN("disabled"), disabled);
}

/**
 * Set the disabled property
 *
 * \param ele       The dom_html_input_element object
 * \param disabled  The status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_set_disabled(dom_html_input_element *ele,
		bool disabled)
{
	return dom_html_element_set_bool_property(&ele->base, "disabled",
			SLEN("disabled"), disabled);
}

/**
 * Get the readOnly property
 *
 * \param ele       The dom_html_input_element object
 * \param disabled  The returned status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_get_read_only(dom_html_input_element *ele,
		bool *read_only)
{
	return dom_html_element_get_bool_property(&ele->base, "readonly",
			SLEN("readonly"), read_only);
}

/**
 * Set the readOnly property
 *
 * \param ele       The dom_html_input_element object
 * \param disabled  The status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_set_read_only(dom_html_input_element *ele,
		bool read_only)
{
	return dom_html_element_set_bool_property(&ele->base, "readonly",
			SLEN("readonly"), read_only);
}

/**
 * Get the checked property
 *
 * \param ele       The dom_html_input_element object
 * \param disabled  The returned status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_get_checked(dom_html_input_element *ele,
		bool *checked)
{
	if(ele->checked_set) {
		*checked = ele->checked;
		return DOM_NO_ERR;
	}

	return dom_html_element_get_bool_property(&ele->base, "checked",
			SLEN("checked"), checked);
}

/**
 * Determine whether an input element is a radio button
 *
 * \param ele  The dom_html_input_element object
 * \return true iff the element's type attribute is (caselessly) "radio"
 */
static bool _dom_html_input_element_is_radio(dom_html_input_element *ele)
{
	dom_html_document *doc = (dom_html_document *)
			((struct dom_node_internal *) ele)->owner;
	dom_string *type = NULL;
	dom_string *radio = NULL;
	bool is_radio = false;
	dom_exception err;

	if (doc == NULL)
		return false;

	err = dom_element_get_attribute(ele, doc->memoised[hds_type], &type);
	if (err != DOM_NO_ERR || type == NULL)
		return false;

	err = dom_string_create((const uint8_t *) "radio", SLEN("radio"),
			&radio);
	if (err == DOM_NO_ERR) {
		is_radio = dom_string_caseless_isequal(type, radio);
		dom_string_unref(radio);
	}

	dom_string_unref(type);

	return is_radio;
}

/**
 * Find the form owner of an input element
 *
 * This is the parser-recorded form pointer if any, else the nearest
 * "form" ancestor element, else NULL.
 *
 * \param ele  The dom_html_input_element object
 * \return the owning node, or NULL if there is none
 */
static struct dom_node_internal *_dom_html_input_element_form_owner(
		dom_html_input_element *ele)
{
	struct dom_node_internal *n;
	dom_html_document *doc = (dom_html_document *)
			((struct dom_node_internal *) ele)->owner;

	if (ele->form != NULL)
		return (struct dom_node_internal *) ele->form;

	if (doc == NULL)
		return NULL;

	for (n = ((struct dom_node_internal *) ele)->parent;
			n != NULL; n = n->parent) {
		if (n->type == DOM_ELEMENT_NODE &&
				dom_string_caseless_isequal(n->name,
				doc->elements[DOM_HTML_ELEMENT_TYPE_FORM]))
			return n;
	}

	return NULL;
}

/**
 * Clear the checkedness of all other radio buttons in this element's group
 *
 * \param ele  The radio button which is about to become checked
 */
static void _dom_html_input_element_uncheck_radio_group(
		dom_html_input_element *ele)
{
	struct dom_node_internal *self = (struct dom_node_internal *) ele;
	dom_html_document *doc = (dom_html_document *) self->owner;
	struct dom_node_internal *owner, *root, *n;
	dom_string *name = NULL;
	dom_exception err;

	if (doc == NULL)
		return;

	if (_dom_html_input_element_is_radio(ele) == false)
		return;

	err = dom_element_get_attribute(ele, doc->memoised[hds_name], &name);
	if (err != DOM_NO_ERR || name == NULL)
		return;

	/* Radio groups are scoped to the form owner's subtree, or to the
	 * whole tree when there is no form owner */
	owner = _dom_html_input_element_form_owner(ele);
	if (owner != NULL) {
		root = owner;
	} else {
		root = self;
		while (root->parent != NULL)
			root = root->parent;
	}

	/* Depth first iteration over the subtree rooted at \c root */
	n = root;
	while (n != NULL) {
		if (n != self && n->type == DOM_ELEMENT_NODE &&
				dom_string_caseless_isequal(n->name,
				doc->elements[DOM_HTML_ELEMENT_TYPE_INPUT])) {
			dom_html_input_element *other =
					(dom_html_input_element *) n;

			if (_dom_html_input_element_form_owner(other) == owner &&
					_dom_html_input_element_is_radio(other)) {
				dom_string *other_name = NULL;

				err = dom_element_get_attribute(other,
						doc->memoised[hds_name],
						&other_name);
				if (err == DOM_NO_ERR && other_name != NULL) {
					if (dom_string_isequal(name,
							other_name)) {
						other->checked = false;
						other->checked_set = true;
					}
					dom_string_unref(other_name);
				}
			}
		}

		if (n->first_child != NULL) {
			n = n->first_child;
		} else if (n != root && n->next != NULL) {
			n = n->next;
		} else {
			/* No children and siblings */
			struct dom_node_internal *parent = n->parent;

			while (n != root && n == parent->last_child) {
				n = parent;
				parent = parent->parent;
			}

			if (n == root)
				n = NULL;
			else
				n = n->next;
		}
	}

	dom_string_unref(name);
}

/**
 * Set the checked property
 *
 * \param ele       The dom_html_input_element object
 * \param disabled  The status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_set_checked(dom_html_input_element *ele,
		bool checked)
{
	if (checked)
		_dom_html_input_element_uncheck_radio_group(ele);

	ele->checked = checked;
	ele->checked_set = true;

	return DOM_NO_ERR;
}

/**
 * Get the defaultValue property
 *
 * \param ele       The dom_html_input_element object
 * \param disabled  The returned status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_get_default_value(
	dom_html_input_element *ele, dom_string **default_value)
{
	*default_value = ele->default_value;

	if (*default_value != NULL)
		dom_string_ref(*default_value);

	return DOM_NO_ERR;
}

/**
 * Set the defaultValue property
 *
 * \param ele       The dom_html_input_element object
 * \param disabled  The status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_set_default_value(
	dom_html_input_element *ele, dom_string *default_value)
{
	if (ele->default_value != NULL)
		dom_string_unref(ele->default_value);

	ele->default_value = default_value;
	ele->default_value_set = true;

	if (ele->default_value != NULL)
		dom_string_ref(ele->default_value);

	return DOM_NO_ERR;
}

/**
 * Get the defaultChecked property
 *
 * \param ele       The dom_html_input_element object
 * \param disabled  The returned status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_get_default_checked(
	dom_html_input_element *ele, bool *default_checked)
{
	*default_checked = ele->default_checked;

	return DOM_NO_ERR;
}

/**
 * Set the defaultChecked property
 *
 * \param ele       The dom_html_input_element object
 * \param disabled  The status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_set_default_checked(
	dom_html_input_element *ele, bool default_checked)
{
	ele->default_checked = default_checked;
	ele->default_checked_set = true;

	return DOM_NO_ERR;
}

/*------------------------------------------------------------------------*/
/* The protected virtual functions */

/* The virtual function used to parse attribute value, see src/core/element.c
 * for detail */
dom_exception _dom_html_input_element_parse_attribute(dom_element *ele,
		dom_string *name, dom_string *value,
		dom_string **parsed)
{
	dom_html_input_element *input = (dom_html_input_element *)ele;
	dom_html_document *html = (dom_html_document *)(ele->base.owner);

	/** \todo Find some way to do the equiv for default_checked to be
	 * false instead of true.  Some end-tag hook in the binding perhaps?
	 */
	if (dom_string_caseless_isequal(name, html->memoised[hds_checked])) {
		if (input->default_checked_set == false) {
			input->default_checked = true;
			input->default_checked_set = true;
		}
	}

	if (dom_string_caseless_isequal(name, html->memoised[hds_value])) {
		if (input->default_value_set == false) {
			input->default_value = value;
			dom_string_ref(value);
			input->default_value_set = true;
		}
	}

	dom_string_ref(value);
	*parsed = value;

	return DOM_NO_ERR;
}

/* The virtual destroy function, see src/core/node.c for detail */
void _dom_virtual_html_input_element_destroy(dom_node_internal *node)
{
	_dom_html_input_element_destroy((struct dom_html_input_element *) node);
}

/* The virtual copy function, see src/core/node.c for detail */
dom_exception _dom_html_input_element_copy(
		dom_node_internal *old, dom_node_internal **copy)
{
	dom_html_input_element *new_node;
	dom_exception err;

	new_node = malloc(sizeof(dom_html_input_element));
	if (new_node == NULL)
		return DOM_NO_MEM_ERR;

	err = dom_html_input_element_copy_internal(old, new_node);
	if (err != DOM_NO_ERR) {
		free(new_node);
		return err;
	}

	*copy = (dom_node_internal *) new_node;

	return DOM_NO_ERR;
}

dom_exception _dom_html_input_element_copy_internal(
		dom_html_input_element *old,
		dom_html_input_element *new)
{
	dom_exception err;

	err = dom_html_element_copy_internal(old, new);
	if (err != DOM_NO_ERR) {
		return err;
	}

	/* A CLONE HAS NO FORM OWNER. The spec resets it: "form owner" is
	 * recomputed from the clone's own position once it is inserted (or
	 * from its `form` content attribute), and a node that has not been
	 * inserted anywhere has none at all.
	 *
	 * Copying the pointer instead was invisible until a component library
	 * turned up. Lit parses each template literal ONCE into a detached
	 * `<template>` -- so the HTML parser gives every control in it a form
	 * owner, the template's own `<form>` -- and then CLONES that content
	 * for every instance it stamps. Every cloned control therefore
	 * pointed at the prototype form inside the template, not at the form
	 * beside it in the shadow root.
	 *
	 * archive.org's Wayback box is that shape. Pressing Return in it
	 * submitted `FORM/TEMPLATE/` -- a form parented to a detached
	 * template, with no listeners on it -- so the `submit` event went
	 * nowhere, the component's handleSubmit() never called
	 * preventDefault(), and the browser fell through to the default
	 * action: POST to the page, because the real form deliberately has
	 * `method="post"` and no action. archive.org answered 405.
	 *
	 * NULL is not a loss of information: forms.c asks libdom first and
	 * falls back to nsk_owner_form(), which walks the ancestors exactly
	 * as the spec defines the owner -- the same path a control built by
	 * document.createElement() already took. */
	new->form = NULL;

	new->default_checked = old->default_checked;
	new->default_checked_set = old->default_checked_set;
	new->default_value = old->default_value == NULL ?
			NULL : dom_string_ref(old->default_value);
	new->default_value_set = old->default_value_set;
	new->checked = old->checked;
	new->checked_set = old->checked_set;
	new->value = old->value == NULL ?
			NULL : dom_string_ref(old->value);
	new->value_set = old->value_set;

	return DOM_NO_ERR;
}

/*-----------------------------------------------------------------------*/
/* API functions */

#define SIMPLE_GET(attr)						\
	dom_exception dom_html_input_element_get_##attr(		\
		dom_html_input_element *element,			\
		dom_string **attr)					\
	{								\
		dom_exception ret;					\
		dom_string *_memo_##attr;				\
									\
		_memo_##attr =						\
			((struct dom_html_document *)			\
			 ((struct dom_node_internal *)element)->owner)->\
			memoised[hds_##attr];				\
									\
		ret = dom_element_get_attribute(element, _memo_##attr, attr); \
									\
		return ret;						\
	}
#define SIMPLE_SET(attr)						\
dom_exception dom_html_input_element_set_##attr(			\
		dom_html_input_element *element,			\
		dom_string *attr)					\
	{								\
		dom_exception ret;					\
		dom_string *_memo_##attr;				\
									\
		_memo_##attr =						\
			((struct dom_html_document *)			\
			 ((struct dom_node_internal *)element)->owner)->\
			memoised[hds_##attr];				\
									\
		ret = dom_element_set_attribute(element, _memo_##attr, attr); \
									\
		return ret;						\
	}

#define SIMPLE_GET_SET(attr) SIMPLE_GET(attr) SIMPLE_SET(attr)

SIMPLE_GET_SET(accept);
SIMPLE_GET_SET(access_key);
SIMPLE_GET_SET(align);
SIMPLE_GET_SET(alt);
SIMPLE_GET_SET(name);
SIMPLE_GET_SET(src);
SIMPLE_GET(type);
SIMPLE_GET_SET(use_map);

/**
 * Get the value property
 *
 * Returns the element's current (dirty) value if one has been set,
 * otherwise falls back to the value attribute (the default value).
 *
 * \param element  The dom_html_input_element object
 * \param value    The returned value
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_get_value(
		dom_html_input_element *element,
		dom_string **value)
{
	dom_string *_memo_value;

	if (element->value_set) {
		*value = element->value;

		if (*value != NULL)
			dom_string_ref(*value);

		return DOM_NO_ERR;
	}

	_memo_value = ((struct dom_html_document *)
			((struct dom_node_internal *)element)->owner)->
			memoised[hds_value];

	return dom_element_get_attribute(element, _memo_value, value);
}

/**
 * Set the value property
 *
 * Stores the element's current (dirty) value; the value attribute is
 * left untouched.
 *
 * \param element  The dom_html_input_element object
 * \param value    The new value
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_set_value(
		dom_html_input_element *element,
		dom_string *value)
{
	if (value != NULL)
		dom_string_ref(value);

	if (element->value != NULL)
		dom_string_unref(element->value);

	element->value = value;
	element->value_set = true;

	return DOM_NO_ERR;
}

/**
 * Undirty the value, so it follows the value content attribute again.
 *
 * \param element  The dom_html_input_element object
 * 
eturn DOM_NO_ERR.
 */
dom_exception dom_html_input_element_reset_value(
		dom_html_input_element *element)
{
	if (element->value != NULL) {
		dom_string_unref(element->value);
		element->value = NULL;
	}

	element->value_set = false;

	return DOM_NO_ERR;
}

/**
 * Undirty the checkedness, so it follows the checked content attribute again.
 *
 * \param element  The dom_html_input_element object
 * 
eturn DOM_NO_ERR.
 */
dom_exception dom_html_input_element_reset_checked(
		dom_html_input_element *element)
{
	element->checked = false;
	element->checked_set = false;

	return DOM_NO_ERR;
}

dom_exception dom_html_input_element_get_size(
	dom_html_input_element *input, dom_ulong *size)
{
	return dom_html_element_get_dom_ulong_property(&input->base, "size",
			SLEN("size"), size);
}

dom_exception dom_html_input_element_set_size(
	dom_html_input_element *input, dom_ulong size)
{
	return dom_html_element_set_dom_ulong_property(&input->base, "size",
			SLEN("size"), size);
}
dom_exception dom_html_input_element_get_tab_index(
	dom_html_input_element *input, int32_t *tab_index)
{
	return dom_html_element_get_int32_t_property(&input->base, "tabindex",
			SLEN("tabindex"), tab_index);
}

dom_exception dom_html_input_element_set_tab_index(
	dom_html_input_element *input, uint32_t tab_index)
{
	return dom_html_element_set_int32_t_property(&input->base, "tabindex",
			SLEN("tabindex"), tab_index);
}

dom_exception dom_html_input_element_get_max_length(
	dom_html_input_element *input, int32_t *max_length)
{
	return dom_html_element_get_int32_t_property(&input->base, "maxlength",
			SLEN("maxlength"), max_length);
}

dom_exception dom_html_input_element_set_max_length(
	dom_html_input_element *input, uint32_t max_length)
{
	return dom_html_element_set_int32_t_property(&input->base, "maxlength",
			SLEN("maxlength"), max_length);
}

dom_exception dom_html_input_element_get_form(
	dom_html_input_element *input, dom_html_form_element **form)
{
	*form = input->form;

	if (*form != NULL)
		dom_node_ref(*form);

	return DOM_NO_ERR;
}

dom_exception _dom_html_input_element_set_form(
	dom_html_input_element *input, dom_html_form_element *form)
{
	input->form = form;

	return DOM_NO_ERR;
}

/**
 * Blur this control
 *
 * \param ele  The form object
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_blur(dom_html_input_element *ele)
{
	struct dom_html_document *doc =
		(dom_html_document *) dom_node_get_owner(ele);
	bool success = false;
	assert(doc != NULL);

	/** \todo Is this event (a) default (b) bubbling and (c) cancelable? */
	return _dom_dispatch_generic_event((dom_document *) doc,
					   (dom_event_target *) ele,
					   doc->memoised[hds_blur], true,
					   true, &success);
}

/**
 * Focus this control
 *
 * \param ele  The form object
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_focus(dom_html_input_element *ele)
{
	struct dom_html_document *doc =
		(dom_html_document *) dom_node_get_owner(ele);
	bool success = false;
	assert(doc != NULL);

	/** \this event doesnt bubble and is non-cancelable src:wikipedia*/
	return _dom_dispatch_generic_event((dom_document *)doc,
					   (dom_event_target *) ele,
					   doc->memoised[hds_focus], false,
					   false, &success);
}

/**
 * Select this control
 *
 * \param ele  The form object
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_select(dom_html_input_element *ele)
{
	struct dom_html_document *doc =
		(dom_html_document *) dom_node_get_owner(ele);
	bool success = false;
	assert(doc != NULL);

	/** \this event bubbles and non-cancelable src:wikipedia*/
	return _dom_dispatch_generic_event((dom_document *)doc,
					   (dom_event_target *) ele,
					   doc->memoised[hds_select], true,
					   false, &success);
}

/**
 * Click this control
 *
 * \param ele  The form object
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_input_element_click(dom_html_input_element *ele)
{
	struct dom_html_document *doc =
		(dom_html_document *) dom_node_get_owner(ele);
	bool success = false;
	dom_exception err;
	assert(doc != NULL);


	/** \This event bubbles & is cancelable src:Wikipedia*/
	err = _dom_dispatch_generic_event((dom_document *)doc,
					   (dom_event_target *) ele,
					   doc->memoised[hds_click], true,
					   true, &success);
	if(err != DOM_NO_ERR)
		return err;

	return dom_html_input_element_set_checked(ele, true);
}

