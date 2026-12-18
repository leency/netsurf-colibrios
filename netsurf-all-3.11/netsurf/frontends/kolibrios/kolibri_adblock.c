/*
 * Domain-level request blocker -- table format and lookup.
 *
 * FILE FORMAT (res/adblock.dat, little endian, written by
 * tools/build-adblock.py):
 *
 *   offset 0   char     magic[8]   "NSKADBL1"
 *   offset 8   uint32   slots      open-addressing table size, power of two
 *   offset 12  uint32   count      number of domains stored
 *   offset 16  uint64   table[slots]   0 = empty slot
 *
 * Only hashes are stored, never the domain text. That is what makes the
 * whole thing fit and stay fast: 64 KiB..1 MiB of table read in one go at
 * start, no per-string allocation (a malloc here is a 4 KiB page), and a hit
 * needs no string compare at all. The false-positive risk of dropping the
 * strings is a 64-bit collision between a listed domain and a domain the
 * user actually visits -- around 1e-10 for a 50k list, i.e. below the rate
 * at which the lists themselves list something wrong.
 *
 * HASH: FNV-1a 64 over the lowercased domain read BACKWARDS (last byte
 * first). Backwards is the whole trick: scanning a host from the right,
 * the accumulated hash at every label boundary is exactly the hash of that
 * suffix. So "static.ads.example.com" tests example.com, ads.example.com
 * and the full host in ONE pass over the string, with one table probe per
 * boundary and no substring copies.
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

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kolibrios/findfile.h"
#include "kolibrios/kolibri_adblock.h"
#include "kolibrios/kolibri_debug.h"

#define ADBLOCK_MAGIC "NSKADBL1"

#define FNV64_OFFSET 0xcbf29ce484222325ULL
#define FNV64_PRIME  0x100000001b3ULL

static uint64_t *adb_table;
static uint32_t adb_mask;		/* slots - 1 */
static uint32_t adb_count;
static bool adb_on = true;
static unsigned int adb_blocked;

/* Host names are ASCII by the time they reach here (nsurl punycodes the
 * rest), so fold case by hand rather than dragging in the locale-aware
 * strncasecmp -- it also keeps this file compilable on the host harness. */
static bool adb_ieq(const char *a, const char *b, size_t n)
{
	size_t i;
	for (i = 0; i < n; i++) {
		unsigned char x = (unsigned char)a[i];
		unsigned char y = (unsigned char)b[i];
		if (x >= 'A' && x <= 'Z')
			x += 'a' - 'A';
		if (y >= 'A' && y <= 'Z')
			y += 'a' - 'A';
		if (x != y)
			return false;
	}
	return true;
}

/* Anti-adblock circumvention hosts, folded into the table over whatever the
 * list shipped. html-load.com's loader (notebookcheck and friends) probes
 * engine internals, concludes it is being interfered with either way, and
 * hijacks the top page to its error host -- which does not even resolve.
 * EasyList blocks the same domains for the same reason; carrying them here
 * keeps a stale adblock.dat from reopening the hole. error-report.com is the
 * same operator's beacon/redirect target. */
static const char *const adb_builtin[] = {
	"html-load.com",
	"error-report.com",
};

/* Cookie-consent platforms (CMPs), folded into the table like adb_builtin but
 * kept apart from it: adb_builtin also flags a page as anti-adblock, which
 * neutralises its obfuscated inline bootstrap, and a CMP is no reason for
 * that. The lists we build from carry only quantcast.com and consensu.org;
 * the rest were fetched and run on every page just to draw a banner -- the
 * CMP bundle plus its locale JSON is typically 100-300 KB of JS parsed
 * before or alongside the page's own. Listed by serving host, not the
 * vendor's bare domain, so the vendors' own sites stay reachable. The risk
 * is a page that waits on the CMP's callback before showing content; such a
 * page goes into adb_never. */
