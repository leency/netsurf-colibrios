/*
 * ColibriOS port: single source of truth for the *policy* side of outgoing
 * HTTP requests -- what User-Agent to present, which language to advertise,
 * whether a host may negotiate HTTP/2.
 *
 * Why this exists: the port has THREE places that physically serialize
 * request headers (http.obj via http_kolibri.c, the HTTP/1.1 text builder and
 * the nghttp2 NVADD block in https_kolibri.c).  While per-host policy lived
 * inside those emitters it had to be patched in every one of them, and twice
 * in a row a fix landed in a path the target host never used (the kolibrios
 * UA token: first only in plain-http while the site is https; then only in
 * the h1 builder while https negotiates h2).  Emitters must stay dumb: they
 * take a filled nsk_req_policy and serialize it, nothing else.
 *
 * Any new per-host compatibility rule belongs HERE, not in a fetcher.
 */

#ifndef NETSURF_CONTENT_FETCHERS_NSK_REQUEST_H
#define NETSURF_CONTENT_FETCHERS_NSK_REQUEST_H

#include <stdbool.h>

struct nsk_req_policy {
	/* Complete User-Agent value, per-host suffix already applied. */
	char ua[192];
	/* Accept-Language value derived from the OS language (fn 26.5). */
	const char *accept_lang;
	/* Host must not negotiate HTTP/2 (ALPN h1-only). */
	bool force_h1;
};

/**
 * Fill the request policy for one host.
 *
 * \param host  NUL-terminated lowercase-or-mixed-case host name (no port);
 *              NULL is tolerated and yields the generic policy.
 * \param out   Policy to fill.
 */
void nsk_request_policy(const char *host, struct nsk_req_policy *out);

/**
 * The OS language as a bare BCP 47 tag ("en-US", "ru", "de", "fi").
 *
 * This is the first entry of the Accept-Language value above with its q-value
 * stripped, which is what navigator.language is defined to report. Scripts
 * that localise themselves read it instead of the header.
 *
 * \return pointer to a static buffer, valid until the next call.
 */
const char *nsk_request_language(void);

/* Record that `host` answered the browser-masquerade UA with a bot-wall stub
 * (Akamai JA3/UA consistency check and the like). From then on
 * nsk_request_policy() hands out a neutral tool UA for it. Returns true the
 * first time (caller should retry the fetch), false if the host was already
 * noted (the neutral UA failed too -- report the error). */
bool nsk_request_note_ua_blocked(const char *host);

/* Record that `host` answered an HTTP/2 navigation with a bot-management
 * challenge (Cloudflare `cf-mitigated: challenge`). From then on
 * nsk_request_policy() sets force_h1 for it, so the retry -- and every later
 * request -- negotiates HTTP/1.1 only. Returns true the first time (caller
 * should retry), false if already noted (h1 was challenged too). */
bool nsk_request_note_h2_challenged(const char *host);

#endif
