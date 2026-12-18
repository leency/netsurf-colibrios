/*
 * Copyright 2026 NetSurf Browser Project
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
 */

/**
 * \file
 * Rule feature set implementation (see style_features.h).
 *
 * Names are interned lwc strings, so membership is pointer identity and the
 * sets are open-addressed pointer hash sets. Every stored string is
 * referenced: the sheets that own them can be destroyed and rebuilt (late
 * stylesheets do exactly that) while the set lives on.
 *
 * Case: HTML attribute names and selectors are lowercased by their parsers,
 * and class/id matching is case-sensitive in standards mode. Quirks-mode
 * documents match classes caselessly, which pointer identity cannot see, so
 * for them the set is not built and queries stay conservative.
 */

#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#include <dom/dom.h>
#include <libcss/libcss.h>

#include "utils/corestrings.h"
#include "utils/errors.h"
#include "utils/nsurl.h"
#include "netsurf/types.h"
#include "netsurf/content_type.h"
#include "content/content_protected.h"

#include "html/private.h"
#include "html/style_features.h"

struct nsk_lwc_set {
	lwc_string **slot;	/**< referenced entries, NULL = empty */
	size_t cap;		/**< capacity, power of two */
	size_t n;		/**< entries used */
};

/** One `[class<op>=<pat>]` selector. */
struct nsk_class_attr_pat {
	lwc_string *pat;	/**< referenced */
	css_selector_attr_match op;
};

/** A plain growable array, not a hash set: these are counted in single
 * digits on real sheets, and every query walks all of them anyway. */
struct nsk_class_attr_pats {
	struct nsk_class_attr_pat *v;
	size_t n, cap;
	bool oom;		/**< an insert failed: answer conservatively */
};

/**
 * Append a pattern, ignoring exact duplicates.
 */
static bool pats_insert(struct nsk_class_attr_pats *p, lwc_string *pat,
		css_selector_attr_match op)
{
	size_t i;

	if (pat == NULL)
		return true;

	for (i = 0; i < p->n; i++) {
		if (p->v[i].pat == pat && p->v[i].op == op)
			return true;
	}

	if (p->n == p->cap) {
		size_t cap = p->cap ? p->cap * 2 : 8;
		struct nsk_class_attr_pat *v;

		v = realloc(p->v, cap * sizeof(*v));
		if (v == NULL) {
			p->oom = true;
			return false;
		}
		p->v = v;
		p->cap = cap;
	}

	p->v[p->n].pat = lwc_string_ref(pat);
	p->v[p->n].op = op;
	p->n++;
	return true;
}

static void pats_free(struct nsk_class_attr_pats *p)
{
	size_t i;

	for (i = 0; i < p->n; i++)
		lwc_string_unref(p->v[i].pat);
	free(p->v);
	p->v = NULL;
	p->n = p->cap = 0;
	p->oom = false;
}

/**
 * Evaluate one attribute selector against a raw attribute value.
 *
 * \a value may be NULL, which is the attribute being absent: every operator
 * form fails then, which is also what CSS says.
 *
 * Case-sensitive throughout. Quirks-mode documents match classes caselessly,
 * and for them no feature set is built at all (see the file header), so the
 * queries never reach here.
 */
static bool pat_matches(const struct nsk_class_attr_pat *p, dom_string *value)
{
	const char *v, *s;
	size_t vlen, slen, i;

	if (value == NULL)
		return false;

	v = dom_string_data(value);
	vlen = dom_string_byte_length(value);
	s = lwc_string_data(p->pat);
	slen = lwc_string_length(p->pat);

	/* CSS Selectors 4, 6.1: an empty pattern never matches, whatever the
	 * operator -- except `=`, where it matches an empty value. */
	if (slen == 0)
		return p->op == CSS_SELECTOR_ATTR_MATCH_EXACT && vlen == 0;

	switch (p->op) {
	case CSS_SELECTOR_ATTR_MATCH_EXACT:
		return vlen == slen && memcmp(v, s, slen) == 0;

	case CSS_SELECTOR_ATTR_MATCH_DASH:
		if (vlen == slen)
			return memcmp(v, s, slen) == 0;
		return vlen > slen && v[slen] == '-' &&
			memcmp(v, s, slen) == 0;

	case CSS_SELECTOR_ATTR_MATCH_INCLUDES:
		/* One of the whitespace-separated tokens. A pattern that
		 * itself contains whitespace can never be a token. */
		for (i = 0; i < slen; i++) {
			if (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' ||
			    s[i] == '\r' || s[i] == '\f')
				return false;
		}
		i = 0;
		while (i < vlen) {
			size_t start;

			while (i < vlen && (v[i] == ' ' || v[i] == '\t' ||
					v[i] == '\n' || v[i] == '\r' ||
					v[i] == '\f'))
				i++;
			start = i;
			while (i < vlen && !(v[i] == ' ' || v[i] == '\t' ||
					v[i] == '\n' || v[i] == '\r' ||
					v[i] == '\f'))
				i++;
			if (i - start == slen &&
			    memcmp(v + start, s, slen) == 0)
				return true;
		}
		return false;

	case CSS_SELECTOR_ATTR_MATCH_PREFIX:
		return vlen >= slen && memcmp(v, s, slen) == 0;

	case CSS_SELECTOR_ATTR_MATCH_SUFFIX:
		return vlen >= slen &&
			memcmp(v + vlen - slen, s, slen) == 0;

	case CSS_SELECTOR_ATTR_MATCH_SUBSTRING:
		if (vlen < slen)
			return false;
		for (i = 0; i + slen <= vlen; i++) {
			if (memcmp(v + i, s, slen) == 0)
				return true;
		}
		return false;
	}

	return true;	/* unknown operator: stay conservative */
}