static const char *const adb_cmp[] = {
	"cdn.cookielaw.org",		/* OneTrust */
	"geolocation.onetrust.com",
	"consent.cookiebot.com",	/* Cookiebot */
	"consentcdn.cookiebot.com",
	"sdk.privacy-center.org",	/* Didomi */
	"api.privacy-center.org",
	"app.usercentrics.eu",		/* Usercentrics */
	"api.usercentrics.eu",
	"web.cmp.usercentrics.eu",
	"privacy-mgmt.com",		/* Sourcepoint */
	"consent.trustarc.com",		/* TrustArc */
	"cdn-cookieyes.com",		/* CookieYes */
	"cdn.iubenda.com",		/* iubenda */
	"cmp.osano.com",		/* Osano */
	"app.termly.io",		/* Termly */
	"cdn.consentmanager.net",	/* consentmanager */
	"delivery.consentmanager.net",
	"cdn.cookie-script.com",	/* CookieScript */
	"cookiehub.net",		/* CookieHub */
	"fundingchoicesmessages.google.com", /* Google Funding Choices */
};

/* Hosts the table may list but we must not block, because a page's own
 * content hangs off them.
 *
 * cdn.optimizely.com serves the A/B SDK's *datafile*, and bbc.com wires its
 * whole client bootstrap through it:
 *
 *   await optimizely.onReady(); config = optimizely.getOptimizelyConfig();
 *   ... if (serversideOptimizelyEnabled && !config) return;   <-- gives up
 *       window.analytics.data = ...            (never runs)
 *       -> echo never initialises              (no echo_initialize_success)
 *       -> useEchoCustomEvent() stays falsy
 *       -> the <video> player's whole useEffect returns on its first line
 *
 * so a blocked datafile is not a missing experiment, it is an article with a
 * play button that does nothing. There is no catch around that await, so the
 * page cannot recover however the request fails.
 *
 * Only the config CDN is exempt. Optimizely's event beacons (logx.optimizely
 * .com) carry the actual tracking and stay blocked -- the table keeps them.
 */
static const char *const adb_never[] = {
	"cdn.optimizely.com",
};

/* Path-scoped rules: a host suffix plus a path prefix.
 *
 * Domain blocking is too blunt for a site we do not support but the user may
 * still reach by hand: youtube.com/watch has to keep loading (or keep failing
 * on its own terms) rather than turn into our not-found page. An
 * <iframe src=".../embed/ID">, though, is a whole second document plus a
 * megabyte of player JS that this port then chews on for tens of seconds, on
 * every page that carries one -- for a video we cannot decode anyway. So the
 * embed endpoint goes, and only it.
 *
 * yandex.ru/ads/ is here for a different reason: the host itself is often
 * simply unreachable from here, and context.js is a blocking <script>, so
 * habr.com paid a full 20 s TCP connect timeout inside its parse (2026-09-01
 * log: NETFETCH ms=20010 dns=0 tls=0 bytes=0). mc.yandex.ru is in
 * adblock.dat; the ad serving lives on the bare domain, which cannot go into
 * the table without taking the search engine with it -- hence a path rule.
 *
 * nike.com/static/analytics-client/ is first-party telemetry ("clickstream"),
 * loaded by the consent layer (privacy-core.js) after the page's own
 * scripts. Its ~370 chunks each carry a base64 protobuf descriptor, and
 * @bufbuild/protobuf builds a type registry out of all of them on load:
 * 1.5 s of pure JS on the host, 88 s in the guest (2026-09-08 log,
 * `JSJOBS n=7 ms=88450`), during which the document is neither parsed nor
 * laid out -- a blank window for a minute and a half, for a library the
 * page renders without.
 *
 * chatgpt.com's css-anchor-positioning-fn- chunk is @oddbird's CSS anchor
 * positioning polyfill with css-tree bundled inside it, imported the moment a
 * popover or the login card opens. It reads every stylesheet on the page,
 * parses each one into an AST and serialises it back out: 165.7 s inside a
 * single promise-job drain, 97.6% of it pure interpreter (2026-09-08 log,
 * `JSJOBS n=8 ms=165690 bridge_ms=3980`), ended only by the runaway-script
 * watchdog. Nothing repaints for any of it -- the page is already on screen,
 * so the long-run paint deliberately stands aside (`LONGRUN skip page-is-up`)
 * -- and the card being polyfilled lays out correctly without it. The gate
 * that would have spared us is one call, `CSS.supports("anchor-name", ...)`,
 * and answering it yes is not available: a site that asks that single
 * question and takes the native branch on yes would then get `anchor()` and
 * `position-area` we do not compute, which is a regression where the JS
 * branch works today. So the chunk goes, and only it. The build hash moves
 * with every deploy; the prefix stops short of it.
 *
 * Unlike the hash table these are matched on the request URL whatever the
 * party: an embed costs the same when youtube.com itself is the document.
 * They also need no adblock.dat -- they are compiled in.
 *
 * accounts.google.com/gsi/ is "Sign in with Google" / One Tap, embedded by
 * third-party sites (alibaba.com 2026-09-13): 270 KB client script, a status
 * XHR that took 5.8 s, then a 3 s iframe document with its own 200 KB inline
 * script and three stylesheets -- all to draw a card whose sign-in cannot
 * complete here (it needs FedCM or a popup handshake). Google's own login
 * lives under /v3/signin and /ServiceLogin, not /gsi/, so it is untouched. */
