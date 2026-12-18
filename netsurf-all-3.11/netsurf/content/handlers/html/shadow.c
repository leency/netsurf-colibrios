/*
 * Copyright 2026 NetSurf KolibriOS port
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
 * Declarative shadow DOM (see shadow.h).
 */

#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#include <dom/dom.h>
#include <dom/bindings/hubbub/parser.h>

#include "utils/corestrings.h"
#include "utils/log.h"

#include "html/shadow.h"

/**
 * Test an element's tag name. HTML uppercases its element names in the DOM;
 * foreign (SVG) elements keep their case, and a shadow host must be an HTML
 * element, so an exact match is what we want here.
 */
static bool node_name_is(dom_node *n, const char *upper)
{
	dom_string *name = NULL;
	bool match;

	if (dom_node_get_node_name(n, &name) != DOM_NO_ERR || name == NULL) {
		return false;
	}

	match = strcmp(dom_string_data(name), upper) == 0;
	dom_string_unref(name);

	return match;
}


static bool node_is_element(dom_node *n)
{
	dom_node_type type;

	return dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
			type == DOM_ELEMENT_NODE;
}


/**
 * Is this `<template>` a declarative shadow root?
 *
 * `shadowrootmode` is the standard attribute; `shadowroot` was the name used
 * by the original Chrome prototype and is still shipped for compatibility by
 * real sites (www.redhat.com emits both).
 */
static bool template_is_shadow_root(dom_node *n);

/* exported interface documented in html/shadow.h */
bool html_shadow_is_root_template(dom_node *n)
{
	return template_is_shadow_root(n);
}

static bool template_is_shadow_root(dom_node *n)
{
	dom_string *val = NULL;
	bool found = false;

	if (node_name_is(n, "TEMPLATE") == false) {
		return false;
	}

	if (dom_element_get_attribute(n, corestring_dom_shadowrootmode,
			&val) == DOM_NO_ERR && val != NULL) {
		dom_string_unref(val);
		found = true;
	} else if (dom_element_get_attribute(n, corestring_dom_shadowroot,
			&val) == DOM_NO_ERR && val != NULL) {
		dom_string_unref(val);
		found = true;
	}

	return found;
}


static void *get_data(dom_node *n, dom_string *key)
{
	void *data = NULL;

	if (dom_node_get_user_data(n, key, &data) != DOM_NO_ERR) {
		return NULL;
	}

	return data;
}


static void set_data(dom_node *n, dom_string *key, void *data)
{
	void *old = NULL;

	if (data == NULL && get_data(n, key) == NULL) {
		/* Nothing to clear. Worth checking: libdom allocates an entry
		 * for the key either way, and the clearing pass runs over
		 * every element of every page. */
		return;
	}

	/* The stored nodes are always an ancestor, a descendant or a sibling
	 * of the node they are recorded on, so they cannot outlive it and no
	 * reference is taken. Every element is cleared before each pass, so a
	 * node that leaves the tree cannot leave a stale pointer behind on one
	 * that stays. */
	(void) dom_node_set_user_data(n, key, data, NULL, (void *) &old);
}


/**
 * Next node in document order within \a root.
 *
 * \param n        Current node; always unreferenced
 * \param root     Subtree root, never walked past
 * \param descend  Whether to walk into \a n's children
 * \return Referenced next node, or NULL when the subtree is exhausted
 */
/**
 * Where a `<template>`'s children actually live.
 *
 * libdom keeps them in a content DocumentFragment rather than under the
 * element (dom_html_template_get_content()), which is what keeps a template's
 * markup out of rendering and selector matching. Everything here that wants to
 * look *inside* a shadow template has to ask for the fragment: reading the
 * element's own children finds nothing, and a shadow host whose tree is
 * "empty" generates no boxes at all -- www.redhat.com's whole masthead
 * (`<rh-navigation-primary>` and every other rh-* component) vanished the day
 * the fragment landed.
 *
 * Falls back to the element itself, so a build whose parser still parents the
 * children directly behaves as it did before.
 *
 * \return Referenced node to look under, or NULL
 */
static dom_node *template_content(dom_node *tmpl)
{
	dom_node *frag = NULL;

	if (dom_html_template_get_content(tmpl, &frag) == DOM_NO_ERR &&
			frag != NULL) {
		return frag;
	}

	return dom_node_ref(tmpl);
}


/* exported interface documented in html/shadow.h */
dom_node *html_shadow_template_content(dom_node *tmpl)
{
	return template_content(tmpl);
}