struct nsk_style_features {
	/** The compiled sheets the sets below were built from, and which of
	 * them the build in progress has claimed. See
	 * html_style_features_begin(). Kept first: a clear of the sets
	 * (features_clear) wipes everything after these. */
	struct css_stylesheet **scanned;
	bool *seen;
	unsigned scanned_n;
	unsigned scanned_cap;
	bool in_pass;		/**< between begin() and end() */
	bool stale;		/**< a memoised sheet was forgotten mid-way */
	unsigned pass_reused;	/**< this pass: sheets answered from the memo */
	unsigned pass_scanned;	/**< this pass: sheets actually walked */

	struct nsk_lwc_set classes;
	struct nsk_lwc_set ids;
	struct nsk_lwc_set attrs;
	/** The same three, restricted to NON-SUBJECT occurrences: the name
	 * qualifies an ancestor or an earlier sibling in some selector (or
	 * sits inside a functional pseudo-class argument), so a change of it
	 * can alter what OTHER elements match. A name absent here can only
	 * change its own element's match, and the invalidation for it drops
	 * one cache entry instead of a subtree. */
	struct nsk_lwc_set classes_reach;
	struct nsk_lwc_set ids_reach;
	struct nsk_lwc_set attrs_reach;
	/** The same three again, restricted to occurrences on the LEFT of a
	 * + or ~ (`.open + .panel`). has_sibling below says only that the
	 * sheets use sibling combinators at all, which every real sheet
	 * does; these say which names can actually move a LATER SIBLING's
	 * match, and so whether an invalidation must leave the mutated
	 * element's own subtree at all. bbc.com's sticky header toggles one
	 * styled-components class on a <NAV> near the top of <body>: on the
	 * coarse answer that dropped every following sibling's subtree --
	 * 2112 cached styles, 4576 re-selects, ~1.5 s per scroll tick. */
	struct nsk_lwc_set classes_sib;
	struct nsk_lwc_set ids_sib;
	struct nsk_lwc_set attrs_sib;
	/** Every `[class...]` selector's own pattern and operator, split by
	 * where the selector sits. Small by nature -- apple.com's whole sheet
	 * set has nine -- and the only way to ask whether a class mutation
	 * moved a particular one of them rather than whether any exists. See
	 * html_style_features_class_attr_moved(). */
	struct nsk_class_attr_pats cls_attr;
	struct nsk_class_attr_pats cls_attr_reach;
	struct nsk_class_attr_pats cls_attr_sib;
	/** Every name a `:has()` argument mentions -- element types, classes,
	 * ids, attribute names, one set for all four kinds (a cross-kind
	 * collision only adds conservatism). A subtree containing none of
	 * them cannot have participated in any `:has()` match, so its
	 * removal cannot change what an ancestor matches. */
	struct nsk_lwc_set has_atoms;
	/** ...unless an argument said something no name covers (a bare
	 * universal, `:not()`): then every subtree may. */
	bool has_atoms_unbounded;
	/** The same pair for `:has()` carried OFF a selector's subject
	 * (`.x:has(a) .y`), where a subtree edit reaches OTHER elements'
	 * matches through the carrier. */
	struct nsk_lwc_set has_reach_atoms;
	bool has_reach_atoms_unbounded;
	/** Every dynamic-state pseudo-class name a `:has()` argument
	 * mentions -- `checked`, `disabled`, `hover`... A state transition
	 * with no mutation behind it can flip a `:has()`, which is why the
	 * state paths keep a document-wide restyle as their backstop; this
	 * says which states any argument can actually SEE. nba.com's four
	 * `:has()` uses mention only `disabled`, so checking a box there
	 * cannot move any of them. */
	struct nsk_lwc_set has_states;
	/** ...unless an argument carried a pseudo-class the scan cannot look
	 * inside (`:not()`): a state test may be hiding in it. */
	bool has_states_unbounded;
	/** Every name an OFF-SUBJECT `:hover` compound requires of its
	 * element (`.card:hover .title` -> `card`). An element carrying none
	 * of them cannot be the ancestor in any `X:hover Y`, so a hover
	 * transition on it cannot restyle anything below it. */
	struct nsk_lwc_set hover_atoms;
	/** ...unless a carrier offered no usable name (`*:hover .x`): then
	 * every element may be one. */
	bool hover_atoms_unbounded;
	/** Carriers qualified by nothing but an element type (`div:hover a`).
	 * Kept apart: one of those in a sheet would otherwise make every
	 * `<div>` on the pointer's path a carrier, which is the unbounded
	 * case wearing a name. */
	struct nsk_lwc_set hover_tags;
	/** `:has()` seen OFF a selector's subject; see the reach report. */
	bool has_has_reach;
	bool has_sibling;
	/** + or ~ whose right side is not the subject (`.a + .b .c`): a
	 * repositioned sibling then reaches its own DESCENDANTS' matches,
	 * so its subtree must go, not just its entry. */
	bool has_sibling_reach;
	/** Positional pseudo-classes counting from the start (:first-child,
	 * :nth-child, :nth-of-type, :first-of-type): an insertion or removal
	 * repositions the FOLLOWING siblings. */
	bool has_positional;
	/** ...and from the end (:last-*, :nth-last-*, :only-*), which
	 * reposition the PRECEDING siblings as well. */
	bool has_positional_first;
	bool has_positional_last;
	bool has_positional_nth_last;
	/* How many elements back from the END an :nth-last-* selector can
	 * reach. NSK_NTH_LAST_UNBOUNDED when an An+B form has no upper
	 * bound; 0 when the family never appears. */
	int nth_last_reach;
	/* How many elements of the INSERTED node's own type, counting back
	 * from the end, an end-anchored -of-type selector can reach: 1 for
	 * :last-of-type / :only-of-type, B for :nth-last-of-type(-An+B),
	 * NSK_NTH_LAST_UNBOUNDED for :nth-last-of-type(An+B) with A > 0;
	 * 0 when the family never appears. */
	int nth_last_of_type_reach;
	/* :has() anywhere: an insertion can then change what an ANCESTOR
	 * matches, which no sibling-scoped invalidation covers. */
	bool has_has;
	/** A positional pseudo-class appears OFF the subject
	 * (`li:last-child span`): then repositioning an element reaches its
	 * descendants. Subject-only positionals -- the Tailwind idiom --
	 * change only the repositioned elements' own matches. */
	bool has_positional_reach;
	/** :empty appears somewhere. */
	bool has_empty;
	/** A pseudo-class that reads the live value of a form control
	 * (:valid, :invalid, :in-range, :placeholder-shown, :user-invalid...).
	 * Those change on every keystroke and nothing mutates the DOM to say
	 * so, so an edit has to invalidate on their behalf -- but only when a
	 * sheet actually uses one. */
	bool has_value_state;
	/** `:hover` (or `:active`) appears somewhere. Pointer motion is the
	 * most frequent event there is, so the hover machinery asks this
	 * first and does nothing at all on the many pages that never style
	 * off it. */
	bool has_hover;
	/** ...and does so somewhere other than on a selector's subject, as in
	 * `.card:hover .title`. Then a change of hover state reaches past the
	 * element itself and its whole subtree has to be re-selected; without
	 * it, only the element's own boxes can have changed. */
	bool has_hover_reach;
	/** `:focus`, `:focus-within` or `:focus-visible` appears somewhere.
	 * Every click moves the focus, so the focus restyle asks this first
	 * for the same reason the hover path does -- and the default sheet
	 * mentions none of the three, so most pages answer no. */
	bool has_focus;
	/** `:checked`, `:indeterminate` or `:default` appears somewhere.
	 * Checkedness changes with no attribute mutation behind it, so the
	 * click paths invalidate for it themselves; a radio does so by
	 * flushing every cached style, which is worth avoiding when no rule
	 * is asking. */
	bool has_checked;
	/** `:defined` appears somewhere. A custom element definition landing
	 * changes what it matches without any DOM mutation, so the registry
	 * asks this before invalidating on its behalf. */
	bool has_defined;
	bool invalid;		/**< build failed: answer "referenced" */
};

