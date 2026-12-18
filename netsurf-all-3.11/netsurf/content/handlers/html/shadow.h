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
 * Declarative shadow DOM: shadow root attachment and flat tree traversal.
 *
 * The HTML parser is supposed to turn `<template shadowrootmode>` into a
 * shadow root on its parent, and the renderer then walks the *flat tree*:
 * a shadow host's own children are replaced by the shadow tree, and each
 * `<slot>` in that tree stands in for the light children assigned to it.
 * Light children that no slot claims are not rendered at all.
 *
 * libdom has no shadow DOM, so this implements the parts the renderer needs
 * without changing the document tree: html_shadow_attach() records the
 * host/slot relationships as DOM user data, and the html_shadow_*() accessors
 * present the flat tree to box construction. The shadow template stays a child
 * of its host in the DOM -- it is simply never visited, because the host
 * descends straight into the template's children.
 *
 * Not covered here (see html_create_style_element(), which drops them): the
 * shadow tree's own stylesheets. They are scoped to the shadow root, and
 * NetSurf has no tree scopes, so they are ignored rather than leaked into the
 * document cascade.
 */

#ifndef NETSURF_HTML_SHADOW_H
#define NETSURF_HTML_SHADOW_H

#include <dom/dom.h>

/**
 * Find declarative shadow roots in a tree and assign light children to slots.
 *
 * Safe to call repeatedly on the same tree: it recomputes the assignment,
 * which is what a re-conversion after a DOM mutation needs.
 *
 * \param root  Root node of the tree to scan (not referenced)
 */
void html_shadow_attach(dom_node *root);

/**
 * Has any shadow root been attached in this process?
 *
 * False on the overwhelming majority of pages, and the flat-tree walks
 * (html_shadow_parent(), html_shadow_assigned_slot()) then reduce to the
 * plain DOM parent -- which matters because they are the ancestor step of
 * every descendant-combinator test libcss makes.
 */
bool html_shadow_in_use(void);

/**
 * The counter behind html_shadow_in_use(), for libcss to read at selection
 * time (css_select_ctx_set_shadow_probe): the first root is usually attached
 * after the selection context was built, so a copied flag would be stale.
 */
const unsigned int *html_shadow_armed(void);

/**
 * Is  n a `<template>` that declares a shadow root?
 *
 * Such a template is the shadow root, not markup: a real browser consumes it
 * during parsing and it is gone from the tree by the time script or a
 * serialiser can see it. This port keeps it in place as the container for the
 * content fragment, so everything that walks or SERIALISES the light DOM has
 * to skip it explicitly -- otherwise innerHTML on the host hands back the
 * component's whole stylesheet (ibm.com: 346 characters where a browser gives
 * 19; tests/slotassign.html).
 */
bool html_shadow_is_root_template(dom_node *n);

/**
 * The content fragment a shadow-root `<template>` keeps its tree in.
 *
 * libdom parents a template's children under a DocumentFragment, not the
 * element, so a walk over the light DOM never sees them. Anything that has
 * to reach every element that just entered the document -- the insertion
 * pass that gives an <iframe> its browsing context -- has to step into the
 * fragment by hand.
 *
 * \param tmpl  A shadow-root template (html_shadow_is_root_template())
 * \return Referenced fragment (or the template itself on a build whose parser
 *         parents children directly), never NULL
 */
dom_node *html_shadow_template_content(dom_node *tmpl);

/**
 * First child of \a n in the flat tree.
 *
 * \param n  Node to walk into
 * \return Referenced node, or NULL if \a n has no flat-tree children
 */
dom_node *html_shadow_first_child(dom_node *n);

/**
 * Next sibling of \a n in the flat tree.
 *
 * \param n  Node to walk on from
 * \return Referenced node, or NULL if \a n is the last of its flat siblings
 */
dom_node *html_shadow_next_sibling(dom_node *n);

/**
 * Parent of \a n in the flat tree.
 *
 * \param n  Node to walk up from
 * \return Referenced node, or NULL if \a n is the flat-tree root
 */
dom_node *html_shadow_parent(dom_node *n);

/**
 * The slot a light node was assigned to, if any.
 *
 * \param n  Node to look up
 * \return Referenced slot element, or NULL if \a n is not slotted
 */
dom_node *html_shadow_assigned_slot(dom_node *n);

/**
 * Is  n connected to the document through the FLAT tree?
 *
 * dom_node_in_document() answers the libdom-tree question, and shadow
 * content is not in the libdom tree: a shadow root here is a
 * `<template shadowrootmode>` whose children libdom keeps in a content
 * fragment, and a fragment has no parent. So every element inside every
 * shadow tree reads as not-in-document, and anything gated on that never
 * happens to it -- custom element connectedCallback reactions above all.
 *
 * That is what left bbc.com's video player a shell. SMP builds its UI from
 * custom elements inside its own shadow root; they upgraded (the constructor
 * ran) but never received connectedCallback, so <smp-video-layout> and its
 * siblings stayed empty, and the first thing to look inside them died on
 * "cannot read property 'style' of undefined" from a timer, far from the
 * cause.
 *
 * \param n  Node to test
 * eturn true when walking html_shadow_parent() from  n reaches the
 *         document
 */
bool html_shadow_connected(dom_node *n);

/**
 * The next node on an event's propagation path: the DOM's "get the parent"
 * over the composed tree (a slotted node continues at its slot, a shadow
 * tree's content fragment at its <template> and then at the host).
 *
 * \param n       Node the path is at
 * \param target  The event's original target (decides where a non-composed
 *                event stops); may be NULL
 * \param evt     The event, for its composed flag and type; may be NULL
 * \return Referenced node, or NULL at the end of the path
 */
dom_node *html_shadow_event_next(dom_node *n, dom_node *target,
		dom_event *evt);

/**
 * DOM "retarget": the node \a a as a listener on \a b may see it -- \a a
 * itself when it is in a tree \a b can reach, otherwise the host of the
 * shadow tree hiding it (repeatedly). With \a b NULL every shadow boundary
 * is crossed, which is what the Window sees.
 *
 * \return Referenced node, never NULL for a non-NULL \a a
 */
dom_node *html_shadow_retarget(dom_node *a, dom_node *b);

/**
 * Install html_shadow_event_next() as libdom's propagation step.
 */
void html_shadow_install_event_hook(void);

#endif
