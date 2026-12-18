/*
 * This file is part of libdom.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2012 Daniel Silverstone <dsilvers@netsurf-browser.org>
 */

#include <assert.h>
#include <stdlib.h>

#include <dom/html/html_text_area_element.h>

#include "html/html_document.h"
#include "html/html_text_area_element.h"

#include "core/node.h"
#include "core/attr.h"
#include "utils/utils.h"

static const struct dom_element_protected_vtable _protect_vtable = {
	{
		DOM_NODE_PROTECT_VTABLE_HTML_TEXT_AREA_ELEMENT
	},
	DOM_HTML_TEXT_AREA_ELEMENT_PROTECT_VTABLE
};

/**
 * Create a dom_html_text_area_element object
 *
 * \param params  The html element creation parameters
 * \param ele     The returned element object
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_html_text_area_element_create(
		struct dom_html_element_create_params *params,
		struct dom_html_text_area_element **ele)
{
	struct dom_node_internal *node;

	*ele = malloc(sizeof(dom_html_text_area_element));
	if (*ele == NULL)
		return DOM_NO_MEM_ERR;

	/* Set up vtables */
	node = (struct dom_node_internal *) *ele;
	node->base.vtable = &_dom_html_element_vtable;
	node->vtable = &_protect_vtable;

	return _dom_html_text_area_element_initialise(params, *ele);
}

/**
 * Initialise a dom_html_text_area_element object
 *
 * \param params  The html element creation parameters
 * \param ele     The dom_html_text_area_element object
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception _dom_html_text_area_element_initialise(
		struct dom_html_element_create_params *params,
		struct dom_html_text_area_element *ele)
{
	ele->form = NULL;
	ele->default_value = NULL;
	ele->default_value_set = false;
	ele->value = NULL;
	ele->value_set = false;

	return _dom_html_element_initialise(params, &ele->base);
}

/**
 * Finalise a dom_html_text_area_element object
 *
 * \param ele  The dom_html_text_area_element object
 */
void _dom_html_text_area_element_finalise(struct dom_html_text_area_element *ele)
{
	if (ele->default_value != NULL) {
		dom_string_unref(ele->default_value);
		ele->default_value = NULL;
		ele->default_value_set = false;
	}

	if (ele->value != NULL) {
		dom_string_unref(ele->value);
		ele->value = NULL;
		ele->value_set = false;
	}

	_dom_html_element_finalise(&ele->base);
}

/**
 * Destroy a dom_html_text_area_element object
 *
 * \param ele  The dom_html_text_area_element object
 */
void _dom_html_text_area_element_destroy(struct dom_html_text_area_element *ele)
{
	_dom_html_text_area_element_finalise(ele);
	free(ele);
}

/*-----------------------------------------------------------------------*/
/* Public APIs */

/**
 * Get the disabled property
 *
 * \param ele       The dom_html_text_area_element object
 * \param disabled  The returned status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_text_area_element_get_disabled(dom_html_text_area_element *ele,
		bool *disabled)
{
	return dom_html_element_get_bool_property(&ele->base, "disabled",
			SLEN("disabled"), disabled);
}

/**
 * Set the disabled property
 *
 * \param ele       The dom_html_text_area_element object
 * \param disabled  The status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_text_area_element_set_disabled(dom_html_text_area_element *ele,
		bool disabled)
{
	return dom_html_element_set_bool_property(&ele->base, "disabled",
			SLEN("disabled"), disabled);
}

/**
 * Get the readOnly property
 *
 * \param ele       The dom_html_text_area_element object
 * \param disabled  The returned status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_text_area_element_get_read_only(dom_html_text_area_element *ele,
		bool *read_only)
{
	return dom_html_element_get_bool_property(&ele->base, "readonly",
			SLEN("readonly"), read_only);
}

/**
 * Set the readOnly property
 *
 * \param ele       The dom_html_text_area_element object
 * \param disabled  The status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_text_area_element_set_read_only(dom_html_text_area_element *ele,
		bool read_only)
{
	return dom_html_element_set_bool_property(&ele->base, "readonly",
			SLEN("readonly"), read_only);
}

/**
 * Get the defaultValue property
 *
 * \param ele       The dom_html_text_area_element object
 * \param disabled  The returned status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_text_area_element_get_default_value(
	dom_html_text_area_element *ele, dom_string **default_value)
{
	dom_exception err;

	if (ele->default_value_set == false) {
		err = dom_node_get_text_content((dom_node *)ele,
						&ele->default_value);
		if (err == DOM_NO_ERR) {
			ele->default_value_set = true;
		}
	}

	*default_value = ele->default_value;

	if (*default_value != NULL)
		dom_string_ref(*default_value);

	return DOM_NO_ERR;
}

/**
 * Set the defaultValue property
 *
 * \param ele       The dom_html_text_area_element object
 * \param disabled  The status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_text_area_element_set_default_value(
	dom_html_text_area_element *ele, dom_string *default_value)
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
 * Get the value property
 *
 * \param ele       The dom_html_text_area_element object
 * \param disabled  The returned status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_text_area_element_get_value(
	dom_html_text_area_element *ele, dom_string **value)
{
	dom_exception err;

	if (ele->value_set == false) {
		err = dom_node_get_text_content((dom_node *)ele,
						&ele->value);
		if (err == DOM_NO_ERR) {
			/* Capture the default the first time anything reads
			 * the value, which is what reset_value() relies on.
			 *
			 * The flag used to be set immediately ABOVE this
			 * test, which made the test unreachable: the element
			 * was marked as having a captured default while
			 * default_value stayed NULL, so a later reset put
			 * NULL back and the textarea came out empty instead
			 * of holding its markup. (hosttools/domtest.c) */
			if (ele->default_value_set == false) {
				ele->default_value_set = true;
				ele->default_value = ele->value;
				dom_string_ref(ele->default_value);
			}
		}
	}

	*value = ele->value;

	if (*value != NULL)
		dom_string_ref(*value);

	return DOM_NO_ERR;
}

