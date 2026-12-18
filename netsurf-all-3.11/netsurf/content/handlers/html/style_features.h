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
 * Rule feature set: which class/id/attribute names the document's active
 * stylesheets actually mention in selectors (ColibriOS dynamic DOM).
 *
 * The analogue of Blink's RuleFeatureSet, at its coarsest useful
 * granularity. A DOM mutation consults it to decide how much of the
 * per-element style cache it invalidates: a change to an attribute no
 * selector ever looks at cannot change what matches anywhere, so nothing
 * needs re-selecting; a change to a referenced class can only affect the
 * element's own subtree (descendant combinators) and, when the sheets use
 * sibling combinators at all, its following siblings' subtrees.
 */

#ifndef NETSURF_HTML_STYLE_FEATURES_H
#define NETSURF_HTML_STYLE_FEATURES_H

#include <stdbool.h>

#include <libwapcaplet/libwapcaplet.h>

struct dom_string;

struct html_content;
struct css_stylesheet;

/**
 * Accumulate one sheet's selector features into the content's
 * under-construction feature set. Creates the set on first call.
 * On allocation failure the set is marked invalid, which every query
 * then reports as "referenced" -- i.e. graceful fallback to the old
 * flush-everything behaviour.
 */
void html_style_features_scan_sheet(struct html_content *c,
		struct css_stylesheet *sheet);

/**
 * Bracket one selection-context build.
 *
 * The feature sets are a union over the compiled sheets the context holds,
 * and a compiled sheet's contribution never changes, so a sheet that was
 * scanned for the previous context need not be scanned again for this one.
 * begin() marks every memoised sheet unseen; scan_sheet() then either
 * re-marks a known sheet (no work) or scans a new one; end() checks for
 * sheets that left the context -- their names are still in the union, so
 * the survivors are rescanned from scratch to drop them -- and reports the
 * pass as FEATSCAN. Without the bracket, scan_sheet() scans unconditionally,
 * as it always did.
 */
void html_style_features_begin(struct html_content *c);
void html_style_features_end(struct html_content *c);

/**
 * A compiled sheet is about to be destroyed. Forget it, so a later sheet
 * allocated at the same address cannot pass for it in the memo.
 */
void html_style_features_forget(struct html_content *c,
		struct css_stylesheet *sheet);

/**
 * Throw away the feature set (sheets changed; a rebuild will re-scan).
 */
void html_style_features_reset(struct html_content *c);

/** Free the feature set at content destruction. */
void html_style_features_fini(struct html_content *c);

/** Does any selector reference this class name? (true when unknown) */
bool html_style_features_class(struct html_content *c, lwc_string *name);

/** Does any selector reference this id? (true when unknown) */
bool html_style_features_id(struct html_content *c, lwc_string *name);

/** Does any selector test this attribute name? (true when unknown) */
bool html_style_features_attr(struct html_content *c, lwc_string *name);

/** Can a change of this class/id/attribute reach OTHER elements' matches --
 * i.e. does it appear in any selector off the subject (qualifying an
 * ancestor, an earlier sibling, or inside :is()/:not()/:has() arguments)?
 * False means a mutation of it invalidates the element alone. All three
 * answer true when no feature set could be built, like the plain queries. */
bool html_style_features_class_reach(struct html_content *c, lwc_string *name);
bool html_style_features_id_reach(struct html_content *c, lwc_string *name);
bool html_style_features_attr_reach(struct html_content *c, lwc_string *name);

/** Does this class/id/attribute qualify the LEFT operand of a + or ~
 * (`.open + .panel`)? Only such a name can change what a LATER SIBLING
 * matches; for every other name an invalidation stays inside the mutated
 * element's own subtree. True when unknown, like the queries above.
 *
 * html_style_features_sibling() below answers the far coarser "any sibling
 * combinator anywhere", which on a real sheet is always true -- gating the
 * following-sibling drop on it alone re-selects the rest of the document
 * whenever a class changes high in the tree. */
bool html_style_features_class_sibling(struct html_content *c,
		lwc_string *name);
bool html_style_features_id_sibling(struct html_content *c, lwc_string *name);
bool html_style_features_attr_sibling(struct html_content *c,
		lwc_string *name);

/** Which `[class...]` selectors to ask about; see
 * html_style_features_class_attr_moved(). */
enum html_class_attr_where {
	HTML_CLASS_ATTR_ANY,		/**< any `[class...]` selector */
	HTML_CLASS_ATTR_REACH,		/**< ...off some selector's subject */
	HTML_CLASS_ATTR_SIBLING		/**< ...left of a `+` or `~` */
};

