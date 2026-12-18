/*
 * Copyright 2008 Vincent Sanders <vince@simtec.co.uk>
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

#ifndef NETSURF_FB_FONT_H
#define NETSURF_FB_FONT_H

extern struct gui_layout_table *framebuffer_layout_table;
extern struct gui_utf8_table *framebuffer_utf8_table;

/**
 * Initialise framebuffer font handling.
 */
bool fb_font_init(void);

/**
 * Finalise framebuffer font handling.
 */
bool fb_font_finalise(void);

/**
 * Find the position in a string where an x coordinate falls.
 *
 * \param[in] fstyle style for this text
 * \param[in] string UTF-8 string to measure
 * \param[in] length length of string, in bytes
 * \param[in] x coordinate to search for
 * \param[out] char_offset updated to offset in string of actual_x, [0..length]
 * \param[out] actual_x updated to x coordinate of character closest to x
 * \return NSERROR_OK and char_offset and actual_x updated or
 *          appropriate error code on faliure
 */
nserror fb_font_position(const struct plot_font_style *fstyle, const char *string, size_t length, int x, size_t *char_offset, int *actual_x);

/**
 * Measure the width of a string.
 *
 * \param[in] fstyle plot style for this text
 * \param[in] string UTF-8 string to measure
 * \param[in] length length of string, in bytes
 * \param[out] width updated to width of string[0..length)
 * \return NSERROR_OK and width updated or appropriate error code on faliure
 */
nserror fb_font_width(const struct plot_font_style *fstyle, const char *string, size_t length, int *width);

/**
 * Take a downloaded @font-face into the font system.
 *
 * See the gui_layout_table::add_font documentation, which this implements,
 * and the commentary above the face table in font_freetype.c.
 *
 * \param[in]  family      family name from the @font-face rule, UTF-8
 * \param[in]  weight_min  lightest CSS weight the face serves
 * \param[in]  weight_max  heaviest, equal to weight_min for one weight
 * \param[in]  italic      the face is italic or oblique
 * \param[in]  data        font file bytes; copied, not kept
 * \param[in]  len         number of bytes
 * \param[out] id          handle to pass to fb_font_drop_webfont()
 * \return NSERROR_OK, NSERROR_INVALID for a file FreeType will not open,
 *         NSERROR_NOSPACE when the table is full, or NSERROR_NOMEM
 */
nserror fb_font_add_webfont(const char *family, int weight_min,
		int weight_max, bool italic, const uint8_t *data, size_t len,
		uintptr_t *id);

/**
 * Release a face registered with fb_font_add_webfont().
 *
 * The face and its bytes go when the last document holding it does.
 */
void fb_font_drop_webfont(uintptr_t id);


#include "kolibrios/font_freetype.h"

#endif /* NETSURF_FB_FONT_H */