/**
 * Set the value property
 *
 * \param ele       The dom_html_text_area_element object
 * \param disabled  The status
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_text_area_element_set_value(
	dom_html_text_area_element *ele, dom_string *value)
{
	dom_exception err;

	if (ele->default_value_set == false) {
		err = dom_node_get_text_content((dom_node *)ele,
						&ele->default_value);
		if (err == DOM_NO_ERR) {
			ele->default_value_set = true;
		}
	}

	if (ele->value != NULL)
		dom_string_unref(ele->value);

	ele->value = value;
	ele->value_set = true;

	if (ele->value != NULL)
		dom_string_ref(ele->value);

	return dom_node_set_text_content((dom_node *)ele, ele->value);
}

/**
 * Undirty the value, putting the element's text content back to the markup.
 *
 * \param ele  The dom_html_text_area_element object
 * 
eturn DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_text_area_element_reset_value(
	dom_html_text_area_element *ele)
{
	dom_exception err;

	/* Nothing was ever typed or assigned, so the text content already is
	 * the default.  Rewriting it would be a no-op the DOM cannot see as
	 * one: it replaces the text node, and every mutation listener -- the
	 * re-box schedule included -- fires for a reset that changed nothing.
	 */
	if (ele->value_set == false) {
		return DOM_NO_ERR;
	}

	/* The default is captured the first time anything asks for it, which
	 * may be now: before that the text content still *is* the default. */
	if (ele->default_value_set == false) {
		err = dom_node_get_text_content((dom_node *)ele,
						&ele->default_value);
		if (err != DOM_NO_ERR) {
			return err;
		}
		ele->default_value_set = true;
	}

	if (ele->value != NULL) {
		dom_string_unref(ele->value);
		ele->value = NULL;
	}

	ele->value_set = false;

	return dom_node_set_text_content((dom_node *)ele, ele->default_value);
}

/*------------------------------------------------------------------------*/
/* The protected virtual functions */

/* The virtual function used to parse attribute value, see src/core/element.c
 * for detail */
dom_exception _dom_html_text_area_element_parse_attribute(dom_element *ele,
		dom_string *name, dom_string *value,
		dom_string **parsed)
{
	UNUSED(ele);
	UNUSED(name);

	dom_string_ref(value);
	*parsed = value;

	return DOM_NO_ERR;
}

/* The virtual destroy function, see src/core/node.c for detail */
void _dom_virtual_html_text_area_element_destroy(dom_node_internal *node)
{
	_dom_html_text_area_element_destroy((struct dom_html_text_area_element *) node);
}

/* The virtual copy function, see src/core/node.c for detail */
dom_exception _dom_html_text_area_element_copy(
		dom_node_internal *old, dom_node_internal **copy)
{
	dom_html_text_area_element *new_node;
	dom_exception err;

	new_node = malloc(sizeof(dom_html_text_area_element));
	if (new_node == NULL)
		return DOM_NO_MEM_ERR;

	err = dom_html_text_area_element_copy_internal(old, new_node);
	if (err != DOM_NO_ERR) {
		free(new_node);
		return err;
	}

	*copy = (dom_node_internal *) new_node;

	return DOM_NO_ERR;
}

