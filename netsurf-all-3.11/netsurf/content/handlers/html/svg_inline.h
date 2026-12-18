/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Inline SVG (<svg> element in HTML) support.
 */

#ifndef netsurf_html_svg_inline_h_
#define netsurf_html_svg_inline_h_

#include <stdbool.h>

struct dom_node;
struct html_content;
struct box;

/**
 * Render an inline <svg> element as a replaced image object.
 *
 * Serialises the element's subtree to standalone SVG, wraps it in a
 * data:image/svg+xml URL and fetches it so the libsvgtiny image handler
 * renders it. Identical icons share one URL (the content cache parses each
 * unique icon once). `currentColor` is substituted with the box's CSS colour.
 *
 * \param n                 the <svg> DOM node
 * \param content           containing HTML content
 * \param box               box created for the element
 * \param convert_children  set to false (children are drawn by the object)
 * \return true on success (including graceful no-ops), false on fatal error
 */
bool nsk_box_svg(struct dom_node *n, struct html_content *content,
		struct box *box, bool *convert_children);

/**
 * Remember an inline <svg> whose `<use href="#id">` named a symbol this
 * document does not have yet.
 *
 * The sprite that defines it is a separate fetch, so on a slow connection
 * every icon on the page is serialised before its symbol exists and comes
 * out empty. Called by the serialiser's owner, not by the serialiser.
 */
void nsk_svg_use_pending(struct html_content *c, struct dom_node *svg);

/**
 * \a inserted may define sprite symbols: re-box every icon whose `<use>`
 * could not resolve.
 *
 * Called from the node-inserted path. Returns immediately when nothing is
 * pending -- one integer compare, which is what it costs on every page that
 * has no such icons -- and otherwise only when the inserted subtree really
 * does contain a <symbol>, so the hundreds of ICON insertions a page makes
 * do not each buy a re-box.
 */
void nsk_svg_use_symbols_arrived(struct html_content *c,
		struct dom_node *inserted);

#endif
