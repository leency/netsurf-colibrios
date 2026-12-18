/*
 * Request policy for the ColibriOS fetchers. See nsk_request.h for why this
 * is a separate module. Keep it free of fetcher/transport types so the host
 * test (hosttools/rqtest.c, built with tcc) can compile it standalone.
 */

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "content/fetchers/nsk_request.h"

#ifndef NSK_HOST_TEST
#include "utils/useragent.h"
#else
/* Host test build: no NetSurf core, no ColibriOS syscalls. */
const char *user_agent_string(void);
#endif

/* Case-insensitive "host == dom or host endswith .dom". */
static bool nsk_host_in_domain(const char *host, const char *dom)
{
	size_t hlen, dlen;

	if (host == NULL)
		return false;

	hlen = strlen(host);
	dlen = strlen(dom);

	if (hlen == dlen && strcasecmp(host, dom) == 0)
		return true;
	if (hlen > dlen && host[hlen - dlen - 1] == '.' &&
			strcasecmp(host + hlen - dlen, dom) == 0)
		return true;

	return false;
}

/* Map the ColibriOS system language (fn 26.5: 1=en 2=fi 3=de 4=ru) to an
 * Accept-Language value, so requests advertise the OS language and
 * multilingual sites (e.g. kolibrios.org /ru vs /en) localize themselves.
 * English is spelled the way Firefox sends it, "en-US,en;q=0.5" (Chromium
 * says q=0.9): the User-Agent claims Firefox, and a bot scorer can compare
 * the two. */
static const char *nsk_sys_accept_language(void)
{
#ifdef NSK_HOST_TEST
	return "en-US,en;q=0.5";
#else
	int lang;
	__asm__ __volatile__("int $0x40" : "=a"(lang) : "a"(26), "b"(5));
	switch (lang) {
	case 1:  return "en-US,en;q=0.5";
	case 2:  return "fi,en;q=0.8";
	case 3:  return "de,en;q=0.8";
	case 4:  return "ru,en;q=0.8";
	default: return "en-US,en;q=0.5";
	}
#endif
}

/* exported interface documented in nsk_request.h */
const char *nsk_request_language(void)
{
	static char tag[16];
	const char *al = nsk_sys_accept_language();
	size_t i;

	/* The first entry of Accept-Language, minus its q-value, is exactly
	 * what navigator.language is defined to report. Deriving it here
	 * keeps the OS language mapping in one place. */
	for (i = 0; i + 1 < sizeof(tag) && al[i] != '\0' &&
			al[i] != ',' && al[i] != ';'; i++)
		tag[i] = al[i];
	tag[i] = '\0';

	return tag;
}

/* Hosts where the browser-masquerade UA earned a 4xx bot-wall stub and a
 * retry with a neutral tool UA was issued (see the https fetcher). Akamai
 * fronts (www.disney.com) run a JA3/UA consistency check: a UA that claims
 * Firefox over a TLS handshake that is not Firefox's gets 403 "Access
 * Denied", while plain "curl/..." passes (verified live: curl UA -> 200,
 * Firefox/Wget/w3m/NetSurf/empty UA -> 403). Session-lifetime, no expiry:
 * a host that wants the neutral UA keeps getting it. */
/* A slot holds a whole host name (DNS allows 253 characters). At 64 the
 * snprintf truncated longer ones and the strcasecmp lookup never matched,
 * so every 403 from such a host was answered with the same-URL redirect
 * "retry", up to the redirect limit, instead of the neutral-UA retry once. */
#define NSK_HOSTSLOT_LEN 256

#define NSK_UABLOCK_SLOTS 8
static char nsk_uablock[NSK_UABLOCK_SLOTS][NSK_HOSTSLOT_LEN];
static unsigned int nsk_uablock_next;

static bool nsk_ua_blocked(const char *host)
{
	int i;

	if (host == NULL)
		return false;
	for (i = 0; i < NSK_UABLOCK_SLOTS; i++)
		if (nsk_uablock[i][0] != '\0' &&
				strcasecmp(nsk_uablock[i], host) == 0)
			return true;
	return false;
}

/* exported interface documented in nsk_request.h */
bool nsk_request_note_ua_blocked(const char *host)
{
	if (host == NULL || host[0] == '\0')
		return false;
	if (nsk_ua_blocked(host))
		return false;	/* already retried once: give up */
	if (strlen(host) >= sizeof(nsk_uablock[0]))
		return false;	/* could not be remembered: no retry */

	snprintf(nsk_uablock[nsk_uablock_next],
		 sizeof(nsk_uablock[0]), "%s", host);
	nsk_uablock_next = (nsk_uablock_next + 1) % NSK_UABLOCK_SLOTS;
	return true;
}

#define NSK_H1FORCE_SLOTS 8
static char nsk_h1force[NSK_H1FORCE_SLOTS][NSK_HOSTSLOT_LEN];
static unsigned int nsk_h1force_next;

static bool nsk_h1_forced(const char *host)
{
	int i;

	if (host == NULL)
		return false;
	for (i = 0; i < NSK_H1FORCE_SLOTS; i++)
		if (nsk_h1force[i][0] != '\0' &&
				strcasecmp(nsk_h1force[i], host) == 0)
			return true;
	return false;
}

/* exported interface documented in nsk_request.h */
bool nsk_request_note_h2_challenged(const char *host)
{
	if (host == NULL || host[0] == '\0')
		return false;
	if (nsk_h1_forced(host))
		return false;
	if (strlen(host) >= sizeof(nsk_h1force[0]))
		return false;	/* could not be remembered: no retry */

	snprintf(nsk_h1force[nsk_h1force_next],
		 sizeof(nsk_h1force[0]), "%s", host);
	nsk_h1force_next = (nsk_h1force_next + 1) % NSK_H1FORCE_SLOTS;
	return true;
}

/* exported interface documented in nsk_request.h */
void nsk_request_policy(const char *host, struct nsk_req_policy *out)
{
	out->accept_lang = nsk_sys_accept_language();
	out->force_h1 = nsk_h1_forced(host);

	if (nsk_ua_blocked(host)) {
		/* Neutral tool UA for hosts that rejected the masquerade. */
		snprintf(out->ua, sizeof(out->ua), "curl/8.13.0");
		return;
	}

	if (nsk_host_in_domain(host, "kolibrios.org")) {
		/* The site sits behind Anubis (the .within.website JS
		 * proof-of-work wall). Anubis' default rule challenges any
		 * client whose User-Agent contains "Mozilla" -- so the Firefox
		 * masquerade is precisely what summons the bot page, and no
		 * suffix appended to it helps (verified live: Mozilla+token ->
		 * challenge, bare token -> real Gitea; protocol irrelevant,
		 * plain http is challenged too). WebView passes because
		 * http.obj's builtin UA has no "Mozilla". So here the
		 * masquerade is REPLACED, not suffixed: present exactly what
		 * WebView presents. Other hosts keep the Firefox UA -- without
		 * it, search engines/CDNs serve scraper walls instead. */
		snprintf(out->ua, sizeof(out->ua), "KolibriOS libHTTP/1.1");
		return;
	}

	snprintf(out->ua, sizeof(out->ua), "%s", user_agent_string());
}