/* ---- pointer hash set -------------------------------------------------- */

static bool set_insert(struct nsk_lwc_set *set, lwc_string *name)
{
	size_t mask, i;

	if (set->cap == 0 || (set->n + 1) * 4 > set->cap * 3) {
		/* grow (load factor 3/4) */
		size_t ncap = (set->cap == 0) ? 64 : set->cap * 2;
		lwc_string **nslot = calloc(ncap, sizeof(*nslot));
		size_t j;

		if (nslot == NULL)
			return false;

		for (j = 0; j < set->cap; j++) {
			lwc_string *s = set->slot[j];

			if (s != NULL) {
				size_t k = lwc_string_hash_value(s) &
						(ncap - 1);
				while (nslot[k] != NULL)
					k = (k + 1) & (ncap - 1);
				nslot[k] = s;
			}
		}
		free(set->slot);
		set->slot = nslot;
		set->cap = ncap;
	}

	mask = set->cap - 1;
	i = lwc_string_hash_value(name) & mask;
	while (set->slot[i] != NULL) {
		if (set->slot[i] == name)
			return true; /* already present */
		i = (i + 1) & mask;
	}

	set->slot[i] = lwc_string_ref(name);
	set->n++;
	return true;
}

/**
 * Caseless membership, for the one set whose entries meet an HTML DOM node
 * NAME: the selectors are lowercase and the names upper, so pointer identity
 * cannot answer. A linear scan of the slots -- the tag carriers on a real
 * sheet are counted in single digits, and the hash the set is built on is
 * the case-SENSITIVE one, so there is no bucket to jump to.
 */
static bool set_contains_caseless(const struct nsk_lwc_set *set,
		lwc_string *name)
{
	size_t i;

	for (i = 0; i < set->cap; i++) {
		bool eq = false;

		if (set->slot[i] == NULL)
			continue;
		if (lwc_string_caseless_isequal(set->slot[i], name, &eq) ==
				lwc_error_ok && eq)
			return true;
	}

	return false;
}

static bool set_contains(const struct nsk_lwc_set *set, lwc_string *name)
{
	size_t mask, i;

	if (set->cap == 0)
		return false;

	mask = set->cap - 1;
	i = lwc_string_hash_value(name) & mask;
	while (set->slot[i] != NULL) {
		if (set->slot[i] == name)
			return true;
		i = (i + 1) & mask;
	}
	return false;
}

static void set_free(struct nsk_lwc_set *set)
{
	size_t i;

	for (i = 0; i < set->cap; i++) {
		if (set->slot[i] != NULL)
			lwc_string_unref(set->slot[i]);
	}
	free(set->slot);
	set->slot = NULL;
	set->cap = set->n = 0;
}

/* ---- building ---------------------------------------------------------- */

