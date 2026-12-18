/*
 * Domain-level request blocker for the ColibriOS frontend.
 *
 * The blocklist is a hash set of domain names built on the host by
 * tools/build-adblock.py out of the usual open lists (hosts files, the
 * ||domain^ subset of EasyList/AdGuard). Cosmetic rules are deliberately
 * not supported: they would need a selector engine run over every element,
 * and the third-party script/beacon domains are where the time actually
 * goes on this port -- a socket, a TLS handshake and a QuickJS bundle each.
 *
 * Lookup cost is one backward pass over the host string plus one probe per
 * label boundary, so a blocked and a passed request cost the same handful
 * of nanoseconds. See kolibri_adblock.c for the format.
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

#ifndef NETSURF_KOLIBRIOS_ADBLOCK_H
#define NETSURF_KOLIBRIOS_ADBLOCK_H

#include <stdbool.h>
#include <stddef.h>

/**
 * Load the blocklist from <respaths[0]>/adblock.dat.
 *
 * A missing or malformed file is not an error: the blocker simply stays
 * inactive and every request goes through.
 *
 * \return true if a usable table was loaded.
 */
bool nsk_adblock_init(void);

/** Whether a table is loaded AND blocking is switched on. Cheap enough to
 * call on the fetch path; it is a single load. */
bool nsk_adblock_enabled(void);

/** Turn blocking on/off at runtime (the table stays loaded). */
void nsk_adblock_set_enabled(bool enable);

/**
 * Should this request be blocked?
 *
 * Only third-party requests are considered: a first-party fetch that happens
 * to live on a listed domain is let through, because blocking it breaks the
 * page the user actually asked for. Callers pass the document (referer) host;
 * with no referer -- a top level navigation the user typed -- nothing is
 * blocked.
 *
 * Hosts need not be NUL terminated; lengths are authoritative.
 */
bool nsk_adblock_check(const char *host, size_t hlen,
		       const char *doc_host, size_t dlen);

/**
 * Should this request be blocked by a path-scoped rule?
 *
 * A short compiled-in list of (domain suffix, path prefix) pairs for endpoints
 * that are ruinously expensive and useless on this port -- youtube's /embed/
 * above all. Unlike nsk_adblock_check() this ignores the party (an embed costs
 * the same first party) and needs no adblock.dat, but it still respects the
 * runtime on/off switch. Only the path is matched, never the query.
 *
 * Neither string need be NUL terminated; lengths are authoritative.
 */
bool nsk_adblock_url_blocked(const char *host, size_t hlen,
			     const char *path, size_t plen);

/**
 * Is \a host a built-in anti-adblock circumvention vendor?
 *
 * These ship a matching obfuscated inline bootstrap with no src -- which a
 * domain block cannot reach -- so a caller that sees one of their resources
 * blocked knows the page also carries that bootstrap, and can neutralise it.
 * Independent of whether blocking is switched on; the vendor list is fixed.
 *
 * \a host need not be NUL terminated; \a hlen is authoritative.
 */
bool nsk_adblock_is_antiadblock(const char *host, size_t hlen);

/** Number of requests blocked since start, for the status line / log. */
unsigned int nsk_adblock_blocked(void);

/** Number of domains in the loaded table (0 if none). */
unsigned int nsk_adblock_domains(void);

#endif
