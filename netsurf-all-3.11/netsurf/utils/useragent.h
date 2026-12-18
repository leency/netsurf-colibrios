/*
 * Copyright 2007 Daniel Silverstone <dsilvers@digital-scurf.org>
 * Copyright 2007 Rob Kendrick <rjek@netsurf-browser.org>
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

#ifndef _NETSURF_UTILS_USERAGENT_H_
#define _NETSURF_UTILS_USERAGENT_H_

/** Retrieve the user agent to present.
 *
 * This is the `user_agent` option resolved: one of the preset names
 * useragent.c knows, a literal UA string the user wrote, or the built-in
 * default when the option is unset.
 *
 * The pointer returned can be relied upon to exist for the duration of the
 * execution of the program, but its CONTENTS are rewritten if the option is
 * changed (about:settings can do that mid-session). Copy the string if you
 * mean to keep it; do not hold the pointer.
 */
const char * user_agent_string(void);

/** navigator.platform for the user agent in force ("Linux x86_64"). */
const char * user_agent_platform(void);

/** navigator.vendor for the user agent in force ("" for a Gecko UA). */
const char * user_agent_vendor(void);

/** navigator.productSub for the user agent in force. */
const char * user_agent_product_sub(void);

/** navigator.appVersion: the user agent with the "Mozilla/" cut off.
 *
 * Points into the same buffer as \ref user_agent_string(); the same rule
 * about copying applies.
 */
const char * user_agent_app_version(void);

/** Free any memory allocated for the user_agent_string
 *
 * After calling this, the value returned by \ref user_agent_string()
 * is to be considered invalid.
 */
void free_user_agent_string(void);

#endif