static css_error feature_cb(void *pw, css_selector_feature feature,
		lwc_string *name, int32_t nth_a, int32_t nth_b)
{
	struct nsk_style_features *f = pw;
	bool ok = true;

	switch (feature) {
	case CSS_SELECTOR_FEATURE_CLASS:
		ok = set_insert(&f->classes, name);
		break;
	case CSS_SELECTOR_FEATURE_ID:
		ok = set_insert(&f->ids, name);
		break;
	case CSS_SELECTOR_FEATURE_ATTRIBUTE:
		ok = set_insert(&f->attrs, name);
		break;
	case CSS_SELECTOR_FEATURE_CLASS_NON_SUBJECT:
		ok = set_insert(&f->classes_reach, name);
		break;
	case CSS_SELECTOR_FEATURE_ID_NON_SUBJECT:
		ok = set_insert(&f->ids_reach, name);
		break;
	case CSS_SELECTOR_FEATURE_ATTRIBUTE_NON_SUBJECT:
		ok = set_insert(&f->attrs_reach, name);
		break;
	case CSS_SELECTOR_FEATURE_CLASS_SIBLING:
		ok = set_insert(&f->classes_sib, name);
		break;
	case CSS_SELECTOR_FEATURE_ID_SIBLING:
		ok = set_insert(&f->ids_sib, name);
		break;
	case CSS_SELECTOR_FEATURE_ATTRIBUTE_SIBLING:
		ok = set_insert(&f->attrs_sib, name);
		break;
	case CSS_SELECTOR_FEATURE_CLASS_ATTR_PATTERN:
		ok = pats_insert(&f->cls_attr, name,
				(css_selector_attr_match) nth_a);
		break;
	case CSS_SELECTOR_FEATURE_CLASS_ATTR_PATTERN_NON_SUBJECT:
		/* Non-subject implies plain: a client asking ANY must see it
		 * too, and libcss reports the two positions separately. */
		ok = pats_insert(&f->cls_attr, name,
				(css_selector_attr_match) nth_a) &&
		     pats_insert(&f->cls_attr_reach, name,
				(css_selector_attr_match) nth_a);
		break;
	case CSS_SELECTOR_FEATURE_CLASS_ATTR_PATTERN_SIBLING:
		ok = pats_insert(&f->cls_attr, name,
				(css_selector_attr_match) nth_a) &&
		     pats_insert(&f->cls_attr_sib, name,
				(css_selector_attr_match) nth_a);
		break;
	case CSS_SELECTOR_FEATURE_HAS_ATOM:
		if (name == NULL)
			f->has_atoms_unbounded = true;
		else
			ok = set_insert(&f->has_atoms, name);
		break;
	case CSS_SELECTOR_FEATURE_HAS_ATOM_REACH:
		if (name == NULL)
			f->has_reach_atoms_unbounded = true;
		else
			ok = set_insert(&f->has_reach_atoms, name);
		break;
	case CSS_SELECTOR_FEATURE_HAS_STATE:
		if (name == NULL)
			f->has_states_unbounded = true;
		else
			ok = set_insert(&f->has_states, name);
		break;
	case CSS_SELECTOR_FEATURE_HOVER_ATOM:
		if (name == NULL)
			f->hover_atoms_unbounded = true;
		else
			ok = set_insert(&f->hover_atoms, name);
		break;
	case CSS_SELECTOR_FEATURE_HOVER_ATOM_TAG:
		if (name == NULL)
			f->hover_atoms_unbounded = true;
		else
			ok = set_insert(&f->hover_tags, name);
		break;
	case CSS_SELECTOR_FEATURE_SIBLING:
		f->has_sibling = true;
		break;
	case CSS_SELECTOR_FEATURE_SUBJECT_KEY:
		/* The late-sheet delta's question, not this set's. */
		break;
	case CSS_SELECTOR_FEATURE_SIBLING_NON_SUBJECT:
		f->has_sibling_reach = true;
		break;
	case CSS_SELECTOR_FEATURE_PSEUDO_CLASS_NON_SUBJECT:
	{
		const char *s = lwc_string_data(name);
		size_t len = lwc_string_length(name);

		if ((len == 5 && strncmp(s, "hover", 5) == 0) ||
		    (len == 6 && strncmp(s, "active", 6) == 0)) {
			/* Pointer state only. The focus family must not be
			 * folded in here while its carriers are not reported
			 * separately -- see scan_compound_has_hover() in
			 * libcss for what that did to the hover walk. */
			f->has_hover_reach = true;
		} else if (len == 3 && strncmp(s, "has", 3) == 0) {
			/* `:has()` OFF the subject (`.x:has(a) .y`,
			 * `.x:has(a) ~ .y`): a subtree edit can then change
			 * OTHER elements' matches through the :has carrier,
			 * which no parent-recheck covers. */
			f->has_has_reach = true;
		} else if (len == 7 && strncmp(s, "defined", 7) == 0) {
			/* `:not(:defined)` arrives as an argument, i.e. off the
			 * subject, which is where it always appears. */
			f->has_defined = true;
		} else if ((len >= 3 && strncmp(s, "nth", 3) == 0) ||
			   (len >= 5 && strncmp(s, "first", 5) == 0) ||
			   (len >= 4 && strncmp(s, "last", 4) == 0) ||
			   (len >= 4 && strncmp(s, "only", 4) == 0)) {
			/* Any positional family member: precision about
			 * which one is not worth the string-compares --
			 * off-subject positionals are rare full stop. */
			f->has_positional_reach = true;
		}
		break;
	}
	case CSS_SELECTOR_FEATURE_PSEUDO_CLASS:
		/* Dynamic state (:hover) is not driven by mutations, but the
		 * pointer path invalidates for it itself and wants to know
		 * whether to bother; the structural pseudos are what
		 * insertions/removals must invalidate for. Note which
		 * families appear. */
	{
		const char *s = lwc_string_data(name);
		size_t len = lwc_string_length(name);

		if ((len == 5 && strncmp(s, "hover", 5) == 0) ||
		    (len == 6 && strncmp(s, "active", 6) == 0)) {
			f->has_hover = true;
		} else if ((len == 5 && strncmp(s, "focus", 5) == 0) ||
			   (len == 12 &&
			    strncmp(s, "focus-within", 12) == 0) ||
			   (len == 13 &&
			    strncmp(s, "focus-visible", 13) == 0)) {
			/* One flag for the family: the restyle walk it gates
			 * reaches ancestors anyway, because :focus-within is
			 * matched BY an ancestor of the focused node. */
			f->has_focus = true;
		} else if ((len == 7 && strncmp(s, "checked", 7) == 0) ||
			   (len == 13 &&
			    strncmp(s, "indeterminate", 13) == 0) ||
			   (len == 7 && strncmp(s, "default", 7) == 0)) {
			f->has_checked = true;
		} else if (len >= 5 && strncmp(s, "empty", 5) == 0 && len == 5) {
			f->has_empty = true;
		} else if (len == 3 && strncmp(s, "has", 3) == 0) {
			f->has_has = true;
		} else if (len == 7 && strncmp(s, "defined", 7) == 0) {
			f->has_defined = true;
		} else if ((len == 5 && strncmp(s, "valid", 5) == 0) ||
			   (len == 7 && strncmp(s, "invalid", 7) == 0) ||
			   (len == 8 && strncmp(s, "in-range", 8) == 0) ||
			   (len == 12 && strncmp(s, "out-of-range", 12) == 0) ||
			   (len == 10 && strncmp(s, "user-valid", 10) == 0) ||
			   (len == 12 && strncmp(s, "user-invalid", 12) == 0) ||
			   (len == 17 &&
			    strncmp(s, "placeholder-shown", 17) == 0)) {
			f->has_value_state = true;
		} else if ((len == 11 && strncmp(s, "first-child", 11) == 0) ||
			   (len == 9 && strncmp(s, "nth-child", 9) == 0) ||
			   (len == 11 && strncmp(s, "nth-of-type", 11) == 0) ||
			   (len == 13 && strncmp(s, "first-of-type", 13) == 0)) {
			f->has_positional = true;
			f->has_positional_first = true;
		} else if ((len == 10 && strncmp(s, "last-child", 10) == 0) ||
			   (len == 14 && strncmp(s, "nth-last-child", 14) == 0) ||
			   (len == 16 && strncmp(s, "nth-last-of-type", 16) == 0) ||
			   (len == 12 && strncmp(s, "last-of-type", 12) == 0) ||
			   (len == 10 && strncmp(s, "only-child", 10) == 0) ||
			   (len == 12 && strncmp(s, "only-of-type", 12) == 0)) {
			int reach = 1;

			f->has_positional = true;
			f->has_positional_last = true;
			/* How far back from the end can this one reach?
			 * :last-child and :only-child reach exactly the last
			 * element. For An+B: a == 0 is the single position B;
			 * a < 0 counts down to 1, so B bounds it; a > 0 runs
			 * to the front and nothing bounds it. */
			/* -of-type members count within the inserted node's
			 * own type; the -child members count every element.
			 * Same arithmetic, separate ledgers. */
			bool of_type = len >= 8 &&
				strncmp(s + len - 8, "-of-type", 8) == 0;

			if ((len == 14 &&
			     strncmp(s, "nth-last-child", 14) == 0) ||
			    (len == 16 &&
			     strncmp(s, "nth-last-of-type", 16) == 0)) {
				f->has_positional_nth_last = true;
				if (nth_a > 0 || nth_b < 0)
					reach = NSK_NTH_LAST_UNBOUNDED;
				else if (nth_b > NSK_NTH_LAST_UNBOUNDED)
					reach = NSK_NTH_LAST_UNBOUNDED;
				else
					reach = nth_b < 1 ? 1 : (int) nth_b;
			}
			if (of_type) {
				if (reach > f->nth_last_of_type_reach)
					f->nth_last_of_type_reach = reach;
			} else {
				if (reach > f->nth_last_reach)
					f->nth_last_reach = reach;
			}
		}
		break;
	}
	}

	if (!ok)
		f->invalid = true;

	return CSS_OK;
}