static const struct {
	const char *host;		/* matched as a domain suffix */
	const char *path;		/* matched as a path prefix */
} adb_path_rules[] = {
	{ "youtube.com",		"/embed/" },
	{ "youtube.com",		"/iframe_api" },
	{ "youtube-nocookie.com",	"/embed/" },
	{ "yandex.ru",			"/ads/" },
	{ "nike.com",			"/static/analytics-client/" },
	{ "chatgpt.com",
	  "/unauth-mweb/assets/css-anchor-positioning-fn-" },
	{ "accounts.google.com",	"/gsi/" },
};

/* FNV-1a 64 over the lowercased domain read backwards -- the generator's
 * domain_hash(), byte for byte (0 remaps to 1: 0 marks an empty slot). */
static uint64_t adb_hash(const char *domain)
{
	uint64_t h = FNV64_OFFSET;
	size_t n = strlen(domain);

	while (n > 0) {
		unsigned char c = (unsigned char)domain[--n];

		if (c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
		h = (h ^ (uint64_t)c) * FNV64_PRIME;
	}
	return h != 0 ? h : 1;
}

/**
 * Probe the table for one suffix hash.
 *
 * Open addressing with linear probing. The generator keeps the load factor
 * at or below 0.7, so a miss walks a couple of slots at worst -- and a miss
 * is the common case, since most requests are not ads.
 */
static inline bool adb_probe(uint64_t h)
{
	uint32_t i = (uint32_t)h & adb_mask;
	uint32_t n;
	uint64_t v;

	/* Bounded by the table size: a table with no empty slot (a corrupt
	 * file, or one whose header lied about its count) spun here for
	 * ever on the first miss. */
	for (n = 0; n <= adb_mask; n++) {
		v = adb_table[i];
		if (v == 0)
			return false;
		if (v == h)
			return true;
		i = (i + 1) & adb_mask;
	}
	return false;
}

/**
 * Test a host and all of its parent domains against the table.
 *
 * \param host  host name, not necessarily NUL terminated
 * \param len   length of \a host
 * \param match_len  filled with the length of the matched suffix on a hit
 * \return true on a hit
 */
static bool adb_lookup(const char *host, size_t len, size_t *match_len)
{
	uint64_t h = FNV64_OFFSET;
	size_t i;
	int dots = 0;

	/* A trailing root dot would shift every suffix hash. */
	while (len > 0 && host[len - 1] == '.')
		len--;

	i = len;
	while (i > 0) {
		unsigned char c = (unsigned char)host[--i];

		if (c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
		h = (h ^ (uint64_t)c) * FNV64_PRIME;

		if (c == '.') {
			/* Hash of a suffix that starts with '.' -- never an
			 * entry, and the next byte will start a real label. */
			dots++;
			continue;
		}
		/* Probe only at a label boundary, and only once there is a
		 * dot inside the suffix: a bare TLD is never listed, so the
		 * rightmost label costs nothing. */
		if (dots > 0 && (i == 0 || host[i - 1] == '.')) {
			if (adb_probe(h)) {
				*match_len = len - i;
				return true;
			}
		}
	}
	return false;
}

/* exported interface documented in kolibri_adblock.h */
bool nsk_adblock_is_antiadblock(const char *host, size_t hlen)
{
	size_t n;

	if (host == NULL || hlen == 0) {
		return false;
	}

	/* A domain-suffix match against the built-in circumvention vendors,
	 * on a label boundary: html-load.com matches sub.html-load.com but
	 * not nothtml-load.com. */
	for (n = 0; n < sizeof(adb_builtin) / sizeof(adb_builtin[0]); n++) {
		size_t dlen = strlen(adb_builtin[n]);

		if (hlen < dlen) {
			continue;
		}
		if (!adb_ieq(host + (hlen - dlen), adb_builtin[n], dlen)) {
			continue;
		}
		if (hlen > dlen && host[hlen - dlen - 1] != '.') {
			continue;
		}
		return true;
	}
	return false;
}

/* exported interface documented in kolibri_adblock.h */
bool nsk_adblock_url_blocked(const char *host, size_t hlen,
			     const char *path, size_t plen)
{
	size_t n;

	if (!adb_on || host == NULL || hlen == 0 || path == NULL)
		return false;

	for (n = 0; n < sizeof(adb_path_rules) / sizeof(adb_path_rules[0]);
	     n++) {
		size_t dlen = strlen(adb_path_rules[n].host);
		size_t rlen = strlen(adb_path_rules[n].path);

		/* Host suffix, on a label boundary: youtube.com matches
		 * www.youtube.com but not notyoutube.com. */
		if (hlen < dlen || plen < rlen)
			continue;
		if (!adb_ieq(host + (hlen - dlen), adb_path_rules[n].host,
			     dlen))
			continue;
		if (hlen > dlen && host[hlen - dlen - 1] != '.')
			continue;
		/* Paths are case sensitive. */
		if (memcmp(path, adb_path_rules[n].path, rlen) != 0)
			continue;

		adb_blocked++;
		return true;
	}
	return false;
}

/* exported interface documented in kolibri_adblock.h */
bool nsk_adblock_check(const char *host, size_t hlen,
		       const char *doc_host, size_t dlen)
{
	size_t mlen;
	size_t n;

	if (adb_table == NULL || !adb_on || host == NULL || hlen == 0)
		return false;

	/* Exempt before anything else: a domain-suffix match on a label
	 * boundary, so cdn.optimizely.com also covers a CNAMEd subdomain of
	 * it but never a lookalike like notcdn.optimizely.com.evil. */
	for (n = 0; n < sizeof(adb_never) / sizeof(adb_never[0]); n++) {
		size_t nlen = strlen(adb_never[n]);

		if (hlen < nlen)
			continue;
		if (!adb_ieq(host + (hlen - nlen), adb_never[n], nlen))
			continue;
		if (hlen > nlen && host[hlen - nlen - 1] != '.')
			continue;
		return false;
	}

	/* No document to be third party to (a typed navigation): never block.
	 * The user asked for this one by name. */
	if (doc_host == NULL || dlen == 0)
		return false;

	if (hlen == dlen && adb_ieq(host, doc_host, hlen))
		return false;

	if (!adb_lookup(host, hlen, &mlen))
		return false;

	/* The document itself sits under the matched domain (say the page is
	 * on ads.example.com and so is the request). That is first party as
	 * far as the user is concerned; let it through. */
	if (dlen >= mlen &&
	    adb_ieq(doc_host + (dlen - mlen), host + (hlen - mlen), mlen) &&
	    (dlen == mlen || doc_host[dlen - mlen - 1] == '.'))
		return false;

	adb_blocked++;
	return true;
}

/* exported interface documented in kolibri_adblock.h */
bool nsk_adblock_init(void)
{
	char path[512];
	FILE *f;
	char magic[8];
	uint32_t slots = 0, count = 0;
	size_t bytes;
	char msg[96];

	if (adb_table != NULL)
		return true;

	if (respaths == NULL || respaths[0] == NULL)
		return false;
	snprintf(path, sizeof(path), "%s/adblock.dat", respaths[0]);

	f = fopen(path, "rb");
	if (f == NULL) {
		nsk_log("ADBLOCK: no adblock.dat, blocking off\n");
		return false;
	}

	if (fread(magic, 1, sizeof(magic), f) != sizeof(magic) ||
	    memcmp(magic, ADBLOCK_MAGIC, sizeof(magic)) != 0 ||
	    fread(&slots, 1, 4, f) != 4 ||
	    fread(&count, 1, 4, f) != 4 ||
	    slots == 0 || (slots & (slots - 1)) != 0 || count >= slots ||
	    /* 2^24 slots is 128 MB, far past any real list; above 2^29 the
	     * byte count below wraps to 0 on this 32-bit target and the
	     * mask then indexed gigabytes past a zero-length block. */
	    slots > (1u << 24)) {
		fclose(f);
		nsk_log("ADBLOCK: adblock.dat malformed, blocking off\n");
		return false;
	}

	bytes = (size_t)slots * sizeof(uint64_t);
	adb_table = malloc(bytes);
	if (adb_table == NULL) {
		fclose(f);
		nsk_log("ADBLOCK: table alloc failed, blocking off\n");
		return false;
	}

	if (fread(adb_table, 1, bytes, f) != bytes) {
		free(adb_table);
		adb_table = NULL;
		fclose(f);
		nsk_log("ADBLOCK: adblock.dat short read, blocking off\n");
		return false;
	}
	fclose(f);

	/* The probes stop at an empty slot, so there must be one; the header
	 * count is not trusted for that, the table is. */
	{
		uint32_t i, used = 0;

		for (i = 0; i < slots; i++)
			if (adb_table[i] != 0)
				used++;
		if (used >= slots) {
			free(adb_table);
			adb_table = NULL;
			nsk_log("ADBLOCK: adblock.dat has no free slot, "
				"blocking off\n");
			return false;
		}
	}

	adb_mask = slots - 1;
	adb_count = count;

	/* Fold the built-in circumvention domains in. The generator keeps the
	 * load factor at 0.7, so room for a handful more is a given; the
	 * guard is for a hand-made table only. */
	{
		size_t nb = sizeof(adb_builtin) / sizeof(adb_builtin[0]);
		size_t nc = sizeof(adb_cmp) / sizeof(adb_cmp[0]);
		size_t n;

		for (n = 0; n < nb + nc; n++) {
			uint64_t h = adb_hash(n < nb ? adb_builtin[n] :
					      adb_cmp[n - nb]);
			uint32_t i = (uint32_t)h & adb_mask;

			uint32_t k;

			if (adb_count + 1 >= slots)
				break;
			for (k = 0; k <= adb_mask &&
				    adb_table[i] != 0 && adb_table[i] != h; k++)
				i = (i + 1) & adb_mask;
			if (k > adb_mask)
				break;		/* no room: table is full */
			if (adb_table[i] == 0) {
				adb_table[i] = h;
				adb_count++;
			}
		}
	}

	snprintf(msg, sizeof(msg), "ADBLOCK: %u domains, %u KiB table\n",
		 (unsigned int)adb_count, (unsigned int)(bytes >> 10));
	nsk_log(msg);
	return true;
}

/* exported interface documented in kolibri_adblock.h */
bool nsk_adblock_enabled(void)
{
	return adb_table != NULL && adb_on;
}

/* exported interface documented in kolibri_adblock.h */
void nsk_adblock_set_enabled(bool enable)
{
	adb_on = enable;
}

/* exported interface documented in kolibri_adblock.h */
unsigned int nsk_adblock_blocked(void)
{
	return adb_blocked;
}

/* exported interface documented in kolibri_adblock.h */
unsigned int nsk_adblock_domains(void)
{
	return adb_table != NULL ? adb_count : 0;
}
