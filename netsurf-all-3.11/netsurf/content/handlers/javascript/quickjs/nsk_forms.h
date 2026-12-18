/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 */

/**
 * \file
 * Constraint validation, shared by every form-control binding.
 *
 * html.idl has declared willValidate/validity/validationMessage/checkValidity
 * on six interfaces since forever, but nothing implemented them: nsgenbind
 * emitted stubs that push nothing, so `validity` read back as undefined while
 * `'validity' in element` answered true. That is the worst possible shape for
 * feature detection -- html5test's `input type=url` probe took it, dereferenced
 * `element.validity.valid` and threw, which aborted its whole run.
 */

#ifndef NETSURF_JAVASCRIPT_QUICKJS_NSK_FORMS_H_
#define NETSURF_JAVASCRIPT_QUICKJS_NSK_FORMS_H_

#include <stdbool.h>
#include <dom/dom.h>

#include "javascript/quickjs/qjs.h"

/* ---- content attribute reflection -------------------------------------- */

/* The IDL attributes these back (min, max, step, pattern, required...) were
 * stubs too, which is its own half of the same bug: html5test sets
 * `element.min = 40` and then expects rangeUnderflow to notice. */

/** push a string attribute's value, "" when absent */
JSValue nsk_reflect_str_get(JSContext *ctx, dom_node *node,
			      const char *attr);
/** set a string attribute from stack index 0 */
JSValue nsk_reflect_str_set(JSContext *ctx, dom_node *node,
			      const char *attr,
		JSValueConst v);
/** push whether a boolean attribute is present */
JSValue nsk_reflect_bool_get(JSContext *ctx, dom_node *node,
			       const char *attr);
/** add or remove a boolean attribute from stack index 0 */
JSValue nsk_reflect_bool_set(JSContext *ctx, dom_node *node,
			       const char *attr,
		JSValueConst v);
/** push a long attribute's value, or `dflt` when absent or malformed */
JSValue nsk_reflect_long_get(JSContext *ctx, dom_node *node,
			       const char *attr, long dflt);
/** set a long attribute from stack index 0 */
JSValue nsk_reflect_long_set(JSContext *ctx, dom_node *node,
			       const char *attr,
		JSValueConst v);

/**
 * Push the form an element belongs to, or null.
 *
 * Two ways to belong: a form="" attribute naming the form's id, or being
 * inside one.  The attribute wins, and it wins even when the element is
 * inside a different form -- which is the whole reason the attribute exists.
 *
 * libdom has a typed get_form() on the few controls it models, but fieldset,
 * object and output are not among them, and all of them answer the same
 * question.
 */
JSValue nsk_form_owner(JSContext *ctx, dom_node *node);

/**
 * Push the listed form controls descending from an element, in tree order.
 *
 * This is fieldset.elements.  A plain array, like the other collections in
 * this port.
 */
JSValue nsk_listed_elements(JSContext *ctx, dom_node *node);

/* ---- constraint validation --------------------------------------------- */

/** is this control a candidate for constraint validation? */
bool nsk_will_validate(dom_node *node);

/** push a ValidityState-shaped object for this control */
JSValue nsk_push_validity(JSContext *ctx, dom_node *node);

/** push the validation message, "" when the control is valid or barred */
JSValue nsk_push_validation_message(JSContext *ctx, dom_node *node);

/** does this control satisfy its constraints? true when barred */
bool nsk_control_is_valid(JSContext *ctx, dom_node *node);

/**
 * Does this control have a range limit at all, and is its value outside it?
 *
 * The pair behind :in-range / :out-of-range, which are defined only for
 * controls that carry a min or a max: a control with neither matches
 * neither selector, so "in range" cannot be the default answer.
 */
bool nsk_has_range_limits(JSContext *ctx, dom_node *node, bool *outside);

/**
 * Does the control's value fail its `pattern`? False when there is no
 * pattern, no value, or the pattern does not compile.
 *
 * Split out from the ValidityState above because the CSS side needs it on its
 * own: `:invalid` can answer everything else without the script engine, but a
 * regular expression has to go through the engine's own RegExp.
 */
bool nsk_pattern_mismatch(JSContext *ctx, dom_node *node);

/** checkValidity()/reportValidity() for one control: fires "invalid" */
JSValue nsk_check_validity(JSContext *ctx, dom_node *node);

/** checkValidity()/reportValidity() for a form: every control, no short cut */
JSValue nsk_form_check_validity(JSContext *ctx, dom_node *form);

/** setCustomValidity(): "" clears it */
JSValue nsk_set_custom_validity(JSContext *ctx, dom_node *node, JSValueConst v);

/** the value an <input type=number|range> setter should actually store.
 *
 * Returns the sanitised string in `out` (borrowed from `in` or a static "").
 * The value sanitisation algorithm is why `input.value = "foobar"` reads back
 * as "" on a number field in every real browser. */
const char *nsk_input_sanitise(dom_node *node, const char *in, size_t inlen,
			       size_t *outlen);

#endif
