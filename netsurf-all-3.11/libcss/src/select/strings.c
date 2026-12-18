/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include <libwapcaplet/libwapcaplet.h>

#include "select/strings.h"
#include "utils/utils.h"

css_error css_select_strings_intern(css_select_strings *str)
{
	lwc_error error;

	/* Universal selector */
	error = lwc_intern_string("*", SLEN("*"), &str->universal);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	/* Pseudo classes */
	error = lwc_intern_string(
			"first-child", SLEN("first-child"),
			&str->first_child);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"link", SLEN("link"),
			&str->link);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"visited", SLEN("visited"),
			&str->visited);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"hover", SLEN("hover"),
			&str->hover);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"active", SLEN("active"),
			&str->active);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"focus", SLEN("focus"),
			&str->focus);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"nth-child", SLEN("nth-child"),
			&str->nth_child);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"nth-last-child", SLEN("nth-last-child"),
			&str->nth_last_child);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"nth-of-type", SLEN("nth-of-type"),
			&str->nth_of_type);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"nth-last-of-type", SLEN("nth-last-of-type"),
			&str->nth_last_of_type);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"last-child", SLEN("last-child"),
			&str->last_child);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"first-of-type", SLEN("first-of-type"),
			&str->first_of_type);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"last-of-type", SLEN("last-of-type"),
			&str->last_of_type);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"only-child", SLEN("only-child"),
			&str->only_child);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"only-of-type", SLEN("only-of-type"),
			&str->only_of_type);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"root", SLEN("root"),
			&str->root);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"empty", SLEN("empty"),
			&str->empty);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"target", SLEN("target"),
			&str->target);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"lang", SLEN("lang"),
			&str->lang);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"enabled", SLEN("enabled"),
			&str->enabled);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"disabled", SLEN("disabled"),
			&str->disabled);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"checked", SLEN("checked"),
			&str->checked);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"has", SLEN("has"),
			&str->has);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"any-link", SLEN("any-link"),
			&str->any_link);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"scope", SLEN("scope"),
			&str->scope);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"default", SLEN("default"),
			&str->dflt);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"indeterminate", SLEN("indeterminate"),
			&str->indeterminate);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"placeholder-shown", SLEN("placeholder-shown"),
			&str->placeholder_shown);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"required", SLEN("required"),
			&str->required);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"optional", SLEN("optional"),
			&str->optional);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"read-only", SLEN("read-only"),
			&str->read_only);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"read-write", SLEN("read-write"),
			&str->read_write);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"valid", SLEN("valid"),
			&str->valid);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"invalid", SLEN("invalid"),
			&str->invalid);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"in-range", SLEN("in-range"),
			&str->in_range);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"out-of-range", SLEN("out-of-range"),
			&str->out_of_range);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"user-valid", SLEN("user-valid"),
			&str->user_valid);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"user-invalid", SLEN("user-invalid"),
			&str->user_invalid);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"open", SLEN("open"),
			&str->open);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"focus-within", SLEN("focus-within"),
			&str->focus_within);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"focus-visible", SLEN("focus-visible"),
			&str->focus_visible);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"dir", SLEN("dir"),
			&str->dir);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"defined", SLEN("defined"),
			&str->defined);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"popover-open", SLEN("popover-open"),
			&str->popover_open);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	/* Pseudo elements */
	error = lwc_intern_string(
			"first-line", SLEN("first-line"),
			&str->first_line);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"first-letter", SLEN("first-letter"),
			&str->first_letter);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"before", SLEN("before"),
			&str->before);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"after", SLEN("after"),
			&str->after);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"placeholder", SLEN("placeholder"),
			&str->placeholder);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"width", SLEN("width"),
			&str->width);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"height", SLEN("height"),
			&str->height);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"prefers-color-scheme", SLEN("prefers-color-scheme"),
			&str->prefers_color_scheme);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"color", SLEN("color"),
			&str->color);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"monochrome", SLEN("monochrome"),
			&str->monochrome);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"pointer", SLEN("pointer"),
			&str->pointer);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"any-pointer", SLEN("any-pointer"),
			&str->any_pointer);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"any-hover", SLEN("any-hover"),
			&str->any_hover);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	error = lwc_intern_string(
			"fine", SLEN("fine"),
			&str->fine);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	/* Internal marker the client's `::slotted()` rewrite appends to the
	 * slotted compound, so that selection can tell those rules apart
	 * from a shadow sheet's ordinary rules. Never written by authors:
	 * the '-' prefix parses as a vendor pseudo-class. */
	error = lwc_intern_string(
			"-ns-slotted", SLEN("-ns-slotted"),
			&str->ns_slotted);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	/* The same idea for `:host`. The client used to rewrite it to
	 * `[data-ns-shadow="<id>"]`, which baked the tree's id into the
	 * SHEET TEXT -- so two components shipping byte-identical CSS
	 * compiled to two different sheets and neither the compiled-sheet
	 * cache nor the duplicate drop could see they were the same. On
	 * ibm.com thirteen shadow trees shared one 716KB sheet and it was
	 * parsed thirteen times, 1.4MB of compiled rules each.
	 *
	 * The marker carries no id: it asks whether the node hosts the tree
	 * whose sheet is being matched, which is what the attribute compare
	 * was doing anyway (see node_host_scope). */
	error = lwc_intern_string(
			"-ns-host", SLEN("-ns-host"),
			&str->ns_host);
	if (error != lwc_error_ok)
		return css_error_from_lwc_error(error);

	return CSS_OK;
}