dom_exception _dom_html_text_area_element_copy_internal(
		dom_html_text_area_element *old,
		dom_html_text_area_element *new)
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

	new->default_value = dom_string_ref(old->default_value);
	new->default_value_set = old->default_value_set;
	new->value = dom_string_ref(old->value);
	new->value_set = old->value_set;

	return DOM_NO_ERR;
}

/*-----------------------------------------------------------------------*/
/* API functions */

#define SIMPLE_GET(attr)						\
	dom_exception dom_html_text_area_element_get_##attr(		\
		dom_html_text_area_element *element,			\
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
dom_exception dom_html_text_area_element_set_##attr(			\
		dom_html_text_area_element *element,			\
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

SIMPLE_GET_SET(access_key);
SIMPLE_GET_SET(name);

dom_exception dom_html_text_area_element_get_type(
	dom_html_text_area_element *text_area, dom_string **type)
{
	dom_html_document *html = (dom_html_document *)
		((dom_node_internal *)text_area)->owner;

	*type = html->memoised[hds_textarea];
	dom_string_ref(*type);

	return DOM_NO_ERR;
}

dom_exception dom_html_text_area_element_get_tab_index(
	dom_html_text_area_element *text_area, int32_t *tab_index)
{
	return dom_html_element_get_int32_t_property(&text_area->base, "tabindex",
			SLEN("tabindex"), tab_index);
}

dom_exception dom_html_text_area_element_set_tab_index(
	dom_html_text_area_element *text_area, uint32_t tab_index)
{
	return dom_html_element_set_int32_t_property(&text_area->base, "tabindex",
			SLEN("tabindex"), tab_index);
}

dom_exception dom_html_text_area_element_get_cols(
	dom_html_text_area_element *text_area, int32_t *cols)
{
	return dom_html_element_get_int32_t_property(&text_area->base, "cols",
			SLEN("cols"), cols);
}

dom_exception dom_html_text_area_element_set_cols(
	dom_html_text_area_element *text_area, uint32_t cols)
{
	return dom_html_element_set_int32_t_property(&text_area->base, "cols",
			SLEN("cols"), cols);
}

dom_exception dom_html_text_area_element_get_rows(
	dom_html_text_area_element *text_area, int32_t *rows)
{
	return dom_html_element_get_int32_t_property(&text_area->base, "rows",
			SLEN("rows"), rows);
}

dom_exception dom_html_text_area_element_set_rows(
	dom_html_text_area_element *text_area, uint32_t rows)
{
	return dom_html_element_set_int32_t_property(&text_area->base, "rows",
			SLEN("rows"), rows);
}

dom_exception dom_html_text_area_element_get_form(
	dom_html_text_area_element *text_area, dom_html_form_element **form)
{
	*form = text_area->form;

	if (*form != NULL)
		dom_node_ref(*form);

	return DOM_NO_ERR;
}

dom_exception _dom_html_text_area_element_set_form(
	dom_html_text_area_element *text_area, dom_html_form_element *form)
{
	text_area->form = form;

	return DOM_NO_ERR;
}

/**
 * Blur this control
 *
 * \param ele  The form object
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_text_area_element_blur(dom_html_text_area_element *ele)
{
	struct dom_html_document *doc =
		(dom_html_document *) dom_node_get_owner(ele);
	bool success = false;
	assert(doc != NULL);

	/* This event does not bubble & is Non-cancellable. Mentioned in w3 specs. More research is needed to prove why. */
	return _dom_dispatch_generic_event((dom_document *) doc,
					   (dom_event_target *) ele,
					   doc->memoised[hds_blur], false,
					   false, &success);
}

/**
 * Focus this control
 *
 * \param ele  The form object
 * \return DOM_NO_ERR on success, appropriate dom_exception on failure.
 */
dom_exception dom_html_text_area_element_focus(dom_html_text_area_element *ele)
{
	struct dom_html_document *doc =
		(dom_html_document *) dom_node_get_owner(ele);
	bool success = false;
	assert(doc != NULL);

	/* This event does not bubble & is Non-cancellable. Mentioned in w3 specs. More research is needed to prove why. */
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
dom_exception dom_html_text_area_element_select(dom_html_text_area_element *ele)
{
	struct dom_html_document *doc =
		(dom_html_document *) dom_node_get_owner(ele);
	bool success = false;
	assert(doc != NULL);

	/* This event bubbles & is non-cancelable. Mentioned in w3 specs. More research is needed to prove why. */
	return _dom_dispatch_generic_event((dom_document *)doc,
					   (dom_event_target *) ele,
					   doc->memoised[hds_select], true,
					   false, &success);
}