static dom_node *walk_next(dom_node *n, dom_node *root, bool descend)
{
	dom_node *next = NULL;

	if (descend &&
	    dom_node_get_first_child(n, &next) == DOM_NO_ERR && next != NULL) {
		dom_node_unref(n);
		return next;
	}

	while (n != NULL) {
		dom_node *parent = NULL;

		if (n == root) {
			dom_node_unref(n);
			return NULL;
		}

		if (dom_node_get_next_sibling(n, &next) == DOM_NO_ERR &&
				next != NULL) {
			dom_node_unref(n);
			return next;
		}

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
			dom_node_unref(n);
			return NULL;
		}

		dom_node_unref(n);
		n = parent;
	}

	return NULL;
}


/**
 * Slot name of a slot element: its `name` attribute, or "" for the default
 * slot.
 */
static bool slot_name_matches(dom_node *slot, dom_string *want)
{
	dom_string *name = NULL;
	bool match;

	if (dom_element_get_attribute(slot, corestring_dom_name,
			&name) != DOM_NO_ERR) {
		name = NULL;
	}

	if (want == NULL) {
		/* Default slot: matches a slot with no name, or name="". */
		match = (name == NULL) || (dom_string_length(name) == 0);
	} else if (name == NULL) {
		match = false;
	} else {
		match = dom_string_isequal(name, want);
	}

	if (name != NULL) {
		dom_string_unref(name);
	}

	return match;
}


/**
 * Find the slot in \a tmpl's subtree that claims name \a want.
 *
 * Nested `<template>` subtrees are skipped: a plain template's contents are
 * inert, and a nested shadow template's slots belong to the inner host.
 *
 * \return Referenced slot element, or NULL
 */
static dom_node *find_slot(dom_node *tmpl, dom_string *want)
{
	dom_node *frag = template_content(tmpl);
	dom_node *n;

	/* Bounded by the fragment: the walk climbs to its root and stops, so it
	 * can never wander out into the host's own siblings. */
	n = walk_next(dom_node_ref(frag), frag, true);
	while (n != NULL) {
		bool descend = true;

		if (node_is_element(n)) {
			if (node_name_is(n, "SLOT")) {
				if (slot_name_matches(n, want)) {
					dom_node_unref(frag);
					return n;
				}
			} else if (node_name_is(n, "TEMPLATE")) {
				descend = false;
			}
		}

		n = walk_next(n, frag, descend);
	}

	dom_node_unref(frag);

	return NULL;
}


/**
 * Attach \a host's declarative shadow root, if it has one, and assign its
 * light children to the shadow tree's slots.
 */
static void attach_host(dom_node *host)
{
	dom_node *child = NULL;
	dom_node *tmpl = NULL;

	/* shadow_visit() offers every node; only an element can be a host. */
	if (node_is_element(host) == false) {
		return;
	}

	/* A shadow root is declared by a `<template>` that is a direct child
	 * of the host. Only the first one counts: attaching a second shadow
	 * root to the same host fails, and the spec leaves such a template
	 * alone as an ordinary (inert) one. */
	if (dom_node_get_first_child(host, &child) != DOM_NO_ERR) {
		return;
	}

	while (child != NULL) {
		dom_node *next = NULL;

		if (node_is_element(child) && template_is_shadow_root(child)) {
			tmpl = child;
			break;
		}

		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(child);
		child = next;
	}

	if (tmpl == NULL) {
		return;
	}

	set_data(host, corestring_dom___ns_key_shadow_root, tmpl);

	/* Assign the light children. An element goes to the slot named by its
	 * `slot` attribute; everything else (including text) goes to the
	 * default slot. A child no slot claims stays unassigned, and is
	 * therefore never reached by the flat tree walk -- which is exactly
	 * how it should render: not at all. */
	if (dom_node_get_first_child(host, &child) != DOM_NO_ERR) {
		child = NULL;
	}

	while (child != NULL) {
		dom_node *next = NULL;
		dom_string *want = NULL;
		dom_node *slot;

		if (child == tmpl) {
			goto next_child;
		}

		if (node_is_element(child) &&
		    dom_element_get_attribute(child, corestring_dom_slot,
				&want) != DOM_NO_ERR) {
			want = NULL;
		}
		if (want != NULL && dom_string_length(want) == 0) {
			/* slot="" is the default slot */
			dom_string_unref(want);
			want = NULL;
		}

		slot = find_slot(tmpl, want);
		if (want != NULL) {
			dom_string_unref(want);
		}

		if (slot != NULL) {
			set_data(child, corestring_dom___ns_key_shadow_slot,
					slot);
			set_data(slot,
				corestring_dom___ns_key_shadow_slot_host,
				host);
			dom_node_unref(slot);
		} else {
			/* Unclaimed: say so, rather than leave whatever the
			 * child was carrying. A child moved in from another
			 * host, or one that was out of the document while the
			 * clearing pass ran, still holds a slot pointer from a
			 * tree that may not exist any more -- and slot_of()
			 * would trust it, because this child's parent IS a
			 * host. Every host walks all its children here, so
			 * after this pass no child of a host holds a stale
			 * assignment. */
			set_data(child, corestring_dom___ns_key_shadow_slot,
					NULL);
		}

	next_child:
		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(child);
		child = next;
	}

	dom_node_unref(tmpl);
}


