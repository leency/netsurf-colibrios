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

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "utils/config.h"
#include "utils/utsname.h"
#include "desktop/version.h"
#include "utils/log.h"
#include "utils/nsoption.h"
#include "utils/useragent.h"

static const char *core_user_agent_string = NULL;

#ifndef NETSURF_UA_FORMAT_STRING
#define NETSURF_UA_FORMAT_STRING "Mozilla/5.0 (%s) NetSurf/%d.%d"
#endif

/**
 * Prepare core_user_agent_string with a string suitable for use as a
 * user agent in HTTP requests.
 */
static void
user_agent_build_string(void)
{
        struct utsname un;
        const char *sysname = "Unknown";
        char *ua_string;
        int len;

        if (uname(&un) >= 0) {
                sysname = un.sysname;
                if (strcmp(sysname, "Linux") == 0) {
			/* Force desktop, not mobile */
                        sysname = "X11; Linux";
                }
        }

        len = snprintf(NULL, 0, NETSURF_UA_FORMAT_STRING,
                       sysname,
                       netsurf_version_major,
                       netsurf_version_minor);
        ua_string = malloc(len + 1);
        if (!ua_string) {
                /** \todo this needs handling better */
                return;
        }
        snprintf(ua_string, len + 1,
                 NETSURF_UA_FORMAT_STRING,
                 sysname,
                 netsurf_version_major,
                 netsurf_version_minor);

        core_user_agent_string = ua_string;

        NSLOG(netsurf, INFO, "Built user agent \"%s\"",
              core_user_agent_string);
}


/**
 * The names the `user_agent` option accepts, and what each one presents.
 *
 * The default is a mainstream desktop Firefox rather than the honest
 * "NetSurf/3.11": search engines and CDNs answer the latter with a scraper
 * wall or a captcha instead of HTML (DuckDuckGo throws its bot challenge at
 * it), and there is nothing to be gained from a UA nobody has a code path for.
 *
 * "netsurf" is the honest one, built from uname() at first use. "kolibrios" is
 * the one WebView presents; it is here because it is the only way past Anubis'
 * proof-of-work wall, whose default rule challenges any UA containing
 * "Mozilla" -- see nsk_request_policy(), which already forces it for
 * kolibrios.org whatever this option says. "android" is worth trying on a slow
 * machine for a reason that has nothing to do with blocking: the mobile page a
 * site serves it is usually a fraction of the desktop one's weight.
 *
 * The version numbers here go stale rather than wrong -- a server that cares
 * reads the major -- but they are worth refreshing when they fall far enough
 * behind that a site starts serving an upgrade notice instead of a page.
 */
static const struct {
	const char *name;
	const char *ua;
} user_agent_presets[] = {
	/* Firefox 153, the release current as this is written (2026-09).
	 * The JavaScript engine is modern QuickJS-ng, and what it offers
	 * (Promise.try, Iterator helpers, RegExp.escape, Error.isError...)
	 * is Firefox 153's set, checked against the real one; claiming 128
	 * made the UA and the engine contradict each other in ways a bot
	 * check can see. Keep this, navigator.* in polyfill.js and the
	 * CSSOM property list in step. */
	{ "firefox",
	  "Mozilla/5.0 (X11; Linux x86_64; rv:153.0) "
	  "Gecko/20100101 Firefox/153.0" },
	{ "chrome",
	  "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
	  "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36" },
	{ "android",
	  "Mozilla/5.0 (Linux; Android 13; Pixel 7) AppleWebKit/537.36 "
	  "(KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36" },
	{ "kolibrios",
	  "KolibriOS libHTTP/1.1" }
	/* "netsurf" is not here: it is built at runtime from uname(). */
};

#define USER_AGENT_PRESET_COUNT \
	(sizeof(user_agent_presets) / sizeof(user_agent_presets[0]))

/** the default when the option is unset, by name in the table above */
#define USER_AGENT_DEFAULT "firefox"


/**
 * Where the resolved UA lives.
 *
 * A fixed buffer rather than an allocation, so the pointer this module hands
 * out stays valid for the life of the program the way useragent.h promises,
 * even though the option behind it can be changed from about:settings while
 * pages are loading. Every caller copies the string immediately (the fetcher
 * into its per-request policy, the JS binding into a duk string), so rewriting
 * the buffer in place is safe; holding the pointer across a settings save is
 * not, and never was.
 */
static char user_agent_resolved[512];
/** the option spelling user_agent_resolved was built from, to spot a change */
static char user_agent_resolved_from[512];


