/*
 * Sec-Fetch-* request metadata for the ColibriOS fetchers.
 *
 * This port masquerades as a desktop Firefox 128 (see utils/useragent.c),
 * because the honest NetSurf UA gets served scraper walls. Firefox sends
 * Sec-Fetch-Dest/Mode/Site (and Sec-Fetch-User on navigations) on every single
 * request, so a client claiming to be Firefox and never sending them is
 * trivially identifiable as a fake. These headers are the same kind of
 * fix as the per-resource Accept header already built in https_kolibri.c:
 * not a feature, just closing a hole in the disguise.
 *
 * Sec-CH-UA* deliberately has no place here: client hints are Chromium-only,
 * and emitting them alongside a Firefox UA would create exactly the
 * inconsistency this is meant to remove.
 *
 * Kept free of NetSurf/mbedTLS dependencies so it can be exercised on the host
 * (hosttools/sftest.c). The one exception is the public-suffix lookup needed
 * to tell same-site from cross-site, which is injected by the caller.
 */

#ifndef NSK_SECFETCH_H
#define NSK_SECFETCH_H

#include <stdbool.h>

/** What a request is for; drives both Accept and Sec-Fetch-Dest so the two
 *  can never contradict each other. Derived from the URL path extension,
 *  which is all the fetcher is given -- an extensionless image URL therefore
 *  looks like a document, exactly as it already does for Accept. */
enum nsk_res_kind {
	NSK_RES_DOCUMENT = 0,
	NSK_RES_IMAGE,
	NSK_RES_STYLE,
	NSK_RES_SCRIPT,
	NSK_RES_FONT
};

/** Values for the four headers. All strings are static literals. */
struct nsk_secfetch {
	const char *dest;	/**< Sec-Fetch-Dest */
	const char *mode;	/**< Sec-Fetch-Mode */
	const char *site;	/**< Sec-Fetch-Site */
	bool user;		/**< emit `Sec-Fetch-User: ?1` */
};

/**
 * Classify a request by its path.
 *
 * \param pathq  Request path, query included (may be NULL)
 * \return the resource kind; NSK_RES_DOCUMENT when nothing else matches
 */
enum nsk_res_kind nsk_res_kind_for(const char *pathq);

/**
 * Public-suffix lookup used to distinguish same-site from cross-site.
 *
 * Must behave like libnspsl's nspsl_getpublicsuffix(): given a hostname,
 * return a pointer to the start of its registrable domain, or NULL if the
 * hostname is itself a public suffix. May be NULL, in which case same-site is
 * never reported and such requests are called cross-site -- always a plausible
 * value for a subresource, just less precise.
 */
typedef const char *(*nsk_psl_fn)(const char *hostname);

/**
 * Work out the Sec-Fetch-* values for one request.
 *
 * \param pathq    Request path with query (may be NULL)
 * \param host     Host being fetched (may be NULL)
 * \param https    True when this request itself goes out over TLS
 * \param referer  Full `Referer:` header VALUE, or NULL when there is none
 * \param psl      Public-suffix lookup, or NULL to disable same-site
 * \param out      Filled in with static strings; never left uninitialised
 */
void nsk_secfetch_derive(const char *pathq, const char *host, bool https,
		const char *referer, nsk_psl_fn psl, struct nsk_secfetch *out);

#endif