/** Deepest nesting of shadow trees a single pass will enter. */
#define SHADOW_MAX_NESTING 64

/** Called for every element the visit reaches. */
typedef void (*shadow_visit_fn)(dom_node *n);

/**
 * Visit every element under \a root, entering shadow templates' content.
 *
 * The DOM walk alone stops at a shadow template, because its children live in
 * a fragment hanging off user data rather than under the element -- and a
 * fragment has no parent, so walk_next() could not climb back out of one even
 * if it descended. Collect the fragments instead and walk each as its own root
 * afterwards, so shadow trees NESTED in shadow trees are reached: a design
 * system nests them freely (redhat.com puts `<rh-icon>` inside
 * `<rh-navigation-primary>`, each with a template of its own), and only the
 * outermost host was being attached.
 */
static void shadow_visit(dom_node *root, shadow_visit_fn fn)
{
	/* The fragments still to walk. This is NOT bounded by nesting depth:
	 * a whole tree is walked before any of its fragments is, so every
	 * shadow root at one level sits here at once -- and reddit.com's
	 * feed has hundreds of hosts in the light DOM (24 posts, each a
	 * dozen components). With a fixed 64-entry array the 65th and later
	 * were silently "left unattached", and which ones those were
	 * depended on the walk's root: a full re-box dropped a different set
	 * than the subtree re-box before it, so a post's "..." menu flipped
	 * between hidden (its <rpl-dropdown> attached, the menu slotted
	 * under a display:none popup) and painted open (host unattached,
	 * its light <faceplate-menu> laid out in the flow) from one
	 * conversion to the next. The array grows; SHADOW_MAX_NESTING is
	 * now only the OOM fallback's size. */
	dom_node *fixed[SHADOW_MAX_NESTING];
	dom_node **pending = fixed;
	size_t cap = SHADOW_MAX_NESTING;
	size_t n_pending = 0;
	dom_node *cur = dom_node_ref(root);

	while (cur != NULL) {
		dom_node *n = dom_node_ref(cur);

		while (n != NULL) {
			/* Every node, not just every element: a light child
			 * assigned to a slot can be a TEXT node (attach_host()
			 * gives one the default slot like any other), and the
			 * clearing pass has to reach those too. */
			fn(n);

			if (node_is_element(n)) {
				if (template_is_shadow_root(n)) {
					if (n_pending == cap) {
						size_t ncap = cap * 2;
						dom_node **grown;

						if (pending == fixed) {
							grown = malloc(ncap *
								sizeof(*grown));
							if (grown != NULL) {
								memcpy(grown, fixed,
								       sizeof(fixed));
							}
						} else {
							grown = realloc(pending,
								ncap *
								sizeof(*grown));
						}
						if (grown != NULL) {
							pending = grown;
							cap = ncap;
						}
					}
					if (n_pending < cap) {
						pending[n_pending++] =
							template_content(n);
					}
					/* else: out of memory; the tree is
					 * left unattached rather than
					 * risking the walk. */
				}
			}
			n = walk_next(n, cur, true);
		}

		dom_node_unref(cur);
		cur = (n_pending > 0) ? pending[--n_pending] : NULL;
	}

	if (pending != fixed) {
		free(pending);
	}
}


static void shadow_clear_one(dom_node *n)
{
	if (node_is_element(n) == false) {
		/* A text node can only ever carry the slot assignment --
		 * it hosts nothing and is no slot -- so one lookup is the
		 * whole job, and this pass runs over every character of the
		 * document. */
		set_data(n, corestring_dom___ns_key_shadow_slot, NULL);
		return;
	}

	set_data(n, corestring_dom___ns_key_shadow_root, NULL);
	set_data(n, corestring_dom___ns_key_shadow_slot, NULL);
	set_data(n, corestring_dom___ns_key_shadow_slot_host, NULL);
}