void css_select_strings_unref(css_select_strings *str)
{
	if (str->universal != NULL)
		lwc_string_unref(str->universal);
	if (str->first_child != NULL)
		lwc_string_unref(str->first_child);
	if (str->link != NULL)
		lwc_string_unref(str->link);
	if (str->visited != NULL)
		lwc_string_unref(str->visited);
	if (str->hover != NULL)
		lwc_string_unref(str->hover);
	if (str->active != NULL)
		lwc_string_unref(str->active);
	if (str->focus != NULL)
		lwc_string_unref(str->focus);
	if (str->nth_child != NULL)
		lwc_string_unref(str->nth_child);
	if (str->nth_last_child != NULL)
		lwc_string_unref(str->nth_last_child);
	if (str->nth_of_type != NULL)
		lwc_string_unref(str->nth_of_type);
	if (str->nth_last_of_type != NULL)
		lwc_string_unref(str->nth_last_of_type);
	if (str->last_child != NULL)
		lwc_string_unref(str->last_child);
	if (str->first_of_type != NULL)
		lwc_string_unref(str->first_of_type);
	if (str->last_of_type != NULL)
		lwc_string_unref(str->last_of_type);
	if (str->only_child != NULL)
		lwc_string_unref(str->only_child);
	if (str->only_of_type != NULL)
		lwc_string_unref(str->only_of_type);
	if (str->root != NULL)
		lwc_string_unref(str->root);
	if (str->empty != NULL)
		lwc_string_unref(str->empty);
	if (str->target != NULL)
		lwc_string_unref(str->target);
	if (str->lang != NULL)
		lwc_string_unref(str->lang);
	if (str->enabled != NULL)
		lwc_string_unref(str->enabled);
	if (str->disabled != NULL)
		lwc_string_unref(str->disabled);
	if (str->checked != NULL)
		lwc_string_unref(str->checked);
	if (str->has != NULL)
		lwc_string_unref(str->has);
	if (str->any_link != NULL)
		lwc_string_unref(str->any_link);
	if (str->scope != NULL)
		lwc_string_unref(str->scope);
	if (str->dflt != NULL)
		lwc_string_unref(str->dflt);
	if (str->indeterminate != NULL)
		lwc_string_unref(str->indeterminate);
	if (str->placeholder_shown != NULL)
		lwc_string_unref(str->placeholder_shown);
	if (str->required != NULL)
		lwc_string_unref(str->required);
	if (str->optional != NULL)
		lwc_string_unref(str->optional);
	if (str->read_only != NULL)
		lwc_string_unref(str->read_only);
	if (str->read_write != NULL)
		lwc_string_unref(str->read_write);
	if (str->valid != NULL)
		lwc_string_unref(str->valid);
	if (str->invalid != NULL)
		lwc_string_unref(str->invalid);
	if (str->in_range != NULL)
		lwc_string_unref(str->in_range);
	if (str->out_of_range != NULL)
		lwc_string_unref(str->out_of_range);
	if (str->user_valid != NULL)
		lwc_string_unref(str->user_valid);
	if (str->user_invalid != NULL)
		lwc_string_unref(str->user_invalid);
	if (str->open != NULL)
		lwc_string_unref(str->open);
	if (str->focus_within != NULL)
		lwc_string_unref(str->focus_within);
	if (str->focus_visible != NULL)
		lwc_string_unref(str->focus_visible);
	if (str->dir != NULL)
		lwc_string_unref(str->dir);
	if (str->defined != NULL)
		lwc_string_unref(str->defined);
	if (str->popover_open != NULL)
		lwc_string_unref(str->popover_open);
	if (str->first_line != NULL)
		lwc_string_unref(str->first_line);
	if (str->first_letter != NULL)
		lwc_string_unref(str->first_letter);
	if (str->before != NULL)
		lwc_string_unref(str->before);
	if (str->after != NULL)
		lwc_string_unref(str->after);
	if (str->placeholder != NULL)
		lwc_string_unref(str->placeholder);

	if (str->width != NULL)
		lwc_string_unref(str->width);
	if (str->height != NULL)
		lwc_string_unref(str->height);
	if (str->prefers_color_scheme != NULL)
		lwc_string_unref(str->prefers_color_scheme);
	if (str->monochrome != NULL)
		lwc_string_unref(str->monochrome);
	if (str->ns_slotted != NULL)
		lwc_string_unref(str->ns_slotted);
	if (str->ns_host != NULL)
		lwc_string_unref(str->ns_host);
	if (str->color != NULL)
		lwc_string_unref(str->color);
	if (str->pointer != NULL)
		lwc_string_unref(str->pointer);
	if (str->any_pointer != NULL)
		lwc_string_unref(str->any_pointer);
	if (str->any_hover != NULL)
		lwc_string_unref(str->any_hover);
	if (str->fine != NULL)
		lwc_string_unref(str->fine);
}
