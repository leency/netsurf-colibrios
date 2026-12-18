/* Host harness for the Sec-Fetch-* derivation
 * (content/fetchers/nsk_secfetch.c). Build/run with tcc:
 *   tcc -Ishimh -I../netsurf-all-3.11/netsurf/content/fetchers \
 *       -o sftest.exe sftest.c \
 *       ../netsurf-all-3.11/netsurf/content/fetchers/nsk_secfetch.c
 */
#include <stdio.h>
#include <string.h>
#include "nsk_secfetch.h"

static int fails;

/* Stand-in for libnspsl: returns the registrable domain by walking back from
 * the end past a known multi-label suffix, so the co.uk case is exercised. */
static const char *fake_psl(const char *host)
{
	static const char *multi[] = { ".co.uk", ".com.au", NULL };
	const char *dot;
	int i, want = 2;

	for (i = 0; multi[i] != NULL; i++) {
		size_t hl = strlen(host), sl = strlen(multi[i]);
		if (hl > sl && strcasecmp(host + hl - sl, multi[i]) == 0) {
			want = 3;
			break;
		}
	}
	/* return a pointer to the last `want` labels, or NULL if the host has
	 * no more labels than the suffix itself */
	dot = host + strlen(host);
	for (i = 0; i < want; i++) {
		const char *p = dot;
		while (p > host && *(p - 1) != '.') p--;
		if (p == host)
			return (i == want - 1) ? host : NULL;
		dot = p - 1;
	}
	return dot + 1;
}

/* Scheme of the request under test; the referer's own scheme is in its URL.
 * Most cases here are an https page fetching from https. */
static int req_https = 1;

static void ck(const char *what, const char *pathq, const char *host,
		const char *ref, const char *dest, const char *mode,
		const char *site, int user)
{
	struct nsk_secfetch sf;

	nsk_secfetch_derive(pathq, host, req_https != 0, ref, fake_psl, &sf);

	if (strcmp(sf.dest, dest) || strcmp(sf.mode, mode) ||
	    strcmp(sf.site, site) || sf.user != (user != 0)) {
		printf("FAIL  %s\n        want %s / %s / %s / user=%d\n"
		       "        got  %s / %s / %s / user=%d\n",
			what, dest, mode, site, user,
			sf.dest, sf.mode, sf.site, sf.user);
		fails++;
	} else {
		printf("ok    %-38s %s / %s / %s%s\n", what,
			sf.dest, sf.mode, sf.site, sf.user ? " / user" : "");
	}
}

int main(void)
{
	const char *H = "www.example.com";

	puts("-- destination from the path (same rule that picks Accept) --");
	ck("typed URL, no referer", "/", H, NULL,
		"document", "navigate", "none", 1);
	ck("html page", "/news/index.html", H, NULL,
		"document", "navigate", "none", 1);
	ck("extensionless path is a document", "/news/story", H, NULL,
		"document", "navigate", "none", 1);
	ck("image", "/img/a.png", H, "https://www.example.com/",
		"image", "no-cors", "same-origin", 0);
	ck("stylesheet", "/s.css", H, "https://www.example.com/",
		"style", "no-cors", "same-origin", 0);
	ck("script", "/app.js", H, "https://www.example.com/",
		"script", "no-cors", "same-origin", 0);
	ck("font is always cors mode", "/f.woff2", H, "https://www.example.com/",
		"font", "cors", "same-origin", 0);
	ck("extension with a query", "/img/a.jpg?v=2", H,
		"https://www.example.com/", "image", "no-cors", "same-origin", 0);
	ck("dot in a directory, not the file", "/v1.2/logo", H,
		"https://www.example.com/", "document", "navigate",
		"same-origin", 1);
	ck("uppercase extension", "/A.PNG", H, "https://www.example.com/",
		"image", "no-cors", "same-origin", 0);
	ck("NULL path", NULL, H, NULL, "document", "navigate", "none", 1);

	puts("");
	puts("-- site --");
	ck("same host", "/a.png", H, "https://www.example.com/page",
		"image", "no-cors", "same-origin", 0);
	ck("host differs in case", "/a.png", H, "https://WWW.Example.COM/p",
		"image", "no-cors", "same-origin", 0);
	ck("subdomain of the same site", "/a.png", "img.example.com",
		"https://www.example.com/p", "image", "no-cors", "same-site", 0);
	ck("co.uk subdomain is same-site", "/a.png", "img.example.co.uk",
		"https://www.example.co.uk/p", "image", "no-cors",
		"same-site", 0);
	ck("different co.uk sites are NOT same-site", "/a.png", "a.co.uk",
		"https://b.co.uk/p", "image", "no-cors", "cross-site", 0);
	ck("third-party CDN", "/a.png", "cdn.othercdn.net",
		"https://www.example.com/p", "image", "no-cors",
		"cross-site", 0);
	ck("https page, http referer -> cross-site", "/a.png", H,
		"http://www.example.com/p", "image", "no-cors", "cross-site", 0);
	ck("referer with a port", "/a.png", H, "https://www.example.com:443/p",
		"image", "no-cors", "same-origin", 0);
	ck("malformed referer", "/a.png", H, "not-a-url",
		"image", "no-cors", "cross-site", 0);
	ck("empty referer", "/a.png", H, "",
		"image", "no-cors", "none", 0);

	puts("");
	puts("-- a plain-http page fetching over plain http --");
	req_https = 0;
	/* git.kolibrios.org is http-only; its "Download ZIP" POST used to be
	 * called cross-site and gitea answered 403. */
	ck("same host over http", "/a.png", H, "http://www.example.com/p",
		"image", "no-cors", "same-origin", 0);
	ck("archive POST target on the same http host",
		"/KolibriOS/kolibrios/archive/main.zip", "git.kolibrios.org",
		"http://git.kolibrios.org/KolibriOS/kolibrios",
		"document", "navigate", "same-origin", 1);
	ck("http subdomain of the same site", "/a.png", "img.example.com",
		"http://www.example.com/p", "image", "no-cors", "same-site", 0);
	ck("http page, https referer -> cross-site", "/a.png", H,
		"https://www.example.com/p", "image", "no-cors", "cross-site", 0);
	ck("http page, no referer", "/", H, NULL,
		"document", "navigate", "none", 1);
	req_https = 1;

	puts("");
	puts("-- no public-suffix lookup available --");
	{
		struct nsk_secfetch sf;
		nsk_secfetch_derive("/a.png", "img.example.com", true,
			"https://www.example.com/p", NULL, &sf);
		if (strcmp(sf.site, "cross-site") != 0) {
			printf("FAIL  without psl: want cross-site, got %s\n",
				sf.site);
			fails++;
		} else {
			puts("ok    without psl subdomain falls back to cross-site");
		}
	}

	printf("\n%s (%d failure%s)\n", fails ? "FAILED" : "PASSED",
		fails, fails == 1 ? "" : "s");
	return fails != 0;
}