/* exported function documented in html/shadow.h */
/* How many shadow roots have been attached, ever. Only ever compared with
 * zero: it is the "can any of the flat-tree machinery apply?" question, and
 * the answer is no for the overwhelming majority of pages. Never decremented
 * -- a document that had a shadow root keeps the slow path for the session,
 * which is the safe direction to be wrong in. */
static unsigned int nsk_shadow_attached;

/* exported function documented in html/shadow.h */
bool html_shadow_in_use(void)
{
	return nsk_shadow_attached != 0;
}

/* exported function documented in html/shadow.h */
const unsigned int *html_shadow_armed(void)
{
	return &nsk_shadow_attached;
}

void html_shadow_attach(dom_node *root)
{
	dom_node *n;
	bool have_dsd = false;
	bool was_attached;

	/* Look before touching anything: the overwhelming majority of pages
	 * have no declarative shadow DOM at all, and for those this read-only
	 * walk is the whole cost. */
	n = dom_node_ref(root);
	while (n != NULL) {
		if (node_is_element(n) && template_is_shadow_root(n)) {
			have_dsd = true;
			dom_node_unref(n);
			break;
		}
		n = walk_next(n, root, true);
	}

	/* The root is never itself a slot, so its slot-host entry is free to
	 * record that this tree carries an assignment that may need clearing
	 * -- the case where a mutation removed the last shadow template. */
	was_attached = get_data(root,
			corestring_dom___ns_key_shadow_slot_host) != NULL;

	if (have_dsd == false && was_attached == false) {
		return;
	}

	/* Pass one: forget the previous assignment. Doing this as its own walk
	 * keeps a re-run correct no matter how the tree changed -- clearing as
	 * we go in pass two would wipe entries the same pass had just made. */
	shadow_visit(root, shadow_clear_one);

	if (have_dsd == false) {
		return;
	}

	/* Pass two: attach each host and assign its children to slots. */
	nsk_shadow_attached++;	/* arms the flat-tree walks; see above */
	shadow_visit(root, attach_host);

	set_data(root, corestring_dom___ns_key_shadow_slot_host, root);
}


/* exported function documented in html/shadow.h */
dom_node *html_shadow_first_child(dom_node *n)
{
	dom_node *first = NULL;
	dom_node *tmpl;

	/* A shadow host's children are its shadow tree's, not its own. The
	 * template element itself is skipped rather than removed from the
	 * document, so it is simply never visited. */
	tmpl = get_data(n, corestring_dom___ns_key_shadow_root);
	if (tmpl != NULL) {
		dom_node *frag = template_content(tmpl);

		if (dom_node_get_first_child(frag, &first) != DOM_NO_ERR) {
			first = NULL;
		}
		dom_node_unref(frag);

		return first;
	}

	/* A slot stands in for the light children assigned to it. With none
	 * assigned it renders its own children instead -- the fallback
	 * content, which is what the plain DOM walk below gives us. */
	{
		dom_node *host;
		dom_node *child = NULL;

		/* A <slot> outside any shadow tree has no host recorded, and
		 * is just an ordinary unknown element. */
		host = get_data(n, corestring_dom___ns_key_shadow_slot_host);
		if (host == NULL || node_name_is(n, "SLOT") == false) {
			goto plain;
		}

		if (dom_node_get_first_child(host, &child) != DOM_NO_ERR) {
			child = NULL;
		}

		while (child != NULL) {
			dom_node *next = NULL;

			if (get_data(child,
				corestring_dom___ns_key_shadow_slot) == n) {
				return child;
			}

			if (dom_node_get_next_sibling(child,
					&next) != DOM_NO_ERR) {
				next = NULL;
			}
			dom_node_unref(child);
			child = next;
		}
	}

plain:
	if (dom_node_get_first_child(n, &first) != DOM_NO_ERR) {
		return NULL;
	}

	return first;
}


/**
 * The slot \a n is assigned to, if that assignment is still good.
 *
 * An assignment is only ever made to a light child of a shadow host, so a node
 * whose parent is not a host any more cannot be slotted -- whatever an old
 * entry says. That check matters because the recorded slot is a BORROWED
 * pointer into a shadow tree the page may since have thrown away: youtube.com
 * (Polymer through the attachShadow polyfill, which plants a
 * `<template shadowrootmode>`) removes a component's light children and
 * re-inserts them elsewhere all the time, and a re-inserted node used to bring
 * its old slot with it. The flat-tree walk then climbed out of a tree that no
 * longer had boxes -- or, once the slot itself was gone, out of nothing at all,
 * which is where box_construct_text() found a text node with no containing
 * block and asserted.
 *
 * The clearing pass in html_shadow_attach() keeps in-document nodes honest;
 * this covers the ones that were out of the document while it ran. Only \a n
 * and its parent are touched, never the recorded slot, so a stale entry is
 * rejected without ever being dereferenced.
 *
 * \return Borrowed slot pointer, or NULL
 */