/* ---- the per-sheet memo ------------------------------------------------ */

static int features_memo_find(const struct nsk_style_features *f,
		const css_stylesheet *sheet)
{
	unsigned i;

	for (i = 0; i < f->scanned_n; i++) {
		if (f->scanned[i] == sheet)
			return (int) i;
	}
	return -1;
}

static bool features_memo_add(struct nsk_style_features *f,
		css_stylesheet *sheet)
{
	if (f->scanned_n == f->scanned_cap) {
		unsigned cap = f->scanned_cap ? f->scanned_cap * 2 : 16;
		css_stylesheet **ns = realloc(f->scanned, cap * sizeof(*ns));
		bool *nseen;

		if (ns == NULL)
			return false;
		f->scanned = ns;
		nseen = realloc(f->seen, cap * sizeof(*nseen));
		if (nseen == NULL)
			return false;
		f->seen = nseen;
		f->scanned_cap = cap;
	}
	f->scanned[f->scanned_n] = sheet;
	f->seen[f->scanned_n] = true;
	f->scanned_n++;
	return true;
}

/** Free the sets and flags, keep the struct and the memo arrays. */
static void features_clear(struct nsk_style_features *f)
{
	css_stylesheet **scanned = f->scanned;
	bool *seen = f->seen;
	unsigned n = f->scanned_n, cap = f->scanned_cap;
	bool in_pass = f->in_pass;

	set_free(&f->classes);
	set_free(&f->ids);
	set_free(&f->attrs);
	set_free(&f->classes_reach);
	set_free(&f->ids_reach);
	set_free(&f->attrs_reach);
	set_free(&f->classes_sib);
	set_free(&f->ids_sib);
	set_free(&f->attrs_sib);
	pats_free(&f->cls_attr);
	pats_free(&f->cls_attr_reach);
	pats_free(&f->cls_attr_sib);
	set_free(&f->has_atoms);
	set_free(&f->has_reach_atoms);
	set_free(&f->has_states);
	set_free(&f->hover_atoms);
	set_free(&f->hover_tags);
	memset(f, 0, sizeof(*f));
	f->scanned = scanned;
	f->seen = seen;
	f->scanned_n = n;
	f->scanned_cap = cap;
	f->in_pass = in_pass;
}