/** Did any `[class...]` selector of the given kind actually CHANGE ITS
 * ANSWER between \a prev and \a nval? True when unknown.
 *
 * This is the exact form of the question html_style_features_attr() can only
 * answer coarsely. That one reports whether a `[class...]` selector exists
 * at all, which every ad-blocking sheet makes true; this one evaluates each
 * such selector's own pattern against the two values.
 *
 * The difference is the whole cost of a class toggle on a busy page. One
 * `[class*=typography-eyebrow]+*` in apple.com's stylesheet put the name
 * `class` into the sibling set, so EVERY class change in the document came
 * out sibling-reaching -- and a re-box note that reaches siblings climbs to
 * the mutated element's parent. Toggling `dotnav-timed-paused` on the
 * carousel's pagination strip therefore re-boxed <DIV.endless-entertainment>
 * (396 elements, ~450 ms) instead of the strip (about 20), and adding
 * `dotnav-trunc-1` to one dot once climbed all the way to <BODY>: 1675
 * selections, 3.6 s. Neither class appears in a sibling selector at all. */
bool html_style_features_class_attr_moved(struct html_content *c,
		struct dom_string *prev, struct dom_string *nval,
		enum html_class_attr_where where);

/** Do the sheets use sibling combinators (+ or ~) anywhere? */
bool html_style_features_sibling(struct html_content *c);

/** ...with the combinator's right side off the subject (`.a + .b .c`)?
 * False: a repositioned sibling's own entry suffices, its subtree keeps. */
bool html_style_features_sibling_reach(struct html_content *c);

/** Does a positional pseudo-class appear off any selector's subject
 * (`li:first-child span`)? False: repositioning invalidates the siblings'
 * own entries only. */
bool html_style_features_positional_reach(struct html_content *c);

/** Any positional pseudo-class (:first-child, :nth-child, ...)? */
bool html_style_features_positional(struct html_content *c);

/** Any start-anchored positional pseudo (:first-child, :nth-child, ...)?
 * Only these move a FOLLOWING sibling when something is inserted before it. */
bool html_style_features_positional_first(struct html_content *c);

/** Any end-anchored positional pseudo (:last-*, :nth-last-*, :only-*)?
 * Only these move a PRECEDING sibling. */
bool html_style_features_positional_last(struct html_content *c);

/** ...specifically :nth-last-child/:nth-last-of-type, whose reach back from
 * the end is a count the scan does not bound. The others (:last-child,
 * :only-child, :last-of-type, :only-of-type) reach exactly one element. */
bool html_style_features_positional_nth_last(struct html_content *c);

/** Reach past this many elements and an :nth-last-* selector is treated as
 * unbounded: past it, naming the affected siblings costs more than naming
 * the parent. */
#define NSK_NTH_LAST_UNBOUNDED 8

/** How many elements back from the END the sheets' :nth-last-* selectors
 * can reach: 0 when the family never appears, NSK_NTH_LAST_UNBOUNDED when
 * an An+B form has no upper bound (or the scan failed). */
int html_style_features_nth_last_reach(struct html_content *c);

/** The same, for the -of-type members: how many elements OF THE INSERTED
 * NODE'S OWN TYPE back from the end they can reach (1 for :last-of-type /
 * :only-of-type, B for :nth-last-of-type(-An+B)). An inserted <p> moves no
 * <div>'s -of-type match, so a walk that counts only same-type siblings
 * covers these exactly. */
int html_style_features_nth_last_of_type_reach(struct html_content *c);

/** Does any selector use :has()? Then an insertion can change what an
 * ANCESTOR matches -- which no sibling-scoped note covers. Reported so a
 * caller can at least know; the escalation it needs is not written yet. */
bool html_style_features_has(struct html_content *c);

/** Does :has() appear OFF some selector's subject (`.x:has(a) .y`,
 * `.x:has(a) ~ .y`)? Then a subtree edit can change OTHER elements' matches
 * through the :has carrier, beyond what re-selecting the carrier itself
 * would fix. Subject-only :has (`X:has(arg)`, the design-system idiom)
 * changes only X's own match. */
bool html_style_features_has_reach(struct html_content *c);

/** With :has() present, is there an argument no name test can bound (a bare
 * universal, :not(), a state pseudo)? Then every subtree may participate in
 * a :has() match. False also when :has never appears. */
bool html_style_features_has_unbounded(struct html_content *c);

/** Is \a name (an element type, class, id or attribute name -- one set for
 * all kinds) mentioned inside some :has() argument? A subtree carrying no
 * such name cannot have participated in any :has() match. Only meaningful
 * when html_style_features_has_unbounded() answered false. */
bool html_style_features_has_atom(struct html_content *c, lwc_string *name);

/** Can a change of one of the states in \a names (pseudo-class names without
 * the colon, e.g. "checked") flip what some :has() matches?
 *
 * True when an argument mentions one of them, and conservatively when an
 * argument carries something the scan cannot look inside (:not()) or there
 * is no feature set. False when :has never appears, and -- the case worth
 * having -- when every :has() in the document is structural: `:has(> img)`,
 * `:has([style*="display:none"])`, `:has(button:disabled)` cannot see a
 * checkbox being checked, so checking one need not restyle the document.
 *
 * This is a different question from the atom reports, which bound which
 * SUBTREES an argument could match and treat a state pseudo as neither
 * atom nor unbounded. */