static dom_node *slot_of(dom_node *n)
{
	dom_node *slot = get_data(n, corestring_dom___ns_key_shadow_slot);
	dom_node *parent = NULL;
	bool host;

	if (slot == NULL) {
		return NULL;
	}

	if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR ||
			parent == NULL) {
		return NULL;
	}

	host = get_data(parent, corestring_dom___ns_key_shadow_root) != NULL;
	dom_node_unref(parent);

	return host ? slot : NULL;
}


/* exported function documented in html/shadow.h */
dom_node *html_shadow_next_sibling(dom_node *n)
{
	dom_node *slot;
	dom_node *next = NULL;

	slot = slot_of(n);
	if (slot != NULL) {
		/* Slotted: the flat siblings are the other light children
		 * assigned to the same slot, in tree order. Any children in
		 * between belong to a different slot, or to none. */
		if (dom_node_get_next_sibling(n, &next) != DOM_NO_ERR) {
			return NULL;
		}

		while (next != NULL) {
			dom_node *after = NULL;

			if (get_data(next,
				corestring_dom___ns_key_shadow_slot) == slot) {
				return next;
			}

			if (dom_node_get_next_sibling(next,
					&after) != DOM_NO_ERR) {
				after = NULL;
			}
			dom_node_unref(next);
			next = after;
		}

		return NULL;
	}

	if (dom_node_get_next_sibling(n, &next) != DOM_NO_ERR) {
		return NULL;
	}

	return next;
}


/* exported function documented in html/shadow.h */
dom_node *html_shadow_assigned_slot(dom_node *n)
{
	dom_node *slot;

	if (html_shadow_in_use() == false) {
		return NULL;	/* no slots exist; see html_shadow_parent */
	}

	slot = slot_of(n);

	if (slot != NULL) {
		return dom_node_ref(slot);
	}

	return NULL;
}


/* exported function documented in html/shadow.h */
/* exported interface documented in html/shadow.h */
bool html_shadow_connected(dom_node *n)
{
	dom_node *cur = n;
	unsigned int guard = 0;
	bool connected = false;

	if (cur == NULL) {
		return false;
	}
	dom_node_ref(cur);

	/* This climbs on STRUCTURE alone -- the DOM parent, and the
	 * content-fragment-to-<template> link libdom keeps natively -- rather
	 * than through html_shadow_parent().
	 *
	 * html_shadow_parent() answers with the DOM parent verbatim until
	 * html_shadow_in_use() is true, and that flag is only armed by
	 * html_shadow_attach(), which runs from BOX CONSTRUCTION. A content
	 * fragment has no parent, so before the document's first box
	 * conversion every node inside every shadow tree looked disconnected.
	 *
	 * That is the whole of archive.org. Its <app-root> is the only
	 * component in the light DOM; everything else Lit stamps lands in
	 * app-root's shadow root while the content is still LOADING, so
	 * dom_event.c's connect gate said "not connected" and
	 * connectedCallback never ran -- no createRenderRoot(), no
	 * enableUpdating(), updateComplete never settling, and the page
	 * frozen at thirteen empty boxes with no error anywhere. The one box
	 * conversion at the end of the load then arms the flag, far too late
	 * for the reactions that were dropped along the way.
	 *
	 * Node::isConnected (Node.bnd) has always answered this question
	 * correctly, and answers it exactly this way; the two must agree,
	 * because a component that reads el.isConnected as true and never
	 * receives connectedCallback is in a state the DOM does not have.
	 *
	 * Slots are deliberately not consulted: a light child assigned to a
	 * slot is connected through its own DOM parent regardless of where
	 * the flat tree renders it, so the slot hop can only get this wrong.
	 *
	 * The cap is a safety net, not a limit anyone should reach: a
	 * mis-linked shadow host could otherwise make this walk forever. */
	while (cur != NULL && guard++ < 4096) {
		dom_node_type type = DOM_ELEMENT_NODE;
		dom_node *parent = NULL;

		if (dom_node_get_node_type(cur, &type) == DOM_NO_ERR &&
		    type == DOM_DOCUMENT_NODE) {
			connected = true;
			break;
		}

		if (dom_node_get_parent_node(cur, &parent) != DOM_NO_ERR) {
			parent = NULL;
		}

		if (parent == NULL) {
			dom_node *tmpl = NULL;

			/* No parent: this may be a shadow root's content
			 * fragment, which libdom can map back to the
			 * <template> holding it. An ORDINARY template's
			 * content stays disconnected -- which is what a real
			 * browser reports too -- so the shadowrootmode test
			 * is what separates the two. */
			if (dom_html_template_get_element(cur,
					&tmpl) == DOM_NO_ERR && tmpl != NULL) {
				if (node_is_element(tmpl) &&
				    template_is_shadow_root(tmpl)) {
					parent = tmpl;
				} else {
					dom_node_unref(tmpl);
				}
			}
		}

		dom_node_unref(cur);
		cur = parent;
	}

	if (cur != NULL) {
		dom_node_unref(cur);
	}

	return connected;
}


