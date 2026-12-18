/*
 * Copyright 2003 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2008 Daniel Silverstone <dsilvers@netsurf-browser.org>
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

#ifndef _NETSURF_RISCOS_PNG_H_
#define _NETSURF_RISCOS_PNG_H_

#include <stddef.h>
#include <stdint.h>

struct bitmap;

nserror nspng_init(void);

/**
 * Decode a PNG held in memory straight into a bitmap.
 *
 * The content system is asynchronous, which is no use to a caller that has the
 * bytes in hand and needs the pixels now -- an SVG that embeds a screenshot as
 * a `data:` URI is decoded while the diagram is being painted.
 *
 * \param data  PNG bytes
 * \param size  Number of bytes
 * \return a bitmap the caller owns (destroy it with guit->bitmap->destroy),
 *         or NULL if the data is not a PNG this build can read
 */
struct bitmap *nspng_decode_buffer(const uint8_t *data, size_t size);

#endif
