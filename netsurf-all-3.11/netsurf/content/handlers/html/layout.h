/*
 * Copyright 2003 James Bursa <bursa@users.sourceforge.net>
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
 * interface to HTML layout.
 *
 * The main interface to the layout code is layout_document(), which takes a
 * normalized box tree and assigns coordinates and dimensions to the boxes, and
 * also adds boxes to the tree (eg. when formatting lines of text).
 */

#ifndef NETSURF_HTML_LAYOUT_H
#define NETSURF_HTML_LAYOUT_H

struct box;
struct html_content;
struct gui_layout_table;

/**
 * Calculate positions of boxes in a document.
 *
 * \param content content of type CONTENT_HTML
 * \param width available width
 * \param height available height
 * \return true on success, false on memory exhaustion
 */
bool layout_document(struct html_content *content, int width, int height);

/**
 * The pixel offset a box's `transform: translate()` gives it under a style.
 *
 * A translation is not a separate paint step here: layout bakes it into
 * box->x/y (layout_apply_transforms()). So the in-place restyle path, which
 * swaps a box's computed style without laying anything out again, has to
 * shift the box by the DIFFERENCE between the old offset and the new one --
 * otherwise the box stays where the old transform put it, which is exactly
 * the thing a script writing `el.style.transform` is asking to change.
 *
 * \param unit_len_ctx  Length conversion context
 * \param box           Box to measure (its geometry resolves percentages)
 * \param style         Style to read the transform from
 * \param tx            Receives the horizontal offset in pixels
 * \param ty            Receives the vertical offset in pixels
 * \return true if the box is translated under that style
 */
bool layout_box_translate_for(const css_unit_ctx *unit_len_ctx,
		struct box *box, const css_computed_style *style,
		int *tx, int *ty);

/**
 * Recompute a box's SCALED_HIT and FIXED_HIT flags from its current style.
 *
 * The other thing layout_apply_transforms() maintains, and the hit test
 * reads them straight off the box.
 *
 * \param box  Box whose style has just been replaced
 */
void layout_box_refresh_scaled_hit(struct box *box);

#endif