dom_node *html_shadow_parent(dom_node *n)
{
	dom_node *parent = NULL;
	dom_node *slot;

	/* Nothing has ever declared a shadow root in this process, so a
	 * node's flat parent IS its DOM parent and none of the work below
	 * can apply. This is the ancestor STEP of every descendant
	 * combinator libcss tests -- tens of thousands of calls per element
	 * on a rule-heavy page -- and it was paying two user-data lookups, a
	 * template check and a node-name fetch per link on documents with no
	 * shadow DOM at all. (Nodes inside a plain <template>'s content are
	 * never styled, so the fragment swap below is not needed here.) */
	if (html_shadow_in_use() == false) {
		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
			return NULL;
		}
		return parent;
	}

	slot = slot_of(n);
	if (slot != NULL) {
		return dom_node_ref(slot);
	}

	if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
		return NULL;
	}

	/* The top of a shadow tree's parent is the template's content
	 * FRAGMENT, not the template: swap it for the template so the
	 * host-resolution below sees the arrangement it was written for.
	 * (A fragment must never escape to callers -- it has no element
	 * vtable, and html_css_enclosing_scope() calling an element op on
	 * one is a jump through garbage.) */
	if (parent != NULL) {
		dom_node *tmpl_of = NULL;

		if (dom_html_template_get_element(parent,
				&tmpl_of) == DOM_NO_ERR && tmpl_of != NULL) {
			dom_node_unref(parent);
			parent = tmpl_of;
		}
	}

	/* Climbing out of a shadow tree lands on the host, not on the
	 * template that declared it. */
	if (parent != NULL && node_is_element(parent) &&
			node_name_is(parent, "TEMPLATE")) {
		dom_node *host = NULL;

		if (dom_node_get_parent_node(parent, &host) == DOM_NO_ERR &&
		    host != NULL) {
			if (get_data(host,
				corestring_dom___ns_key_shadow_root) ==
					parent) {
				dom_node_unref(parent);
				return host;
			}
			dom_node_unref(host);
		}
	}

	return parent;
}


/* --- event propagation across shadow boundaries ------------------------ *
 *
 * libdom builds an event's propagation path along DOM parents. That path
 * never enters a shadow tree from a slotted light node, and never leaves one
 * from a node inside it (the content fragment has no parent), so a listener
 * on a shadow host -- which is where a component listens for the clicks on
 * its own slotted trigger, and on the buttons in its own shadow -- saw
 * nothing. reddit.com's post "..." menu is an <rpl-dropdown> in a component's
 * shadow whose trigger is slotted light DOM; its gallery's ">" is a button
 * inside <gallery-carousel>'s shadow. Both dead (2026-09-10).
 *
 * This is the DOM's "get the parent" for the composed path, installed into
 * libdom as its propagation step (dom_node_set_event_parent_hook()):
 *
 *   - a slotted node continues at its slot;
 *   - the top of a shadow tree (the content fragment) continues at the
 *     <template> that holds it, and that at the host -- unless the event is
 *     not composed AND the fragment is the original target's own root, in
 *     which case the path ends at the shadow root, as the spec says.
 */

static bool type_is(dom_string *type, const char *name)
{
	size_t len = strlen(name);

	return dom_string_byte_length(type) == len &&
		memcmp(dom_string_data(type), name, len) == 0;
}

/* The UA events the DOM defines as composed. A page-made event says so
 * through its own flag (Event.bnd sets it from the constructor's init). */