static void features_scan_raw(html_content *c, css_stylesheet *sheet);

/* exported interface documented in style_features.h */
void html_style_features_begin(html_content *c)
{
	struct nsk_style_features *f = c->style_features;
	unsigned i;

	if (f == NULL)
		return;		/* nothing memoised; scan_sheet allocates */
	for (i = 0; i < f->scanned_n; i++)
		f->seen[i] = false;
	f->in_pass = true;
	f->pass_reused = 0;
	f->pass_scanned = 0;
}

/* exported interface documented in style_features.h */
void html_style_features_end(html_content *c)
{
	struct nsk_style_features *f = c->style_features;
	unsigned i, dropped = 0, rescanned = 0;
	unsigned reused, scanned;

	if (f == NULL)
		return;

	reused = f->pass_reused;
	scanned = f->pass_scanned;
	f->in_pass = false;

	for (i = 0; i < f->scanned_n; i++) {
		if (!f->seen[i])
			dropped++;
	}

	if (dropped != 0 || f->stale) {
		/* A sheet left the context (or was destroyed under us). The
		 * union still carries its names, which is safe -- a stale
		 * name only says "referenced" -- but it would never come out
		 * again, and each such sheet would widen the answers a bit
		 * more. Rebuild from the survivors. */
		css_stylesheet **keep;
		unsigned nkeep = 0;

		keep = malloc((f->scanned_n + 1) * sizeof(*keep));
		if (keep != NULL) {
			for (i = 0; i < f->scanned_n; i++) {
				if (f->seen[i])
					keep[nkeep++] = f->scanned[i];
			}
			features_clear(f);
			f->scanned_n = 0;
			for (i = 0; i < nkeep; i++) {
				features_scan_raw(c, keep[i]);
				f = c->style_features;
				if (f == NULL)
					break;
				if (!features_memo_add(f, keep[i]))
					f->stale = true;
				rescanned++;
			}
			free(keep);
		} else {
			/* Cannot rebuild: keep the wider answers, and try
			 * again next pass. */
			f->stale = true;
		}
	}

	{
		extern void nsk_log(const char *);
		char b[96];

		snprintf(b, sizeof(b),
			 "FEATSCAN reused=%u scanned=%u dropped=%u rescan=%u\n",
			 reused, scanned, dropped, rescanned);
		nsk_log(b);
	}

	f = c->style_features;
	if (f != NULL && (dropped != 0 || rescanned != 0))
		f->stale = false;
}

/* exported interface documented in style_features.h */
void html_style_features_forget(html_content *c, css_stylesheet *sheet)
{
	struct nsk_style_features *f = c->style_features;
	int at;

	if (f == NULL || sheet == NULL)
		return;
	at = features_memo_find(f, sheet);
	if (at < 0)
		return;
	f->scanned_n--;
	f->scanned[at] = f->scanned[f->scanned_n];
	f->seen[at] = f->seen[f->scanned_n];
	/* Its names are still in the union; the next end() rebuilds. */
	f->stale = true;
}

/* exported interface documented in style_features.h */
void html_style_features_scan_sheet(html_content *c, css_stylesheet *sheet)
{
	struct nsk_style_features *f;

	if (sheet == NULL)
		return;

	if (c->quirks == DOM_DOCUMENT_QUIRKS_MODE_FULL) {
		/* Caseless class matching: pointer identity is not enough. */
		html_style_features_reset(c);
		return;
	}

	f = c->style_features;
	if (f != NULL && f->in_pass) {
		int at = features_memo_find(f, sheet);

		if (at >= 0) {
			f->seen[at] = true;
			f->pass_reused++;
			return;
		}
	}

	features_scan_raw(c, sheet);

	f = c->style_features;
	if (f != NULL) {
		if (f->in_pass)
			f->pass_scanned++;
		if (!features_memo_add(f, sheet))
			f->stale = true;
	}
}

/** The scan itself: walk the sheet's selectors into the sets. */
static void features_scan_raw(html_content *c, css_stylesheet *sheet)
{
	if (c->style_features == NULL) {
		c->style_features = calloc(1, sizeof(*c->style_features));
		if (c->style_features == NULL)
			return; /* NULL set answers "referenced" */
	}

	{
		bool unb0 = c->style_features->has_reach_atoms_unbounded;

		(void) css_stylesheet_scan_features(sheet, feature_cb,
				c->style_features);

		/* Which sheet turned the :has reach bound off: one sheet is
		 * enough to close the removal-splice gate for the whole
		 * document, so name it. */
		if (!unb0 && c->style_features->has_reach_atoms_unbounded) {
			extern void nsk_log(const char *);
			static int budget = 10;

			if (budget > 0) { budget--;
				const char *url = NULL;
				char b[160];

				(void) css_stylesheet_get_url(sheet, &url);
				snprintf(b, sizeof(b),
					 "HASREACH unbounded by %.120s\n",
					 url != NULL ? url : "?");
				nsk_log(b);
			}
		}
	}
}

