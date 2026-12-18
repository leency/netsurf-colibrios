/*
 * Sec-Fetch-* request metadata. See nsk_secfetch.h.
 */

#include <stddef.h>
#include <string.h>
#include <strings.h>

#include "nsk_secfetch.h"

/* Exported function documented in nsk_secfetch.h */
enum nsk_res_kind nsk_res_kind_for(const char *pathq)
{
	static const struct { const char *ext; enum nsk_res_kind kind; } map[] = {
		{ "gif",   NSK_RES_IMAGE },
		{ "webp",  NSK_RES_IMAGE },
		{ "png",   NSK_RES_IMAGE },
		{ "jpg",   NSK_RES_IMAGE },
		{ "jpeg",  NSK_RES_IMAGE },
		{ "bmp",   NSK_RES_IMAGE },
		{ "ico",   NSK_RES_IMAGE },
		{ "svg",   NSK_RES_IMAGE },
		{ "avif",  NSK_RES_IMAGE },
		{ "css",   NSK_RES_STYLE },
		{ "js",    NSK_RES_SCRIPT },
		{ "mjs",   NSK_RES_SCRIPT },
		{ "woff2", NSK_RES_FONT },
		{ "woff",  NSK_RES_FONT },
		{ "ttf",   NSK_RES_FONT },
		{ "otf",   NSK_RES_FONT },
		{ "eot",   NSK_RES_FONT },
	};
	const char *q, *e, *dot;
	size_t i;

	if (pathq == NULL)
		return NSK_RES_DOCUMENT;

	/* Isolate the path (drop the query) and find the last extension.
	 * Same walk as nsk_accept_for() in https_kolibri.c, deliberately. */
	q = strchr(pathq, '?');
	dot = NULL;
	for (e = pathq; *e != '\0' && (q == NULL || e < q); e++) {
		if (*e == '.')
			dot = e + 1;
		else if (*e == '/')
			dot = NULL;
	}
	if (dot == NULL)
		return NSK_RES_DOCUMENT;

	for (i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
		size_t el = strlen(map[i].ext);
		const char *end = dot + el;

		if (!strncasecmp(dot, map[i].ext, el) &&
		    (*end == '\0' || *end == '?' || (q != NULL && end == q)))
			return map[i].kind;
	}

	return NSK_RES_DOCUMENT;
}

/* Copy the host out of an absolute URL into buf. Returns false if the URL is
 * not absolute or has no host. Any port is kept off (compared separately is
 * overkill here: we only ever fetch https on its default port). */
static bool url_host(const char *url, char *buf, size_t bufsz,
		bool *is_https)
{
	const char *p, *end;
	size_t n;

	*is_https = false;
	if (url == NULL)
		return false;

	if (!strncasecmp(url, "https://", 8)) {
		*is_https = true;
		p = url + 8;
	} else if (!strncasecmp(url, "http://", 7)) {
		p = url + 7;
	} else {
		return false;		/* relative or some other scheme */
	}

	/* userinfo@ is not something llcache emits, but skip it if present so
	 * a stray one cannot be mistaken for the host. */
	{
		const char *at = strchr(p, '@');
		const char *slash = strchr(p, '/');
		if (at != NULL && (slash == NULL || at < slash))
			p = at + 1;
	}

	for (end = p; *end != '\0' && *end != '/' && *end != ':' &&
			*end != '?' && *end != '#'; end++)
		;

	n = (size_t)(end - p);
	if (n == 0 || n >= bufsz)
		return false;

	memcpy(buf, p, n);
	buf[n] = '\0';
	return true;
}

/* Exported function documented in nsk_secfetch.h */
void nsk_secfetch_derive(const char *pathq, const char *host, bool https,
		const char *referer, nsk_psl_fn psl, struct nsk_secfetch *out)
{
	enum nsk_res_kind kind = nsk_res_kind_for(pathq);
	char rhost[256];
	bool ref_https = false;

	switch (kind) {
	case NSK_RES_IMAGE:
		out->dest = "image";  out->mode = "no-cors"; break;
	case NSK_RES_STYLE:
		out->dest = "style";  out->mode = "no-cors"; break;
	case NSK_RES_SCRIPT:
		out->dest = "script"; out->mode = "no-cors"; break;
	case NSK_RES_FONT:
		/* Fonts are always fetched in CORS mode, even same-origin. */
		out->dest = "font";   out->mode = "cors";    break;
	case NSK_RES_DOCUMENT:
	default:
		out->dest = "document"; out->mode = "navigate"; break;
	}

	/* Sec-Fetch-User marks a navigation the user actually asked for. We
	 * cannot distinguish a user click from any other navigation here, and
	 * every document fetch this browser makes is one -- there is no
	 * scripted navigation without JS driving it. */
	out->user = (kind == NSK_RES_DOCUMENT);

	/* Sec-Fetch-Site. No referer means the URL was entered directly or
	 * came from a bookmark. */
	if (referer == NULL || referer[0] == '\0') {
		out->site = "none";
		return;
	}

	if (host == NULL ||
	    !url_host(referer, rhost, sizeof(rhost), &ref_https)) {
		out->site = "cross-site";
		return;
	}

	/* Scheme is part of the origin, and of the site too: Sec-Fetch-Site is
	 * computed schemefully, so http://x.example and https://x.example are
	 * cross-site to each other. What matters is the referer's scheme
	 * against THIS request's, not against https -- this fetcher serves
	 * plain http as well. Testing it against https alone called every
	 * request an http page makes cross-site, including the ones to its own
	 * origin: git.kolibrios.org is served over http, and its "Download
	 * ZIP" POSTs to /archive/main.zip, which gitea answers with
	 * `403 cross-origin request detected from Sec-Fetch-Site header`. */
	if (ref_https != https) {
		out->site = "cross-site";
		return;
	}

	if (strcasecmp(rhost, host) == 0) {
		out->site = "same-origin";
		return;
	}

	/* Different hosts sharing a registrable domain (img.example.co.uk vs
	 * example.co.uk) are same-site. Without a public-suffix lookup this
	 * cannot be decided safely -- comparing the last two labels would call
	 * a.co.uk and b.co.uk the same site -- so fall back to cross-site,
	 * which is at least always a plausible value for a subresource. */
	if (psl != NULL) {
		const char *rreg = psl(rhost);
		const char *hreg = psl(host);

		if (rreg != NULL && hreg != NULL &&
		    strcasecmp(rreg, hreg) == 0) {
			out->site = "same-site";
			return;
		}
	}

	out->site = "cross-site";
}
