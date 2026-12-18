/*
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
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

#ifndef NETSURF_CSS_HINTS_H_
#define NETSURF_CSS_HINTS_H_

#include <stdint.h>

#include <libcss/libcss.h>

nserror css_hint_init(void);
void css_hint_fini(void);

/**
 * Callback to retrieve presentational hints for a node
 *
 * \param[in] pw HTML document
 * \param[in] node DOM node
 * \param[out] nhints number of hints retrieved
 * \param[out] hints retrieved hints
 * \return CSS_OK               on success,
 *         CSS_PROPERTY_NOT_SET if there is no hint for the requested property,
 *         CSS_NOMEM            on memory exhaustion.
 */
css_error node_presentational_hint(
		void *pw,
		void *node,
		uint32_t *nhints,
		css_hint **hints);

/**
 * Parser for colours specified in attribute values.
 *
 * \param data    Data to parse (NUL-terminated)
 * \param result  Pointer to location to receive resulting css_color
 * \return true on success, false on invalid input
 */
bool nscss_parse_colour(const char *data, css_color *result);

/**
 * Parser for an SVG `fill`/`stroke` presentation attribute.
 *
 * Reads the paint values the cascade can carry -- `none`, `currentColor`,
 * `transparent`, a hex triple, a named colour and rgb()/rgba(). A paint
 * server (`url(#grad)`), a custom-property reference or any syntax not
 * listed leaves the attribute where it is: those have no computed-value
 * spelling here, so they must stay in the markup for libsvgtiny to read.
 *
 * \param data    Attribute value to parse (NUL-terminated)
 * \param type    Receives a css_fill_e / css_stroke_e value
 * \param result  Receives the colour, when  type is CSS_FILL_COLOR
 * @return true if the value was one the cascade can carry
 */
bool nscss_parse_svg_paint(const char *data, uint8_t *type, css_color *result);

#endif
