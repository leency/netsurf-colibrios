/*
 * Copyright 2016 Vincent Sanders <vince@netsurf-browser.org>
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
 *
 * Interface to platform-specific layout operation table.
 *
 * This table is part of the layout used to measure glyphs before
 * rendering, previously referred to as font functions.
 *
 * \note This is an old interface within the browser, it has been
 * broken out purely to make the API obvious not as an indication this
 * is the correct approach.
 */

#ifndef _NETSURF_LAYOUT_H_
#define _NETSURF_LAYOUT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct plot_font_style;

struct gui_layout_table
{
	/**
	 * Measure the width of a string.
	 *
	 * \param[in] fstyle plot style for this text
	 * \param[in] string UTF-8 string to measure
	 * \param[in] length length of string, in bytes
	 * \param[out] width updated to width of string[0..length)
	 * \return NSERROR_OK and width updated or appropriate error
	 *          code on faliure
	 */
	nserror (*width)(const struct plot_font_style *fstyle, const char *string, size_t length, int *width);


	/**
	 * Find the position in a string where an x coordinate falls.
	 *
	 * \param[in] fstyle style for this text
	 * \param[in] string UTF-8 string to measure
	 * \param[in] length length of string, in bytes
	 * \param[in] x coordinate to search for
	 * \param[out] char_offset updated to offset in string of actual_x, [0..length]
	 * \param[out] actual_x updated to x coordinate of character closest to x
	 * \return NSERROR_OK and char_offset and actual_x updated or appropriate error code on faliure
	 */
	nserror (*position)(const struct plot_font_style *fstyle, const char *string, size_t length, int x, size_t *char_offset, int *actual_x);


	/**
	 * Find where to split a string to make it fit a width.
	 *
	 * \param[in] fstyle       style for this text
	 * \param[in] string       UTF-8 string to measure
	 * \param[in] length       length of string, in bytes
	 * \param[in] x            width available
	 * \param[out] char_offset updated to offset in string of actual_x, [1..length]
	 * \param[out] actual_x updated to x coordinate of character closest to x
	 * \return NSERROR_OK or appropriate error code on faliure
	 *
	 * On exit, char_offset indicates first character after split point.
	 *
	 * \note char_offset of 0 must never be returned.
	 *
	 *   Returns:
	 *     char_offset giving split point closest to x, where actual_x <= x
	 *   else
	 *     char_offset giving split point closest to x, where actual_x > x
	 *
	 * Returning char_offset == length means no split possible
	 */
	nserror (*split)(const struct plot_font_style *fstyle, const char *string, size_t length, int x, size_t *char_offset, int *actual_x);


	/**
	 * Vertical metrics of a face.
	 *
	 * Without this the core has to guess where the baseline of a line box
	 * sits, and the guess it used everywhere -- three quarters of the box
	 * height -- moves with the box rather than with the font. Two runs of
	 * the same text with different line-heights then get baselines that
	 * are pixels apart, which is visible whenever a design puts text and
	 * an icon on one line.
	 *
	 * \param[in] fstyle    style for this text
	 * \param[out] ascent   updated to the ascent above the baseline, px
	 * \param[out] descent  updated to the descent below it, px (positive)
	 * \return NSERROR_OK and ascent/descent updated, or appropriate error
	 *
	 * \note Optional: may be NULL, and the core then falls back to its
	 *       own approximation.
	 */
	nserror (*metrics)(const struct plot_font_style *fstyle, int *ascent, int *descent);


	/**
	 * Take a downloaded @font-face into the font system.
	 *
	 * The bytes are a whole font file -- TrueType, OpenType, WOFF or
	 * WOFF2 -- as fetched from the src of an @font-face rule. The
	 * frontend keeps them (and any face it builds over them) until the
	 * matching drop_font(); the caller's copy does not outlive the call.
	 *
	 * Registration is by family name, so a face registered here is what
	 * plot_font_style::families names, and it is shared by every document
	 * that asks for the same family. Weight is a range because that is
	 * how a variable font declares itself (`font-weight: 100 900`), and a
	 * single-weight face passes the same number twice.
	 *
	 * A second registration of a face already held bumps its reference
	 * count instead of loading it twice -- a reload, or a second tab on
	 * the same site, costs nothing.
	 *
	 * \param[in] family      family name from the @font-face rule, UTF-8
	 * \param[in] weight_min  lightest CSS weight the face serves
	 * \param[in] weight_max  heaviest, equal to weight_min for one weight
	 * \param[in] italic      the face is italic or oblique
	 * \param[in] data        font file bytes
	 * \param[in] len         number of bytes
	 * \param[out] id         handle for the matching drop_font()
	 * \return NSERROR_OK if the face is now usable, otherwise an error --
	 *         NSERROR_INVALID for a file the font system cannot read
	 *
	 * \note Optional: may be NULL, and web fonts are then never fetched.
	 */
	nserror (*add_font)(const char *family, int weight_min, int weight_max,
			bool italic, const uint8_t *data, size_t len,
			uintptr_t *id);


	/**
	 * Release a face registered with add_font().
	 *
	 * Balances one successful add_font(), by the id it handed back. The
	 * face and its bytes go when the last document referencing them does.
	 *
	 * \note Optional: may be NULL, and faces then live for the session.
	 */
	void (*drop_font)(uintptr_t id);
};

#endif
