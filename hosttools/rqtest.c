/* Host harness for the request-policy module (nsk_request.c). Build & run
 * with tcc:
 *
 *   tcc -DNSK_HOST_TEST -I../netsurf-all-3.11/netsurf/content/fetchers \
 *       -I../netsurf-all-3.11/netsurf -run rqtest.c
 *
 * Asserts the invariants every serializer relies on: the kolibrios.org token
 * goes to that domain (and subdomains) ONLY, force_h1 follows it, and no
 * other host ever sees the token. This is the guard against the "patched one
 * transport, missed another" bug class -- the policy is computed once here,
 * and the fetchers only serialize it. */
#include <stdio.h>
#include <string.h>

#include "nsk_request.h"
#include "../netsurf-all-3.11/netsurf/content/fetchers/nsk_request.c"

const char *user_agent_string(void)
{
	return "Mozilla/5.0 (X11; Linux x86_64; rv:128.0) "
	       "Gecko/20100101 Firefox/128.0";
}

static int failures = 0;

/* kos=1: UA must be EXACTLY http.obj's builtin (what WebView presents) --
 * Anubis challenges any UA containing "Mozilla", so the masquerade must be
 * fully absent, not merely suffixed. kos=0: UA must be exactly the Firefox
 * masquerade, with no trace of the ColibriOS token (DDG trips on it). */
static const char *want_chrome =
	"Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
	"AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";

/* kos: 0 = the Firefox masquerade, 1 = the ColibriOS token, 2 = the Chrome
 * masquerade investing.com's Cloudflare rules insist on. */
static void expect_h1(const char *host, int kos, int want_h1)
{
	struct nsk_req_policy p;
	const char *want = kos == 1 ? "KolibriOS libHTTP/1.1" :
			kos == 2 ? want_chrome : user_agent_string();

	nsk_request_policy(host, &p);

	if (strcmp(p.ua, want) != 0 || (int) p.force_h1 != want_h1) {
		printf("FAIL %-28s ua=[%s] h1=%d\n",
			host ? host : "(null)", p.ua, (int) p.force_h1);
		failures++;
	} else {
		printf("ok   %-28s kos=%d h1=%d\n",
			host ? host : "(null)", kos, want_h1);
	}
}

/* h2 is the default everywhere; only the one noted host gives it up. */
static void expect(const char *host, int kos)
{
	expect_h1(host, kos, 0);
}

int main(void)
{
	expect("kolibrios.org",          1);
	expect("KOLIBRIOS.ORG",          1);
	expect("git.kolibrios.org",      1);
	expect("board.kolibrios.org",    1);
	expect("wiki.KolibriOS.org",     1);

	expect("duckduckgo.com",         0);
	expect("html.duckduckgo.com",    0);
	expect("notkolibrios.org",       0);   /* suffix, no dot */
	expect("kolibrios.org.evil.com", 0);   /* prefix attack */
	expect("menuetos.net",           0);
	/* investing.com had a Chrome-UA + force_h1 rule for a while. It was
	 * wrong: the media host answers Cloudflare's "Just a moment..."
	 * managed challenge, which no User-Agent and no protocol choice can
	 * satisfy. Reverted -- these hosts take the ordinary masquerade. */
	expect("investing.com",          0);
	expect("www.investing.com",      0);
	expect("content-media.investing.com", 0);
	expect("olx.ua",                 0);   /* h2-gated site: h2 must stay */
	expect("",                       0);
	expect(NULL,                     0);

	printf(failures ? "== %d FAILURE(S)\n" : "== all passed\n", failures);
	return failures != 0;
}