/* exported interface documented in style_features.h */
void html_style_features_reset(html_content *c)
{
	html_style_features_fini(c);
}

/* exported interface documented in style_features.h */
void html_style_features_fini(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL)
		return;

	set_free(&f->classes);
	set_free(&f->ids);
	set_free(&f->attrs);
	set_free(&f->classes_reach);
	set_free(&f->ids_reach);
	set_free(&f->attrs_reach);
	set_free(&f->classes_sib);
	set_free(&f->ids_sib);
	set_free(&f->attrs_sib);
	pats_free(&f->cls_attr);
	pats_free(&f->cls_attr_reach);
	pats_free(&f->cls_attr_sib);
	set_free(&f->has_atoms);
	set_free(&f->has_reach_atoms);
	set_free(&f->has_states);
	set_free(&f->hover_atoms);
	set_free(&f->hover_tags);
	free(f->scanned);
	free(f->seen);
	free(f);
	c->style_features = NULL;
}

/* ---- queries ----------------------------------------------------------- */

/* exported interface documented in style_features.h */
bool html_style_features_class_reach(html_content *c, lwc_string *name)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return set_contains(&f->classes_reach, name);
}

/* exported interface documented in style_features.h */
bool html_style_features_class_sibling(html_content *c, lwc_string *name)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return set_contains(&f->classes_sib, name);
}

/* exported interface documented in style_features.h */
bool html_style_features_id_sibling(html_content *c, lwc_string *name)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return set_contains(&f->ids_sib, name);
}

/* exported interface documented in style_features.h */
bool html_style_features_attr_sibling(html_content *c, lwc_string *name)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return set_contains(&f->attrs_sib, name);
}

bool html_style_features_class_attr_moved(html_content *c,
		dom_string *prev, dom_string *nval,
		enum html_class_attr_where where)
{
	struct nsk_style_features *f = c->style_features;
	const struct nsk_class_attr_pats *p;
	size_t i;

	if (f == NULL || f->invalid)
		return true;

	switch (where) {
	case HTML_CLASS_ATTR_REACH:	p = &f->cls_attr_reach; break;
	case HTML_CLASS_ATTR_SIBLING:	p = &f->cls_attr_sib; break;
	default:			p = &f->cls_attr; break;
	}

	if (p->oom)
		return true;

	for (i = 0; i < p->n; i++) {
		if (pat_matches(&p->v[i], prev) !=
		    pat_matches(&p->v[i], nval))
			return true;
	}
	return false;
}

/* exported interface documented in style_features.h */
bool html_style_features_id_reach(html_content *c, lwc_string *name)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return set_contains(&f->ids_reach, name);
}

/* exported interface documented in style_features.h */
bool html_style_features_attr_reach(html_content *c, lwc_string *name)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return set_contains(&f->attrs_reach, name);
}

/* exported interface documented in style_features.h */
bool html_style_features_class(html_content *c, lwc_string *name)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return set_contains(&f->classes, name);
}

/* exported interface documented in style_features.h */
bool html_style_features_id(html_content *c, lwc_string *name)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return set_contains(&f->ids, name);
}

/* exported interface documented in style_features.h */
bool html_style_features_attr(html_content *c, lwc_string *name)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return set_contains(&f->attrs, name);
}

/* exported interface documented in style_features.h */
bool html_style_features_sibling_reach(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_sibling_reach;
}

/* exported interface documented in style_features.h */
bool html_style_features_positional_reach(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_positional_reach;
}

/* exported interface documented in style_features.h */
bool html_style_features_sibling(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_sibling;
}

/* exported interface documented in style_features.h */
bool html_style_features_positional(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_positional;
}

/* exported interface documented in style_features.h */
bool html_style_features_positional_last(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_positional_last;
}

/* exported interface documented in style_features.h */
bool html_style_features_positional_first(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_positional_first;
}

/* exported interface documented in style_features.h */
bool html_style_features_positional_nth_last(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_positional_nth_last;
}

/* exported interface documented in style_features.h */
int html_style_features_nth_last_reach(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return NSK_NTH_LAST_UNBOUNDED;
	return f->nth_last_reach;
}

/* exported interface documented in style_features.h */
int html_style_features_nth_last_of_type_reach(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return NSK_NTH_LAST_UNBOUNDED;
	return f->nth_last_of_type_reach;
}

/* exported interface documented in style_features.h */
bool html_style_features_has(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_has;
}

/* exported interface documented in style_features.h */
bool html_style_features_has_reach(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_has_reach;
}

/* exported interface documented in style_features.h */
bool html_style_features_has_unbounded(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	if (f->has_has == false)
		return false;	/* no :has at all: nothing to bound */
	return f->has_atoms_unbounded;
}

/* exported interface documented in style_features.h */
bool html_style_features_has_atom(html_content *c, lwc_string *name)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	if (f->has_has == false)
		return false;
	return set_contains(&f->has_atoms, name);
}

