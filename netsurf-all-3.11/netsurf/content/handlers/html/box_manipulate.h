/*
 * Copyright 2005 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2003 Phil Mellor <monkeyson@users.sourceforge.net>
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
 * Box tree manipulation interface.
 */

#ifndef NETSURF_HTML_BOX_MANIPULATE_H
#define NETSURF_HTML_BOX_MANIPULATE_H


/**
 * Create a box tree node.
 *
 * \param  styles       selection results for the box, or NULL
 * \param  style        computed style for the box (not copied), or 0
 * \param  style_owned  whether style is owned by this box
 * \param  href         href for the box (copied), or 0
 * \param  target       target for the box (not copied), or 0
 * \param  title        title for the box (not copied), or 0
 * \param  id           id for the box (not copied), or 0
 * \param  context      context for allocations
 * \return  allocated and initialised box, or 0 on memory exhaustion
 *
 * styles is always owned by the box, if it is set.
 * style is only owned by the box in the case of implied boxes.
 */
struct box * box_create(css_select_results *styles, css_computed_style *style, bool style_owned, struct nsurl *href, const char *target, const char *title, lwc_string *id, void *context);


/**
 * Add a child to a box tree node.
 *
 * \param parent box giving birth
 * \param child box to link as last child of parent
 */
void box_add_child(struct box *parent, struct box *child);


/**
 * Insert a new box as a sibling to a box in a tree.
 *
 * \param box box already in tree
 * \param new_box box to link into tree as next sibling
 */
void box_insert_sibling(struct box *box, struct box *new_box);


/**
 * Unlink a box from the box tree and then free it recursively.
 *
 * \param box box to unlink and free recursively.
 */
void box_unlink_and_free(struct box *box);


/**
 * Free a box tree recursively.
 *
 * \param  box  box to free recursively
 *
 * The box and all its children is freed.
 */
void box_free(struct box *box);


/**
 * Free the data in a single box structure.
 *
 * \param box box to free
 */
void box_free_box(struct box *box);


/**
 * Release the offscreen paint rasters of a whole subtree.
 *
 * \param box  root of the subtree, or NULL
 *
 * For a subtree that has just left the render tree but stays allocated --
 * superseded box generations are kept in the content's talloc context until
 * the page closes, so their destructors run far too late to matter. The
 * rasters are a pure paint cache: nothing reads them off an unlinked box, and
 * a box that is somehow painted again simply rebuilds. Destruction is
 * deferred (nsk_bitmap_retire()) because the knockout plotter may still hold
 * the pointers from the redraw in progress.
 */
void box_retire_rasters(struct box *box);

/**
 * Retire the control back-pointers of a box tree about to be freed.
 *
 * A form control outlives its boxes on purpose, so only the pointer
 * BACK from the control to the box is dropped, and only where it still
 * names a box in this tree. See the definition for why this cannot live
 * in the box destructor.
 */
void box_retire_gadgets(struct box *box);

/**
 * Retire the iframe back-pointers of a box tree about to be freed.
 *
 * An iframe's browser_window outlives its box -- it belongs to the parent
 * window's array, and its browsing context, history and JS survive any
 * rebuild -- and it caches the box it is plotted into. Nothing in the tree
 * owns it, so freeing a generation leaves that cache dangling, and the next
 * browser_window_sync_iframes() writes through it.
 *
 * Same deal as box_retire_gadgets(): run on the old tree at the moment the
 * new one is installed, where the window is certain to still be there.
 */
void box_retire_iframes(struct box *box);


/**
 * Applies the given scroll setup to a box. This includes scroll
 * creation/deletion as well as scroll dimension updates.
 *
 * \param c		content in which the box is located
 * \param box		the box to handle the scrolls for
 * \param bottom	whether the horizontal scrollbar should be present
 * \param right		whether the vertical scrollbar should be present
 * \return		true on success false otherwise
 */
nserror box_handle_scrollbars(struct content *c, struct box *box,
		bool bottom, bool right);


/**
 * Remember where an element is scrolled to, so a re-box can put it back.
 *
 * A rebuilt box tree makes fresh scrollbars, and a fresh scrollbar starts at
 * zero. The offset is stashed on the DOM node, which outlives the box.
 *
 * \param box  the scrolled box; ignored if it has no scrollbars or no node
 */
void box_scroll_pos_note(struct box *box);

/**
 * Move an element's remembered vertical scroll offset by dy, for a box that
 * scrolls but has no scrollbar object yet (rebuilt, not laid out). The next
 * layout's restore puts the new bar there.
 *
 * \return true if the remembered offset changed
 */
bool box_scroll_pos_nudge(struct box *box, int dy);

/**
 * The vertical scroll offset to paint and hit-test a box at.
 *
 * The scrollbar's offset when the box has one. A scroller that was re-boxed
 * and not yet laid out has no scrollbar object, and reading 0 there drew it
 * scrolled to the top for a frame; it answers from the element's remembered
 * offset instead.
 */
int box_scroll_offset_y(struct box *box);


/**
 * True while box_handle_scrollbars() is putting a rebuilt scrollbar back
 * where the element was. Nothing actually scrolled, so the `scroll` event
 * that a real move fires must not be sent.
 */
extern bool box_scroll_restoring;


/**
 * Give a box the scrollbars its overflow calls for, if it has none yet.
 *
 * The decision of WHICH boxes scroll -- what overflow values count, which box
 * types are eligible, and that an axis needs a bar only when it actually
 * overflows -- lives here so that redrawing and script agree on it. It has to
 * be reachable from script because the bars are otherwise created during the
 * first redraw, and an element's scrollTop is readable and settable before the
 * page has ever been painted.
 *
 * \param c    content in which the box is located
 * \param box  the box to consider
 * \return NSERROR_OK when the box now has the scrollbars it should have
 *         (including none), or an appropriate error code.
 */
nserror box_ensure_scrollbars(struct content *c, struct box *box);


#endif