static bool event_is_composed(dom_event *evt)
{
	static const char *const composed_types[] = {
		"click", "dblclick", "auxclick", "contextmenu",
		"mousedown", "mouseup", "mousemove", "mouseover", "mouseout",
		"mouseenter", "mouseleave", "wheel",
		"keydown", "keyup", "keypress",
		"input", "beforeinput",
		"focus", "blur", "focusin", "focusout",
		"pointerdown", "pointerup", "pointermove", "pointerover",
		"pointerout", "pointerenter", "pointerleave", "pointercancel",
		"gotpointercapture", "lostpointercapture",
		"touchstart", "touchend", "touchmove", "touchcancel",
		"dragstart", "drag", "dragenter", "dragleave", "dragover",
		"drop", "dragend",
		"compositionstart", "compositionupdate", "compositionend",
		"selectstart", "copy", "cut", "paste",
		NULL
	};
	dom_string *type = NULL;
	bool flag = false;
	size_t i;

	if (evt == NULL) {
		return false;
	}
	if (dom_event_get_composed(evt, &flag) == DOM_NO_ERR && flag) {
		return true;
	}
	if (dom_event_get_type(evt, &type) != DOM_NO_ERR || type == NULL) {
		return false;
	}
	for (i = 0; composed_types[i] != NULL; i++) {
		if (type_is(type, composed_types[i])) {
			flag = true;
			break;
		}
	}
	dom_string_unref(type);
	return flag;
}

/* The top of the DOM tree holding n (a document, or a parentless
 * fragment/node). Referenced. */
static dom_node *dom_root_of(dom_node *n)
{
	dom_node *cur = dom_node_ref(n);
	unsigned int guard = 0;

	while (guard++ < 4096) {
		dom_node *parent = NULL;

		if (dom_node_get_parent_node(cur, &parent) != DOM_NO_ERR ||
		    parent == NULL) {
			return cur;
		}
		dom_node_unref(cur);
		cur = parent;
	}
	return cur;
}

/* The shadow root (content fragment) holding n, or NULL for a node in the
 * light DOM or in an ordinary template's content. Referenced. */
static dom_node *shadow_root_of(dom_node *n)
{
	dom_node *root = dom_root_of(n);
	dom_node *tmpl = NULL;
	dom_node_type type = DOM_ELEMENT_NODE;

	if (root == NULL) {
		return NULL;
	}
	if (dom_node_get_node_type(root, &type) == DOM_NO_ERR &&
	    type == DOM_DOCUMENT_FRAGMENT_NODE &&
	    dom_html_template_get_element(root, &tmpl) == DOM_NO_ERR &&
	    tmpl != NULL) {
		bool is_shadow = node_is_element(tmpl) &&
			template_is_shadow_root(tmpl);

		dom_node_unref(tmpl);
		if (is_shadow) {
			return root;
		}
	}
	dom_node_unref(root);
	return NULL;
}

/* The host of a shadow root fragment. Referenced. */
static dom_node *host_of_fragment(dom_node *frag)
{
	dom_node *tmpl = NULL;
	dom_node *host = NULL;

	if (dom_html_template_get_element(frag, &tmpl) != DOM_NO_ERR ||
	    tmpl == NULL) {
		return NULL;
	}
	if (dom_node_get_parent_node(tmpl, &host) != DOM_NO_ERR) {
		host = NULL;
	}
	dom_node_unref(tmpl);
	return host;
}

/* Is frag a shadow-including inclusive ancestor of b? */
static bool shadow_including_ancestor(dom_node *frag, dom_node *b)
{
	dom_node *cur = dom_node_ref(b);
	unsigned int guard = 0;

	while (cur != NULL && guard++ < 4096) {
		dom_node *parent = NULL;

		if (cur == frag) {
			dom_node_unref(cur);
			return true;
		}
		if (dom_node_get_parent_node(cur, &parent) != DOM_NO_ERR) {
			parent = NULL;
		}
		if (parent == NULL) {
			dom_node_type type = DOM_ELEMENT_NODE;

			if (dom_node_get_node_type(cur, &type) == DOM_NO_ERR &&
			    type == DOM_DOCUMENT_FRAGMENT_NODE) {
				parent = host_of_fragment(cur);
			}
		}
		dom_node_unref(cur);
		cur = parent;
	}
	if (cur != NULL) {
		dom_node_unref(cur);
	}
	return false;
}


/**
 * Is \a slot still a node of \a n's host's shadow tree?
 *
 * The slot assignment is a raw pointer (set_data takes no reference), and
 * only the attach pass run by box construction refreshes it. Box
 * construction reads it right after that pass; an event can arrive any time
 * in between -- after a framework re-rendered the shadow tree without the
 * <slot>, and the slot was freed. So the event path only follows a slot it
 * can find again, comparing pointers and never dereferencing the stored one.
 */
