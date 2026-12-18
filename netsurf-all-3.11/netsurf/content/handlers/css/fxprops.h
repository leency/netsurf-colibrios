/*
 * Copyright 2026 The NetSurf KolibriOS port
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

/** \file
 * The CSS property names a style declaration answers to (see fxprops.c).
 */

#ifndef NETSURF_CSS_FXPROPS_H_
#define NETSURF_CSS_FXPROPS_H_

#include <stdbool.h>
#include <stdint.h>

/**
 * How many property names a style declaration publishes.
 */
uint32_t nscss_fx_property_count(void);

/**
 * The idx'th property name, or NULL past the end. Sorted by name.
 */
const char *nscss_fx_property_name(uint32_t idx);

/**
 * The initial value to answer for a published property libcss does not
 * parse, NULL for one it does (and for a name that is not published at all).
 * Ask libcss first: this is the last-resort answer.
 */
const char *nscss_fx_property_initial(const char *name);

/**
 * The property `name` is another spelling of (`-webkit-transform` ->
 * `transform`), or NULL when it is a property in its own right. The two
 * share a cascade slot, so a computed read of either must answer the same.
 */
const char *nscss_fx_property_alias(const char *name);

#endif