/**
 * Resolve \a spelling -- a preset name or a literal UA -- into the buffer.
 */
static void user_agent_resolve(const char *spelling)
{
	unsigned int i;

	for (i = 0; i < USER_AGENT_PRESET_COUNT; i++) {
		if (strcasecmp(spelling, user_agent_presets[i].name) == 0) {
			snprintf(user_agent_resolved,
				 sizeof(user_agent_resolved), "%s",
				 user_agent_presets[i].ua);
			return;
		}
	}

	if (strcasecmp(spelling, "netsurf") == 0) {
		if (core_user_agent_string == NULL) {
			user_agent_build_string();
		}
		snprintf(user_agent_resolved, sizeof(user_agent_resolved),
			 "%s",
			 (core_user_agent_string == NULL) ?
				user_agent_presets[0].ua : core_user_agent_string);
		return;
	}

	/* Not a name we know: the user typed a UA, so present exactly it. */
	snprintf(user_agent_resolved, sizeof(user_agent_resolved), "%s",
		 spelling);
}


/**
 * The rest of `navigator`, kept in step with whatever UA is in force.
 *
 * These four properties are hard facts about the engine in every real
 * browser, and the scripts that read them read them ALONGSIDE the UA -- a
 * "Chrome/131" user agent next to `navigator.vendor == ""` is not a browser
 * that exists, and saying so is precisely what bot detection is looking for.
 * So they are derived here from the resolved UA rather than stated in the
 * binding, which is where they used to be pinned to the Firefox spelling.
 *
 * Classified by what the UA names, not by which preset was picked, so a UA the
 * user typed in by hand gets the same treatment as a preset.
 */
static struct {
	const char *platform;
	const char *vendor;
	const char *product_sub;
} user_agent_ident;

static void user_agent_classify(const char *ua)
{
	bool webkit = (strstr(ua, "AppleWebKit/") != NULL);
	bool mobile = (strstr(ua, "Mobile") != NULL) ||
		      (strstr(ua, "Android") != NULL);

	/* Gecko's productSub is a constant; WebKit's is a different constant.
	 * Neither has meant a date for twenty years. */
	user_agent_ident.product_sub = webkit ? "20030107" : "20100101";
	user_agent_ident.vendor = webkit ? "Google Inc." : "";
	user_agent_ident.platform = mobile ? "Linux armv8l" : "Linux x86_64";
}


/* exported interface documented in useragent.h */
const char *user_agent_platform(void)
{
	user_agent_string(); /* ensure the classification is current */
	return user_agent_ident.platform;
}


/* exported interface documented in useragent.h */
const char *user_agent_vendor(void)
{
	user_agent_string();
	return user_agent_ident.vendor;
}


/* exported interface documented in useragent.h */
const char *user_agent_product_sub(void)
{
	user_agent_string();
	return user_agent_ident.product_sub;
}


/* exported interface documented in useragent.h */
const char *user_agent_app_version(void)
{
	const char *ua = user_agent_string();

	/* navigator.appVersion is the user agent with the "Mozilla/" cut off
	 * -- that is all it has ever been. A UA that does not start that way
	 * (the honest one does not) has no tail to give, so report the whole
	 * thing rather than a slice of something else. */
	if (strncmp(ua, "Mozilla/", 8) == 0) {
		return ua + 8;
	}

	return ua;
}


/* exported interface documented in useragent.h */
const char *
user_agent_string(void)
{
	const char *spelling = NULL;

	/* Called before the option table exists only if something fetches
	 * during startup; fall back to the default rather than faulting. */
	if (nsoptions != NULL) {
		spelling = nsoption_charp(user_agent);
	}
	if ((spelling == NULL) || (spelling[0] == 0)) {
		spelling = USER_AGENT_DEFAULT;
	}

	if ((user_agent_resolved[0] == 0) ||
	    (strcmp(spelling, user_agent_resolved_from) != 0)) {
		snprintf(user_agent_resolved_from,
			 sizeof(user_agent_resolved_from), "%s", spelling);
		user_agent_resolve(spelling);
		user_agent_classify(user_agent_resolved);

		NSLOG(netsurf, INFO, "User agent \"%s\" -> \"%s\"",
		      spelling, user_agent_resolved);
	}

	return user_agent_resolved;
}

/* Public API documented in useragent.h */
void
free_user_agent_string(void)
{
	if (core_user_agent_string != NULL) {
		/* Nasty cast because we need to de-const it to free it */
		free((void *)core_user_agent_string);
		core_user_agent_string = NULL;
	}
}