static bool slot_is_live(dom_node *n, dom_node *slot)
{
	dom_node *host = NULL, *tmpl, *c = NULL, *frag, *w;
	bool tmpl_ok = false, found = false;

	if (dom_node_get_parent_node(n, &host) != DOM_NO_ERR || host == NULL)
		return false;
	tmpl = get_data(host, corestring_dom___ns_key_shadow_root);

	/* The declaring <template> is itself only remembered by pointer:
	 * it has to still be one of the host's children. */
	if (tmpl != NULL &&
	    dom_node_get_first_child(host, &c) == DOM_NO_ERR) {
		while (c != NULL) {
			dom_node *next = NULL;

			if (c == tmpl)
				tmpl_ok = true;
			if (tmpl_ok ||
			    dom_node_get_next_sibling(c, &next) != DOM_NO_ERR)
				next = NULL;
			dom_node_unref(c);
			c = next;
		}
	}
	dom_node_unref(host);
	if (tmpl_ok == false)
		return false;

	frag = template_content(tmpl);
	w = walk_next(dom_node_ref(frag), frag, true);
	while (w != NULL) {
		if (w == slot) {
			found = true;
			dom_node_unref(w);
			break;
		}
		w = walk_next(w, frag, true);
	}
	dom_node_unref(frag);

	return found;
}


/* exported interface documented in html/shadow.h */
dom_node *html_shadow_event_next(dom_node *n, dom_node *target,
		dom_event *evt)
{
	dom_node *parent = NULL;
	dom_node *slot;
	dom_node *tmpl = NULL;
	dom_node_type type = DOM_ELEMENT_NODE;

	if (n == NULL) {
		return NULL;
	}

	if (html_shadow_in_use() == false) {
		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
			return NULL;
		}
		return parent;
	}

	/* A slotted light node: its slot, not its DOM parent -- when that
	 * slot still exists (see slot_is_live()). */
	slot = slot_of(n);
	if (slot != NULL && slot_is_live(n, slot)) {
		return dom_node_ref(slot);
	}

	if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
		return NULL;
	}
	if (parent != NULL) {
		/* The DOM parent -- which for a shadow root's <template> is
		 * the host, so the step out of a shadow tree is: fragment,
		 * template, host. */
		return parent;
	}

	/* No parent: the top of a shadow tree is its content fragment. */
	if (dom_node_get_node_type(n, &type) != DOM_NO_ERR ||
	    type != DOM_DOCUMENT_FRAGMENT_NODE) {
		return NULL;
	}
	if (dom_html_template_get_element(n, &tmpl) != DOM_NO_ERR ||
	    tmpl == NULL) {
		return NULL;
	}
	if (node_is_element(tmpl) == false ||
	    template_is_shadow_root(tmpl) == false) {
		dom_node_unref(tmpl);
		return NULL;
	}

	/* A non-composed event fired INSIDE this shadow tree stops here; one
	 * that entered through a slot (its target's root is elsewhere)
	 * carries on out, composed or not. */
	if (event_is_composed(evt) == false && target != NULL) {
		dom_node *root = dom_root_of(target);
		bool own = (root == n);

		if (root != NULL) {
			dom_node_unref(root);
		}
		if (own) {
			dom_node_unref(tmpl);
			return NULL;
		}
	}

	return tmpl;
}


/* exported interface documented in html/shadow.h */
dom_node *html_shadow_retarget(dom_node *a, dom_node *b)
{
	dom_node *cur;
	unsigned int guard = 0;

	if (a == NULL) {
		return NULL;
	}
	cur = dom_node_ref(a);
	if (html_shadow_in_use() == false) {
		return cur;
	}

	while (guard++ < 64) {
		dom_node *frag = shadow_root_of(cur);
		dom_node *host;

		if (frag == NULL) {
			return cur;
		}
		if (b != NULL && shadow_including_ancestor(frag, b)) {
			dom_node_unref(frag);
			return cur;
		}
		host = host_of_fragment(frag);
		dom_node_unref(frag);
		if (host == NULL) {
			return cur;
		}
		dom_node_unref(cur);
		cur = host;
	}
	return cur;
}


static dom_node_internal *event_parent_hook(dom_node_internal *node,
		dom_node_internal *target, struct dom_event *evt)
{
	dom_node *next = html_shadow_event_next((dom_node *) node,
			(dom_node *) target, (dom_event *) evt);

	/* Borrowed: the tree (parent, slot assignment, template link) holds
	 * the node for the whole dispatch, and libdom's target array takes
	 * its own reference. */
	if (next != NULL) {
		dom_node_unref(next);
	}
	return (dom_node_internal *) next;
}


/* exported interface documented in html/shadow.h */
void html_shadow_install_event_hook(void)
{
	dom_node_set_event_parent_hook(event_parent_hook);
}