bool html_style_features_has_state(struct html_content *c,
		const char *const *names, int n);

/** Copy the (borrowed) :has() atoms into \a out. Returns the count (0 when
 * :has never appears), or -1 when they cannot bound the question: an
 * unbounded argument, more atoms than \a max, or no feature set. */
int html_style_features_has_atoms_get(struct html_content *c,
		lwc_string **out, int max);

/** The same, for :has() carried off a selector's subject (`.x:has(a) .y`).
 * 0 when no off-subject :has appears. */
int html_style_features_has_reach_atoms_get(struct html_content *c,
		lwc_string **out, int max);

/** Is :empty used anywhere? */
bool html_style_features_empty(struct html_content *c);

/**
 * Does any selector read the live value of a form control -- :valid,
 * :invalid, :in-range, :out-of-range, :placeholder-shown, :user-valid,
 * :user-invalid? Typing changes what those match without mutating the DOM,
 * so an edit must invalidate on their behalf; everywhere else it must not,
 * since that would mean a style pass per keystroke.
 */
bool html_style_features_value_state(struct html_content *c);

/**
 * Does any selector use :hover or :active? Pointer motion is far too
 * frequent to re-select speculatively, so the hover path checks this before
 * it does anything, and a page whose sheets never mention either costs
 * nothing beyond this call.
 */
bool html_style_features_hover(struct html_content *c);

/**
 * Does any :hover / :active appear off the subject of its selector, as in
 * `.card:hover .title`? If not, a change of hover state can only have
 * changed the style of the element itself, and its subtree can be left
 * alone.
 *
 * Pointer state only: sharing this answer and the carrier sets with the
 * focus family was tried and let one unbounded focus carrier turn every
 * element into a hover carrier (see scan_compound_has_hover() in libcss).
 */
bool html_style_features_hover_reach(struct html_content *c);

/** html_style_features_hover_carrier() answers. */
enum {
	/** No `X:hover Y` rule can have this element as its X, so its hover
	 * transition changes nothing below it. */
	NSK_HOVER_CARRIER_NONE = 0,
	/** Only an element-type carrier matches (`div:hover a` and the
	 * element is a `<div>`). True of thousands of elements per page, so
	 * the caller should bound what it spends on the strength of it. */
	NSK_HOVER_CARRIER_WEAK,
	/** A class or id carrier matches -- or the sheets' carriers could
	 * not be bounded at all, which answers the same way. */
	NSK_HOVER_CARRIER_STRONG
};

/**
 * Can a change of hover state on THIS element restyle anything below it?
 *
 * html_style_features_hover_reach() answers the page-wide question -- does
 * `X:hover Y` appear anywhere -- and on a page that says yes every pointer
 * move had to re-select the whole subtree of every element whose hover state
 * changed. The two ends of an ordinary move are the page's top-level
 * containers (a site header and its main outlet), so that was the document,
 * twice per move: discuss.codemirror.net blew the 400-element restyle budget
 * on 11 of its 24 hover re-boxes and then paid a 4-8 s rebuild of both
 * containers for a pointer crossing a nav link.
 *
 * libcss reports the names each off-subject `:hover` compound requires of
 * its element (CSS_SELECTOR_FEATURE_HOVER_ATOM, ..._TAG). An element
 * carrying none of them is the ancestor in no `X:hover Y`. Conservative in
 * both directions: unbounded carriers (`*:hover .x`), a failed scan or a
 * NULL node answer STRONG.
 */
int html_style_features_hover_carrier(struct html_content *c,
		struct dom_node *node);

/**
 * Does any selector use :focus, :focus-within or :focus-visible? A click
 * moves the focus, so without this gate every click on a page restyled the
 * focus chain and -- when anything in it changed layout -- asked for a
 * re-box that could not say which element it was for, i.e. a full one. The
 * default sheet mentions none of the three, so an ordinary page answers
 * false and a click costs nothing here.
 */
bool html_style_features_focus(struct html_content *c);

/**
 * Does any selector read a checkable control's live state -- :checked,
 * :indeterminate or :default? Checkedness changes with no attribute
 * mutation to announce it, so the click paths invalidate on its behalf;
 * on a page whose sheets never ask, that invalidation (a full style-cache
 * flush, for a radio) is pure loss.
 */
bool html_style_features_checked(struct html_content *c);

/**
 * Does any selector use :defined? Only then can customElements.define()
 * change what matches -- and on a page that never mentions it, a define
 * (youtube registers ~250) must not cost a style-cache flush and a full
 * re-box each.
 */
bool html_style_features_defined(struct html_content *c);

#endif