/* exported interface documented in style_features.h */
bool html_style_features_has_state(html_content *c, const char *const *names,
		int n)
{
	struct nsk_style_features *f = c->style_features;
	int i;

	if (f == NULL || f->invalid)
		return true;
	if (f->has_has == false && f->has_has_reach == false)
		return false;	/* no :has at all: nothing to flip */
	if (f->has_states_unbounded)
		return true;
	if (f->has_states.n == 0)
		return false;

	/* By text, not by interned pointer: the caller names a state family
	 * in C source and has no lwc_string for it, and the set holds at
	 * most a handful of entries on any real sheet. */
	for (i = 0; i < n; i++) {
		size_t len = strlen(names[i]);
		size_t j;

		for (j = 0; j < f->has_states.cap; j++) {
			lwc_string *s = f->has_states.slot[j];

			if (s != NULL && lwc_string_length(s) == len &&
			    memcmp(lwc_string_data(s), names[i], len) == 0)
				return true;
		}
	}
	return false;
}

/* exported interface documented in style_features.h */
int html_style_features_has_atoms_get(html_content *c, lwc_string **out,
		int max)
{
	struct nsk_style_features *f = c->style_features;
	size_t i;
	int n = 0;

	if (f == NULL || f->invalid)
		return -1;
	if (f->has_has == false)
		return 0;
	if (f->has_atoms_unbounded || (int) f->has_atoms.n > max)
		return -1;
	for (i = 0; i < f->has_atoms.cap; i++) {
		if (f->has_atoms.slot[i] != NULL)
			out[n++] = f->has_atoms.slot[i];
	}
	return n;
}

/* exported interface documented in style_features.h */
int html_style_features_has_reach_atoms_get(html_content *c,
		lwc_string **out, int max)
{
	struct nsk_style_features *f = c->style_features;
	size_t i;
	int n = 0;

	if (f == NULL || f->invalid)
		return -1;
	if (f->has_has_reach == false)
		return 0;
	if (f->has_reach_atoms_unbounded ||
	    (int) f->has_reach_atoms.n > max)
		return -1;
	for (i = 0; i < f->has_reach_atoms.cap; i++) {
		if (f->has_reach_atoms.slot[i] != NULL)
			out[n++] = f->has_reach_atoms.slot[i];
	}
	return n;
}

/* exported interface documented in style_features.h */
bool html_style_features_empty(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_empty;
}

/* exported interface documented in style_features.h */
bool html_style_features_value_state(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_value_state;
}

/* exported interface documented in style_features.h */
bool html_style_features_hover(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_hover;
}

/* exported interface documented in style_features.h */
int html_style_features_hover_carrier(html_content *c, dom_node *node)
{
	struct nsk_style_features *f = c->style_features;
	lwc_string **classes = NULL;
	uint32_t n_classes = 0, i;
	dom_string *ds = NULL;
	bool hit = false;

	if (f == NULL || f->invalid || f->hover_atoms_unbounded)
		return NSK_HOVER_CARRIER_STRONG;
	/* No off-subject :hover at all: the caller's own reach gate has
	 * already answered, but say it plainly rather than depending on the
	 * sets being empty for the right reason. */
	if (f->has_hover_reach == false)
		return NSK_HOVER_CARRIER_NONE;
	if (f->hover_atoms.n == 0 && f->hover_tags.n == 0)
		return NSK_HOVER_CARRIER_NONE;
	if (node == NULL)
		return NSK_HOVER_CARRIER_STRONG;

	/* Classes first: they are what a carrier is normally named by, and
	 * the element's list is already interned, so each test is a pointer
	 * hash. */
	if (f->hover_atoms.n > 0 &&
	    dom_element_get_classes(node, &classes, &n_classes) ==
			DOM_NO_ERR) {
		for (i = 0; i < n_classes; i++) {
			if (hit == false &&
			    set_contains(&f->hover_atoms, classes[i]))
				hit = true;
			lwc_string_unref(classes[i]);
		}
	}

	if (hit == false && f->hover_atoms.n > 0) {
		dom_string *idv = NULL;

		if (dom_element_get_attribute(node, corestring_dom_id,
				&idv) == DOM_NO_ERR && idv != NULL) {
			lwc_string *idl = NULL;

			if (dom_string_intern(idv, &idl) == DOM_NO_ERR) {
				hit = set_contains(&f->hover_atoms, idl);
				lwc_string_unref(idl);
			}
			dom_string_unref(idv);
		}
	}

	if (hit)
		return NSK_HOVER_CARRIER_STRONG;

	/* The element type, and only as the weak answer. The atoms are
	 * lowercase and the HTML DOM's node names are upper, so this is the
	 * one test that cannot ride on pointer identity -- dom_string_intern
	 * gives the interned upper-case name, which is why the set is asked
	 * with the caseless hash instead. */
	if (f->hover_tags.n > 0 &&
	    dom_node_get_node_name(node, &ds) == DOM_NO_ERR && ds != NULL) {
		lwc_string *tag = NULL;

		if (dom_string_intern(ds, &tag) == DOM_NO_ERR) {
			hit = set_contains_caseless(&f->hover_tags, tag);
			lwc_string_unref(tag);
		}
		dom_string_unref(ds);
	}

	return hit ? NSK_HOVER_CARRIER_WEAK : NSK_HOVER_CARRIER_NONE;
}

/* exported interface documented in style_features.h */
bool html_style_features_hover_reach(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_hover_reach;
}

/* exported interface documented in style_features.h */
bool html_style_features_focus(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_focus;
}

/* exported interface documented in style_features.h */
bool html_style_features_checked(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_checked;
}

/* exported interface documented in style_features.h */
bool html_style_features_defined(html_content *c)
{
	struct nsk_style_features *f = c->style_features;

	if (f == NULL || f->invalid)
		return true;
	return f->has_defined;
}
