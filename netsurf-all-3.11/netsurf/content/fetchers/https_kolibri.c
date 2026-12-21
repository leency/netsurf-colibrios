/*
 * ColibriOS HTTP and HTTPS scheme fetcher for NetSurf.
 *
 * Both schemes run through the one state machine here: raw TCP via kernel
 * fn 75, TLS via the statically linked mbedTLS (kos_mbedtls), DNS via
 * network.obj's getaddrinfo. The whole exchange is non-blocking and driven
 * from the fetcher poll(), so the browser stays responsive during the
 * handshake and download.
 *
 * http:// used to be a separate fetcher over ColibriOS' http.obj, whose
 * http_get() resolves DNS and connects BEFORE returning -- a blocking call
 * in the middle of the browser's event loop, and (until fetch_start stopped
 * dispatching inline) in the middle of HTML parsing. That fetcher is gone:
 * a plain fetch is this one with the TLS steps skipped, which is also why
 * keep-alive, the stall watchdog, gzip, framing and the request builder are
 * now shared instead of existing twice. HTTP/2 stays TLS-only -- it is
 * negotiated by ALPN, and h2c upgrade is not worth having.
 *
 * SECURITY: this first cut uses MBEDTLS_SSL_VERIFY_NONE (no certificate
 * validation) and a weak RDTSC-seeded RNG. It gets HTTPS content on screen;
 * it is NOT yet a secure transport. Cert verification (CA bundle) and a
 * proper entropy source are follow-ups.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

#include "utils/nsurl.h"
#include "utils/url.h"		/* url_unescape() for URL credentials */
#include "utils/corestrings.h"
#include "utils/log.h"
#include "utils/utils.h"	/* SLEN() for the multipart encoder */
#include "content/fetch.h"
#include "content/fetchers.h"
#include "content/urldb.h"
/* shared non-2xx stub rule + status formatting */
#include "nsk_status.h"
#include "https_kolibri.h"
#include "utils/useragent.h"
#include "utils/nsoption.h"

#include "content/fetchers/nsk_sock.h"
#include "content/fetchers/nsk_dns.h"
#include "content/fetchers/nsk_proxy.h"
#include "kolibrios/kolibri_time.h"
/* We read a few internal mbedtls_ssl_context / mbedtls_ssl_session fields --
 * handshake state and in_msg for diagnostics and the silent-redial heuristic,
 * id/id_len/ticket_len for the session cache. mbedTLS 3.x hides them behind
 * MBEDTLS_PRIVATE(); opt back in before any mbedTLS header is pulled in. */
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
/* mbedTLS 4: low-level crypto lives in mbedtls/private/ behind this */
#define MBEDTLS_DECLARE_PRIVATE_IDENTIFIERS
#include "mbedtls/ssl.h"
#include "mbedtls/net_sockets.h" /* MBEDTLS_ERR_NET_* + MBEDTLS_ERR_SSL_WANT_* */
#include "mbedtls/private/ecp.h" /* MBEDTLS_ECP_DP_* curve ids */
#include "mbedtls/md.h"          /* MBEDTLS_MD_* hash ids */
#include "mbedtls/error.h"       /* mbedtls_strerror() */
#include "content/fetchers/nsk_tlsbio.h"
#include "psa/crypto.h"          /* psa_crypto_init() -- TLS 1.3 needs PSA */

#include <nghttp2/nghttp2.h>
#include <nsutils/base64.h>	/* Authorization: Basic */

#include "kolibrios/kolibri_random.h"

#include "nsk_framing.h"
#include "nsk_multipart.h"
#include "nsk_secfetch.h"
#include "nsk_cenc.h"

#include "kolibrios/kolibri_prof.h"
#include "nsk_request.h"
#include "nsk_adns.h"
#include "nsk_websocket.h"
#include "kolibrios/kolibri_debug.h"

/* Retry a Cloudflare-challenged h2 navigation over HTTP/1.1 (CFWALL).
 * Off: the h2 fingerprint it worked around is fixed, and pinning a host
 * to h1 made Cloudflare refuse the cf_clearance its own challenge issued
 * (rutracker login.php looped on 403). */
#define NSK_CFWALL_H1_RETRY 0

/* ---- asynchronous resolver ----------------------------------------------
 *
 * DNS queries used to go through network.obj's getaddrinfo -- a blocking
 * call that held the whole event loop for its 5 s single-attempt timeout,
 * per host. A page naming a few new hosts froze the browser for the sum of
 * them, with the status bar stuck on "Connecting..." and the log unflushed
 * (2026-08-24). So the lookup is now its own fetcher state: build the query
 * with nsk_dns.c, send it over a non-blocking UDP socket to the stack's
 * resolver (same fn 76 source network.obj reads), and poll for the answer
 * from HS_RESOLVE like every other state polls its socket. network.obj is
 * no longer involved -- and the WebSocket client, which used to call it,
 * now resolves through this same code (nsk_adns.h): network.obj stopped
 * loading once nothing else pulled it in, so every wss:// URL died with
 * "no resolver" before it ever reached a socket.
 *
 * Retries are ours now too: three attempts, 2.5 s apart, where network.obj
 * sent once and waited five -- a lost UDP packet used to cost the full
 * timeout AND the browser. The 20 s setup watchdog stays the outer bound.
 */

#define NSK_ADNS_TRY_CS 250u	/* per-attempt wait before resending */
#define NSK_ADNS_TRIES  3

/* struct nsk_adns and these four entry points are declared in
 * nsk_adns.h: the WebSocket client resolves through the same code. */

/* Fill \a dst with a ColibriOS sockaddr for ip:port. Returns its length
 * (16), or 0 for a port that is not a number in 1-65535. */
int nsk_adns_sockaddr(unsigned char *dst, const unsigned char ip[4],
		      const char *port)
{
	int p = port ? atoi(port) : 0;

	if (p <= 0 || p > 65535)
		return 0;
	memset(dst, 0, 16);
	dst[0] = KAF_INET;
	dst[2] = (unsigned char)(p >> 8);	/* network byte order */
	dst[3] = (unsigned char)p;
	memcpy(dst + 4, ip, 4);
	return 16;
}

void nsk_adns_cancel(struct nsk_adns *a)
{
	if (a->sock > 0)
		ks_close(a->sock);
	a->sock = 0;
}

/* Kick off a lookup for \a host. 0 = in flight (poll for it); -1 = could
 * not even start (no resolver configured, no socket). */
int nsk_adns_begin(struct nsk_adns *a, const char *host)
{
	unsigned char sa[16];
	unsigned int srv = ks_dns_server();
	int ret;

	a->done = -1;
	if (srv == 0) {
		nsk_log("DNSA no resolver configured\n");
		return -1;
	}

	nsk_random_bytes(&a->id, sizeof(a->id));
	a->qlen = nsk_dns_build_query(a->q, sizeof(a->q), host, a->id);
	if (a->qlen < 0)
		return -1;

	a->sock = ks_socket(KAF_INET, KSOCK_DGRAM | (int)KSO_NONBLOCK,
			    KIPPROTO_UDP);
	if (a->sock < 0) {
		a->sock = 0;
		return -1;
	}

	memset(sa, 0, sizeof(sa));
	sa[0] = KAF_INET;
	sa[3] = 53;
	memcpy(sa + 4, &srv, 4);	/* fn 76 dword is already wire order */
	ret = ks_connect(a->sock, sa, sizeof(sa));
	if (ret != 0 && nsk_neterr != KE_ISCONN) {
		nsk_adns_cancel(a);
		return -1;
	}
	if (ks_send(a->sock, a->q, a->qlen, 0) < 0) {
		nsk_adns_cancel(a);
		return -1;
	}

	{ char b[160]; snprintf(b, sizeof(b),
		"DNSA query %.80s srv=%u.%u.%u.%u id=%04x\n", host,
		srv & 0xff, (srv >> 8) & 0xff, (srv >> 16) & 0xff, srv >> 24,
		(unsigned)a->id); nsk_log(b); }

	a->tries = 1;
	a->t0_cs = a->sent_cs = ks_now_cs();
	a->done = 0;
	return 0;
}

/* Advance an in-flight lookup; never blocks. Returns a->done. */
int nsk_adns_poll(struct nsk_adns *a, const char *host,
		  const char *port)
{
	unsigned char pkt[1500];
	unsigned char ip[4];
	int n, r;

	if (a->done != 0)
		return a->done;

	for (;;) {
		n = ks_recv(a->sock, pkt, sizeof(pkt), KMSG_DONTWAIT);
		if (n <= 0)
			break;

		r = nsk_dns_parse_response(pkt, n, a->id, host, ip);
		if (r == NSK_DNS_IGNORE)
			continue;	/* stray packet; the answer may follow */

		nsk_adns_cancel(a);
		if (r == NSK_DNS_OK) {
			a->raddrlen = nsk_adns_sockaddr(a->raddr, ip, port);
			a->done = (a->raddrlen > 0) ? 1 : -1;
			{ char b[160]; snprintf(b, sizeof(b),
				"DNSA ok %.80s = %u.%u.%u.%u try=%d %ucs\n",
				host, ip[0], ip[1], ip[2], ip[3], a->tries,
				ks_now_cs() - a->t0_cs); nsk_log(b); }
		} else {
			a->done = -1;
			{ char b[128]; snprintf(b, sizeof(b),
				"DNSA negative %.80s\n", host); nsk_log(b); }
		}
		return a->done;
	}

	if (ks_now_cs() - a->sent_cs >= NSK_ADNS_TRY_CS) {
		if (a->tries >= NSK_ADNS_TRIES) {
			nsk_adns_cancel(a);
			a->done = -1;
			{ char b[128]; snprintf(b, sizeof(b),
				"DNSA timeout %.80s tries=%d\n", host,
				a->tries); nsk_log(b); }
			return a->done;
		}
		/* The socket stays: the late answer to attempt N still
		 * carries our id and is as good as any. */
		ks_send(a->sock, a->q, a->qlen, 0);
		a->tries++;
		a->sent_cs = ks_now_cs();
		{ char b[128]; snprintf(b, sizeof(b),
			"DNSA retry %.80s try=%d\n", host, a->tries);
		  nsk_log(b); }
	}
	return a->done;
}

/* ---- negative host cache ------------------------------------------------
 *
 * A host that does not resolve costs the resolver's full retry budget (the
 * browser stays live under it now, but the fetch slot is held and the page
 * visibly waits). Pages that reference a dead host do so several times over
 * (board.kolibrios.org's viewtopic embeds a series of foto.mail.ru images),
 * so the first failure is remembered and the rest fail at no cost.
 *
 * Keyed on host:port, TTL deliberately short -- about one page load, not a
 * browsing session. A resolve can fail for reasons that have nothing to do
 * with the host being gone (the stack still coming up, a momentary DNS
 * hiccup), and a long park would blacklist a live site on one bad sample.
 */
#define NSK_DEADHOST_N      8
/* "host:port" whole: a DNS name is at most 253 characters, a port 5. The
 * key used to be 96 bytes, and two hosts sharing their first 90 characters
 * (long tokenised CDN names) collided -- one took the other's cached
 * address, or its dead-host mark. */
#define NSK_DEADHOST_KEY    (253 + 1 + 5 + 1)
#define NSK_DEADHOST_TTL_CS 3000u	/* 30 s */

static struct {
	char key[NSK_DEADHOST_KEY];	/* "" = free slot */
	unsigned int at_cs;
	/* Whether the resolve itself failed, or the host resolved and then
	 * never answered. Only affects what the error page says -- claiming
	 * "DNS resolution failed" for a host we connected to and handshook
	 * with sends the reader looking in the wrong place entirely. */
	bool dns;
} nsk_deadhost[NSK_DEADHOST_N];
static unsigned int nsk_deadhost_next;

static void nsk_deadhost_key(char *out, size_t cap,
		const char *host, const char *port)
{
	snprintf(out, cap, "%s:%s", host ? host : "?", port ? port : "?");
}

static bool nsk_deadhost_check(const char *host, const char *port, bool *dns)
{
	char key[NSK_DEADHOST_KEY];
	unsigned int now = ks_now_cs();
	int i;

	nsk_deadhost_key(key, sizeof(key), host, port);
	for (i = 0; i < NSK_DEADHOST_N; i++) {
		if (nsk_deadhost[i].key[0] == '\0' ||
		    strcmp(nsk_deadhost[i].key, key) != 0)
			continue;
		if (now - nsk_deadhost[i].at_cs < NSK_DEADHOST_TTL_CS) {
			if (dns != NULL)
				*dns = nsk_deadhost[i].dns;
			return true;
		}
		nsk_deadhost[i].key[0] = '\0';	/* expired */
		return false;
	}
	return false;
}

static void nsk_deadhost_note(const char *host, const char *port, bool dns)
{
	char key[NSK_DEADHOST_KEY];
	int i;

	nsk_deadhost_key(key, sizeof(key), host, port);
	for (i = 0; i < NSK_DEADHOST_N; i++) {
		if (strcmp(nsk_deadhost[i].key, key) == 0) {
			nsk_deadhost[i].at_cs = ks_now_cs();
			nsk_deadhost[i].dns = dns;
			return;
		}
	}
	i = (int)(nsk_deadhost_next++ % NSK_DEADHOST_N);
	snprintf(nsk_deadhost[i].key, sizeof(nsk_deadhost[i].key), "%s", key);
	nsk_deadhost[i].at_cs = ks_now_cs();
	nsk_deadhost[i].dns = dns;
}

/* ---- positive address cache ---------------------------------------------
 *
 * The other half of the same problem. A page's sub-resources are fetched in
 * parallel and each miss on the keep-alive pool resolves the origin again:
 * board.kolibrios.org's index does six back-to-back resolves of one host.
 * On this LAN that is ~50ms apiece and invisible; on a slow or distant
 * resolver it is the whole connect budget, paid over and over inside the
 * event loop.
 *
 * getaddrinfo hands back a ready-made sockaddr with the port already set
 * (see struct nsk_addrinfo), so the cache stores those bytes verbatim and
 * ks_connect() takes them unchanged. Keyed host:port for that reason -- the
 * port is baked into the address.
 *
 * Ten minutes, not the original one: a minute did not even cover ONE load
 * of bbc.com (124 s wall), so its F5 re-resolved every host -- and the
 * geo XHR to www.bbc.co.uk paid dns=49.7 s under a JS-starved event loop,
 * blew the page's 30 s timeout, and BBC's error fallback bounced the user
 * to bbc.co.uk and back. A DNS change inside ten minutes is the rarer
 * failure by far, and the TTL still bounds it.
 */
#define NSK_DNSPOS_N        16
#define NSK_DNSPOS_ADDRMAX  32
#define NSK_DNSPOS_TTL_CS   60000u	/* 10 min */

static struct {
	char key[NSK_DEADHOST_KEY];	/* "" = free slot */
	unsigned char addr[NSK_DNSPOS_ADDRMAX];
	int addrlen;
	unsigned int at_cs;
} nsk_dnspos[NSK_DNSPOS_N];
static unsigned int nsk_dnspos_next;

static bool nsk_dnspos_get(const char *host, const char *port,
		unsigned char *addr, int *addrlen)
{
	char key[NSK_DEADHOST_KEY];
	unsigned int now = ks_now_cs();
	int i;

	nsk_deadhost_key(key, sizeof(key), host, port);
	for (i = 0; i < NSK_DNSPOS_N; i++) {
		if (nsk_dnspos[i].key[0] == '\0' ||
		    strcmp(nsk_dnspos[i].key, key) != 0)
			continue;
		if (now - nsk_dnspos[i].at_cs >= NSK_DNSPOS_TTL_CS) {
			nsk_dnspos[i].key[0] = '\0';	/* expired */
			return false;
		}
		memcpy(addr, nsk_dnspos[i].addr, nsk_dnspos[i].addrlen);
		*addrlen = nsk_dnspos[i].addrlen;
		return true;
	}
	return false;
}

static void nsk_dnspos_put(const char *host, const char *port,
		const void *addr, int addrlen)
{
	char key[NSK_DEADHOST_KEY];
	int i, slot = -1;

	if (addr == NULL || addrlen <= 0 || addrlen > NSK_DNSPOS_ADDRMAX)
		return;

	nsk_deadhost_key(key, sizeof(key), host, port);
	for (i = 0; i < NSK_DNSPOS_N; i++) {
		if (strcmp(nsk_dnspos[i].key, key) == 0) { slot = i; break; }
		if (slot < 0 && nsk_dnspos[i].key[0] == '\0') slot = i;
	}
	if (slot < 0)
		slot = (int)(nsk_dnspos_next++ % NSK_DNSPOS_N);

	snprintf(nsk_dnspos[slot].key, sizeof(nsk_dnspos[slot].key), "%s", key);
	memcpy(nsk_dnspos[slot].addr, addr, addrlen);
	nsk_dnspos[slot].addrlen = addrlen;
	nsk_dnspos[slot].at_cs = ks_now_cs();
}

/* ---- raw ColibriOS sockets (syscall 75) ---------------------------------
 *
 * ks_socket/connect/send/recv/close and ks_now_cs are static inlines in
 * nsk_sock.h; only the shared errno lives here.
 */

int nsk_neterr;

#define HTTPS_STALL_CS 3000u

/* ...and a much longer one for a response that is still being GENERATED.
 *
 * A streaming endpoint sends its headers, sends what it has, and then goes
 * quiet for as long as the answer takes to produce. chatgpt.com's
 * `/unauth-mweb/conversation/updates` does exactly that: 1807 bytes of the
 * first templates, then nothing while the model writes -- and at 30 s the
 * watchdog declared the socket wedged, retired the shared connection under
 * every other stream on it and restarted the POST. The site recovered by
 * asking `/conversation/prepare` again, which came back 503 "ChatGPT is
 * temporarily experiencing issues", and that is the error the page showed.
 *
 * Waiting longer on its own would be a straight trade of one failure for
 * another (docs.google.com's connection went silent for good after 4.4 MB
 * and every later request spliced onto the corpse). The liveness PING below
 * is what makes the longer budget safe: it is granted only while the peer
 * keeps answering probes, so a genuinely dead socket still dies in seconds
 * -- sooner than the old 30 s, in fact. */
#define HTTPS_STREAM_CS 12000u	   /* 120 s of "the server is still writing" */
#define HTTPS_PING_EVERY_CS 1000u  /* 10 s between liveness probes */
#define HTTPS_PING_WAIT_CS 500u	   /* 5 s for the PONG, then it is wedged */

/* How long a fetch will wait for another fetch's in-flight handshake to the
   same origin before giving up and dialling its own. Comfortably longer than a
   handshake (~7.5 s of waiting, measured), short enough that a dead peer or an
   HTTP/1.1 origin -- where there is no connection to share -- costs one pause,
   not a stall. */
#define HTTPS_DIAL_WAIT_CS 1500u       /* 30 s with no progress -> give up */
/* Getting as far as a request on the wire is a separate, much shorter budget:
 * a connect or handshake that never completes used to be exempt from the
 * watchdog altogether (the old test treated "not receiving" as progress), so
 * one wedged socket kept the document's active-fetch count above zero and the
 * throbber spun forever. */
/* 20 s, not 30: a handshake makes no visible progress from out here (resp_len
 * stays 0 and the state does not change until it completes), so the budget has
 * to clear the slowest REAL full handshake on this target with room to spare.
 * Measured ones are well under a second; see the F12 zone profiler. */
#define HTTPS_SETUP_CS 2000u       /* 20 s to resolve+connect+handshake */

/* ...and the TCP handshake alone gets a much tighter one. It used to need no
 * budget of its own because kernel tcp_connect() blocked and enforced
 * TCP_time_connect itself; with SO_NONBLOCK that enforcement is gone (the
 * kernel arms its connect timer only on the blocking path), so an
 * unreachable peer sat here until the 20 s setup budget expired -- and
 * board.kolibrios.org's viewtopic pays that twice for foto.mail.ru, once on
 * :80 and again on the automatic https retry, which is where a 18 s load
 * became a 41 s one; at 6 s the same page came to 13 s, of which 12 were
 * those two waits.
 *
 * 4 s is still an order of magnitude above a real SYN/ACK, including a slow
 * link, and this budget covers nothing else -- the resolve happened before
 * it starts, and the TLS handshake and the server's thinking time get the
 * separate, much longer setup and stall budgets. The margin over the 3 s
 * that would also do is deliberate: being wrong here is not free, because a
 * timed-out origin also lands in the negative cache for 30 s, so a
 * genuinely slow host would be skipped for the rest of the page load. */
#define HTTPS_CONNECT_CS 400u      /* 4 s to complete the TCP handshake */

/* ...except for the page itself. The negative-cache argument above is about
 * a page's third-party subresources; a navigation is one fetch the user is
 * staring at, with nothing else to get on with. On 2026-09-27 the host's own
 * connect() to lite.duckduckgo.com took 7.5 s every time (google.com 9 s,
 * github.com 11 s) and slirp answers the guest's SYN only once that finishes,
 * so every address-bar search died at 4 s with "TCP connect timed out".
 * 15 s still fits inside the 20 s setup budget with the TLS handshake. */
#define HTTPS_CONNECT_NAV_CS 1500u /* 15 s for a navigation's TCP handshake */

/* ...and the TLS handshake gets one of its own, for the same reason one step
 * later: a peer that completes the TCP handshake and then says nothing is
 * indistinguishable from a slow one out here (no state change, no response
 * bytes), so it used to sit out the whole 20 s setup budget. korrespondent.net
 * paid exactly that for ui.ill.in.ua/s/disclaimer.min.js -- `STALL st=2 ...
 * sent=0/394` after `NETFETCH ms=20940 dns=20 tls=0`, and 21 s of the page's
 * 25 s were that one dead script (2026-09-04 sweep).
 *
 * 8 s against handshakes that measure well under a second, and unlike the
 * connect budget this one covers the server's certificate chain and its own
 * key exchange work, so the margin is deliberately wider. */
#define HTTPS_HANDSHAKE_CS 800u    /* 8 s to complete the TLS handshake */

/* ---- global mbedTLS state (shared, read-only during handshakes) --------- */

static mbedtls_ssl_config       g_conf;
/* Same settings but ALPN http/1.1 only, for hosts whose policy sets
 * force_h1 (mbedTLS ALPN lives on the config, so per-host choice needs a
 * second config; everything else in it is identical). */
static mbedtls_ssl_config       g_conf_h1;
/* ECDHE group preference shared by both configs; see tls_global_init().
 * mbedTLS 3.x takes IANA NamedGroup ids (uint16_t), not ecp_group_id. */
static const uint16_t *g_curves;
static int g_tls_ready = 0;

static int tls_global_init(void)
{
	int ret;
	if (g_tls_ready)
		return 0;

	mbedtls_ssl_config_init(&g_conf);

	/* mbedTLS 4: all TLS randomness comes from PSA (seeded by kos_rng.c),
	 * there is no conf RNG any more. Idempotent. */
	if (nsk_psa_init() != 0) {
		nsk_log("TLS psa_crypto_init fail\n");
		return -1;
	}

	ret = mbedtls_ssl_config_defaults(&g_conf, MBEDTLS_SSL_IS_CLIENT,
			MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
	if (ret != 0) {
		char b[64]; sprintf(b, "TLS conf_defaults fail %d\n", ret); nsk_log(b);
		return -1;
	}

	mbedtls_ssl_conf_authmode(&g_conf, MBEDTLS_SSL_VERIFY_NONE);

	/* Advertise ALPN "h2" first, then "http/1.1". This is the ONE thing that
	 * matters for the OLX/abcnews "bot shell": those CDNs serve the full
	 * server-rendered page (with photos) to any client that negotiates h2 and
	 * a stripped shell to HTTP/1.1 -- the discriminator is the negotiated
	 * protocol, NOT the TLS/JA3 fingerprint (proven: a Node http2 client whose
	 * JA3 is not Chrome's still gets the full page). If the server picks h2 we
	 * drive nghttp2 (HS_H2 path); otherwise we fall back to HTTP/1.1.
	 *
	 * We deliberately do NOT restrict ciphersuites/curves/sig-hashes or pin the
	 * TLS version here. An earlier attempt to mimic a Chrome JA3 that way was
	 * (a) pointless -- the gate is h2, not JA3 -- and (b) actively harmful: the
	 * narrowed mbedTLS 2.16 ClientHello made some servers (giphy.com) reply
	 * with a fatal handshake alert (-0x7780). Stock mbedTLS defaults negotiate
	 * fine everywhere; leave them alone. */
	{
		static const char *alpn[] = { "h2", "http/1.1", NULL };
		mbedtls_ssl_conf_alpn_protocols(&g_conf, alpn);
	}

	/* ECDHE curve PREFERENCE, not restriction: the same set mbedTLS
	 * offers by default, reordered. mbedTLS 2.16 lists its curves
	 * strongest-first -- secp521r1, brainpoolP512r1, secp384r1, ... --
	 * with x25519 last, and a server that honours the client's order
	 * (Ookla's do) then runs the handshake on P-521, whose pure-C bignum
	 * arithmetic is ~10x an x25519 exchange. On Leency's 2009 TCG QEMU
	 * that is a 0.9 s handshake to a speedtest server, 2.7 s when four
	 * run back to back, and the stats WebSocket for the upload stage
	 * missed the SDK's 3 s soft timeout -- upload 0.00, result refused,
	 * no Result ID. Chrome offers x25519 first for the same reason.
	 * Every curve stays in the list, so no server sees a narrower
	 * ClientHello than before (see the giphy -0x7780 note above). */
	{
		/* The wish list; what mbedTLS is handed is this filtered
		 * through its own curve table below. 2.16 writes the
		 * supported_groups extension in one pass and ABANDONS THE
		 * WHOLE EXTENSION the moment a list entry has no table row
		 * ("invalid curve in ssl configuration") -- and its table has
		 * no x448 although MBEDTLS_ECP_DP_CURVE448_ENABLED is set. A
		 * ClientHello with no curves at all still offers the ECDHE
		 * suites, so google/ookla quietly fell back to static RSA and
		 * Cloudflare, which has none, answered handshake_failure: the
		 * whole of speedtest.net unreachable for one enum. */
		static const mbedtls_ecp_group_id wish[] = {
			MBEDTLS_ECP_DP_CURVE25519,
			MBEDTLS_ECP_DP_SECP256R1,
			MBEDTLS_ECP_DP_SECP384R1,
			MBEDTLS_ECP_DP_SECP521R1,
			MBEDTLS_ECP_DP_BP256R1,
			MBEDTLS_ECP_DP_BP384R1,
			MBEDTLS_ECP_DP_BP512R1,
			MBEDTLS_ECP_DP_SECP256K1,
			/* 4.x dropped secp224/192 r1/k1 */
			MBEDTLS_ECP_DP_CURVE448,
			MBEDTLS_ECP_DP_NONE
		};
		/* mbedTLS 3.x wants the IANA NamedGroup id of each, and
		 * offers only groups it can actually do -- so map every
		 * wish-list curve through its own table (tls_id) and drop any
		 * with no row, exactly as the 2.16 code did, terminating with
		 * IANA group 0. */
		static uint16_t groups[sizeof(wish) / sizeof(wish[0])];
		size_t ci = 0, wi;

		for (wi = 0; wish[wi] != MBEDTLS_ECP_DP_NONE; wi++) {
			const mbedtls_ecp_curve_info *info =
				mbedtls_ecp_curve_info_from_grp_id(wish[wi]);
			if (info != NULL)
				groups[ci++] = info->tls_id;
		}
		groups[ci] = MBEDTLS_SSL_IANA_TLS_GROUP_NONE;

		if (ci >= 2) {
			mbedtls_ssl_conf_groups(&g_conf, groups);
			g_curves = groups;
		}
	}

	/* h1-only twin for force_h1 hosts (see nsk_request_policy). */
	mbedtls_ssl_config_init(&g_conf_h1);
	ret = mbedtls_ssl_config_defaults(&g_conf_h1, MBEDTLS_SSL_IS_CLIENT,
			MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
	if (ret != 0) {
		char b[64]; sprintf(b, "TLS h1 conf_defaults fail %d\n", ret);
		nsk_log(b);
		return -1;
	}
	mbedtls_ssl_conf_authmode(&g_conf_h1, MBEDTLS_SSL_VERIFY_NONE);
	{
		static const char *alpn_h1[] = { "http/1.1", NULL };
		mbedtls_ssl_conf_alpn_protocols(&g_conf_h1, alpn_h1);
	}
	/* Same curve preference for the h1 twin -- the WebSocket path
	 * (nsk_websocket.c) handshakes on this config, and it is the stats
	 * socket's handshake that the upload stage waits on. */
	if (g_curves != NULL)
		mbedtls_ssl_conf_groups(&g_conf_h1, g_curves);

	g_tls_ready = 1;
	nsk_log("TLS global init ok\n");
	return 0;
}

/* exported interface documented in https_kolibri.h */
mbedtls_ssl_config *nsk_tls_config_h1(void)
{
	if (tls_global_init() != 0)
		return NULL;

	return &g_conf_h1;
}

/* ---- per-fetch state ---------------------------------------------------- */

enum https_state {
	HS_INIT = 0,   /* resolve, dial, ssl setup */
	HS_CONNECT,    /* SYN is out; waiting for the TCP handshake */
	HS_HANDSHAKE,
	HS_SEND,
	HS_RECV,
	HS_H2,         /* HTTP/2: pump nghttp2 session until the stream closes */
	HS_EMIT,       /* parse buffered response, hand to core */
	HS_RESOLVE,    /* DNS answer is in flight; appended so the numbers
	                  older logs printed for the states above keep */
	HS_TUNNEL,     /* CONNECT sent to the proxy, waiting for its 200 */
	HS_DEAD
};

struct https_fetch {
	struct fetch *fetch_handle;
	struct https_fetch *next;
	struct https_fetch *next_dead;

	char *url_string;
	/* Backing store for a FETCH_ERROR text built per fetch ("HTTP 456 ...
	 * -- <body>"): the core takes a plain const char * and does not copy. */
	char errbuf[256];
	char *host;
	char *port;                /* decimal string for getaddrinfo */
	struct nsk_req_policy pol; /* per-host request policy (UA, force_h1) */
	struct nsk_secfetch sf;    /* Sec-Fetch-* for this request (static strs) */
	/* This fetch IS the page: a browser_window document load, not something
	 * the page asked for. Sec-Fetch-Dest cannot say -- it is derived from
	 * the path, and an extension-less XHR ("/userinfo") comes out
	 * "document" like any article URL does. */
	bool  navigation;
	char *request;             /* full HTTP request text */
	int   req_len;
	int   req_sent;
	/* A failure the DRAIN ran into while dialling. The drain may not
	 * call back (see https_drain_h1), so the message -- always a
	 * literal -- waits here for the next fetcher poll to report it. */
	const char *deferred_err;

	/* Raw request pieces kept for the HTTP/2 path (nghttp2 wants the fields,
	 * not the pre-formatted HTTP/1.1 blob). Populated in setup. */
	char  *h2_method;          /* "GET" / "POST" */
	char  *h2_path;            /* path?query */
	char  *h2_accept;          /* Accept value */
	char  *h2_lang;            /* Accept-Language value */
	char  *h2_cookie;          /* Cookie value, or NULL */
	char **h2_xhdrs;           /* NULL-terminated extra "Name: value" copies */
	char  *h2_post;            /* POST body, or NULL -- the ONLY copy;
	                            * h1 (HS_SEND) and h2 both send from it */
	char  *req_ctype;          /* caller's Content-Type value, or NULL */
	/* The request carries a body, so Content-Type/Content-Length go out.
	 * Keyed on the caller handing us a body (even an empty one), not on
	 * the method: with X-NSK-Method the method no longer says. */
	int   h2_has_body;
	/* Caller-supplied Sec-Fetch-Dest/Mode (see https_setup); f->sf points
	 * here when it does. The header vector is the caller's and is gone
	 * after setup, so the values are copied. */
	char  sf_dest_buf[24];
	char  sf_mode_buf[24];
	size_t h2_postlen;
	size_t h2_postoff;         /* bytes fed to nghttp2 data provider */

	/* Upload accounting for the h1 send path (NETFETCH txp/txd/full).
	 * Who pushed the request onto the wire -- the fetcher poll or the
	 * JS-interrupt drain -- and how often the kernel's 32 KB transmit
	 * ring answered "full". A 25 MB body that goes out at 5 KB/s reads
	 * completely differently under the two: rare polls each pushing a
	 * whole ring (the drain is what is missing) versus every push
	 * bouncing off a ring the kernel is not emptying. */
	unsigned int  tx_poll_rounds;   /* send rounds from https_step */
	unsigned int  tx_drain_rounds;  /* send rounds from https_drain_h1 */
	unsigned long tx_drain_bytes;   /* bytes those drain rounds pushed */
	unsigned int  tx_full;          /* rounds ended by a full ring */
	size_t        tx_body_reported; /* body bytes last told to the caller */
	unsigned int  tx_progress_cs;   /* when the ring last took a byte */
	/* The ring answered "full" and a recv probe found the peer gone
	 * (EOF/RST): set by the drain, which may not act on it, acted on by
	 * the next poll. ColibriOS socket_send_tcp swallows sends into a
	 * reset socket (see https_send_peer_gone). */
	int           tx_peer_gone;

	/* The shared connection this fetch has a stream on; NULL for h1. The
	 * fetch does not own it (see struct h2_conn). */
	struct h2_conn *h2c;
	int32_t h2_streamid;
	int   is_h2;
	int   h2_done;             /* our stream closed */
	int   h2_eos;              /* ...and it closed CLEANLY (END_STREAM) */
	unsigned char *h2_hdr;     /* synthetic HTTP/1.1 header block */
	size_t h2_hdr_len, h2_hdr_cap;
	unsigned int h2_status;
	/* A 1xx informational response arrived and the final one has not.
	 * nghttp2 hands the real response to the callback as HCAT_HEADERS,
	 * which would otherwise be dropped as trailers. */
	int   h2_info;
	int   h2_takehdr;          /* take the HEADERS frame being delivered */

	int   sock;
	/* The address connect() was called with, kept so HS_CONNECT can
	 * re-issue it as a completion probe. */
	unsigned char conn_addr[NSK_DNSPOS_ADDRMAX];
	int   conn_addrlen;
	/* In-flight/completed async lookup; .done==1 survives a stale-pool
	 * redial so retried_stale never resolves twice. */
	struct nsk_adns adns;
	/* Heap-owned so a live connection can be parked in the keep-alive pool
	 * after the fetch that opened it is gone. NULL until the handshake is
	 * set up; ownership moves to the pool in https_pool_park(). Stays NULL
	 * for the whole life of a plain fetch. */
	mbedtls_ssl_context *ssl;

	/* http:// -- no TLS setup, no handshake state, no ALPN and so never
	 * h2; reads and writes go straight to the socket. Everything else
	 * (pool, framing, watchdog, emit) is shared. Also the log prefix: a
	 * trace reading "HTTPS park conn host:80" for a plain fetch is worse
	 * than no prefix at all. */
	bool  plain;

	/* The proxy from network.ini, NULL when going direct. The socket is
	 * dialled to it instead of to host:port: http:// then asks it for an
	 * absolute URI, https:// first tunnels with CONNECT (HS_TUNNEL). The
	 * pool stays keyed by the origin -- a parked connection is a tunnel
	 * to that origin, or a proxy link that carried a request for it. */
	const struct nsk_proxy *px;
	char  px_buf[768];         /* CONNECT out, then the proxy's answer */
	int   px_len, px_off;

	unsigned char *resp;       /* accumulated response bytes */
	size_t resp_len;
	size_t resp_cap;

	enum https_state state;
	bool  abort;
	bool  finished;
	bool  dead;

	/* keep-alive bookkeeping */
	bool  reused;              /* this connection came from the pool */
	bool  retried_stale;       /* already restarted once after a dead reuse */

	/* This fetch was refused by the negative host cache without a socket
	 * ever being opened, so its failure is not evidence about the host --
	 * it IS the cache's own answer. See https_error(). */
	bool  refused_by_deadhost;

	/* A cached session was offered for an abbreviated handshake; the
	 * handshake log line says whether the server took it. */
	bool  sess_offered;
	bool  no_reuse;            /* response says the connection cannot be kept */
	size_t body_end;           /* offset just past the body, 0 = not yet known */

	/* Streamed delivery of large plain bodies (see https_stream_step):
	 * 0 = undecided, 1 = streaming, -1 = this response is not eligible.
	 * stream_sent counts bytes of resp already handed to the core
	 * (headers included), so the emit path knows what is left. */
	int stream_state;
	size_t stream_sent;
	unsigned int stream_last_cs;
	/* h2 streaming (h2_stream_step): body bytes already delivered and
	 * dropped from resp, and the announced body length they count
	 * against. h1 streaming keeps everything in resp; h2 keeps only the
	 * body there, so it can afford to throw the delivered part away --
	 * a 25 MB mp4 used to sit in resp (grown by doubling to 64 MB) until
	 * the end, then get copied whole into the llcache. */
	size_t stream_dropped;
	size_t stream_clen;

	unsigned int last_len;         /* resp_len at last progress */
	unsigned int last_progress_cs;
	/* h2c->rx_bytes when this fetch last made progress. The difference at
	 * stall time is the whole question: bytes kept flowing on the shared
	 * connection and none were ours (starvation) or nothing came at all. */
	unsigned long last_conn_rx;
	int last_state;                /* poller->state at last progress */
	bool torn_down;                /* https_teardown already ran */

	/* Wall-clock milestones (fn 26.9 centiseconds), for the load-time
	 * breakdown. The CPU profiler cannot see any of this: a page load is
	 * mostly WAITING, and which wait dominates -- DNS, TCP, the TLS round
	 * trips, or the server thinking -- decides what is worth fixing. */
	unsigned int t_start_cs;       /* fetch handed to the state machine */
	unsigned int t_dial_cs;        /* connect() issued, SYN on the wire */
	unsigned int t_connect_cs;     /* TCP established (0 if pooled) */
	unsigned int t_ready_cs;       /* TLS done / pooled conn adopted */
	unsigned int t_firstbyte_cs;   /* first response byte seen */
	unsigned int t_defer_cs;       /* when we started waiting for a peer's
	                                * handshake to this same origin */
};

static struct https_fetch *https_head;      /* ring (dummy head) */
static int https_in_poll;
static void https_report_upload(struct https_fetch *f, size_t sent);
/* Set while the drain is dialling on a fetch's behalf: no core
 * callback may run from there. See https_drain_dial(). */
static bool nsk_drain_dial;
static void https_step(struct https_fetch *f);
static struct https_fetch *https_dead_list;

/* ---- always-on fetcher CPU accounting (see https_kolibri.h) ------------- */

static unsigned long long nsk_netcpu_ns[NSK_NETCPU_COUNT];
static unsigned int nsk_netcpu_hs_n;
static int nsk_netcpu_em_depth;		/* emit can nest through the core */

static inline void nsk_netcpu_add(enum nsk_netcpu_bucket b, uint64_t t0)
{
	nsk_netcpu_ns[b] += nsk_prof_now() - t0;
}

/* exported interface documented in https_kolibri.h */
void nsk_netcpu_counters(unsigned long long out[], unsigned int *hs_n)
{
	memcpy(out, nsk_netcpu_ns, sizeof(nsk_netcpu_ns));
	*hs_n = nsk_netcpu_hs_n;
}

/* Log prefix for a fetch, so a plain and a TLS fetch can be told apart in the
 * trace. h2-only sites keep the literal "HTTPS": h2 is negotiated by ALPN and
 * so never happens without TLS. */
#define SCH(f) ((f)->plain ? "HTTP" : "HTTPS")

/* ---- helpers ------------------------------------------------------------ */

static bool resp_append(struct https_fetch *f, const unsigned char *d, size_t n)
{
	if (f->t_firstbyte_cs == 0 && n > 0)
		f->t_firstbyte_cs = ks_now_cs();

	if (f->resp_len + n + 1 > f->resp_cap) {
		size_t nc = f->resp_cap ? f->resp_cap * 2 : 8192;
		while (nc < f->resp_len + n + 1)
			nc *= 2;
		unsigned char *nb = realloc(f->resp, nc);
		if (nb == NULL)
			return false;
		f->resp = nb;
		f->resp_cap = nc;
	}
	memcpy(f->resp + f->resp_len, d, n);
	f->resp_len += n;
	f->resp[f->resp_len] = '\0';
	return true;
}

static void https_ring_remove(struct https_fetch *f)
{
	struct https_fetch *p = https_head;
	while (p != NULL) {
		if (p->next == f) { p->next = f->next; break; }
		p = p->next;
	}
}

/* Public-suffix lookup for Sec-Fetch-Site (same-site vs cross-site). libnspsl
 * is linked in for cookie domain checks (see content/urldb.c); when it is not
 * built in, nsk_secfetch_derive() simply never reports same-site. */
#ifdef WITH_NSPSL
#include <nspsl.h>
static const char *nsk_psl_lookup(const char *hostname)
{
	return nspsl_getpublicsuffix(hostname);
}
#else
#define nsk_psl_lookup NULL
#endif

/* ---- HTTP/1.1 keep-alive connection pool -------------------------------- */

/* mbedTLS BIO callbacks, defined below; the pool re-points them when a
 * connection changes owner. */
static int bio_send(void *ctx, const unsigned char *buf, size_t len);
static int bio_recv(void *ctx, unsigned char *buf, size_t len);

/* Every sub-resource used to pay a fresh TCP connect plus a full TLS
 * handshake -- several round trips each, which on a page with thirty images
 * dominates the load time. HTTP/1.1 connections whose response was properly
 * delimited (Content-Length or chunked) and that neither side asked to close
 * are parked here instead, keyed by host/port, and picked up by the next fetch
 * to the same origin: it starts straight at HS_SEND.
 *
 * h2 connections are never pooled -- nghttp2 multiplexes within one fetch and
 * sharing a session across fetches is a different (much larger) change.
 *
 * A parked connection can be closed by the server at any time, so a fetch that
 * reuses one is prepared to throw it away and start over on a fresh socket
 * exactly once (see f->reused / f->retried_stale in https_step).
 */
/* Sized for the peak: the core runs up to nsoption max_fetchers_per_host (5)
 * fetches per host, and a page pulls from a handful of origins, so ~20 live
 * connections at the burst. At 6 slots the pool thrashed -- 88 parks against
 * 39 adoptions, every eviction costing a fresh TLS handshake later. Each idle
 * slot holds an mbedTLS context (~32K of record buffers) plus an nghttp2
 * session, which is the price of not repeating a ~1 Gcycle handshake. */
#define HTTPS_POOL_MAX     20
#define HTTPS_POOL_IDLE_CS 500u    /* 5 s: below every common server timeout */
/* h2 idles longer: CDN h2 timeouts are 60 s+, the sessions are precisely what
 * saves a handshake on the NEXT page of the same site, and a conn that died
 * while parked costs only a redial (https_retry_stale). */
#define HTTPS_POOL_IDLE_H2_CS 3000u

/* Stable indirection between an nghttp2 session and its current owner.
 *
 * nghttp2 fixes user_data at session creation, but a parked h2 connection
 * outlives the fetch that created it and is later driven by a different one.
 * The callbacks therefore receive this carrier and look up the CURRENT fetch;
 * while the connection sits in the pool, cur is NULL. */
/*
 * A live HTTP/2 connection, shared by every fetch to its origin.
 *
 * Serial reuse (one owner at a time) still cost one TLS handshake per
 * concurrent request: the core runs up to nsoption max_fetchers_per_host
 * fetches at once, so five parallel requests meant five connections and five
 * handshakes. Measured on habr, handshakes were 170 s of the page's total
 * waiting -- more than the server's own think time and the body transfer put
 * together. Multiplexing is the entire point of h2, so this holds the session
 * and the socket, and every fetch to the origin opens a stream on it.
 *
 * Lifetime is by reference count, not by owner: the connection outlives any
 * one fetch, is parked when the last stream closes, and is only torn down on
 * timeout or error.
 */
/* Concurrent streams one connection will carry. The core caps concurrent
 * fetches per host, but a finished stream stays attached until its fetch is
 * freed, so the table needs headroom above that. */
#define H2_MAX_STREAMS 32

struct h2_conn {
	nghttp2_session *sess;
	int sock;
	mbedtls_ssl_context *ssl;
	char *host;
	char *port;
	int force_h1;

	/* Stream id -> the fetch collecting that response. nghttp2 hands the
	 * callbacks a stream id and this object; the fetch is looked up here,
	 * which is what makes several in flight at once possible. */
	struct {
		int32_t sid;
		struct https_fetch *f;
	} smap[H2_MAX_STREAMS];
	int nstreams;

	int refs;                  /* fetches holding a stream right now */
	unsigned int parked_cs;    /* when refs last hit 0 */
	bool dead;                 /* GOAWAY or I/O error: take no new streams */
	bool unshared;             /* not in h2_conns[]: destroy at refs == 0 */

	/* Stall diagnostics only. When a stream sits at zero bytes until the
	 * watchdog kills it, these separate "the socket went quiet" from "we
	 * read plenty but none of it was ours" from "our WINDOW_UPDATEs never
	 * made it out because the write side kept refusing them". */
	unsigned long rx_bytes;    /* ciphertext-decoded bytes fed to nghttp2 */
	unsigned long tx_bytes;    /* bytes nghttp2 handed us and we wrote */
	unsigned int  wblock;      /* h2_send_cb returns of WOULDBLOCK */

	/* Liveness probe. A response that is still being GENERATED looks
	 * exactly like a wedged socket from out here -- no bytes, healthy
	 * windows, want_w=0 -- and the stall watchdog cannot tell them apart
	 * by waiting longer. A PING can: the peer's TLS+h2 stack answers it
	 * without the application, so a PONG says "the socket is fine, the
	 * server is thinking" and silence says the connection really is
	 * gone. Set by the poll (sent) and by h2_on_frame_recv (ok);
	 * ping_sent_cs is zero when no probe is outstanding. */
	unsigned int ping_sent_cs;
	unsigned int ping_ok_cs;

	struct h2_conn *next_dead; /* deferred-destroy list; see below */
};

/*
 * Connections whose teardown was deferred because a poll was in progress.
 *
 * A fetch's own free is already deferred this way, and for the same reason: a
 * FETCH_ERROR callback runs arbitrary core code (llcache, the conversion
 * cascade, JS) which RE-ENTERS the fetcher poll. Freeing a connection from
 * inside that re-entry pulls the socket and the TLS context out from under an
 * outer h2_pump() still using them -- and a freed mbedTLS context yields
 * garbage lengths, which is a ring-0 page fault the moment one reaches
 * ks_send(). Drained when the last poll unwinds.
 */
static struct h2_conn *h2_dead_list;

/* One slot per origin, with room to spare: a real page pulls from ten-odd
 * hosts (habr: the site, two CDNs, fonts, analytics...), and an origin with no
 * slot gets NO sharing at all -- every one of its subresources opens a fresh
 * connection and pays a fresh handshake. Sized at 8 this backfired badly: the
 * busiest CDN lost the race for slots and took 30 handshakes where its
 * neighbour, which did get one, took 13 for six times the traffic. */
#define H2_CONN_MAX 24
static struct h2_conn *h2_conns[H2_CONN_MAX];

static void h2_conn_destroy(struct h2_conn *hc);

static struct https_fetch *h2_conn_lookup(struct h2_conn *hc, int32_t sid)
{
	int i;

	for (i = 0; i < hc->nstreams; i++) {
		struct https_fetch *f = hc->smap[i].f;

		if (hc->smap[i].sid != sid)
			continue;
		/* A re-entrant poll can retire a fetch while its entry is still
		 * here; appending a response body to it would write into memory
		 * on its way out. */
		if (f == NULL || f->dead || f->finished)
			return NULL;
		return f;
	}
	return NULL;
}

static bool h2_conn_attach(struct h2_conn *hc, int32_t sid,
		struct https_fetch *f)
{
	int i;

	if (hc->nstreams >= H2_MAX_STREAMS)
		return false;
	/* One entry per fetch, ever: a second would outlive the fetch's detach
	 * and leave h2_conn_lookup() handing a dangling pointer to the DATA
	 * callback. */
	for (i = 0; i < hc->nstreams; i++) {
		if (hc->smap[i].f == f)
			return false;
	}
	hc->smap[hc->nstreams].sid = sid;
	hc->smap[hc->nstreams].f = f;
	hc->nstreams++;
	hc->refs++;
	return true;
}

static void h2_conn_detach(struct h2_conn *hc, struct https_fetch *f)
{
	int i;

	for (i = 0; i < hc->nstreams; i++) {
		if (hc->smap[i].f != f)
			continue;
		hc->smap[i] = hc->smap[hc->nstreams - 1];
		hc->nstreams--;
		if (hc->refs > 0)
			hc->refs--;
		if (hc->refs == 0)
			hc->parked_cs = ks_now_cs();
		return;
	}
}

struct https_conn {
	char *host;
	char *port;
	int   force_h1;            /* which ssl_config the session was made with */
	int   plain;               /* a bare TCP connection: ssl is NULL */
	int   sock;                /* -1 = free slot */
	mbedtls_ssl_context *ssl;
	unsigned int parked_cs;
};
static struct https_conn https_pool[HTTPS_POOL_MAX];
static int https_pool_ready;

static void https_conn_close(struct https_conn *c)
{
	if (c->ssl != NULL) {
		mbedtls_ssl_free(c->ssl);
		free(c->ssl);
		c->ssl = NULL;
	}
	if (c->sock > 0)
		ks_close(c->sock);
	c->sock = -1;
	free(c->host); c->host = NULL;
	free(c->port); c->port = NULL;
}

static void https_pool_init(void)
{
	int i;
	if (https_pool_ready)
		return;
	for (i = 0; i < HTTPS_POOL_MAX; i++)
		https_pool[i].sock = -1;
	https_pool_ready = 1;
}

/* Close any parked connection that has been idle long enough that the server
 * may already have dropped it. Cheap; called on every take/park. */
static void https_pool_expire(void)
{
	unsigned int now = ks_now_cs();
	int i;

	for (i = 0; i < HTTPS_POOL_MAX; i++) {
		if (https_pool[i].sock > 0 &&
		    (now - https_pool[i].parked_cs) > HTTPS_POOL_IDLE_CS)
			https_conn_close(&https_pool[i]);
	}
}

/*
 * TLS session cache, for connections the pool cannot save.
 *
 * The pool only helps within its 5-second idle window; outside it every
 * reconnect to the same host paid a FULL handshake again -- ECDHE key exchange
 * plus parsing the server's certificate chain, which the profiler shows as the
 * single largest CPU cost of a page load (fetch poll: 50%, and bio_recv is
 * non-blocking, so that is genuine crypto work, not waiting).
 *
 * Remembering the session (ticket or session-ID; mbedTLS 2.16 handles either
 * transparently) turns the next handshake to that host into an abbreviated
 * one: no key exchange, no certificate chain. One round trip and symmetric
 * crypto only.
 *
 * Keyed by host:port. Deliberately more entries than the pool has sockets:
 * a session is ~a few hundred bytes, and the win repeats for every revisit.
 */
#define TLS_SESS_MAX 16

struct tls_sess_ent {
	char *host;                    /* NULL = free slot */
	char *port;
	int force_h1;                  /* sessions are per-config */
	mbedtls_ssl_session sess;
	unsigned int stamp;            /* LRU */
};
static struct tls_sess_ent tls_sess_cache[TLS_SESS_MAX];
static unsigned int tls_sess_clock;

/* Remember the (just-completed) handshake's session for \a f's origin. */
static void tls_sess_save(struct https_fetch *f)
{
	struct tls_sess_ent *ent = NULL;
	int i;

	if (f->ssl == NULL || f->host == NULL || f->port == NULL)
		return;

	/* Reuse this origin's slot, else a free one, else evict the oldest. */
	{
		struct tls_sess_ent *free_ent = NULL, *old_ent = NULL;

		for (i = 0; i < TLS_SESS_MAX; i++) {
			struct tls_sess_ent *e = &tls_sess_cache[i];

			if (e->host == NULL) {
				if (free_ent == NULL)
					free_ent = e;
				continue;
			}
			if (strcmp(e->host, f->host) == 0 &&
			    strcmp(e->port, f->port) == 0 &&
			    e->force_h1 == f->pol.force_h1) {
				ent = e;
				break;
			}
			if (old_ent == NULL || e->stamp < old_ent->stamp)
				old_ent = e;
		}

		if (ent == NULL)
			ent = (free_ent != NULL) ? free_ent : old_ent;

		if (ent->host != NULL && ent != free_ent && i == TLS_SESS_MAX) {
			/* evicting somebody else's slot */
			free(ent->host); free(ent->port);
			ent->host = NULL; ent->port = NULL;
			mbedtls_ssl_session_free(&ent->sess);
		}
	}

	if (ent->host == NULL) {
		mbedtls_ssl_session_init(&ent->sess);
		ent->host = strdup(f->host);
		ent->port = strdup(f->port);
		if (ent->host == NULL || ent->port == NULL) {
			free(ent->host); free(ent->port);
			ent->host = NULL; ent->port = NULL;
			return;
		}
		ent->force_h1 = f->pol.force_h1;
	}

	/* get_session deep-copies over the previous contents */
	if (mbedtls_ssl_get_session(f->ssl, &ent->sess) != 0) {
		free(ent->host); free(ent->port);
		ent->host = NULL; ent->port = NULL;
		mbedtls_ssl_session_free(&ent->sess);
		return;
	}
	ent->stamp = ++tls_sess_clock;
}

/* Offer a cached session for \a f's origin to its (set-up, pre-handshake)
 * ssl context. Harmless if the server declines: mbedTLS falls back to a full
 * handshake by itself. */
static void tls_sess_offer(struct https_fetch *f)
{
	int i;

	for (i = 0; i < TLS_SESS_MAX; i++) {
		if (tls_sess_cache[i].host != NULL &&
		    strcmp(tls_sess_cache[i].host, f->host) == 0 &&
		    strcmp(tls_sess_cache[i].port, f->port) == 0 &&
		    tls_sess_cache[i].force_h1 == f->pol.force_h1) {
			mbedtls_ssl_session *s = &tls_sess_cache[i].sess;

			mbedtls_ssl_set_session(f->ssl, s);
			tls_sess_cache[i].stamp = ++tls_sess_clock;

			f->sess_offered = true;

			{ char b[96]; sprintf(b,
				"TLS offer session %.40s id=%u ticket=%u\n",
				f->host, (unsigned) s->id_len,
				(unsigned) s->ticket_len);
			  nsk_log(b); }
			return;
		}
	}
}

/*
 * Page-load wall clock, aggregated over every fetch.
 *
 * Summed across fetches these overlap (up to max_fetchers_per_host run at
 * once), so they are not a timeline -- they are "how much waiting of each kind
 * did this page cost in total", which is what says whether to attack round
 * trips or bytes.
 */
static unsigned int agg_n, agg_pooled;
static unsigned long agg_dns_connect_cs, agg_tls_cs, agg_wait_cs, agg_body_cs;

void nsk_fetch_timing_counters(unsigned int *n, unsigned int *pooled,
		unsigned long *connect, unsigned long *tls,
		unsigned long *wait, unsigned long *body)
{
	*n = agg_n; *pooled = agg_pooled;
	*connect = agg_dns_connect_cs; *tls = agg_tls_cs;
	*wait = agg_wait_cs; *body = agg_body_cs;
}

void nsk_fetch_timing_reset(void)
{
	agg_n = agg_pooled = 0;
	agg_dns_connect_cs = agg_tls_cs = agg_wait_cs = agg_body_cs = 0;
}

/*
 * Where the bytes went.
 *
 * The recv counters say how much came off the wire in total (61 MB on a news
 * front page, which is what raised the question); this says which URLs that
 * total is made of, and -- because entries are keyed by URL rather than by
 * fetch -- whether anything was pulled more than once. A resource fetched
 * twice is the cheapest 17% of TLS decryption anyone will ever save.
 *
 * Deliberately unbounded in neither memory nor time: 256 entries covers a
 * heavy page (this one used 184 fetches) and the linear scan over them costs
 * nothing next to a network fetch. Overflow is reported rather than silently
 * folded away, so the table is never mistaken for the whole story.
 */
/*
 * Keyed by the FULL url. A fixed-size key was tried first and was actively
 * misleading: image CDNs put the variant in the query ("...jpg?w=384"), so
 * truncating to 96 chars folded four distinct resources into one entry and
 * reported them as refetches. 227 real urls came back as 123.
 */
#define TRAF_MAX 256

struct traf_ent {
	char *url;			/* owned */
	unsigned long long bytes;
	unsigned int n;
};

static struct traf_ent traf[TRAF_MAX];
static unsigned int traf_used;
static unsigned int traf_dropped;
static unsigned long long traf_total;
/* <1K, <4K, <16K, <64K, <256K, <1M, >=1M */
static unsigned int traf_hist[7];

static void nsk_fetch_traffic_add(const char *url, unsigned long long bytes)
{
	unsigned int i;

	traf_total += bytes;

	traf_hist[bytes < 1024ull ? 0 :
		  bytes < 4096ull ? 1 :
		  bytes < 16384ull ? 2 :
		  bytes < 65536ull ? 3 :
		  bytes < 262144ull ? 4 :
		  bytes < 1048576ull ? 5 : 6]++;

	if (url == NULL)
		url = "(no url)";

	for (i = 0; i < traf_used; i++) {
		if (strcmp(traf[i].url, url) == 0) {
			traf[i].bytes += bytes;
			traf[i].n++;
			return;
		}
	}

	if (traf_used >= TRAF_MAX) {
		traf_dropped++;
		return;
	}

	traf[traf_used].url = strdup(url);
	if (traf[traf_used].url == NULL) {
		traf_dropped++;
		return;
	}
	traf[traf_used].bytes = bytes;
	traf[traf_used].n = 1;
	traf_used++;
}

void nsk_fetch_traffic_reset(void)
{
	unsigned int i;

	for (i = 0; i < traf_used; i++) {
		free(traf[i].url);
		traf[i].url = NULL;
	}
	traf_used = traf_dropped = 0;
	traf_total = 0;
	memset(traf_hist, 0, sizeof traf_hist);
}

/**
 * Log the traffic breakdown. Called by the profiler dump, which owns the
 * decision of when; this only knows how.
 */
void nsk_fetch_traffic_dump(void)
{
	static const char *const bin[7] = {
		"<1K", "1-4K", "4-16K", "16-64K", "64-256K", "256K-1M", ">=1M"
	};
	char b[256];
	unsigned int shown, i, j;

	if (traf_used == 0)
		return;

	snprintf(b, sizeof b,
		 "  traffic total=%luK over %u urls%s | "
		 "<1K=%u 1-4K=%u 4-16K=%u 16-64K=%u 64-256K=%u "
		 "256K-1M=%u >=1M=%u\n",
		 (unsigned long)(traf_total / 1024ull), traf_used,
		 traf_dropped ? " (table full, some dropped)" : "",
		 traf_hist[0], traf_hist[1], traf_hist[2], traf_hist[3],
		 traf_hist[4], traf_hist[5], traf_hist[6]);
	nsk_log(b);
	(void)bin;

	/* Selection sort over the top few: the table is small and this runs
	 * once, so an in-place partial sort beats hauling in a comparator. */
	shown = traf_used < 15 ? traf_used : 15;
	for (i = 0; i < shown; i++) {
		unsigned int best = i;

		for (j = i + 1; j < traf_used; j++) {
			if (traf[j].bytes > traf[best].bytes)
				best = j;
		}
		if (best != i) {
			struct traf_ent t = traf[i];
			traf[i] = traf[best];
			traf[best] = t;
		}

		snprintf(b, sizeof b, "    %7luK  x%-2u  %.180s\n",
			 (unsigned long)(traf[i].bytes / 1024ull),
			 traf[i].n, traf[i].url);
		nsk_log(b);
	}

	/*
	 * Same resource, different query: an image CDN variant ("?w=384").
	 * Fetching a picture at two sizes means one of them was thrown away,
	 * and on a page of photographs that is most of the traffic -- so the
	 * bytes spent on all but the first variant get their own line.
	 */
	{
		unsigned long long extra = 0;
		unsigned int extra_n = 0;

		for (i = 0; i < traf_used; i++) {
			const char *qi = strchr(traf[i].url, '?');
			size_t li = qi ? (size_t)(qi - traf[i].url)
				       : strlen(traf[i].url);

			for (j = 0; j < i; j++) {
				const char *qj = strchr(traf[j].url, '?');
				size_t lj = qj ? (size_t)(qj - traf[j].url)
					       : strlen(traf[j].url);

				if (li == lj &&
				    strncmp(traf[i].url, traf[j].url, li) == 0) {
					extra += traf[i].bytes;
					extra_n++;
					break;
				}
			}
		}

		if (extra_n != 0) {
			snprintf(b, sizeof b,
				 "    variants: %u urls are another size of a "
				 "resource already fetched, %luK\n",
				 extra_n, (unsigned long)(extra / 1024ull));
			nsk_log(b);
		}
	}

	/* Refetches are the actionable half of this table, and a URL pulled
	 * twice can sit well below the top 15 by size. Call them out wherever
	 * they are. */
	for (i = 0; i < traf_used; i++) {
		if (traf[i].n > 1 && i >= shown) {
			snprintf(b, sizeof b, "    REFETCH x%-2u %7luK  %.90s\n",
				 traf[i].n,
				 (unsigned long)(traf[i].bytes / 1024ull),
				 traf[i].url);
			nsk_log(b);
		}
	}
}

/* Fold one finished fetch into the aggregate. */
static void nsk_fetch_timing_add(struct https_fetch *f)
{
	unsigned int now = ks_now_cs();

	/* Bytes are worth counting even for a fetch that never got as far as
	 * a timestamp, so this comes before the early return. h2 keeps its
	 * header block separately; h1 already has it inside resp. */
	nsk_fetch_traffic_add(f->url_string,
			      (unsigned long long)f->resp_len +
			      (unsigned long long)f->stream_dropped +
			      (unsigned long long)f->h2_hdr_len);

	if (f->t_start_cs == 0)
		return;

	agg_n++;
	if (f->t_connect_cs == 0)
		agg_pooled++;
	else
		agg_dns_connect_cs += f->t_connect_cs - f->t_start_cs;

	if (f->t_ready_cs != 0 && f->t_connect_cs != 0)
		agg_tls_cs += f->t_ready_cs - f->t_connect_cs;

	if (f->t_firstbyte_cs != 0 && f->t_ready_cs != 0)
		agg_wait_cs += f->t_firstbyte_cs - f->t_ready_cs;

	if (f->t_firstbyte_cs != 0)
		agg_body_cs += now - f->t_firstbyte_cs;

	/*
	 * The aggregate above sums overlapping fetches, so it cannot answer
	 * the one question a slow load actually poses: are the 190 seconds
	 * spread thinly over every request (the wire is slow) or parked in a
	 * handful of them (something stalled)? That needs one line per fetch.
	 *
	 * The four spans are disjoint and in order, so they add up to total:
	 *   dns   t_start -> t_connect   name lookup + TCP (0 for a pooled conn)
	 *   tls   t_connect -> t_ready   handshake
	 *   wait  t_ready -> t_firstbyte request on the wire, server thinking
	 *   body  t_firstbyte -> now     the bytes arriving
	 * A fetch that never saw a byte reports body=0 and its wait is the
	 * whole tail -- that is the stalled shape, and it reads differently
	 * from a big body= on a fat response.
	 *
	 * The clock is fn 26.9, so every span is a multiple of 10ms; sub-tick
	 * fetches honestly read as 0.
	 */
	{
		unsigned int dns_cs = (f->t_connect_cs != 0) ?
			f->t_connect_cs - f->t_start_cs : 0;
		unsigned int tls_cs = (f->t_ready_cs != 0 && f->t_connect_cs != 0) ?
			f->t_ready_cs - f->t_connect_cs : 0;
		unsigned int wait_cs = (f->t_firstbyte_cs != 0 && f->t_ready_cs != 0) ?
			f->t_firstbyte_cs - f->t_ready_cs :
			((f->t_ready_cs != 0) ? now - f->t_ready_cs : 0);
		unsigned int body_cs = (f->t_firstbyte_cs != 0) ?
			now - f->t_firstbyte_cs : 0;
		unsigned long long bytes = (unsigned long long)f->resp_len +
			(unsigned long long)f->stream_dropped +
			(unsigned long long)f->h2_hdr_len;
		/* Upload diagnostic: bytes of the REQUEST body actually pushed
		 * to the wire vs the whole body. For h1 the send offset is
		 * f->req_sent (headers included, so it starts a few hundred
		 * over req_len's worth); for h2 the data provider's cursor is
		 * h2_postoff. Divided by the wait span above this says the true
		 * upload rate the browser achieved -- which is the only way to
		 * tell a slow uplink from the browser not draining the socket. */
		unsigned int tx_sent = f->is_h2 ?
			(unsigned int)f->h2_postoff : (unsigned int)f->req_sent;
		unsigned int tx_total = f->is_h2 ?
			(unsigned int)f->h2_postlen :
			(unsigned int)(f->req_len + (int)f->h2_postlen);
		char b[440];

		/* txp/txd: send rounds under the fetcher poll / under the
		 * drain, with the bytes the drain rounds pushed (the poll's
		 * share is tx minus that); full: rounds that ended on a full
		 * transmit ring. Rare rounds each moving ~32 KB say the
		 * browser was not pushing; many rounds moving a few KB say
		 * the kernel was not emptying the ring. */
		snprintf(b, sizeof b,
			 "NETFETCH ms=%u dns=%u tls=%u wait=%u body=%u "
			 "bytes=%llu tx=%u/%u txp=%u txd=%u/%lu full=%u "
			 "txstall=%u pooled=%d h2=%d fb=%d %.220s\n",
			 (now - f->t_start_cs) * 10u,
			 dns_cs * 10u, tls_cs * 10u, wait_cs * 10u,
			 body_cs * 10u, bytes, tx_sent, tx_total,
			 f->tx_poll_rounds, f->tx_drain_rounds,
			 f->tx_drain_bytes, f->tx_full,
			 /* ms since the ring last took a request byte; a
			  * value near ms= with tx short of total says the
			  * send froze right after the start */
			 (f->tx_progress_cs != 0 && tx_sent < tx_total) ?
				(now - f->tx_progress_cs) * 10u : 0,
			 (f->t_connect_cs == 0) ? 1 : 0,
			 f->is_h2 ? 1 : 0,
			 (f->t_firstbyte_cs != 0) ? 1 : 0,
			 (f->url_string != NULL) ? f->url_string : "(none)");
		nsk_log(b);
	}
}

/* Close this fetch's own connection (not pooled). */
static void https_conn_drop(struct https_fetch *f)
{
	if (f->ssl != NULL) {
		mbedtls_ssl_free(f->ssl);
		free(f->ssl);
		f->ssl = NULL;
	}
	if (f->sock > 0)
		ks_close(f->sock);
	f->sock = -1;
}

/* Adopt a parked connection for \a f. Returns true if one was found, in which
 * case f->sock/f->ssl are live and the TLS handshake is already done. */
static bool https_pool_take(struct https_fetch *f)
{
	int i;

	https_pool_init();
	https_pool_expire();

	for (i = 0; i < HTTPS_POOL_MAX; i++) {
		struct https_conn *c = &https_pool[i];

		if (c->sock <= 0 || c->host == NULL || c->port == NULL)
			continue;
		if (strcmp(c->host, f->host) != 0 ||
		    strcmp(c->port, f->port) != 0 ||
		    c->plain != (f->plain ? 1 : 0) ||
		    c->force_h1 != (f->pol.force_h1 ? 1 : 0))
			continue;

		f->sock = c->sock;
		f->ssl = c->ssl;
		f->reused = true;
		/* The BIO closure captured the previous fetch; re-point it.
		 * A plain connection has no ssl context to re-point. */
		if (f->ssl != NULL)
			mbedtls_ssl_set_bio(f->ssl, f, bio_send, bio_recv, NULL);

		c->sock = -1;
		c->ssl = NULL;
		free(c->host); c->host = NULL;
		free(c->port); c->port = NULL;

		{ char b[128]; snprintf(b, sizeof(b),
			"%s reuse pooled conn %.60s:%s\n",
			SCH(f), f->host, f->port); nsk_log(b); }
		return true;
	}
	return false;
}

/* Park \a f's connection for reuse. Returns true if the pool took ownership
 * (f->sock / f->ssl are cleared), false if the caller must close it. */
static bool https_pool_park(struct https_fetch *f)
{
	int i, victim = -1;
	unsigned int oldest = 0;

	if (f->sock <= 0 || (f->ssl == NULL && !f->plain))
		return false;
	if (f->no_reuse || f->host == NULL || f->port == NULL)
		return false;
	/* h2 keeps its connections in its own pool, shared rather than handed
	 * over (see struct h2_conn); this one is for h1 only. */
	if (f->is_h2)
		return false;
	/* Only a completed, properly delimited h1 response leaves the
	 * connection in a known-good state at a message boundary. */
	if (f->body_end == 0 || f->resp_len != f->body_end)
		return false;

	https_pool_init();
	https_pool_expire();

	for (i = 0; i < HTTPS_POOL_MAX; i++) {
		if (https_pool[i].sock <= 0) { victim = i; break; }
		if (victim < 0 ||
		    (ks_now_cs() - https_pool[i].parked_cs) > oldest) {
			oldest = ks_now_cs() - https_pool[i].parked_cs;
			victim = i;
		}
	}
	if (victim < 0)
		return false;

	if (https_pool[victim].sock > 0)
		https_conn_close(&https_pool[victim]);	/* evict the stalest */

	https_pool[victim].host = strdup(f->host);
	https_pool[victim].port = strdup(f->port);
	if (https_pool[victim].host == NULL || https_pool[victim].port == NULL) {
		free(https_pool[victim].host); https_pool[victim].host = NULL;
		free(https_pool[victim].port); https_pool[victim].port = NULL;
		return false;
	}
	https_pool[victim].force_h1 = f->pol.force_h1 ? 1 : 0;
	https_pool[victim].plain = f->plain ? 1 : 0;
	https_pool[victim].sock = f->sock;
	https_pool[victim].ssl = f->ssl;
	https_pool[victim].parked_cs = ks_now_cs();

	/* mbedTLS keeps a pointer to the fetch for its BIO callbacks; the fetch
	 * is about to be freed, so blank it until the connection is taken up
	 * again (https_pool_take re-points it at the new owner). */
	if (f->ssl != NULL)
		mbedtls_ssl_set_bio(f->ssl, NULL, bio_send, bio_recv, NULL);

	f->sock = -1;
	f->ssl = NULL;

	{ char b[128]; snprintf(b, sizeof(b), "%s park conn %.60s:%s\n",
		SCH(f), https_pool[victim].host, https_pool[victim].port);
	  nsk_log(b); }
	return true;
}

static void https_free(struct https_fetch *f)
{
	if (f == NULL || f->dead)
		return;
	f->dead = true;
	f->finished = true;
	nsk_fetch_timing_add(f);
	https_ring_remove(f);

	/* An h2 fetch owns nothing but its stream: drop it and leave the
	 * connection for the others (or parked for the next request to this
	 * origin). Only when it is the last one out, and the connection is no
	 * longer usable, does it get torn down. */
	if (f->h2c != NULL) {
		struct h2_conn *hc = f->h2c;

		/* Only cancel a stream that has NOT finished. RSTing one the
		 * server already closed queues a frame about a stream nghttp2
		 * has forgotten, on a session other fetches are still using. */
		if (f->h2_streamid != 0 && !f->h2_done && !hc->dead)
			nghttp2_submit_rst_stream(hc->sess, NGHTTP2_FLAG_NONE,
						  f->h2_streamid,
						  NGHTTP2_CANCEL);
		h2_conn_detach(hc, f);
		f->h2c = NULL;

		{ char b[128]; snprintf(b, sizeof(b),
			"HTTPS h2 stream done %.50s streams=%d refs=%d%s\n",
			hc->host ? hc->host : "?", hc->nstreams, hc->refs,
			hc->dead ? " dead" : "");
		  nsk_log(b); }

		/* Keep a healthy connection parked for the next request to this
		 * origin; only a broken one is torn down, and only once nobody
		 * is left on it. Logged above, because this frees it. */
		if (hc->refs == 0 && (hc->dead || hc->unshared))
			h2_conn_destroy(hc);
	} else if (!https_pool_park(f)) {
		/* h1: park at a message boundary, else close. */
		https_conn_drop(f);
	}
	nsk_adns_cancel(&f->adns);	/* aborted mid-resolve */
	free(f->url_string); f->url_string = NULL;
	free(f->host); f->host = NULL;
	free(f->port); f->port = NULL;
	free(f->request); f->request = NULL;
	free(f->resp); f->resp = NULL;
	free(f->h2_method); f->h2_method = NULL;
	free(f->h2_path); f->h2_path = NULL;
	free(f->h2_accept); f->h2_accept = NULL;
	free(f->h2_lang); f->h2_lang = NULL;
	free(f->h2_cookie); f->h2_cookie = NULL;
	free(f->h2_post); f->h2_post = NULL;
	free(f->req_ctype); f->req_ctype = NULL;
	free(f->h2_hdr); f->h2_hdr = NULL;
	if (f->h2_xhdrs) {
		int k;
		for (k = 0; f->h2_xhdrs[k] != NULL; k++) free(f->h2_xhdrs[k]);
		free(f->h2_xhdrs); f->h2_xhdrs = NULL;
	}

	if (https_in_poll > 0) {
		f->next_dead = https_dead_list;
		https_dead_list = f;
		return;
	}
	free(f);
}

/* Finish this fetch: remove from core queues + free (deferred if in poll). */
static void https_teardown(struct https_fetch *f)
{
	if (f->torn_down)
		return;         /* re-entered from a FETCH_ERROR callback */
	f->torn_down = true;
	f->finished = true;
	fetch_remove_from_queues(f->fetch_handle);
	fetch_free(f->fetch_handle);
}

static void https_error(struct https_fetch *f, const char *msg)
{
	fetch_msg m;

	/* Under the drain there is a layout or a script on the stack and
	 * FETCH_ERROR runs llcache -> conversion -> JS. Record it; the
	 * next poll reports it with the core in a state that can take
	 * it. Every caller passes a string literal, so the pointer keeps.
	 */
	if (nsk_drain_dial) {
		if (f->deferred_err == NULL)
			f->deferred_err = msg;
		return;
	}
	{ char b[160]; snprintf(b, sizeof(b), "%s ERR %s host=%s\n",
		SCH(f), msg, f->host ? f->host : "?"); nsk_log(b); }

	/* Park the origin if this fetch died without a single byte ever
	 * coming back. That is the whole class of unreachable host --
	 * refused, timed out, black-holed -- not just the DNS failure the
	 * cache originally covered: board.kolibrios.org's viewtopic embeds
	 * foto.mail.ru, which resolves fine and then never answers a SYN, and
	 * every reference to it paid that separately (twice over, since the
	 * failed http fetch is retried as https).
	 *
	 * Deliberately narrow. A response that arrived and was then rejected
	 * (a 404, a stub 403) has t_firstbyte_cs set and is not cached -- the
	 * host is plainly alive. A pooled connection that turned out to be
	 * dead is not cached either: https_retry_stale() redials, and the
	 * failure says nothing about the host. What can still be caught
	 * wrongly is a live host that is merely too slow to answer within the
	 * setup budget; the 30s TTL bounds that to the page being loaded, and
	 * POSTs skip the cache entirely (see the check before the resolve).
	 *
	 * A fetch the cache itself refused is NOT such evidence, and noting it
	 * makes the cache self-sustaining: every refusal pushes at_cs forward,
	 * so a page that keeps retrying inside the window keeps the host
	 * parked for as long as it keeps asking, and the TTL never runs out.
	 * tomshardware.com's Firework carousel re-requests its posters every
	 * few seconds; one TLS handshake timeout on cdn3.fireworktv.com (the
	 * guest was 30s deep in JS at the time) blacklisted the host for 90s
	 * of a 30s TTL, 19 refusals without a single SYN, and two of the three
	 * video tiles stayed on their blurhash placeholders that whole time. */
	if (f->t_firstbyte_cs == 0 && !f->reused && !f->retried_stale &&
	    !f->refused_by_deadhost &&
	    f->host != NULL && f->port != NULL)
		nsk_deadhost_note(f->host, f->port, false);

	/* Retire the fetch BEFORE the callback, not after it.
	 *
	 * FETCH_ERROR runs arbitrary core code -- llcache, the document
	 * conversion cascade, JS -- and that code re-enters the fetcher poll.
	 * While f was still marked live the poller could step it again and
	 * error it a second time from inside its own error handler; on
	 * google.com a stalled favicon went into fetch_send_callback() and
	 * never came back out to the https_teardown() below, so it stayed
	 * registered forever. Being finished is now true before anyone else
	 * gets to look. */
	f->finished = true;

	m.type = FETCH_ERROR;
	m.data.error = msg;
	fetch_send_callback(&m, f->fetch_handle);
	nsk_log(f->plain ? "HTTP ERR-CB-DONE\n" : "HTTPS ERR-CB-DONE\n");
	https_teardown(f);
}

/* HTTP Basic credentials for this URL, as a ready "Authorization: Basic ..."
 * header line, or NULL when urldb holds none.
 *
 * curl does this for the other frontends (CURLOPT_USERPWD); nothing did it
 * here, so the core's login page (about:query/auth) took a password, stored
 * it in urldb and then re-fetched without it -- the same 401 forever. NULL
 * realm on the lookup: urldb walks the path tree, which is where
 * browser_window__handle_login() put the credentials.
 */
static char *nsk_auth_header(struct nsurl *url)
{
	const char *auth;
	char *userpass = NULL;
	lwc_string *user;
	uint8_t *b64 = NULL;
	size_t b64len = 0;
	char *hdr;

	/* Credentials written into the URL (https://user:pass@host/) come
	 * first: they are this request's, while urldb's are the site's.
	 * libcurl does this for the other frontends inside the handle, so
	 * nobody in the core ever had to. */
	user = nsurl_get_component(url, NSURL_USERNAME);
	if (user != NULL) {
		lwc_string *pass = nsurl_get_component(url, NSURL_PASSWORD);
		char *u = NULL, *p = NULL;
		size_t ul = 0, pl = 0;

		/* nsurl keeps the components in their URL form, i.e. still
		 * percent-encoded ("p%40ss" for a password of "p@ss"); the
		 * credential is the decoded text, which is what libcurl sends
		 * for the other frontends. */
		if (url_unescape(lwc_string_data(user),
				 lwc_string_length(user), &ul, &u) != NSERROR_OK)
			u = NULL;
		if (pass != NULL &&
		    url_unescape(lwc_string_data(pass),
				 lwc_string_length(pass), &pl, &p) != NSERROR_OK)
			p = NULL;

		if (u != NULL)
			userpass = malloc(ul + 1 + pl + 1);
		if (userpass != NULL) {
			memcpy(userpass, u, ul);
			userpass[ul] = ':';
			if (p != NULL && pl > 0)
				memcpy(userpass + ul + 1, p, pl);
			userpass[ul + 1 + pl] = '\0';
		}
		free(u);
		free(p);
		if (pass != NULL)
			lwc_string_unref(pass);
		lwc_string_unref(user);
	}

	auth = (userpass != NULL) ? userpass : urldb_get_auth_details(url, NULL);
	if (auth == NULL || *auth == '\0') {
		free(userpass);
		return NULL;
	}

	if (nsu_base64_encode_alloc((const uint8_t *)auth, strlen(auth),
				    &b64, &b64len) != NSUERROR_OK ||
	    b64 == NULL) {
		free(userpass);
		return NULL;
	}
	free(userpass);

	hdr = malloc(21 + b64len + 1);		/* "Authorization: Basic " */
	if (hdr != NULL) {
		memcpy(hdr, "Authorization: Basic ", 21);
		memcpy(hdr + 21, b64, b64len);
		hdr[21 + b64len] = '\0';
	}

	free(b64);
	return hdr;
}

/* ---- mbedTLS BIO over the raw socket ------------------------------------ */

/* ctx is NULL while a connection sits parked in the keep-alive pool and has no
 * owning fetch. Nothing should drive TLS in that state, but fail closed rather
 * than dereference NULL if anything ever does. */
static int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
	struct https_fetch *f = ctx;

	if (f == NULL)
		return MBEDTLS_ERR_NET_SEND_FAILED;
	return nsk_tlsbio_send(f->sock, buf, len);
}

/*
 * Recv syscall accounting, read by the F12 profiler.
 *
 * One mbedtls_ssl_read can issue several recvs (record header, then body),
 * so the zone's call count does not say how many times we entered the kernel
 * -- and on this platform the kernel round trip is the suspected cost, not
 * the decryption. These count the syscalls themselves and how many of them
 * came back empty.
 */
unsigned int nsk_tls_recv_calls;
unsigned int nsk_tls_recv_empty;	/* returned EWOULDBLOCK */
unsigned long long nsk_tls_recv_bytes;	/* delivered by the productive ones */

/* Kept under its old name for the plain-socket reads below; the TLS reads
 * count inside nsk_tlsbio_recv(). */
#define tls_recv_acct(n) nsk_tls_recv_note(n)

void nsk_tls_recv_counters(unsigned int *calls, unsigned int *empty,
		unsigned long long *bytes)
{
	*calls = nsk_tls_recv_calls;
	*empty = nsk_tls_recv_empty;
	*bytes = nsk_tls_recv_bytes;
}

void nsk_tls_recv_reset(void)
{
	nsk_tls_recv_calls = nsk_tls_recv_empty = 0;
	nsk_tls_recv_bytes = 0;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len)
{
	struct https_fetch *f = ctx;

	if (f == NULL)
		return MBEDTLS_ERR_NET_RECV_FAILED;
	return nsk_tlsbio_recv(f->sock, buf, len);
}

/* Same two, bound to a shared h2 connection instead of a single fetch: the
 * socket belongs to the connection once several streams are running on it. */
static int bio_send_conn(void *ctx, const unsigned char *buf, size_t len)
{
	struct h2_conn *hc = ctx;

	if (hc == NULL || hc->sock <= 0)
		return MBEDTLS_ERR_NET_SEND_FAILED;
	return nsk_tlsbio_send(hc->sock, buf, len);
}

static int bio_recv_conn(void *ctx, unsigned char *buf, size_t len)
{
	struct h2_conn *hc = ctx;

	if (hc == NULL || hc->sock <= 0)
		return MBEDTLS_ERR_NET_RECV_FAILED;
	return nsk_tlsbio_recv(hc->sock, buf, len);
}

/* ---- response parsing --------------------------------------------------- */

/* De-chunk a Transfer-Encoding: chunked body in place. Returns new length.
 *
 * The arithmetic is 32-bit and the size line comes from the server: a size
 * that would wrap the accumulator, or one that makes `in + sz` wrap below
 * `len`, is refused rather than clamped -- the clamp `in + sz > len` was the
 * hole, a size of FFFFFFF0 with `in` past 16 slipped under it and the
 * memmove ran ~4 GiB off the end of the buffer. What has been de-chunked
 * so far is returned; the rest of the body is unframeable. */
static size_t dechunk(unsigned char *body, size_t len)
{
	size_t in = 0, out = 0;
	while (in < len) {
		/* parse hex chunk size up to CRLF */
		size_t sz = 0; int any = 0;
		while (in < len && isxdigit(body[in])) {
			int c = body[in++];
			int v = (c <= '9') ? c - '0'
				: (c | 0x20) - 'a' + 10;
			if (sz > ((size_t) 0x7FFFFFFF >> 4))
				return out;    /* size would wrap: bad framing */
			sz = sz * 16 + v; any = 1;
		}
		/* skip to end of line (ignore chunk extensions) */
		while (in < len && body[in] != '\n') in++;
		if (in < len) in++;            /* eat '\n' */
		if (!any || sz == 0) break;    /* last chunk */
		if (sz > len - in) sz = len - in;	/* in <= len: no wrap */
		memmove(body + out, body + in, sz);
		out += sz; in += sz;
		/* trailing CRLF after chunk data */
		while (in < len && (body[in] == '\r' || body[in] == '\n')) in++;
	}
	return out;
}

/* ---- response framing (for keep-alive) ---------------------------------- */

/*
 * Decide where this response ends, so the connection can be reused instead of
 * waiting for the server to close it.
 *
 * Caches the verdict in f->body_end / f->no_reuse; the scan itself lives in
 * nsk_framing.c (pure, host-testable). Returns true once the response is
 * complete. A body with neither Content-Length nor chunked framing is
 * delimited only by the close -- HTTP/1.1 requires the server to close in that
 * case -- so it is reported incomplete and the existing EOF path handles it.
 */
static bool https_response_complete(struct https_fetch *f)
{
	struct nsk_framing fr;

	if (f->body_end != 0)
		return f->resp_len >= f->body_end;

	/* A streamed live response (h1 audio with no length) ends only at
	 * the close; its resp holds just the undelivered tail, with no
	 * header block in front, so there is nothing to frame -- and
	 * scanning it on every poll was the old cost of keeping it whole. */
	if (f->stream_state == 1)
		return false;

	nsk_framing_scan(f->resp, f->resp_len, &fr);

	if (fr.no_reuse)
		f->no_reuse = true;
	if (fr.body_end != 0)
		f->body_end = fr.body_end;

	return fr.complete;
}

/* Byte threshold for streamed delivery. Below it the buffered path is
 * fine and better tested; above it progress events are the point. */
#define NSK_STREAM_MIN_BODY (256u * 1024u)

/* The header delivery https_emit would have done, for a response that is
 * going to be streamed: the code, Date calibration ahead of any cookie, then
 * each header line. `buf[0, hdr_end)` is the status line and the CRLF-ended
 * header lines -- resp for h1, the synthesised h2_hdr block for h2. */
static void https_stream_send_headers(struct https_fetch *f,
		const unsigned char *buf, size_t hdr_end)
{
	fetch_msg msg;
	size_t i, ls, le;
	int pass;

	fetch_set_http_code(f->fetch_handle, 200);
	for (pass = 0; pass < 2; pass++) {
		for (ls = 0, i = 0; i < hdr_end; i++) {
			char *line;

			if (buf[i] != '\n')
				continue;
			le = i - ls;
			if (le > 0 && buf[ls + le - 1] == '\r')
				le--;
			if (ls == 0 || le == 0) {
				/* the status line, or a blank */
				ls = i + 1;
				continue;
			}
			line = malloc(le + 1);
			if (line == NULL) {
				ls = i + 1;
				continue;
			}
			memcpy(line, buf + ls, le);
			line[le] = '\0';
			if (pass == 0) {
				if (!strncasecmp(line, "date:", 5)) {
					char *v = line + 5;

					while (*v == ' ' || *v == '\t')
						v++;
					nsk_clock_note_server_date(v);
				}
			} else {
				if (!strncasecmp(line, "set-cookie:", 11)) {
					char *v = line + 11;

					while (*v == ' ' || *v == '\t')
						v++;
					fetch_set_cookie(f->fetch_handle, v);
				}
				msg.type = FETCH_HEADER;
				msg.data.header_or_data.buf =
					(const uint8_t *)line;
				msg.data.header_or_data.len = strlen(line);
				fetch_send_callback(&msg, f->fetch_handle);
			}
			free(line);
			ls = i + 1;
		}
	}
}

/*
 * Deliver a large plain response as it arrives instead of in one piece at
 * the end.
 *
 * The buffered design hands the whole body over in a single FETCH_DATA once
 * the response completes, so an XMLHttpRequest fires exactly one progress
 * event, at completion. A page that MEASURES via those events sees zero the
 * whole transfer: speedtest.net samples e.loaded deltas every 50ms while
 * its 25 MB /download XHRs run, saw no delta for the whole 15 s stage, and
 * failed the test with the gauge parked at 0.00.
 *
 * Only the simple shape streams -- HTTP/1.x, status 200, an explicit
 * Content-Length of at least NSK_STREAM_MIN_BODY, no Content-Encoding, no
 * Transfer-Encoding. That keeps gzip inflation, chunk deframing, the
 * non-2xx bot-wall retries and every other special case in https_emit(),
 * which then only has to deliver whatever tail the stream had not sent yet.
 * Everything else -- small API replies, encoded text, h2 -- keeps the
 * buffered path unchanged.
 *
 * Called from the HS_RECV read loop after each append; never finishes the
 * fetch (completion still flows through https_response_complete -> HS_EMIT).
 */
static void https_stream_step(struct https_fetch *f)
{
	fetch_msg msg;
	unsigned char *buf = f->resp;
	size_t i, ls, le;

	if (f->stream_state < 0 || f->is_h2 || f->abort)
		return;

	if (f->stream_state == 0) {
		size_t total = f->resp_len;
		size_t hdr_end = 0, clen = 0;
		int have_clen = 0;
		int live_audio = 0;
		int pass;

		for (i = 0; i + 1 < total; i++) {
			if (buf[i] == '\n' && buf[i + 1] == '\n') {
				hdr_end = i + 2;
				break;
			}
			if (i + 3 < total && buf[i] == '\r' &&
			    buf[i + 1] == '\n' && buf[i + 2] == '\r' &&
			    buf[i + 3] == '\n') {
				hdr_end = i + 4;
				break;
			}
		}
		if (hdr_end == 0) {
			/* Headers this large are their own problem; let the
			 * buffered path be the one to report it. */
			if (total > 32768)
				f->stream_state = -1;
			return;
		}

		/* "HTTP/x.y 200" and nothing else. A 1xx prefix or any other
		 * status keeps the buffered path with its redirect, auth and
		 * bot-wall handling. */
		{
			char *sp = memchr(buf, ' ', hdr_end);

			if (sp == NULL || atoi(sp + 1) != 200) {
				f->stream_state = -1;
				return;
			}
		}

		/* One pass over the header lines for eligibility... */
		for (ls = 0, i = 0; i < hdr_end; i++) {
			const char *line = (const char *)buf + ls;

			if (buf[i] != '\n')
				continue;
			le = i - ls;
			if (le > 0 && line[le - 1] == '\r')
				le--;
			if (ls != 0 && le > 0) {
				if (le > 15 && !strncasecmp(line,
						"content-length:", 15)) {
					clen = strtoul(line + 15, NULL, 10);
					have_clen = 1;
				} else if (le > 13 && !strncasecmp(line,
						"content-type:", 13)) {
					const char *v = line + 13;
					size_t vl = le - 13;

					while (vl > 0 && (*v == ' ' ||
							  *v == '\t')) {
						v++;
						vl--;
					}
					live_audio = (vl >= 6 &&
						!strncasecmp(v, "audio/", 6));
				} else if ((le > 17 && !strncasecmp(line,
						"content-encoding:", 17)) ||
					   (le > 18 && !strncasecmp(line,
						"transfer-encoding:", 18))) {
					f->stream_state = -1;
					return;
				}
			}
			ls = i + 1;
		}
		/* A Content-Length this 32-bit target cannot add to an
		 * offset (4294967295, or "-1", which strtoul accepts) would
		 * wrap body_end to hdr_end - 1: complete at once, an empty
		 * 200 and no error. Such a response takes the buffered path,
		 * where nsk_framing refuses the length and reads to the
		 * close. */
		/*
		 * A live radio stream (Icecast/AIS: "HTTP/1.0 200", audio/aacp,
		 * Connection: close, no Content-Length) never ends, so the
		 * buffered path would hold it until a close that does not
		 * come: willy.radio dialled, handshook, and the <audio> got
		 * nothing (2026-09-11). Sound without a length streams until
		 * the close -- body_end 0 -- and video.c opens the demuxer on
		 * the first 64 KB the way it does for any audio/ * fetch.
		 */
		if (!have_clen && live_audio) {
			clen = 0;
		} else if (!have_clen || clen < NSK_STREAM_MIN_BODY ||
		    clen > (size_t) 0x7FFFFFFF - hdr_end) {
			f->stream_state = -1;
			return;
		}

		/* ...then the delivery https_emit would have done: the code,
		 * Date calibration ahead of any cookie, each header line. */
		https_stream_send_headers(f, buf, hdr_end);
		(void) pass;

		f->body_end = have_clen ? hdr_end + clen : 0;
		f->stream_sent = hdr_end;
		f->stream_last_cs = ks_now_cs();
		f->stream_state = 1;
		{ char b[160]; snprintf(b, sizeof(b),
			"%s stream clen=%lu%s host=%s\n", SCH(f),
			(unsigned long)clen, have_clen ? "" : " (live audio)",
			f->host ? f->host : "?");
		  nsk_log(b); }
	}

	if (f->stream_state == 1 && f->resp_len > f->stream_sent) {
		size_t limit = f->resp_len;
		bool complete;
		unsigned int now = ks_now_cs();

		if (f->body_end != 0 && limit > f->body_end)
			limit = f->body_end;
		complete = (f->body_end != 0 && f->resp_len >= f->body_end);

		if (limit <= f->stream_sent)
			return;

		/* Throttled: every chunk is a readystatechange plus a
		 * progress dispatch into JS, which is real work here -- and
		 * work that competes with the very page code measuring the
		 * transfer. At 100ms per fetch, four parallel speedtest
		 * downloads kept the thread busy enough that the engine's
		 * side-channel latency PING went unanswered past its timeout
		 * and it tore the connection down mid-stage. 250ms is still
		 * five samples per stage-second. The first chunk also waits
		 * for enough bytes that content sniffing sees what the
		 * buffered path would have shown it. */
		if (!complete) {
			if (limit - f->stream_sent < 1024)
				return;
			if (now - f->stream_last_cs < 25 &&
			    limit - f->stream_sent < 1048576)
				return;
		}

		msg.type = FETCH_DATA;
		msg.data.header_or_data.buf = f->resp + f->stream_sent;
		msg.data.header_or_data.len = limit - f->stream_sent;
		f->stream_sent = limit;
		f->stream_last_cs = now;
		fetch_send_callback(&msg, f->fetch_handle);
		if (f->abort)
			return;

		/* Live audio (no length, body_end 0) never ends on its own:
		 * an Icecast stream kept whole in resp grew by ~57 MB an hour
		 * until the guest ran out. Nothing reads the delivered part
		 * again -- the response ends at the close, and
		 * https_response_complete() does not rescan a live one -- so
		 * drop it, as h2_stream_step() does. */
		if (f->body_end == 0 && f->stream_sent > 0) {
			size_t rest = f->resp_len - f->stream_sent;

			if (rest > 0)
				memmove(f->resp, f->resp + f->stream_sent,
					rest);
			f->stream_dropped += f->stream_sent;
			f->resp_len = rest;
			f->resp[rest] = '\0';
			f->stream_sent = 0;
		}
	}
}

/*
 * The h2 counterpart of https_stream_step(), with one thing the h1 path
 * cannot have: delivered body bytes are DROPPED from resp.
 *
 * h2 keeps its header block in h2_hdr and only the body in resp, so once a
 * chunk has gone to the core nothing else needs it. The buffered design
 * held the whole body until the stream closed -- resp grows by doubling, so
 * a 25 MB mp4 sat in a 64 MB buffer, was then copied whole into a combined
 * header+body buffer, and copied once more into the llcache. nytimes.com
 * autoplays five 1080p promos of that size at once; the guest ran out of
 * memory mid-page and died in memcpy inside h2_pump with 4 KB free
 * (2026-09-07). Streamed, resp holds at most what arrived between two polls.
 *
 * Same eligibility as h1: status 200, an explicit Content-Length of at least
 * NSK_STREAM_MIN_BODY, no Content-Encoding. Everything else keeps the
 * buffered path. The completion side (HS_H2, h2_done) then combines the
 * header block with the TAIL only and lets https_emit_inner send that tail
 * and FINISHED, exactly as it does for a streamed h1 response.
 *
 * Runs from the fetch's own HS_H2 poll only -- never from the h2 receive
 * callbacks, which the network drain runs from inside script (see
 * https_drain) and which must therefore stay buffer-only.
 */
static void h2_stream_step(struct https_fetch *f)
{
	fetch_msg msg;

	if (f->stream_state < 0 || !f->is_h2 || f->abort)
		return;

	if (f->stream_state == 0) {
		const char *h, *end, *p;
		size_t clen = 0;
		int have_clen = 0;

		/* Headers are complete once body bytes have followed them. */
		if (f->resp_len == 0 || f->h2_hdr == NULL ||
		    f->h2_hdr_len == 0)
			return;
		if (f->h2_status != 200) {
			f->stream_state = -1;
			return;
		}
		h = (const char *)f->h2_hdr;
		end = h + f->h2_hdr_len;
		for (p = h; p < end; p++) {
			if (p != h && p[-1] != '\n')
				continue;
			if (end - p > 15 &&
			    !strncasecmp(p, "content-length:", 15)) {
				clen = strtoul(p + 15, NULL, 10);
				have_clen = 1;
			} else if ((end - p > 17 &&
				    !strncasecmp(p, "content-encoding:", 17)) ||
				   (end - p > 18 &&
				    !strncasecmp(p, "transfer-encoding:", 18))) {
				f->stream_state = -1;
				return;
			}
		}
		if (!have_clen || clen < NSK_STREAM_MIN_BODY ||
		    clen > (size_t) 0x7FFFFFFF) {
			f->stream_state = -1;
			return;
		}

		https_stream_send_headers(f, f->h2_hdr, f->h2_hdr_len);
		if (f->abort)
			return;

		f->stream_clen = clen;
		f->stream_sent = 0;
		f->stream_dropped = 0;
		f->stream_last_cs = ks_now_cs();
		f->stream_state = 1;
		{ char b[160]; snprintf(b, sizeof(b),
			"%s h2 stream clen=%lu host=%s\n", SCH(f),
			(unsigned long)clen, f->host ? f->host : "?");
		  nsk_log(b); }
	}

	if (f->stream_state == 1 && f->resp_len > f->stream_sent) {
		size_t limit = f->resp_len;
		size_t have = f->resp_len + f->stream_dropped;
		bool complete = (have >= f->stream_clen);
		unsigned int now = ks_now_cs();

		/* Never hand over more than announced. */
		if (have > f->stream_clen)
			limit -= have - f->stream_clen;
		if (limit <= f->stream_sent)
			return;

		/* Same throttle as the h1 path: chunks are JS progress
		 * events, and the first one waits for enough bytes to sniff. */
		if (!complete) {
			if (limit - f->stream_sent < 1024)
				return;
			if (now - f->stream_last_cs < 25 &&
			    limit - f->stream_sent < 1048576)
				return;
		}

		msg.type = FETCH_DATA;
		msg.data.header_or_data.buf = f->resp + f->stream_sent;
		msg.data.header_or_data.len = limit - f->stream_sent;
		f->stream_sent = limit;
		f->stream_last_cs = now;
		fetch_send_callback(&msg, f->fetch_handle);
		if (f->abort)
			return;

		/* Drop what has been delivered; anything past `limit`
		 * (bytes beyond the announced length) shifts down. */
		if (f->stream_sent > 0) {
			size_t rest = f->resp_len - f->stream_sent;

			if (rest > 0)
				memmove(f->resp, f->resp + f->stream_sent,
					rest);
			f->stream_dropped += f->stream_sent;
			f->resp_len = rest;
			f->resp[rest] = '\0';
			f->stream_sent = 0;
		}
	}
}

static void https_emit_inner(struct https_fetch *f)
{
	fetch_msg msg;
	unsigned char *buf = f->resp;
	size_t total = f->resp_len;
	size_t i, hdr_end = 0;
	unsigned int code = 0;
	int chunked = 0;
	enum nsk_content_encoding cenc = NSK_CE_NONE;
	char *location = NULL;
	char *realm = NULL;	/* from a Basic WWW-Authenticate, else NULL */
	int cf_challenge = 0;	/* cf-mitigated: challenge seen in the headers */

	/* A streamed live response has delivered (and dropped) everything
	 * it had by the close; its empty resp is a finished stream. */
	if ((buf == NULL || total == 0) && f->stream_state != 1) {
		https_error(f, "Empty HTTPS response");
		return;
	}

	/* Aborted since the last poll looked (a streamed FETCH_DATA ran an
	 * onprogress handler that called xhr.abort(), say): llcache has
	 * already cleared the object's fetch pointer and considers it
	 * complete, so every message from here would land on an object that
	 * is done with us -- FETCH_DATA into llcache_fetch_process_data reads
	 * fetch_http_code(NULL). Same check after each callback below. */
	if (f->abort) {
		https_teardown(f);
		return;
	}

	/* Emit exactly once. FETCH_DATA below runs the page's XHR handler
	 * synchronously, and that handler can start fetches of its own,
	 * whose setup pumps the fetchers -- re-entering the poll while this
	 * fetch still reads HS_EMIT delivered the SAME response a second
	 * time (docs.google.com's browserchannel got its 35701-byte frame
	 * twice, and the duplicate ")]}'" prefix at the parser's offset
	 * killed the calc feed). Park the state before the first callback;
	 * every path out of here tears the fetch down anyway. */
	f->state = HS_DEAD;

	/* Streamed delivery already sent the headers and most of the body;
	 * all that is left is the tail and the FINISHED. */
	if (f->stream_state == 1) {
		if (f->body_end != 0 && f->body_end < total)
			total = f->body_end;
		if (total > f->stream_sent) {
			msg.type = FETCH_DATA;
			msg.data.header_or_data.buf = buf + f->stream_sent;
			msg.data.header_or_data.len = total - f->stream_sent;
			f->stream_sent = total;
			fetch_send_callback(&msg, f->fetch_handle);
			if (f->abort) {
				https_teardown(f);
				return;
			}
		}
		msg.type = FETCH_FINISHED;
		fetch_send_callback(&msg, f->fetch_handle);
		https_teardown(f);
		return;
	}

	/* Keep-alive: anything past the framed end of this response belongs to
	 * the connection, not to this message. Nothing should send it (we do
	 * not pipeline), but never hand it to the core if it turns up. */
	if (f->body_end != 0 && f->body_end < total)
		total = f->body_end;

	/* find header/body split (\r\n\r\n, tolerate \n\n), skipping any 1xx
	 * informational block in front of the real response -- 103 Early Hints
	 * is common now and carries neither Content-Type nor Content-Encoding,
	 * so treating it as the reply turns the page into a download. */
	for (;;) {
		hdr_end = 0;
		for (i = 0; i + 1 < total; i++) {
			if (buf[i] == '\n' && buf[i + 1] == '\n') { hdr_end = i + 2; break; }
			if (i + 3 < total && buf[i] == '\r' && buf[i+1] == '\n'
			    && buf[i+2] == '\r' && buf[i+3] == '\n') { hdr_end = i + 4; break; }
		}
		if (hdr_end == 0) { https_error(f, "Malformed HTTPS response"); return; }

		/* status line -> code */
		code = 0;
		{
			char *sp = memchr(buf, ' ', hdr_end);
			if (sp) code = (unsigned int)atoi(sp + 1);
		}
		if (code < 100 || code >= 200)
			break;
		{ char b[96]; snprintf(b, sizeof b,
			"%s informational %u host=%s\n", SCH(f), code,
			f->host ? f->host : "?"); nsk_log(b); }
		buf += hdr_end;
		total -= hdr_end;
	}
	{ char b[160]; snprintf(b, sizeof(b),
		"%s emit code=%u hdr=%u body=%u host=%s\n",
		SCH(f), code, (unsigned)hdr_end, (unsigned)(total - hdr_end),
		f->host ? f->host : "?"); nsk_log(b); }

	fetch_set_http_code(f->fetch_handle, code);

	/* Pre-scan two headers BEFORE the per-line delivery below: Date must
	 * calibrate the clock ahead of any Set-Cookie in the same block (the
	 * cookie's Expires is judged against time(NULL) as it is stored --
	 * see kolibri_time.h), and cf-mitigated decides the retry further
	 * down. Header names are case-insensitive. */
	{
		size_t ls = 0, i;
		for (i = 0; i < hdr_end; i++) {
			if (buf[i] != '\n')
				continue;
			if (i > ls) {
				const char *line = (const char *)buf + ls;
				size_t le = i - ls;
				if (le > 0 && line[le - 1] == '\r')
					le--;
				if (le > 5 && !strncasecmp(line, "date:", 5)) {
					char dv[64];
					size_t vs = 5, n;
					while (vs < le && (line[vs] == ' ' ||
							   line[vs] == '\t'))
						vs++;
					n = le - vs;
					if (n >= sizeof(dv))
						n = sizeof(dv) - 1;
					memcpy(dv, line + vs, n);
					dv[n] = '\0';
					nsk_clock_note_server_date(dv);
				} else if (le > 13 &&
					   !strncasecmp(line, "cf-mitigated:", 13)) {
					size_t vs = 13;
					while (vs < le && (line[vs] == ' ' ||
							   line[vs] == '\t'))
						vs++;
					if (le - vs >= 9 &&
					    !strncasecmp(line + vs, "challenge", 9))
						cf_challenge = 1;
				}
			}
			ls = i + 1;
		}
	}

	/* deliver each header line (skip the HTTP/x status line itself) */
	{
		uint64_t nt0 = nsk_prof_now();
		size_t ls = 0;
		int first = 1;
		for (i = 0; i < hdr_end; i++) {
			if (buf[i] == '\n') {
				size_t le = i;
				if (le > ls && buf[le - 1] == '\r') le--;
				if (le > ls) {
					char *line = (char *)malloc(le - ls + 1);
					if (line) {
						memcpy(line, buf + ls, le - ls);
						line[le - ls] = '\0';
						if (!first) {
							if (!strncasecmp(line, "transfer-encoding:", 18)
							    && strcasestr(line, "chunked"))
								chunked = 1;
							if (!strncasecmp(line, "content-encoding:", 17)) {
								const char *v = line + 17;
								while (*v == ' ' || *v == '\t') v++;
								cenc = nsk_content_encoding_parse(v);
							}
							if (!strncasecmp(line, "location:", 9)) {
								char *v = line + 9;
								while (*v == ' ' || *v == '\t') v++;
								free(location);
								location = strdup(v);
							}
							if (!strncasecmp(line, "www-authenticate:", 17)) {
								char *v = line + 17;
								char *r;
								while (*v == ' ' || *v == '\t') v++;
								r = nsk_auth_realm(v);
								if (r != NULL) {
									free(realm);
									realm = r;
								}
							}
							if (!strncasecmp(line, "set-cookie:", 11)) {
								char *v = line + 11;
								while (*v == ' ' || *v == '\t') v++;
								{ char cb[160]; sprintf(cb,
								    "%s-SETCOOKIE %.40s <- [%.90s]\n",
								    SCH(f), f->host, v); nsk_log(cb); }
								fetch_set_cookie(f->fetch_handle, v);
							}
							msg.type = FETCH_HEADER;
							msg.data.header_or_data.buf = (const uint8_t *)line;
							msg.data.header_or_data.len = strlen(line);
							fetch_send_callback(&msg, f->fetch_handle);
						}
						free(line);
					}
					first = 0;
				}
				ls = i + 1;
			}
		}
		nsk_netcpu_add(NSK_NETCPU_EM_HDR, nt0);
	}

	if (f->abort) {		/* a header callback aborted us; see above */
		free(location);
		free(realm);
		https_teardown(f);
		return;
	}

	/* 304 Not Modified: the cached copy is fresh (llcache switches to it).
	 * Must be handled BEFORE the redirect check — 304 is in the 3xx range
	 * but carries no Location, so it used to fall through and get delivered
	 * as a normal empty-body response, leaving every revalidated asset
	 * empty (broken styles) and re-requested forever (infinite loop). */
	if (code == 304) {
		msg.type = FETCH_NOTMODIFIED;
		fetch_send_callback(&msg, f->fetch_handle);
		free(location);
		https_teardown(f);
		return;
	}

	/* 401 with a Basic challenge, on a fetch that may raise the login
	 * page: report FETCH_AUTH so llcache can look up (or ask for)
	 * credentials and refetch -- fetch_https_kolibri_setup() then puts
	 * them on the wire. Never for a Bearer/Negotiate challenge, and never
	 * for an XHR (fetch_no_auth_prompt): there the status IS the answer,
	 * and turning it into an auth event would fire onerror and throw the
	 * body away. Those fall through to the ordinary non-2xx path below. */
	if (code == 401 && realm != NULL &&
	    fetch_verbatim_status(f->fetch_handle) == false) {
		{ char b[160]; snprintf(b, sizeof b,
			"%s auth 401 host=%s realm=[%.60s]\n", SCH(f),
			f->host ? f->host : "?", realm); nsk_log(b); }
		msg.type = FETCH_AUTH;
		msg.data.auth.realm = realm;
		fetch_send_callback(&msg, f->fetch_handle);
		free(realm);
		free(location);
		https_teardown(f);
		return;
	}
	free(realm);
	realm = NULL;

	/* redirect? */
	if (code >= 300 && code < 400 && location != NULL) {
		msg.type = FETCH_REDIRECT;
		msg.data.redirect = location;
		fetch_send_callback(&msg, f->fetch_handle);
		free(location);
		https_teardown(f);
		return;
	}
	free(location);

	/* body */
	{
		unsigned char *body = buf + hdr_end;
		size_t blen = total - hdr_end;
		unsigned char *inflated = NULL;
		size_t inflated_len = 0;

		if (chunked) blen = dechunk(body, blen);

		if (cenc != NSK_CE_NONE && blen > 0) {
			uint64_t t0 = nsk_prof_begin();
			uint64_t nt0 = nsk_prof_now();
			bool ok = nsk_content_decode(cenc, body, blen,
					&inflated, &inflated_len);
			nsk_netcpu_add(NSK_NETCPU_GZ, nt0);
			nsk_prof_end(NSK_PROF_GZIP, t0);
			if (ok) {
				/* Named so a brotli response is visible in the
				 * log at all: without it the only tell that a
				 * body was never decoded is the parser choking
				 * hundreds of lines later. */
				char b[96];
				sprintf(b, "%s decode %s %u -> %u host=%.40s\n",
					SCH(f),
					cenc == NSK_CE_BROTLI ? "br" : "gzip",
					(unsigned)blen, (unsigned)inflated_len,
					f->host ? f->host : "?");
				nsk_log(b);
				body = inflated;
				blen = inflated_len;
			} else {
				char b[96];
				sprintf(b, "%s decode FAILED enc=%d %u bytes, "
					"showing raw body host=%.40s\n",
					SCH(f), (int)cenc, (unsigned)blen,
					f->host ? f->host : "?");
				nsk_log(b);
			}
		}

		/* What a 4xx/5xx actually said, first line only. A bot wall's
		 * reason ("error 1010", "Attention Required", a Ray ID) is the
		 * one thing that tells a UA rule from a fingerprint rule from
		 * a hotlink rule, and by the time the content handler rejects
		 * the text/html body (HLCBAD) it is gone. */
		if (code < 200 || code > 299) {
			char snip[200];
			size_t si = 0, bi;

			for (bi = 0; bi < blen && si + 1 < sizeof(snip); bi++) {
				unsigned char ch = ((const unsigned char *) body)[bi];

				if (ch == '\n' || ch == '\r' || ch == '\t')
					ch = ' ';
				if (ch < 0x20 || ch > 0x7e)
					continue;
				if (ch == ' ' && si > 0 && snip[si - 1] == ' ')
					continue;
				snip[si++] = (char) ch;
			}
			snip[si] = '\0';
			{ char b[300]; snprintf(b, sizeof(b),
				"HTTPBODY %u host=%s len=%u [%.180s]\n",
				code, f->host ? f->host : "?",
				(unsigned) blen, snip);
				nsk_log(b); }
		}

		/* Non-2xx carrying too little to be a page: report the status
		 * and quote the reply instead of rendering a blank window.
		 * Same rule (and threshold) as the plain-HTTP fetcher -- see
		 * NSK_NON2XX_MIN_BODY there. aspero.pro answers 456 over TLS
		 * as well, with the same 47-byte anti-bot <script>, so without
		 * this the https retry just reproduced the empty page.
		 * 304/3xx never reach here: both return above.
		 *
		 * GET only. A request with a BODY is an API call -- XHR,
		 * fetch(), a form post -- and for those an HTTP error status
		 * is not a failure to be turned into a fetch error: it is the
		 * answer, and the caller is entitled to read the status and
		 * the body off it (XHR 4.6.2, Fetch 5.5 -- a fetch rejects
		 * only on a NETWORK failure). Reporting FETCH_ERROR instead
		 * fires xhr.onerror, so the whole reply is thrown away and
		 * the caller is told "Network request failed".
		 *
		 * hotels.com is where that cost the page: its Akamai gateway
		 * answers every /graphql POST `429 Too Many Requests` with a
		 * 108-byte JSON body, and Apollo saw a dead network rather
		 * than a status it could report. GlobalHeaderQuery,
		 * IncentiveQuery, OneKeyUniversalOnboardingQuery and the rest
		 * all failed the same way, so the masthead fell back to its
		 * minimal variant and the destination typeahead had nothing
		 * to show. */
		/* Cloudflare bot management answered an HTTP/2 navigation with
		 * its managed challenge (`cf-mitigated: challenge`, 403 + the
		 * "Verify you are human" page whose Turnstile we cannot run).
		 * chatgpt.com is the case: from the host the same headers over
		 * HTTP/1.1 -- curl/schannel, python/OpenSSL, TLS 1.2 or 1.3 --
		 * get the real page, and a Node http2 client does too, so the
		 * verdict hangs on OUR h2+mbedTLS combination. Retry once over
		 * HTTP/1.1 (the noted host makes nsk_request_policy() pick the
		 * h1-only TLS config): if the challenge was the h2 fingerprint
		 * the page loads; if it comes back challenged again the log
		 * says so and the TLS hello is the remaining suspect. GET only,
		 * same reasoning as the UA-wall retry below. */
		if (NSK_CFWALL_H1_RETRY && cf_challenge &&
		    code >= 400 && code < 500 &&
		    f->h2_streamid != 0 &&
		    f->url_string != NULL &&
		    (f->h2_method == NULL ||
		     strcmp(f->h2_method, "GET") == 0) &&
		    nsk_request_note_h2_challenged(f->host)) {
			{ char b[200]; snprintf(b, sizeof(b),
				"CFWALL %u host=%s over h2 -> retry HTTP/1.1\n",
				code, f->host ? f->host : "?");
				nsk_log(b); }
			free(inflated);
			msg.type = FETCH_REDIRECT;
			msg.data.redirect = f->url_string;
			fetch_send_callback(&msg, f->fetch_handle);
			https_teardown(f);
			return;
		} else if (cf_challenge) {
			char b[200]; snprintf(b, sizeof(b),
				"CFWALL %u host=%s over %s, no retry%s\n",
				code, f->host ? f->host : "?",
				f->h2_streamid != 0 ? "h2" : "h1",
				f->h2_streamid == 0 ? " (challenged on h1 too)" : "");
			nsk_log(b);
		}

		/* ... and not for a script-issued request either: a GET XHR
		 * against an API is as entitled to read a short 401/403/404
		 * body as a POST is. Only the method was checked before, so
		 * `{"need":"login"}` came back to the page as a network
		 * error with status 0. */
		if ((code < 200 || code > 299) &&
		    blen < NSK_NON2XX_MIN_BODY &&
		    fetch_verbatim_status(f->fetch_handle) == false &&
		    (f->h2_method == NULL ||
		     strcmp(f->h2_method, "GET") == 0)) {
			/* 4xx stub with the browser-masquerade UA: likely a
			 * JA3/UA consistency wall (Akamai 403 on
			 * www.disney.com). Retry the same URL once -- the
			 * noted host makes nsk_request_policy() hand out a
			 * neutral tool UA, which such walls let through.
			 * Reported as FETCH_REDIRECT to the same URL so the
			 * core re-runs the fetch through normal machinery.
			 * The note is once per host: if the neutral UA fails
			 * too, the next stub lands in the error report. */
			/* GET only. The retry is a FETCH_REDIRECT to the same
			 * URL, so the core replays the whole request -- and
			 * replaying a POST sends the body a second time under
			 * a UA that no longer matches the page that built it.
			 * techpowerup.com's bot wall is the case: its
			 * /.firewall/verify token is single-use, so the retry
			 * spent it and turned a first reply that said what was
			 * wrong into "Token not found" on every attempt after.
			 * A UA wall answers the navigation, not the API call
			 * behind it, so there is nothing to win here either. */
			/* And never on 404/410: those say the PATH is absent,
			 * not that the client is unwelcome. ww9.spreedtest.net
			 * answered a missing favicon.ico with nginx's plain
			 * 404; that flipped the whole host to the curl UA for
			 * the session, and the page's bot-check POST that
			 * followed went out as curl -- the server answered
			 * "OK" instead of {"success":true} and the page
			 * showed "Verification failed". A UA wall is a
			 * 401/403/406/429, never "Not Found". */
			if (code >= 400 && code < 500 &&
			    code != 404 && code != 410 &&
			    f->url_string != NULL &&
			    (f->h2_method == NULL ||
			     strcmp(f->h2_method, "GET") == 0) &&
			    strstr(f->pol.ua, "Mozilla") != NULL &&
			    nsk_request_note_ua_blocked(f->host)) {
				{ char b[200]; snprintf(b, sizeof(b),
					"UAWALL %u host=%s -> retry neutral UA\n",
					code, f->host ? f->host : "?");
					nsk_log(b); }
				free(inflated);
				msg.type = FETCH_REDIRECT;
				msg.data.redirect = f->url_string;
				fetch_send_callback(&msg, f->fetch_handle);
				https_teardown(f);
				return;
			}

			nsk_format_stub_error(f->errbuf, sizeof(f->errbuf),
					      code, body, blen);
			free(inflated);
			https_error(f, f->errbuf);
			return;
		}

		/* Small bodies are where the interesting failures live (bot
		 * sensors, challenge pages, geo blocks): log a sanitized peek
		 * so nsdbg.txt shows WHAT the server actually sent, not just
		 * how many bytes it was. */
		if (blen > 0 && blen < 4096) {
			char pk[200];
			size_t i, o = 0;

			for (i = 0; i < blen && o < sizeof(pk) - 1; i++) {
				unsigned char ch = body[i];
				pk[o++] = (ch >= 32 && ch < 127) ? (char)ch
								 : '.';
			}
			pk[o] = '\0';
			nsk_log(SCH(f)); nsk_log(" peek [");
			nsk_log(pk); nsk_log("]\n");
		}

		if (blen > 0) {
			uint64_t nt0 = nsk_prof_now();

			msg.type = FETCH_DATA;
			msg.data.header_or_data.buf = body;
			msg.data.header_or_data.len = blen;
			fetch_send_callback(&msg, f->fetch_handle);
			nsk_netcpu_add(NSK_NETCPU_EM_DATA, nt0);
			if (f->abort) {	/* the data handler aborted us */
				free(inflated);
				https_teardown(f);
				return;
			}
		}

		free(inflated);
	}

	{
		uint64_t nt0 = nsk_prof_now();

		msg.type = FETCH_FINISHED;
		fetch_send_callback(&msg, f->fetch_handle);
		https_teardown(f);
		nsk_netcpu_add(NSK_NETCPU_EM_FIN, nt0);
	}
}

/* The NETCPU_EM bracket around the real emit. Depth-guarded because the
 * delivery can re-enter (a synchronous script the parser runs can complete
 * another fetch): only the outermost span is charged. */
static void https_emit(struct https_fetch *f)
{
	uint64_t nt0 = nsk_prof_now();

	nsk_netcpu_em_depth++;
	https_emit_inner(f);
	if (--nsk_netcpu_em_depth == 0)
		nsk_netcpu_add(NSK_NETCPU_EM, nt0);
}

/* ---- HTTP/2 (nghttp2) path ---------------------------------------------- */

/* Append to the synthetic HTTP/1.1 header block we rebuild from h2 headers,
 * so the existing https_emit() (status/redirect/cookie/gzip/delivery) can be
 * reused unchanged. */
static void h2_hdr_put(struct https_fetch *f, const char *s, size_t n)
{
	if (f->h2_hdr_len + n + 1 > f->h2_hdr_cap) {
		size_t nc = f->h2_hdr_cap ? f->h2_hdr_cap * 2 : 1024;
		unsigned char *nb;
		while (nc < f->h2_hdr_len + n + 1) nc *= 2;
		nb = realloc(f->h2_hdr, nc);
		if (nb == NULL) return;             /* best effort */
		f->h2_hdr = nb; f->h2_hdr_cap = nc;
	}
	memcpy(f->h2_hdr + f->h2_hdr_len, s, n);
	f->h2_hdr_len += n;
	f->h2_hdr[f->h2_hdr_len] = '\0';
}

static ssize_t h2_send_cb(nghttp2_session *s, const uint8_t *data,
			  size_t len, int flags, void *user)
{
	struct h2_conn *hc = user;
	int n;
	(void)s; (void)flags;
	if (hc == NULL || hc->ssl == NULL)
		return NGHTTP2_ERR_WOULDBLOCK;
	n = nsk_ssl_write(hc->ssl, data, len);
	if (n == MBEDTLS_ERR_SSL_WANT_WRITE || n == MBEDTLS_ERR_SSL_WANT_READ) {
		hc->wblock++;
		return NGHTTP2_ERR_WOULDBLOCK;
	}
	if (n <= 0) {
		char b[120];
		snprintf(b, sizeof(b), "HTTPS h2 write failed code=-0x%04X len=%u %.50s\n",
			 (unsigned) -n, (unsigned) len, hc->host ? hc->host : "?");
		nsk_log(b);
		return NGHTTP2_ERR_CALLBACK_FAILURE;
	}
	hc->tx_bytes += (unsigned long)n;
	return n;
}

/* Decide ONCE PER HEADERS FRAME whether its fields belong to the response.
 *
 * nghttp2 tags the first HEADERS on a client stream NGHTTP2_HCAT_RESPONSE
 * whatever the status, so a 103 Early Hints lands there and the real response
 * then arrives as NGHTTP2_HCAT_HEADERS -- the same category as trailers.
 * The decision cannot be made per header field: clearing the flag on the
 * final :status would then reject every header line after it in that same
 * frame (which left mspaintmeme.com an "emit code=200 hdr=19" with no
 * Content-Type at all -- still a download, just a differently-broken one).
 */
static int h2_on_begin_headers(nghttp2_session *s, const nghttp2_frame *frame,
			       void *user)
{
	struct https_fetch *f = h2_conn_lookup(user, frame->hd.stream_id);
	(void)s;
	if (f == NULL)
		return 0;
	if (frame->hd.type != NGHTTP2_HEADERS) {
		f->h2_takehdr = 0;
		return 0;
	}
	f->h2_takehdr = (frame->headers.cat == NGHTTP2_HCAT_RESPONSE ||
			(frame->headers.cat == NGHTTP2_HCAT_HEADERS &&
			 f->h2_info));
	f->h2_info = 0;                     /* consumed by this frame */
	return 0;
}

static int h2_on_header(nghttp2_session *s, const nghttp2_frame *frame,
			const uint8_t *name, size_t namelen,
			const uint8_t *value, size_t valuelen,
			uint8_t flags, void *user)
{
	struct https_fetch *f = h2_conn_lookup(user, frame->hd.stream_id);
	(void)s; (void)flags;
	if (f == NULL)
		return 0;
	if (frame->hd.type != NGHTTP2_HEADERS || !f->h2_takehdr)
		return 0;                    /* push, trailers, or a 1xx block */
	if (namelen == 7 && memcmp(name, ":status", 7) == 0) {
		unsigned int st = (unsigned)atoi((const char *)value);
		char line[64];
		int n;
		/* 100 Continue / 103 Early Hints: informational, not the
		 * response. Throw the block away and wait for the real one --
		 * keeping it made mspaintmeme.com a 103 with no Content-Type,
		 * so the page was offered as a download (of its still
		 * brotli-encoded body). */
		if (st >= 100 && st < 200) {
			char b[96];
			snprintf(b, sizeof b,
				 "%s h2 informational %u host=%s\n",
				 SCH(f), st, f->host ? f->host : "?");
			nsk_log(b);
			f->h2_info = 1;      /* expect the real one next */
			f->h2_takehdr = 0;   /* drop the rest of this frame */
			f->h2_hdr_len = 0;
			if (f->h2_hdr != NULL)
				f->h2_hdr[0] = '\0';
			return 0;
		}
		f->h2_status = st;
		n = snprintf(line, sizeof line, "HTTP/1.1 %.*s OK\r\n",
			     (int)valuelen, value);
		h2_hdr_put(f, line, n);
		return 0;
	}
	if (namelen > 0 && name[0] == ':')
		return 0;                           /* other pseudo-headers */
	h2_hdr_put(f, (const char *)name, namelen);
	h2_hdr_put(f, ": ", 2);
	h2_hdr_put(f, (const char *)value, valuelen);
	h2_hdr_put(f, "\r\n", 2);
	return 0;
}

static int h2_on_data(nghttp2_session *s, uint8_t flags, int32_t sid,
		      const uint8_t *data, size_t len, void *user)
{
	struct https_fetch *f = h2_conn_lookup(user, sid);
	(void)flags;
	/* Not one of ours: a pushed stream (we disable push, but a race can
	 * still deliver one) or a stream whose fetch is already gone. */
	if (f == NULL) {
		nghttp2_submit_rst_stream(s, NGHTTP2_FLAG_NONE, sid,
					  NGHTTP2_REFUSED_STREAM);
		return 0;
	}
	/* The lookup above already tied this stream id to the fetch that asked
	 * for it, which is what keeps a pushed stream's payload out of the
	 * document body -- pushed CSS used to be spliced into the middle of the
	 * HTML source (chase.com/Akamai). */
	if (!resp_append(f, data, len))
		return NGHTTP2_ERR_CALLBACK_FAILURE;
	return 0;
}

/* The other half of the liveness probe: a PING the peer echoed back. That is
 * the only evidence available out here that a silent connection is still a
 * connection, so the stall watchdog waits on it before retiring one. */
static int h2_on_frame_recv(nghttp2_session *s, const nghttp2_frame *frame,
			    void *user)
{
	struct h2_conn *hc = user;
	(void)s;

	if (hc != NULL && frame != NULL &&
	    frame->hd.type == NGHTTP2_PING &&
	    (frame->hd.flags & NGHTTP2_FLAG_ACK) != 0) {
		unsigned int now = ks_now_cs();

		hc->ping_ok_cs = now | 1u;
		hc->ping_sent_cs = 0;
	}
	return 0;
}

static int h2_on_close(nghttp2_session *s, int32_t sid, uint32_t code,
		       void *user)
{
	struct https_fetch *f = h2_conn_lookup(user, sid);
	(void)s;
	/* NOT terminate_session: one stream ending says nothing about the
	 * others still running on this connection, and the connection is the
	 * valuable part -- tearing it down here is what forced a fresh TLS
	 * handshake per subresource. */
	if (f != NULL) {
		f->h2_done = 1;
		/* NGHTTP2_NO_ERROR is the normal end of a stream; anything
		 * else (RST_STREAM, a GOAWAY taking the stream down) means
		 * the body stopped short of where the server meant it to. The
		 * difference matters -- see h2_body_complete(). */
		if (code == NGHTTP2_NO_ERROR)
			f->h2_eos = 1;
	}
	return 0;
}

static ssize_t h2_data_read(nghttp2_session *s, int32_t sid, uint8_t *buf,
			    size_t length, uint32_t *data_flags,
			    nghttp2_data_source *source, void *user)
{
	struct https_fetch *f = h2_conn_lookup(user, sid);
	size_t rem;
	if (f == NULL)
		return NGHTTP2_ERR_CALLBACK_FAILURE;
	rem = f->h2_postlen - f->h2_postoff;
	size_t n = rem < length ? rem : length;
	(void)s; (void)source;
	if (n) memcpy(buf, f->h2_post + f->h2_postoff, n);
	f->h2_postoff += n;
	if (f->h2_postoff >= f->h2_postlen)
		*data_flags |= NGHTTP2_DATA_FLAG_EOF;
	https_report_upload(f, f->h2_postoff);
	return (ssize_t)n;
}

/* Tear a connection down and drop it from the pool. Only ever called when no
 * fetch still holds a stream on it. */
static void h2_conn_destroy(struct h2_conn *hc)
{
	int i;

	if (hc == NULL)
		return;

	/* Unpublish immediately either way: nobody must find it again. */
	for (i = 0; i < H2_CONN_MAX; i++) {
		if (h2_conns[i] == hc)
			h2_conns[i] = NULL;
	}

	/* An outer h2_pump() may still be holding this connection's socket and
	 * TLS context; see the h2_dead_list note. */
	if (https_in_poll > 0) {
		struct h2_conn *q;

		for (q = h2_dead_list; q != NULL; q = q->next_dead) {
			if (q == hc)
				return;		/* already queued */
		}
		hc->dead = true;
		hc->next_dead = h2_dead_list;
		h2_dead_list = hc;
		return;
	}

	if (hc->sess != NULL)
		nghttp2_session_del(hc->sess);
	if (hc->ssl != NULL) {
		mbedtls_ssl_free(hc->ssl);
		free(hc->ssl);
	}
	if (hc->sock > 0)
		ks_close(hc->sock);
	free(hc->host);
	free(hc->port);
	free(hc);
}

/* Close idle connections the server has probably dropped by now, and any that
 * went dead with nobody left to notice. */
static void h2_conn_expire(void)
{
	unsigned int now = ks_now_cs();
	int i;

	for (i = 0; i < H2_CONN_MAX; i++) {
		struct h2_conn *hc = h2_conns[i];

		if (hc == NULL || hc->refs > 0)
			continue;
		if (hc->dead ||
		    (now - hc->parked_cs) > HTTPS_POOL_IDLE_H2_CS)
			h2_conn_destroy(hc);
	}
}

/* exported interface documented in content/fetch.h */
bool nsk_fetch_host_multiplexes(const char *host, size_t hostlen)
{
	int i;

	if (host == NULL || hostlen == 0)
		return false;

	for (i = 0; i < H2_CONN_MAX; i++) {
		struct h2_conn *hc = h2_conns[i];

		if (hc == NULL || hc->dead || hc->sock <= 0)
			continue;
		if (hc->nstreams >= H2_MAX_STREAMS)
			continue;
		if (strncmp(hc->host, host, hostlen) != 0 ||
		    hc->host[hostlen] != '\0')
			continue;
		return true;
	}
	return false;
}

/* A live connection to this origin that will take another stream, or NULL. */
static struct h2_conn *h2_conn_find(struct https_fetch *f)
{
	int i;

	h2_conn_expire();

	for (i = 0; i < H2_CONN_MAX; i++) {
		struct h2_conn *hc = h2_conns[i];

		if (hc == NULL || hc->dead || hc->sock <= 0)
			continue;
		if (hc->nstreams >= H2_MAX_STREAMS)
			continue;
		if (hc->force_h1 != (f->pol.force_h1 ? 1 : 0))
			continue;
		if (strcmp(hc->host, f->host) != 0 ||
		    strcmp(hc->port, f->port) != 0)
			continue;
		return hc;
	}
	return NULL;
}

/**
 * Wrap \a f's freshly handshaked socket in a shared connection.
 *
 * Ownership of the socket and the TLS context moves to the connection: from
 * here the BIO talks to the connection, not to any one fetch, because several
 * fetches will be reading and writing through it at once.
 */
static struct h2_conn *h2_conn_new(struct https_fetch *f)
{
	nghttp2_session_callbacks *cbs;
	nghttp2_settings_entry iv[4];
	struct h2_conn *hc;
	int rv, i;

	hc = calloc(1, sizeof(*hc));
	if (hc == NULL)
		return NULL;

	hc->host = strdup(f->host);
	hc->port = strdup(f->port);
	if (hc->host == NULL || hc->port == NULL) {
		free(hc->host); free(hc->port); free(hc);
		return NULL;
	}
	hc->force_h1 = f->pol.force_h1 ? 1 : 0;
	hc->sock = f->sock;
	hc->ssl = f->ssl;

	if (nghttp2_session_callbacks_new(&cbs) != 0) {
		free(hc->host); free(hc->port); free(hc);
		return NULL;
	}
	nghttp2_session_callbacks_set_send_callback(cbs, h2_send_cb);
	nghttp2_session_callbacks_set_on_begin_headers_callback(cbs,
			h2_on_begin_headers);
	nghttp2_session_callbacks_set_on_header_callback(cbs, h2_on_header);
	nghttp2_session_callbacks_set_on_data_chunk_recv_callback(cbs, h2_on_data);
	nghttp2_session_callbacks_set_on_stream_close_callback(cbs, h2_on_close);
	nghttp2_session_callbacks_set_on_frame_recv_callback(cbs,
			h2_on_frame_recv);
	rv = nghttp2_session_client_new(&hc->sess, cbs, hc);
	nghttp2_session_callbacks_del(cbs);
	if (rv != 0) {
		free(hc->host); free(hc->port); free(hc);
		return NULL;
	}

	/* The socket is the connection's now; the fetch must not close it. */
	f->sock = -1;
	f->ssl = NULL;
	mbedtls_ssl_set_bio(hc->ssl, hc, bio_send_conn, bio_recv_conn, NULL);

	/* Firefox 128's connection preface, which is what our User-Agent
	 * claims: SETTINGS 1:65536;4:131072;5:16384 and a connection
	 * WINDOW_UPDATE of 12517377 (Akamai-style fingerprint
	 * "1:65536;4:131072;5:16384|12517377|...|m,p,a,s"). The old
	 * 3:100;4:1048576;2:0 + 16 MiB window matched no browser at all.
	 * ENABLE_PUSH=0 stays: we have no push cache, a pushed response can
	 * only ever be dead weight (and, before responses were keyed by
	 * stream id, actively corrupted the document body). Per-stream
	 * windows are widened again right after each submit, see the
	 * nghttp2_submit_request() site. */
	iv[0].settings_id = NGHTTP2_SETTINGS_HEADER_TABLE_SIZE;
	iv[0].value = 65536;
	iv[1].settings_id = NGHTTP2_SETTINGS_ENABLE_PUSH;
	iv[1].value = 0;
	iv[2].settings_id = NGHTTP2_SETTINGS_INITIAL_WINDOW_SIZE;
	iv[2].value = 131072;
	iv[3].settings_id = NGHTTP2_SETTINGS_MAX_FRAME_SIZE;
	iv[3].value = 16384;
	nghttp2_submit_settings(hc->sess, NGHTTP2_FLAG_NONE, iv, 4);
	/* Connection receive window: 65535 + 12517377, Firefox's value. Big
	 * enough that a multi-MB SSR page never stalls on flow control. */
	nghttp2_session_set_local_window_size(hc->sess, NGHTTP2_FLAG_NONE, 0,
					      65535 + 12517377);

	for (i = 0; i < H2_CONN_MAX; i++) {
		if (h2_conns[i] == NULL) {
			h2_conns[i] = hc;
			return hc;
		}
	}

	/* Full: drop the connection nobody is using rather than leave this one
	 * unregistered. An unregistered connection is invisible to
	 * h2_conn_find(), so its origin silently loses sharing entirely and
	 * goes back to a handshake per subresource -- which is exactly the
	 * cost this whole mechanism exists to avoid. */
	{
		struct h2_conn *victim = NULL;
		int vi = -1;

		for (i = 0; i < H2_CONN_MAX; i++) {
			if (h2_conns[i]->refs > 0)
				continue;
			if (victim == NULL ||
			    h2_conns[i]->parked_cs < victim->parked_cs) {
				victim = h2_conns[i];
				vi = i;
			}
		}

		if (victim != NULL) {
			h2_conn_destroy(victim);	/* clears its slot */
			h2_conns[vi] = hc;
			return hc;
		}
	}

	/* Every slot is an active connection. This one still works for its own
	 * fetch; it just will not be found by anybody else -- and, being in no
	 * table, by nobody who could close it later either. Marked so that
	 * https_free() destroys it once its last stream detaches: parked it
	 * would be a leaked socket the kernel keeps walking. */
	nsk_log("HTTPS h2 conn table full, connection unshared\n");
	hc->unshared = true;
	return hc;
}

/* Open a stream for this fetch on its connection. Identical whether the
 * connection was just handshaked or is already carrying other streams. */
static int h2_submit(struct https_fetch *f)
{
	struct h2_conn *hc = f->h2c;

	nghttp2_nv nva[40];
	nghttp2_data_provider dp, *dpp = NULL;
	size_t ni = 0;
	int k;
	int32_t sid;
	char clen[24];

	/* Per-stream state; stale values would leak the previous fetch's
	 * response into this one when the session is reused. */
	f->h2_done = 0;
	f->h2_eos = 0;
	f->h2_hdr_len = 0;
	f->h2_status = 0;
	f->h2_info = 0;
	f->h2_takehdr = 0;
	f->resp_len = 0;

#define NVADD(N, V) do { \
		const char *n_ = (N), *v_ = (V); \
		nva[ni].name = (uint8_t *)n_; nva[ni].value = (uint8_t *)v_; \
		nva[ni].namelen = strlen(n_); nva[ni].valuelen = strlen(v_); \
		nva[ni].flags = NGHTTP2_NV_FLAG_NONE; ni++; \
	} while (0)

	/* Pseudo-header order m,p,a,s is Firefox's (Chrome: m,a,s,p). It is
	 * part of the HTTP/2 fingerprint bot managers compare against the
	 * User-Agent we present, which claims Firefox. Same for the SETTINGS
	 * and connection WINDOW_UPDATE in h2_conn_new(). */
	NVADD(":method", f->h2_method);
	NVADD(":path", f->h2_path);
	NVADD(":authority", f->host);
	NVADD(":scheme", "https");
	/* nghttp2 copies name/value on submit (no NO_COPY flags set), and
	 * f->pol lives as long as the fetch anyway. */
	NVADD("user-agent", f->pol.ua);
	NVADD("accept", f->h2_accept);
	NVADD("accept-language", f->h2_lang);
	/* h2 responses go through https_emit() too, which inflates the whole
	 * buffered body -- see the Accept-Encoding note in https_setup(). */
	NVADD("accept-encoding", "gzip, deflate, br");
	/* The rest in Firefox 153's order (checked against its own requests,
	 * 2026-09-28), which is part of the same fingerprint: the body's
	 * content-type/-length, then origin and referer (the extra headers),
	 * cookie, upgrade-insecure-requests -- navigations only, Firefox does
	 * not send it for a script, an image or an XHR -- the Sec-Fetch-*
	 * set, priority, and te last. It used to be upgrade-insecure-requests
	 * on everything, cookie after Sec-Fetch-User, and no priority. */
	/* Keyed on the caller having handed us a body, not on h2_post: an
	 * XHR `send()` with no body is still a POST (XMLHttpRequest.bnd hands
	 * the fetcher "" for it), and h2_post is only allocated for a
	 * non-empty body. Chrome sends `content-length: 0` for exactly that
	 * request. Not on the method either: a PUT or DELETE (X-NSK-Method)
	 * carries these the same way, and an OPTIONS preflight carries
	 * neither. */
	if (f->h2_has_body) {
		NVADD("content-type",
		      (f->req_ctype != NULL) ? f->req_ctype :
			      "application/x-www-form-urlencoded");
		/* HTTP/2 frames the body itself, so content-length is
		 * optional -- but every browser sends it for a body of known
		 * length, and an origin behind a gateway is entitled to
		 * insist. hotels.com's does: /trvl-px/v2/ppid is an empty
		 * POST with `Content-Type: application/json`, and its
		 * gateway answered `411 Length Required` to it every time,
		 * while the h1 path (which has always sent the header, see
		 * https_setup) was fine. */
		sprintf(clen, "%u", (unsigned) f->h2_postlen);
		NVADD("content-length", clen);
	}
	/* extra headers: stored flattened as name,value,name,value,...,NULL
	 * (names already lowercased at setup). */
	if (f->h2_xhdrs) {
		for (k = 0; f->h2_xhdrs[k] != NULL && f->h2_xhdrs[k + 1] != NULL
			     && ni < 31; k += 2)
			NVADD(f->h2_xhdrs[k], f->h2_xhdrs[k + 1]);
	}
	if (f->h2_cookie)
		NVADD("cookie", f->h2_cookie);
	{
		const char *d = f->sf.dest != NULL ? f->sf.dest : "";
		const char *prio = NULL;

		if (strcmp(d, "document") == 0 || strcmp(d, "iframe") == 0 ||
		    strcmp(d, "frame") == 0)
			NVADD("upgrade-insecure-requests", "1");
		/* Same Sec-Fetch-* as the h1 path; derived once in setup. */
		NVADD("sec-fetch-dest", f->sf.dest);
		NVADD("sec-fetch-mode", f->sf.mode);
		NVADD("sec-fetch-site", f->sf.site);
		if (f->sf.user)
			NVADD("sec-fetch-user", "?1");
		/* RFC 9218 priority, as Firefox assigns it by destination. */
		if (strcmp(d, "document") == 0)
			prio = "u=0, i";
		else if (strcmp(d, "iframe") == 0 || strcmp(d, "frame") == 0)
			prio = "u=4, i";
		else if (strcmp(d, "style") == 0 || strcmp(d, "script") == 0)
			prio = "u=2";
		else if (strcmp(d, "font") == 0)
			prio = "u=3";
		else if (strcmp(d, "image") == 0)
			prio = "u=5, i";
		else if (d[0] == '\0' || strcmp(d, "empty") == 0)
			prio = "u=4";
		if (prio != NULL)
			NVADD("priority", prio);
	}
	/* Firefox ends every h2 request with `te: trailers` -- the one TE
	 * value HTTP/2 permits. */
	NVADD("te", "trailers");
#undef NVADD

	if (f->h2_post) {
		dp.source.ptr = NULL;
		dp.read_callback = h2_data_read;
		dpp = &dp;
	}
	sid = nghttp2_submit_request(hc->sess, NULL, nva, ni, dpp, f);
	if (sid < 0)
		return -1;
	if (!h2_conn_attach(hc, sid, f)) {
		nghttp2_submit_rst_stream(hc->sess, NGHTTP2_FLAG_NONE, sid,
					  NGHTTP2_CANCEL);
		return -1;
	}
	f->h2_streamid = sid;
	/* Our SETTINGS advertise Firefox's 128 KiB initial stream window (see
	 * h2_conn_new); that is too small for a polled event loop to keep a
	 * multi-MB asset streaming, so widen THIS stream's window right away.
	 * A stream WINDOW_UPDATE is not part of any h2 fingerprint. 8 MB so
	 * the server can have a whole bundle in flight while a long callback
	 * keeps us from consuming -- Sheets' 1.13 MB calcworker sat exactly
	 * at the old 1 MB limit waiting for updates that only a poll sent. */
	nghttp2_session_set_local_window_size(hc->sess, NGHTTP2_FLAG_NONE, sid,
					      (8 << 20));
	{ char b[96]; sprintf(b, "HTTPS h2 stream=%d host=%.48s\n",
		(int)sid, f->host ? f->host : "?"); nsk_log(b); }
	return 0;
}

static int h2_begin(struct https_fetch *f)
{
	f->h2c = h2_conn_new(f);
	if (f->h2c == NULL)
		return -1;
	return h2_submit(f);
}

static bool https_retry_stale(struct https_fetch *f);
static bool https_restart(struct https_fetch *f);

/* Why a shared h2 connection was retired: every stream still on it then
 * fails as "h2 connection failed", which names none of this. */
static void h2_conn_died(struct h2_conn *hc, const char *where, int code)
{
	char b[160];

	if (hc->dead)
		return;
	snprintf(b, sizeof(b), "HTTPS h2 conn dead in %s code=-0x%04X rx=%lu %.60s\n",
		 where, (unsigned) (code < 0 ? -code : code), hc->rx_bytes,
		 hc->host ? hc->host : "?");
	nsk_log(b);
	hc->dead = true;
}

/**
 * Did the whole body arrive?
 *
 * A connection that dies mid-transfer used to be indistinguishable from one
 * that finished: both left `h2_done` set, and h2_pump() spliced whatever had
 * accumulated onto the 200 and handed it to https_emit(). The caller has no
 * way to tell, so a half-downloaded file entered the cache as a good one.
 *
 * weather.com is what found it. A 6.4s JS timer (`JSTIMER slow handle=623
 * fn=[nrWrapper] ms=6400`) stopped the fetcher polling; the connection was
 * dropped at 98304 of 197249 br-compressed bytes; the chunk inflated to
 * 331218 of 649236 and failed to compile with "SyntaxError: invalid property
 * name" -- five characters before the truncation point. That chunk is the
 * city page's own bundle, so nothing rendered: the whole page stayed at its
 * server-side skeletons.
 *
 * Two ways to be sure the body is whole: the stream ended cleanly, or the
 * announced content-length is all there (some servers do close abruptly on
 * an otherwise complete response, and failing those would be a regression).
 */
static bool h2_body_complete(const struct https_fetch *f)
{
	const char *h, *end, *p;

	if (f->h2_eos)
		return true;

	if (f->h2_hdr == NULL || f->h2_hdr_len == 0)
		return false;

	h = (const char *)f->h2_hdr;
	end = h + f->h2_hdr_len;

	for (p = h; p + 15 <= end; p++) {
		if (p != h && p[-1] != '\n')
			continue;
		if (strncasecmp(p, "content-length:", 15) != 0)
			continue;
		/* The block is CRLF-terminated, so strtoul stops at the CR.
		 * Streamed bytes have left resp but still count. */
		return f->resp_len + f->stream_dropped >=
				strtoul(p + 15, NULL, 10);
	}

	return false;	/* no length announced and no clean end: truncated */
}

/**
 * Refuse a short body: retry the request once, else fail the fetch.
 *
 * Never emit it. A truncated script is worse than a missing one -- it is
 * cached, it compiles to a syntax error rather than firing `error`, and the
 * page has no way to know.
 */
static void h2_truncated(struct https_fetch *f)
{
	{ char b[160]; snprintf(b, sizeof(b),
		"HTTPS h2 TRUNCATED body=%u eos=%d %.90s\n",
		(unsigned)f->resp_len, f->h2_eos,
		f->url_string ? f->url_string : "?");
	  nsk_log(b); }

	/* https_restart(), not https_retry_stale(): a short body is worth one
	 * more try whether or not the connection came out of the pool.
	 *
	 * Unless part of the body has already been STREAMED to the core: a
	 * retry would deliver the headers and the first bytes a second time
	 * on top of them. That response is lost; say so. */
	if (f->stream_state == 1 && f->stream_dropped > 0) {
		https_error(f, "Connection closed mid-stream");
		return;
	}
	if (https_restart(f))
		return;

	https_error(f, "Connection closed before the response finished");
}

/* Drive the nghttp2 session: pump queued frames out, read TLS records in,
 * feed them to nghttp2. When our stream closes, splice the collected headers
 * and body into a synthetic HTTP/1.1 response and reuse https_emit(). */
static void h2_pump(struct https_fetch *f)
{
	struct h2_conn *hc = f->h2c;
	unsigned char tmp[4096];
	/* Reads per poll. This is a THROUGHPUT CEILING, not just a fairness
	 * knob: the connection only advances while fetcher_poll() runs, and
	 * that is scheduled at 10ms but re-armed from scratch by every new
	 * fetch, so on a page that queues hundreds of images it actually
	 * fires a few times a second. Eight 4K reads per fire capped
	 * seznam.cz at ~21 KB/s -- 10.4 MB took 487 of its 558 second load.
	 * A larger budget costs nothing when the socket is empty (the first
	 * WANT_READ breaks out), and only bites when data really is waiting.
	 * 256 x 4K = 1 MB per fire: with the opportunistic drain running
	 * between polls the backlog is usually small, but the first poll
	 * after a quiet stretch can meet a whole asset at once. */
	int budget = 256;
	int rv;

	if (hc == NULL) {
		https_error(f, "h2 connection gone");
		return;
	}

	/* The connection died under some other stream on it. */
	if (hc->dead && !f->h2_done) {
		if (https_retry_stale(f))
			return;
		https_error(f, "h2 connection failed");
		return;
	}

	/* Everything below drives the SHARED session, so a read here delivers
	 * DATA to whichever fetch owns the stream it arrives on -- that is what
	 * lets several requests share one connection, and it means any fetch
	 * polling is enough to move all of them along. */
	rv = nghttp2_session_send(hc->sess);
	if (rv != 0) {
		h2_conn_died(hc, "pump send", rv);
		if (https_retry_stale(f))
			return;		/* connection died while idle */
		https_error(f, "h2 send failed");
		return;
	}

	while (budget-- > 0) {
		uint64_t t0 = nsk_prof_begin();
		uint64_t nt0 = nsk_prof_now();
		int n = nsk_ssl_read(hc->ssl, tmp, sizeof tmp);
		nsk_netcpu_add(NSK_NETCPU_RD, nt0);
		nsk_prof_end(NSK_PROF_TLS_READ, t0);
		/* Charged against the same t0, so the empty share includes the
		 * handful of cycles the line above costs -- irrelevant next to
		 * a kernel entry, and it keeps the two zones comparable. */
		if (n == MBEDTLS_ERR_SSL_WANT_READ ||
		    n == MBEDTLS_ERR_SSL_WANT_WRITE)
			nsk_prof_end(NSK_PROF_TLS_READ_IDLE, t0);
		/* break, NOT return: on a shared connection END_STREAM for
		 * OUR stream usually arrives inside some other fetch's pump,
		 * which sets h2_done from h2_on_close(). By the time we poll,
		 * the socket is empty and we get WANT_READ -- returning here
		 * skipped the completion check below and left a fully received
		 * response parked in HS_H2 until the 30s watchdog killed it.
		 * (korrespondent.net: both big stylesheets lost this way while
		 * the small ones, which finished inside their own pump, were
		 * fine.) Falling through to the h2_done test costs nothing
		 * when the stream really is unfinished. */
		if (n == MBEDTLS_ERR_SSL_WANT_READ ||
		    n == MBEDTLS_ERR_SSL_WANT_WRITE)
			break;
		if (n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || n == 0) {
			h2_conn_died(hc, "pump eof", n);
			/* EOF before any response: the server closed a
			 * connection we had adopted. Not an error. */
			if (f->h2_hdr_len == 0 && https_retry_stale(f))
				return;
			if (!h2_body_complete(f)) {
				h2_truncated(f); return;
			}
			f->h2_done = 1; break;
		}
		if (n < 0) {
			h2_conn_died(hc, "pump read", n);
			if (f->h2_done || f->h2_hdr_len > 0) {
				if (!h2_body_complete(f)) {
					h2_truncated(f); return;
				}
				break;
			}
			if (https_retry_stale(f))
				return;
			https_error(f, "h2 read failed"); return;
		}
		hc->rx_bytes += (unsigned long)n;
		t0 = nsk_prof_begin();
		nt0 = nsk_prof_now();
		if (nghttp2_session_mem_recv(hc->sess, tmp, n) < 0) {
			nsk_netcpu_add(NSK_NETCPU_H2, nt0);
			nsk_prof_end(NSK_PROF_H2, t0);
			h2_conn_died(hc, "pump h2 recv", 0);
			https_error(f, "h2 protocol error"); return;
		}
		rv = nghttp2_session_send(hc->sess);
		nsk_netcpu_add(NSK_NETCPU_H2, nt0);
		nsk_prof_end(NSK_PROF_H2, t0);
		if (rv != 0) {
			h2_conn_died(hc, "pump h2 send", rv);
			https_error(f, "h2 send failed"); return;
		}
		if (f->h2_done) break;
	}

	/* Hand the core what has arrived so far, if this response streams.
	 * From here, not from the receive callbacks: those also run from the
	 * mid-script drain, where nothing may call into the core. */
	h2_stream_step(f);
	if (f->abort) {
		https_teardown(f);
		return;
	}

	if (!f->h2_done)
		return;                             /* resume next poll */

	/* stream complete: assemble synthetic response, hand to https_emit */
	if (f->h2_hdr_len == 0) {
		/* A GOAWAY that raced our submit closes the stream unanswered
		 * (REFUSED_STREAM). On an adopted connection that is staleness,
		 * not failure. */
		if (https_retry_stale(f))
			return;
		https_error(f, "h2 no response headers");
		return;
	}
	/* h2_done says the stream is over, not that the body is whole: a
	 * RST_STREAM lands here too. */
	if (!h2_body_complete(f)) {
		h2_truncated(f);
		return;
	}
	{
		size_t bodylen = f->resp_len;
		size_t total = f->h2_hdr_len + 2 + bodylen;
		unsigned char *comb = malloc(total + 1);
		if (comb == NULL) { https_error(f, "Out of memory"); return; }
		memcpy(comb, f->h2_hdr, f->h2_hdr_len);
		comb[f->h2_hdr_len] = '\r';
		comb[f->h2_hdr_len + 1] = '\n';
		if (bodylen)
			memcpy(comb + f->h2_hdr_len + 2, f->resp, bodylen);
		comb[total] = '\0';
		free(f->resp);
		f->resp = comb; f->resp_len = total; f->resp_cap = total + 1;

		/* Streamed: resp held only the undelivered tail (or nothing),
		 * and the headers went out long ago. Point https_emit_inner's
		 * streamed branch at the tail: it sends `resp + stream_sent`
		 * up to body_end, then FINISHED. */
		if (f->stream_state == 1) {
			f->stream_sent = f->h2_hdr_len + 2;
			f->body_end = total;
		}
	}
	f->state = HS_EMIT;
	https_emit(f);
}

/* ---- opportunistic network drain ---------------------------------------- */

/* The main loop spends whole seconds inside single scheduled callbacks --
 * a multi-MB bundle executing, a conversion pass -- and for that entire
 * stretch nothing reads the sockets. The guest's TCP window closes, the
 * server (or QEMU's slirp) sits on the rest of the asset, and NETIDLE
 * measured the result: 3 fetch polls a second draining ~25KB each, 75KB/s
 * on a link that is not the bottleneck at all.
 *
 * This is the counterpart: pull waiting ciphertext off every live h2
 * connection and feed it through nghttp2 WITHOUT delivering anything to
 * the core. Every h2 receive callback is buffer-only (h2_on_data appends
 * to the owning fetch, h2_on_header collects, h2_on_close sets flags), so
 * this is safe to run from anywhere on the main thread -- a QuickJS
 * interrupt tick mid-script, the scheduler between callbacks -- as long
 * as the fetcher poll itself is not on the stack. Completion, emission
 * and errors stay where they were: the owning fetch's next real poll
 * finds h2_done/hc->dead and takes the paths that already exist.
 *
 * h1 fetches are left alone on purpose: their receive path runs the
 * chunked-framing scan and the streamed delivery (fetch_send_callback ->
 * core -> JS), neither of which may run from here. */

static unsigned int nsk_drain_calls;	/* drains that found the guard open */
static unsigned long long nsk_drain_bytes;	/* plaintext bytes pulled */

static void https_drain_conns(void)
{
	static unsigned char tmp[16384];
	int i;

	for (i = 0; i < H2_CONN_MAX; i++) {
		struct h2_conn *hc = h2_conns[i];
		int budget = 256;

		if (hc == NULL || hc->dead || hc->refs == 0 ||
		    hc->sess == NULL)
			continue;
		/* Send first: the WINDOW_UPDATEs for whatever the previous
		 * drain consumed are what keep the server sending. */
		if (nghttp2_session_send(hc->sess) != 0) {
			h2_conn_died(hc, "drain send", 0);
			continue;
		}
		while (budget-- > 0) {
			int n = nsk_ssl_read(hc->ssl, tmp, sizeof tmp);

			if (n == MBEDTLS_ERR_SSL_WANT_READ ||
			    n == MBEDTLS_ERR_SSL_WANT_WRITE)
				break;
			if (n <= 0) {
				/* EOF or a TLS error: mark it and step away.
				 * The dead-connection handling in h2_pump()
				 * sorts the streams into complete / retry /
				 * error with the core in a state that can
				 * take those callbacks. */
				h2_conn_died(hc, "drain read", n);
				break;
			}
			hc->rx_bytes += (unsigned long)n;
			nsk_drain_bytes += (unsigned long long)n;
			if (nghttp2_session_mem_recv(hc->sess, tmp,
						     (size_t)n) < 0) {
				h2_conn_died(hc, "drain h2 recv", 0);
				break;
			}
			if (nghttp2_session_send(hc->sess) != 0) {
				h2_conn_died(hc, "drain h2 send", 0);
				break;
			}
		}
	}
}

/*
 * One round of pushing the h1 request (header block, then the body) onto
 * the socket: as many records as the kernel's transmit ring takes, then stop.
 *
 * Shared by https_step() (HS_SEND under the fetcher poll) and the drain
 * below. `from_drain` picks the error policy: under the poll a failed send
 * retries a stale pooled connection or raises https_error(); the drain must
 * call nothing back into the core, so it leaves the failure on the socket --
 * the next real poll issues the same send, sees the same answer and handles
 * it the way it always has.
 *
 * Returns 1 when the whole request is out (state moved to HS_RECV), 0 when
 * the ring filled or the fetch errored out.
 */
/*
 * The transmit ring answered "full". Is the peer still there?
 *
 * ColibriOS socket_send_tcp takes data into the ring and clears the socket's
 * errorcode BEFORE calling tcp_output, and never looks at SS_CANTSENDMORE --
 * so a send into a connection the peer has already reset or closed
 * "succeeds" until the ring is full and then returns 0 with errorcode 0,
 * byte for byte the answer a healthy socket gives while the kernel drains
 * the ring. In HS_SEND nothing reads the socket, so the EOF sat unnoticed
 * and the fetch waited out the whole stall timeout (speedtest.net uploads
 * on the 2009 QEMU: 3 of 4 POSTs frozen at ~100 KB for 20 s). A recv probe
 * tells them apart: once SS_CANTRCVMORE is set socket_receive returns the
 * ring count (0) instead of -1/EWOULDBLOCK. Bytes waiting mid-upload mean
 * the server answered (or sent a TLS alert) before the body was in --
 * nothing this side can consume with a record half-written, so that
 * connection is finished too.
 */
static int https_send_peer_gone(struct https_fetch *f)
{
	char b;
	int n = ks_recv(f->sock, &b, 1, KMSG_PEEK | KMSG_DONTWAIT);

	if (n < 0)
		return nsk_neterr != KE_WOULDBLOCK;
	return 1;	/* 0 = EOF; >0 = unread reply mid-request */
}

/* Tell the caller (XHR's upload.onprogress) how much of the body is out.
 *
 * "Out" is handed to the transport: the kernel's transmit ring on h1, the
 * nghttp2 data provider on h2. Both sit a ring's worth ahead of the wire,
 * which on an 8 MB upload is noise, and on a stalled one reads as "stuck at
 * 1 MB" -- the truth.
 *
 * Under the fetcher poll only: the drain runs inside a QuickJS interrupt and
 * must call nothing back (see https_drain_h1). What a drain pushed is
 * reported by the next poll round, which reads the same counter. Thinned to
 * one report per HTTPS_UPLOAD_REPORT_STEP; the last byte is always told. */
#define HTTPS_UPLOAD_REPORT_STEP (64 * 1024)

static void https_report_upload(struct https_fetch *f, size_t sent)
{
	if (https_in_poll == 0 || f->fetch_handle == NULL ||
	    f->h2_postlen == 0 || sent <= f->tx_body_reported)
		return;
	if (sent < f->h2_postlen &&
	    sent - f->tx_body_reported < HTTPS_UPLOAD_REPORT_STEP)
		return;
	f->tx_body_reported = sent;
	fetch_report_upload(f->fetch_handle, sent, f->h2_postlen);
}

/* Bytes one send round may push before yielding. The ring is 32-128 KB,
 * but a connection whose kernel-side path never blocks (slirp forwards
 * straight into a host socket) took all 25 MB in ONE drain round -- seconds
 * inside a QuickJS interrupt. 1 MB per round at a ~30 ms drain cadence is
 * still ~30 MB/s per connection. */
#define HTTPS_SEND_ROUND_MAX (1024 * 1024)

static int https_send_step(struct https_fetch *f, int from_drain)
{
	/* Header block (f->request) first, then the body (f->h2_post) -- one
	 * running offset across both, so a short write resumes in the right
	 * buffer. The body is not appended to f->request any more: keeping
	 * it there doubled every upload's heap footprint (see the
	 * single-buffer comment in setup). */
	int req_total = f->req_len + (int)f->h2_postlen;
	int round_start = f->req_sent;
	int ret;

	if (from_drain)
		f->tx_drain_rounds++;
	else
		f->tx_poll_rounds++;
	if (f->tx_progress_cs == 0)
		f->tx_progress_cs = ks_now_cs();
	if (!from_drain && f->req_sent > f->req_len)
		https_report_upload(f, (size_t)(f->req_sent - f->req_len));

	while (f->req_sent < req_total) {
		const char *src;
		int avail;

		if (f->req_sent - round_start >= HTTPS_SEND_ROUND_MAX)
			return 0;
		if (f->req_sent < f->req_len) {
			src = f->request + f->req_sent;
			avail = f->req_len - f->req_sent;
		} else {
			src = f->h2_post + (f->req_sent - f->req_len);
			avail = req_total - f->req_sent;
		}
		if (f->plain) {
			ret = ks_send(f->sock, src, avail, 0);
			/* The transmit buffer filling up is normal on a
			 * ColibriOS socket; come back next round rather than
			 * spinning on the syscall. */
			if (ret < 0 && nsk_neterr == KE_WOULDBLOCK) {
				f->tx_full++;
				if (https_send_peer_gone(f))
					goto peer_gone;
				return 0;
			}
			/* socket_send_tcp reports the bytes it took into the
			 * ring AND the socket's errorcode separately, so a
			 * positive count does not mean the connection is
			 * alive -- while the connect is still in flight the
			 * ring accepts everything. Check the errno, not the
			 * count. */
			if (nsk_neterr != 0 && nsk_neterr != KE_WOULDBLOCK) {
				if (from_drain)
					return 0;
				{ char b[64]; sprintf(b, "%s send err %d\n",
					SCH(f), nsk_neterr); nsk_log(b); }
				if (https_retry_stale(f))
					return 0;
				https_error(f, "send failed");
				return 0;
			}
		} else {
			ret = nsk_ssl_write(f->ssl,
				(const unsigned char *)src, avail);
			if (ret == MBEDTLS_ERR_SSL_WANT_READ ||
			    ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
				f->tx_full++;
				if (https_send_peer_gone(f))
					goto peer_gone;
				return 0;
			}
		}
		/* 0 bytes taken with no error is the full-ring answer on
		 * this stack (see bio_send); retry next round rather than
		 * declaring the send failed. */
		if (ret == 0 && f->plain && nsk_neterr == 0) {
			f->tx_full++;
			if (https_send_peer_gone(f))
				goto peer_gone;
			return 0;
		}
		if (ret <= 0) {
			if (from_drain)
				return 0;
			if (https_retry_stale(f))
				return 0;
			https_error(f, f->plain ? "send failed"
						: "TLS write failed");
			return 0;
		}
		f->req_sent += ret;
		f->tx_progress_cs = ks_now_cs();
		if (f->req_sent > f->req_len)
			https_report_upload(f,
				(size_t)(f->req_sent - f->req_len));
		if (from_drain) {
			f->tx_drain_bytes += (unsigned long)ret;
			nsk_drain_bytes += (unsigned long long)ret;
		}
	}
	f->state = HS_RECV;
	return 1;

peer_gone:
	{
		char b[320];
		snprintf(b, sizeof b,
			 "SENDDEAD %s sent=%d/%d stalled=%ums full=%u "
			 "reused=%d %s %.160s\n",
			 SCH(f), f->req_sent, req_total,
			 (ks_now_cs() - f->tx_progress_cs) * 10u, f->tx_full,
			 f->reused ? 1 : 0,
			 from_drain ? "(drain, poll acts)" :
			 f->retried_stale ? "giving up" : "redialling",
			 f->url_string ? f->url_string : "");
		nsk_log(b);
	}
	if (from_drain) {
		f->tx_peer_gone = 1;
		return 0;
	}
	/* The server closed before it had the request, so nothing was
	 * acted on: one fresh connection and the request from byte 0
	 * (https_restart resets req_sent). Pooled or not -- a brand-new
	 * connection died this way too. */
	if (!f->retried_stale && https_restart(f))
		return 0;
	https_error(f, "connection closed during upload");
	return 0;
}

/*
 * The same thing for HTTP/1.1 and plain HTTP.
 *
 * https_drain_conns() above walks h2_conns[] and nothing else, so a site that
 * never negotiated h2 got no drain at all: on 2026-09-01 gitea (bare HTTP/1.1)
 * pulled 11 KB of its 1088 KB through the drain while tv.apple.com pulled
 * 1244 KB of 4442 KB. Fourteen avatar fetches sat unread across an 8.2s module
 * link, and the peers' windows closed behind them.
 *
 * What makes the h2 drain safe is that nghttp2 buffers into its session and
 * calls nothing back; the fetch only completes from h2_pump(), under the
 * fetcher poll, with the core in a state that can take a callback. The h1
 * equivalent has to preserve exactly that property, so this reads into
 * f->resp and STOPS. It does not run https_stream_step() (which delivers
 * partial bodies to a streaming XHR), does not test the framing, does not
 * move the state to HS_EMIT and does not raise https_error(). Errors and EOF
 * are simply left on the socket: mbedtls_ssl_read() and ks_recv() both report
 * them again on the next call, so HS_RECV in https_step() sees an unchanged
 * situation a poll later and handles it the way it always has.
 *
 * The stall watchdog needs no teaching either -- it counts progress as
 * `resp_len != last_len`, and these bytes land in resp_len.
 */
static void https_drain_h1(void)
{
	static unsigned char tmp[4096];
	struct https_fetch *f;

	for (f = https_head->next; f != NULL; f = f->next) {
		int budget = 32;

		if (f->dead || f->finished || f->abort)
			continue;

		/* A fetch that has not connected yet is invisible to the
		 * loop below -- it has no socket to read and no request in
		 * flight -- so on a page that never returns to the event
		 * loop it simply never starts. ibm.com: a 16.6 s
		 * DOMContentLoaded handler and the re-boxes its own
		 * measuring forced, and in that whole window the fetcher
		 * was polled ONCE (the DNS answer). Its AEM image script
		 * gives its probe 8 s (AbortSignal.timeout), so all eight
		 * died with `tx=0/2797` -- not one byte sent -- and the
		 * page fell back to URLs IBM answers 404 to. The cards had
		 * no pictures.
		 *
		 * Dial, handshake and send are as callback-free as the
		 * read below, given three guards: no h2 attach (that ends
		 * in h2_pump, which delivers), no falling into HS_RECV
		 * (which emits), and https_error() parked in deferred_err
		 * for the next poll to raise. */
		if (f->state == HS_INIT || f->state == HS_RESOLVE ||
		    f->state == HS_CONNECT || f->state == HS_TUNNEL ||
		    f->state == HS_HANDSHAKE) {
			int steps = 4;

			nsk_drain_dial = true;
			while (steps-- > 0 && !f->dead && !f->finished &&
			       f->deferred_err == NULL &&
			       (f->state == HS_INIT ||
				f->state == HS_RESOLVE ||
				f->state == HS_CONNECT ||
				f->state == HS_TUNNEL ||
				f->state == HS_HANDSHAKE)) {
				enum https_state was = f->state;

				https_step(f);
				if (f->state == was)
					break;	/* waiting on the wire */
			}
			nsk_drain_dial = false;
			{ static int budget = 30;
			  if (budget > 0) { budget--; char b[140];
				snprintf(b, sizeof(b),
					 "NETDIAL drain st=%d err=%.24s %.60s\n",
					 (int) f->state,
					 f->deferred_err ? f->deferred_err : "-",
					 f->host ? f->host : "?");
				nsk_log(b); } }
		}

		if (f->is_h2)
			continue;
		if (f->plain ? (f->sock <= 0) : (f->ssl == NULL))
			continue;

		/* The request side. This drain used to read and nothing else,
		 * so an upload lived only in the fetcher poll -- and on a page
		 * whose timers cost hundreds of ms each that poll comes round
		 * every few SECONDS (see nsk_ws_pump). speedtest.net's upload
		 * stage: four 25 MB POSTs pushed 100-165 KB each in 19.5 s
		 * (NETFETCH tx=98966/25000662), 0.2 Mbps against a 12.8 Mbps
		 * download that the read side of this very drain was carrying.
		 * Pushing here is as callback-free as reading: it only moves
		 * req_sent, and the state change to HS_RECV is one the poll
		 * makes itself. Errors stay on the socket for the poll. */
		if (f->state == HS_SEND) {
			if (!f->tx_peer_gone)	/* else: the poll's to act on */
				https_send_step(f, 1);
			continue;
		}
		if (f->state != HS_RECV)
			continue;

		while (budget-- > 0) {
			int ret;

			if (f->plain) {
				ret = ks_recv(f->sock, tmp, sizeof(tmp),
					      KMSG_DONTWAIT);
				tls_recv_acct(ret);
				if (ret < 0 && nsk_neterr == KE_WOULDBLOCK)
					break;
			} else {
				ret = nsk_ssl_read(f->ssl, tmp,
						       sizeof(tmp));
				if (ret == MBEDTLS_ERR_SSL_WANT_READ ||
				    ret == MBEDTLS_ERR_SSL_WANT_WRITE)
					break;
			}

			/* EOF, close-notify or a hard error: leave it exactly
			 * where it is for https_step() to interpret. */
			if (ret <= 0)
				break;

			if (!resp_append(f, tmp, (size_t) ret)) {
				/* Out of memory is https_step()'s to report;
				 * dropping bytes here would corrupt the body,
				 * so stop and let the next poll read the rest
				 * (and fail there if it must). */
				break;
			}
			nsk_drain_bytes += (unsigned long long) ret;
		}
	}
}

/* exported interface documented in https_kolibri.h */
void nsk_net_drain_maybe(void)
{
	static int draining;
	static unsigned int last_cs;
	unsigned int now;

	/* Never while the fetcher poll (or another drain) is on the stack:
	 * h2_pump() and https_emit() are using the same sessions. */
	if (draining || https_in_poll > 0)
		return;
	if (!nsoption_bool(net_drain))
		return;
	now = ks_now_cs();
	if (now - last_cs < 3)		/* at most every ~30ms */
		return;
	last_cs = now;
	draining = 1;
	nsk_drain_calls++;
	{
		uint64_t nt0 = nsk_prof_now();

		https_drain_conns();
		https_drain_h1();
		nsk_netcpu_add(NSK_NETCPU_DRAIN, nt0);
		/* Which load phase the drain ran inside (DRAINPH). */
		if (nsk_load_running)
			nsk_drain_phase_ns[nsk_load_cur] +=
				nsk_prof_now() - nt0;
	}
	draining = 0;
}

/* For the NETIDLE line. */
void nsk_net_drain_counters(unsigned int *calls, unsigned long long *bytes)
{
	*calls = nsk_drain_calls;
	*bytes = nsk_drain_bytes;
}

/* ---- per-fetch state machine (one step per poll) ------------------------ */

/*
 * A connection taken from the keep-alive pool may have been closed by the
 * server between being parked and being reused; that shows up as a failed
 * write, or a clean EOF before any response byte. Neither is a real error --
 * throw the connection away and start the fetch over on a fresh socket.
 *
 * Only ever done once per fetch, and only for a reused connection, so a
 * genuinely broken server still fails instead of looping.
 *
 * \return true if the fetch was rewound (caller should return immediately)
 */
/**
 * Start this fetch again from scratch on a fresh connection.
 *
 * Once only (`retried_stale`). Everything the first attempt
 * accumulated is dropped -- headers, body, stream -- so the retry
 * cannot splice onto a partial response.
 */
static bool https_restart(struct https_fetch *f)
{
	if (f->retried_stale)
		return false;

	/* Streaming has begun: the core already holds this response's
	 * headers (and maybe part of its body). A second attempt would
	 * deliver both again on top of them -- a duplicated header set and
	 * a body restarting at byte 0 inside a half-sent one. Every caller
	 * turns a refusal into an error, which is the honest outcome. This
	 * covers the h2 paths that reach here through https_retry_stale()
	 * (dead shared connection, the stall watchdog) as well as
	 * h2_truncated(). */
	if (f->stream_state == 1)
		return false;

	/* Let go of the shared connection: it is dead, and the redial
	 * renegotiates ALPN on a fresh socket. Other fetches still attached
	 * will notice hc->dead on their next pump and redial too. */
	if (f->h2c != NULL) {
		f->h2c->dead = true;
		h2_conn_detach(f->h2c, f);
		if (f->h2c->refs == 0)
			h2_conn_destroy(f->h2c);
		f->h2c = NULL;
	}
	f->is_h2 = 0;
	f->h2_done = 0;
	f->h2_eos = 0;
	f->h2_hdr_len = 0;
	f->h2_streamid = 0;

	https_conn_drop(f);
	f->reused = false;
	f->retried_stale = true;
	f->req_sent = 0;
	/* The h2 data provider's offset, and (since the body left f->request)
	 * the h1 body's too via req_sent above. Without this a retried POST
	 * resumed the body mid-way and sent a request short of its own
	 * Content-Length. */
	f->h2_postoff = 0;
	f->tx_peer_gone = 0;
	f->tx_progress_cs = 0;
	f->resp_len = 0;
	f->body_end = 0;
	f->no_reuse = false;
	/* A fresh response decides afresh whether it streams; a streamed
	 * first attempt must not have the retry start mid-body. */
	f->stream_state = 0;
	f->stream_sent = 0;
	f->stream_dropped = 0;
	f->stream_clen = 0;
	/* The second attempt has its own connect, handshake and first byte;
	 * leaving the first attempt's marks made `wait=` in NETFETCH subtract
	 * a later t_ready from an earlier t_firstbyte and print
	 * `wait=4294966486`. t_start_cs stays, so `ms=` still covers the whole
	 * affair including the retry, which is what the page actually paid. */
	f->t_connect_cs = 0;
	f->t_ready_cs = 0;
	f->t_firstbyte_cs = 0;
	f->state = HS_INIT;
	return true;
}

/**
 * The pooled connection turned out to be dead before it answered.
 *
 * Only worth retrying when the connection was adopted from the
 * pool: on a freshly dialled one a failure is a real failure.
 */
static bool https_retry_stale(struct https_fetch *f)
{
	if (!f->reused || f->retried_stale)
		return false;

	nsk_log(f->plain ? "HTTP pooled conn was dead, redialling\n"
			 : "HTTPS pooled conn was dead, redialling\n");

	return https_restart(f);
}

/* Where the socket goes: the proxy when there is one, else the origin. */
#define DIAL_HOST(f) ((f)->px != NULL ? (f)->px->host : (f)->host)
#define DIAL_PORT(f) ((f)->px != NULL ? (f)->px->port : (f)->port)

/**
 * HS_TUNNEL: push the CONNECT out, then read the proxy's answer.
 *
 * \return 1 once the tunnel is open, 0 while waiting on the wire, -1 after
 *         reporting the failure.
 */
static int https_tunnel_step(struct https_fetch *f)
{
	int ret, status, hlen;

	if (f->px_off < f->px_len) {
		ret = ks_send(f->sock, f->px_buf + f->px_off,
			      f->px_len - f->px_off, 0);
		if (ret < 0) {
			if (nsk_neterr == KE_WOULDBLOCK)
				return 0;
			https_error(f, "Proxy connection failed");
			return -1;
		}
		f->px_off += ret;
		if (f->px_off < f->px_len)
			return 0;
		/* The buffer now collects the answer. px_off is parked past
		 * anything px_len can reach (it stops at sizeof - 1): left at
		 * the request's length, a partial answer longer than the
		 * request re-entered this branch and was sent back to the
		 * proxy. */
		f->px_len = 0;
		f->px_off = (int) sizeof(f->px_buf);
	}

	for (;;) {
		ret = ks_recv(f->sock, f->px_buf + f->px_len,
			      (int)sizeof(f->px_buf) - 1 - f->px_len,
			      KMSG_DONTWAIT);
		if (ret < 0 && nsk_neterr == KE_WOULDBLOCK)
			break;
		if (ret <= 0) {
			https_error(f, "Proxy closed the connection");
			return -1;
		}
		f->px_len += ret;
		hlen = nsk_proxy_reply(f->px_buf, f->px_len,
				       (int)sizeof(f->px_buf) - 1, &status);
		if (hlen < 0) {
			https_error(f, "Bad answer from proxy");
			return -1;
		}
		if (hlen == 0)
			continue;

		{ char b[160]; snprintf(b, sizeof(b),
			"PROXY CONNECT %.60s:%s -> %d\n",
			f->host, f->port, status); nsk_log(b); }
		if (status == 407) {
			https_error(f, f->px->auth[0] != '\0'
				? "Proxy rejected the user/password from network.ini"
				: "Proxy wants a user/password (network.ini [proxy])");
			return -1;
		}
		if (status < 200 || status > 299) {
			snprintf(f->errbuf, sizeof(f->errbuf),
				 "Proxy refused the tunnel (%d)", status);
			https_error(f, f->errbuf);
			return -1;
		}
		/* Bytes past the proxy's own header would be the server
		 * talking before our ClientHello: whatever that is, not TLS. */
		if (hlen != f->px_len) {
			https_error(f, "Bad answer from proxy");
			return -1;
		}
		return 1;
	}

	if (f->t_connect_cs != 0 &&
	    (ks_now_cs() - f->t_connect_cs) > HTTPS_HANDSHAKE_CS) {
		https_error(f, "Proxy did not answer CONNECT");
		return -1;
	}
	return 0;
}

static void https_step(struct https_fetch *f)
{
	int ret;

	if (f->state == HS_RESOLVE) {
		switch (nsk_adns_poll(&f->adns, DIAL_HOST(f), DIAL_PORT(f))) {
		case 0:
			return;		/* still waiting on the wire */
		case 1:
			/* Prime the shared cache too: the fetches parked in
			 * the dial-wait below get their hit without sending
			 * a duplicate query. */
			nsk_dnspos_put(DIAL_HOST(f), DIAL_PORT(f),
				       f->adns.raddr, f->adns.raddrlen);
			f->state = HS_INIT;
			break;		/* fall into HS_INIT and dial NOW */
		default:
			nsk_deadhost_note(f->host, f->port, true);
			https_error(f, "DNS resolution failed");
			return;
		}
	}

	if (f->state == HS_INIT) {
		if (!f->plain && tls_global_init() != 0) {
			https_error(f, "TLS init failed"); return; }

		/* An already-open connection to this origin skips DNS, the TCP
		 * handshake and the TLS handshake entirely. */
		if (f->t_start_cs == 0)
			f->t_start_cs = ks_now_cs();

		/* A live h2 connection to this origin takes another stream --
		 * no socket, no handshake, no round trips at all. This is the
		 * multiplexing that lets one connection serve a whole page
		 * instead of one per subresource. */
		/* Not under the drain: attaching to a live session ends in
		 * h2_pump(), which delivers. The poll does this one. */
		if (!f->retried_stale && !f->plain && !nsk_drain_dial) {
			struct h2_conn *hc = h2_conn_find(f);

			if (hc != NULL) {
				f->h2c = hc;
				f->is_h2 = 1;
				f->reused = true;
				/* t_connect_cs stays 0: the aggregate counts
				 * this as a reuse, with no connect and no
				 * handshake to attribute. */
				f->t_ready_cs = ks_now_cs();

				if (h2_submit(f) != 0) {
					/* GOAWAY that surfaced after we picked
					 * this connection. Redial fresh. */
					nsk_log("HTTPS h2 conn refused stream,"
						" redialling\n");
					if (https_retry_stale(f))
						return;
					https_error(f, "h2 submit failed");
					return;
				}

				{ char b[128]; snprintf(b, sizeof(b),
					"HTTPS h2 share conn %.60s:%s streams=%d\n",
					f->host, f->port, hc->nstreams);
				  nsk_log(b); }

				f->state = HS_H2;
				h2_pump(f);
				return;
			}
		}

		/* Somebody else is already handshaking to this origin: wait for
		 * their connection instead of dialling a second one.
		 *
		 * A connection only becomes findable once its handshake
		 * finishes, so at the start of a page the concurrent fetches to
		 * one host all missed and each dug its own -- six connects to
		 * assets.habr.com in a row, sharing only starting long after.
		 * That is ~3 handshakes per host where 1 will do, and a
		 * handshake is 7.5 s of waiting here. */
		/* Plain fetches never wait here: the point of the wait is to
		 * share ONE handshake, and there is no handshake to share --
		 * a second TCP connect is cheap and parallelism is worth
		 * more. HS_HANDSHAKE is also a state they never enter, so the
		 * scan below could only ever match a TLS peer. */
		if (!f->retried_stale && !f->plain &&
		    f->host != NULL && f->port != NULL) {
			struct https_fetch *g;
			bool dialling = false;

			for (g = https_head->next; g != NULL; g = g->next) {
				if (g == f || g->dead || g->finished)
					continue;
				if (g->state != HS_HANDSHAKE &&
				    g->state != HS_TUNNEL &&
				    g->state != HS_CONNECT &&
				    g->state != HS_RESOLVE)
					continue;	/* not actually dialling */
				if (g->pol.force_h1 != f->pol.force_h1)
					continue;
				if (g->host == NULL || g->port == NULL)
					continue;
				if (strcmp(g->host, f->host) != 0 ||
				    strcmp(g->port, f->port) != 0)
					continue;
				dialling = true;
				break;
			}

			if (dialling) {
				unsigned int now = ks_now_cs();

				if (f->t_defer_cs == 0)
					f->t_defer_cs = now;

				/* Bounded: if their handshake dies, or the
				 * origin turns out to be HTTP/1.1 (where there
				 * is nothing to share), stop waiting and dial. */
				if ((now - f->t_defer_cs) < HTTPS_DIAL_WAIT_CS) {
					/* Not a stall: we are making progress by
					 * NOT adding a redundant handshake. */
					f->last_progress_cs = now;
					return;
				}
			}
		}

		if (!f->retried_stale && https_pool_take(f)) {
			/* No connect and no handshake: t_connect_cs stays 0,
			 * which is how the aggregate counts a pooled reuse. */
			f->t_ready_cs = ks_now_cs();
			f->state = HS_SEND;
			goto sending;
		}

		/* A host that just failed to resolve is not asked again for
		 * the TTL. POSTs are exempt: they are user actions, and
		 * refusing a form submit on the strength of a failed image
		 * fetch is not acceptable.
		 *
		 * Document loads are exempt for the same reason, and it is not
		 * a hypothetical one: bbc.com's bootstrap XHRs
		 * www.bbc.co.uk/userinfo, that fetch handshook and then went
		 * quiet until the 20s setup watchdog killed it, and the page
		 * reacted by location.replace()ing to www.bbc.co.uk -- which
		 * this check then refused instantly, on the strength of the
		 * very failure that caused the navigation. The user got an
		 * error page for a host the browser never dialled.
		 *
		 * The cache is there so a page with thirty references to one
		 * dead host pays the setup timeout once. A navigation is a
		 * single fetch and the only thing on screen: paying the
		 * timeout for it is exactly right.
		 *
		 * Sub-resources of the document's own origin are exempt for
		 * the same reason. The cache's premise -- one timeout, for a
		 * host the page can live without -- does not hold for the
		 * origin the document came from: those files ARE the page.
		 * weather.com showed the whole failure mode. The wire went
		 * quiet for a few seconds, three _next/static chunk fetches
		 * timed out, that put weather.com in the cache, and the five
		 * remaining chunks were refused without a single SYN -- by
		 * which point the wire was back and the address still in the
		 * dial cache below. webpack called .call() on the modules
		 * that never arrived and the site painted its own "This page
		 * couldn't load" over a document that had loaded fine.
		 * Re-dialling our own origin per chunk is the cheaper
		 * mistake. Everything third-party stays behind the cache. */
		if (f->h2_method != NULL && strcmp(f->h2_method, "POST") != 0 &&
		    !f->navigation) {
			bool dns_failed = true;

			if (nsk_deadhost_check(f->host, f->port, &dns_failed)) {
				/* Derived from the Referer the core built, so
				 * a page that suppresses it falls back to the
				 * old behaviour rather than to a wrong one. */
				bool own = (f->sf.site != NULL &&
					    strcmp(f->sf.site,
						   "same-origin") == 0);

				{ char b[128]; snprintf(b, sizeof(b),
					"DNSNEG %s %.60s:%s dns=%d\n",
					own ? "spare" : "skip",
					f->host ? f->host : "?",
					f->port ? f->port : "?",
					(int)dns_failed); nsk_log(b); }

				if (!own) {
					f->refused_by_deadhost = true;
					https_error(f, dns_failed
						? "DNS resolution failed"
						: "Host did not respond");
					return;
				}
			}
		}

		{
			unsigned char addr[NSK_DNSPOS_ADDRMAX];
			unsigned char ip[4];
			int addrlen = 0;

			if (f->adns.done == 1) {
				/* Just resolved, in HS_RESOLVE above. Taken
				 * from the fetch, not the shared cache: the
				 * cache slot could already be evicted by a
				 * page resolving more hosts than it has
				 * slots. */
				memcpy(addr, f->adns.raddr, f->adns.raddrlen);
				addrlen = f->adns.raddrlen;
			} else if (nsk_dns_ip4_literal(DIAL_HOST(f), ip)) {
				/* 10.0.2.2 and friends: nothing to resolve,
				 * nothing worth a cache slot. */
				addrlen = nsk_adns_sockaddr(addr, ip, DIAL_PORT(f));
				if (addrlen == 0) {
					https_error(f, "bad port"); return; }
			} else if (nsk_dnspos_get(DIAL_HOST(f), DIAL_PORT(f),
						  addr, &addrlen)) {
				{ char b[128]; snprintf(b, sizeof(b),
					"%s addr-cache %.60s:%s\n", SCH(f),
					DIAL_HOST(f), DIAL_PORT(f)); nsk_log(b); }
			} else {
				{ char b[128]; snprintf(b, sizeof(b),
					"%s resolve %.60s:%s\n", SCH(f),
					DIAL_HOST(f), DIAL_PORT(f)); nsk_log(b); }

				if (nsk_adns_begin(&f->adns, DIAL_HOST(f)) != 0) {
					nsk_deadhost_note(f->host, f->port,
							  true);
					https_error(f, "DNS resolution failed");
					return;
				}
				f->state = HS_RESOLVE;
				return;
			}

			f->sock = ks_socket(KAF_INET,
					    KSOCK_STREAM | (int)KSO_NONBLOCK,
					    KIPPROTO_TCP);
			if (f->sock < 0) {
				https_error(f, "socket() failed"); return; }

			/* Kept for the completion probe in HS_CONNECT. */
			memcpy(f->conn_addr, addr, f->conn_addrlen = addrlen);
			ret = ks_connect(f->sock, addr, addrlen);
		}
		/* EINPROGRESS is the normal answer now: the SYN is out and
		 * the kernel finishes the handshake in the background. Wait
		 * for it in HS_CONNECT rather than pressing on -- data
		 * written to a connecting socket is happily buffered in the
		 * send ring, so pressing on would hide a dead peer until the
		 * response-side watchdog fired, and that is twenty seconds
		 * of an active fetch slot per unreachable endpoint. */
		if (ret != 0 && (nsk_neterr == KE_INPROGRESS ||
				 nsk_neterr == KE_ALREADY)) {
			f->t_dial_cs = ks_now_cs();
			f->state = HS_CONNECT;
			return;
		}
		if (ret != 0 && nsk_neterr != 0 && nsk_neterr != KE_ISCONN) {
			char b[64]; sprintf(b, "%s connect err %d\n",
				SCH(f), nsk_neterr); nsk_log(b);
			https_error(f, "TCP connect failed");
			return;
		}
		f->t_connect_cs = ks_now_cs();
		goto established;
	}

	if (f->state == HS_CONNECT) {
		/* Re-issuing connect() is the one side-effect-free way to ask
		 * the kernel whether this socket is up: socket_connect()
		 * answers EALREADY from its SS_ISCONNECTING check and EISCONN
		 * from tcp_connect()'s first test, both before anything is
		 * touched. A third answer is informative too -- EINPROGRESS
		 * means the socket was NOT connecting any more, i.e. the
		 * attempt died and we just dialled again, so treat it as the
		 * failure it reports rather than waiting out the clock. */
		ret = ks_connect(f->sock, f->conn_addr, f->conn_addrlen);

		if (ret == 0 || nsk_neterr == KE_ISCONN) {
			f->t_connect_cs = ks_now_cs();
			goto established;
		}

		if (nsk_neterr == KE_ALREADY) {
			if ((ks_now_cs() - f->t_dial_cs) >
			    (f->navigation ? HTTPS_CONNECT_NAV_CS
					   : HTTPS_CONNECT_CS)) {
				char b[96]; sprintf(b,
					"%s connect timeout %.50s:%s\n",
					SCH(f), f->host ? f->host : "?",
					f->port ? f->port : "?");
				nsk_log(b);
				https_error(f, "TCP connect timed out");
			}
			return;		/* still dialling */
		}

		{ char b[64]; sprintf(b, "%s connect err %d\n",
			SCH(f), nsk_neterr); nsk_log(b); }
		https_error(f, "TCP connect failed");
		return;
	}

	if (f->state == HS_INIT) {
established:

		/* Plain: the socket IS the transport. No setup, no
		 * handshake, no ALPN -- straight to the request. */
		if (f->plain) {
			nsk_log(f->px ? "HTTP connected to proxy\n"
				      : "HTTP connected\n");
			f->t_ready_cs = f->t_connect_cs;
			f->state = HS_SEND;
			goto sending;
		}

		if (f->px != NULL) {
			f->px_len = nsk_proxy_connect_req(f->px, f->px_buf,
					(int)sizeof(f->px_buf), f->host, f->port);
			f->px_off = 0;
			if (f->px_len < 0) {
				https_error(f, "Proxy request too long");
				return;
			}
			f->state = HS_TUNNEL;
		} else {
			/* Reached from HS_CONNECT by goto: without this the
			 * TLS setup below never runs and every direct
			 * https:// fetch spins on EISCONN until STALL. */
			f->state = HS_INIT;
		}
	}

	if (f->state == HS_TUNNEL) {
		if (https_tunnel_step(f) <= 0)
			return;
		f->state = HS_INIT;	/* tunnel up: TLS setup below */
	}

	if (f->state == HS_INIT) {
		nsk_log(f->px ? "HTTPS tunnel open, handshake...\n"
			      : "HTTPS connected, handshake...\n");

		f->ssl = calloc(1, sizeof(*f->ssl));
		if (f->ssl == NULL) { https_error(f, "Out of memory"); return; }
		mbedtls_ssl_init(f->ssl);
		if (mbedtls_ssl_setup(f->ssl,
				f->pol.force_h1 ? &g_conf_h1 : &g_conf) != 0) {
			https_error(f, "ssl_setup failed"); return; }
		mbedtls_ssl_set_hostname(f->ssl, f->host);
		mbedtls_ssl_set_bio(f->ssl, f, bio_send, bio_recv, NULL);
		/* A remembered session makes this an abbreviated handshake:
		 * no ECDHE, no certificate chain. See tls_sess_save(). */
		tls_sess_offer(f);
		f->state = HS_HANDSHAKE;
	}

	if (f->state == HS_HANDSHAKE) {
		uint64_t t0 = nsk_prof_begin();
		uint64_t nt0 = nsk_prof_now();
		ret = mbedtls_ssl_handshake(f->ssl);
		nsk_netcpu_add(NSK_NETCPU_HS, nt0);
		nsk_netcpu_hs_n++;
		nsk_prof_end(NSK_PROF_TLS_HS, t0);
		if (ret == MBEDTLS_ERR_SSL_WANT_READ ||
		    ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
			if (f->t_connect_cs != 0 &&
			    (ks_now_cs() - f->t_connect_cs) >
					HTTPS_HANDSHAKE_CS) {
				char b[128];

				snprintf(b, sizeof b,
					 "HTTPS handshake timeout state=%d "
					 "%.50s:%s\n",
					 f->ssl != NULL ? f->ssl->state : -1,
					 f->host ? f->host : "?",
					 f->port ? f->port : "?");
				nsk_log(b);
				/* ClientHello went out and not one byte of
				 * ServerHello came back: a lost segment on a
				 * fresh socket, not a dead host. The first
				 * search of a session to lite.duckduckgo.com
				 * died here at 8s every time while a manual
				 * retry went straight through. Redial once. */
				if (f->ssl != NULL &&
				    f->ssl->state <= MBEDTLS_SSL_SERVER_HELLO &&
				    https_restart(f)) {
					nsk_log("HTTPS handshake silent, redialling\n");
					return;
				}
				https_error(f, "TLS handshake timed out");
			}
			return;
		}
		if (ret != 0) {
			/* The bare code was never enough to act on: the same
			 * -0x7780 covers "server hated our ClientHello",
			 * "server hated our resumption offer" and "server hung
			 * up mid-flight". Log what actually happened -- the
			 * mbedTLS message, the handshake state we died in, the
			 * peer, and for a fatal alert the level/description the
			 * server sent, which is the only field that says WHY. */
			char b[320];
			char err[128];

			err[0] = '\0';
			mbedtls_strerror(ret, err, sizeof(err));

			if (ret == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE) {
				snprintf(b, sizeof(b),
					"HTTPS handshake fail -0x%x [%s] "
					"state=%d host=%s sess=%d "
					"alert level=%u desc=%u\n",
					-ret, err, f->ssl->state,
					f->host ? f->host : "?",
					f->sess_offered ? 1 : 0,
					(unsigned) f->ssl->in_msg[0],
					(unsigned) f->ssl->in_msg[1]);
			} else {
				snprintf(b, sizeof(b),
					"HTTPS handshake fail -0x%x [%s] "
					"state=%d host=%s sess=%d\n",
					-ret, err, f->ssl->state,
					f->host ? f->host : "?",
					f->sess_offered ? 1 : 0);
			}
			nsk_log(b);

			/* Put the code on the error page too, so a screenshot
			 * is diagnostic without NSDBG.TXT. */
			snprintf(f->errbuf, sizeof(f->errbuf),
				 "TLS handshake failed (-0x%x %s)", -ret, err);
			https_error(f, f->errbuf);
			return;
		}
		/* Did the server accept the session we offered?
		 *
		 * Not by comparing session ids: with ticket-based resumption
		 * the id is empty on both sides, so an id compare reports every
		 * handshake as full. An abbreviated handshake skips the
		 * Certificate message instead, so no peer certificate is the
		 * reliable signal. */
		{
			const char *kind;

			if (mbedtls_ssl_get_peer_cert(f->ssl) == NULL)
				kind = "RESUMED";
			else
				kind = f->sess_offered ? "full (offer refused)"
						       : "full";

			{ const char *cs = mbedtls_ssl_get_ciphersuite(f->ssl);
			  char b[160]; snprintf(b, sizeof(b),
				"HTTPS handshake ok [%s] %s %.60s\n", kind,
				mbedtls_ssl_get_version(f->ssl),
				cs ? cs : "?"); nsk_log(b); }
		}
		f->t_ready_cs = ks_now_cs();
		tls_sess_save(f);	/* remember for the next connection */
		{
			const char *alp = mbedtls_ssl_get_alpn_protocol(f->ssl);
			if (alp != NULL && strcmp(alp, "h2") == 0) {
				nsk_log("HTTPS ALPN=h2, using nghttp2\n");
				if (h2_begin(f) != 0) {
					https_error(f, "h2 session init failed");
					return;
				}
				f->is_h2 = 1;
				f->state = HS_H2;
			} else {
				{ char b[48]; sprintf(b, "HTTPS ALPN=%s (h1.1)\n",
					alp ? alp : "(none)"); nsk_log(b); }
				f->state = HS_SEND;
			}
		}
	}

	if (f->state == HS_H2) {
		h2_pump(f);
		return;
	}

sending:
	if (f->state == HS_SEND) {
		/* The drain found the peer gone but may not act on it (no
		 * callbacks from there); the same round under the poll may:
		 * running it again re-probes and takes the peer_gone path
		 * with from_drain=0. */
		f->tx_peer_gone = 0;
		/* Shared with https_drain_h1(); see https_send_step(). A
		 * round that stops short (ring full, error, stale-retry)
		 * leaves the state alone and the next poll resumes. */
		if (!https_send_step(f, 0))
			return;
	}

	/* The request is out; reading it back is what emits, so that is
	 * the poll's half. The drain's own read loop picks the bytes up
	 * meanwhile -- HS_RECV is a state it already handles. */
	if (nsk_drain_dial)
		return;

	if (f->state == HS_RECV) {
		unsigned char tmp[4096];
		/* Bounded reads per poll so the UI keeps ticking -- but see
		 * h2_pump(): polls are far rarer than the 10ms schedule
		 * suggests, so too small a budget is a hard throughput cap. */
		int budget = 64;
		while (budget-- > 0) {
			uint64_t t0 = nsk_prof_begin();
			uint64_t nt0 = nsk_prof_now();
			if (f->plain) {
				ret = ks_recv(f->sock, tmp, sizeof(tmp),
					      KMSG_DONTWAIT);
				tls_recv_acct(ret);
				nsk_netcpu_add(NSK_NETCPU_RD, nt0);
				nsk_prof_end(NSK_PROF_TLS_READ, t0);
				if (ret < 0 && nsk_neterr == KE_WOULDBLOCK) {
					nsk_prof_end(NSK_PROF_TLS_READ_IDLE, t0);
					break;
				}
				/* A read error on a bare socket is the same
				 * event as a TLS read error: fall through to
				 * the shared handling below by mapping it
				 * onto the negative/zero cases it already
				 * knows. ks_recv returns 0 only at EOF. */
			} else {
				ret = nsk_ssl_read(f->ssl, tmp,
						       sizeof(tmp));
				nsk_netcpu_add(NSK_NETCPU_RD, nt0);
				nsk_prof_end(NSK_PROF_TLS_READ, t0);
				if (ret == MBEDTLS_ERR_SSL_WANT_READ ||
				    ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
					nsk_prof_end(NSK_PROF_TLS_READ_IDLE, t0);
					break;	/* framing check, then next poll */
				}
			}
			if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || ret == 0) {
				/* A pooled connection the server had already timed
				   out closes here without a byte of reply; that is
				   not an error, just a lost race -- redial. */
				if (f->resp_len == 0 && https_retry_stale(f))
					return;
				f->no_reuse = true;
				f->state = HS_EMIT; break;
			}
			if (ret < 0) {
				/* connection reset etc.: if we have a full-looking
				   response deliver it, otherwise error out. */
				if (f->resp_len == 0 && https_retry_stale(f))
					return;
				f->no_reuse = true;
				/* A live stream drops what it delivered, so an
				 * empty resp there still means "had a body". */
				if (f->resp_len > 0 || f->stream_state == 1) {
					f->state = HS_EMIT; break;
				}
				https_error(f, f->plain ? "recv failed"
							: "TLS read failed");
				return;
			}
			if (!resp_append(f, tmp, ret)) { https_error(f, "Out of memory"); return; }
		}

		/* With keep-alive the server will not close to mark the end, so
		   stop as soon as the framing says we have it all -- otherwise
		   we would sit here until the stall watchdog fired.

		   Checked once per poll, NOT after every read: until the end of
		   a chunked body arrives, nsk_framing_scan() re-walks the whole
		   buffer from the start, so a per-read check would be quadratic
		   in the body size (and with gzip on, most text resources come
		   back chunked). Once Content-Length is known the cached
		   f->body_end makes this O(1) either way. The WANT_READ exit
		   above funnels through here too: the common end of a response
		   is exactly "everything arrived, then the socket went quiet",
		   and returning early on WANT_READ would leave the completed
		   response undetected until the watchdog killed the fetch. */
		https_stream_step(f);

		if (f->state != HS_EMIT && https_response_complete(f))
			f->state = HS_EMIT;
		if (f->state != HS_EMIT)
			return;   /* more next poll */
	}

	if (f->state == HS_EMIT) {
		https_emit(f);
		return;
	}
}

/* Choose an Accept header value based on the request path's file extension,
 * so sub-resources advertise the type a real browser would. Defaults to the
 * document Accept (needed for e.g. the DuckDuckGo bot-challenge bypass).
 *
 * image/avif is NOT advertised for content negotiation, and that is a
 * deliberate reversal. We CAN decode it -- content/handlers/image/avif.c on
 * libavif + dav1d -- and nothing here disables that: a URL that names the
 * format, or a server that returns image/avif regardless of what we asked
 * for, still gets decoded and drawn. What advertising it bought us was worse
 * images at a higher price: Cloudflare Images (`cf-resized:` -- ikea.com is
 * the case that showed it) answers an avif-capable Accept with a *10-bit*
 * AVIF, which the 8-bit-only dav1d built by build-dav1d.sh cannot decode at
 * all, so every photo on such a site fell back to alt text. And where it did
 * decode, an AV1 intra frame is several times the work of the JPEG the same
 * CDN would otherwise have sent. Omitting the token gets JPEG/PNG back.
 * The ".avif" row below keeps the token: there the format is already decided
 * by the URL, and a strict origin may 406 a request that does not accept it.
 *
 * image/webp is still deliberately NOT advertised, for a different and
 * unrelated reason: our libwebp mis-decodes the extended (VP8X + ICC) WebP
 * that image CDNs like OLX's ireland.apollo.olxcdn.com return -- it reports a
 * bogus 160x160 size and renders blank. Content-negotiating CDNs key off an
 * explicit "image/webp" token (apollo ignores q-values), so omitting it makes
 * them fall back to JPEG/PNG, which our libjpeg/libpng decode reliably.
 * `image/*` stays (harmless: apollo still serves JPEG without the webp token).
 *
 * Note what advertising AVIF costs: a site that was serving us JPEG will now
 * serve AV1, which is a far more expensive decode. NSK_PROF_DEC_AVIF in the
 * F12 profile is where that shows up, and nsoption enable_avif turns the
 * frame decode back off without disturbing layout. */
static const char *nsk_accept_for(const char *pathq)
{
	const char *q, *dot, *e;
	size_t i;
	static const struct { const char *ext; const char *accept; } map[] = {
		{ "avif", "image/avif,image/png,image/jpeg,image/gif,image/apng,image/svg+xml,image/*,*/*;q=0.8" },
		{ "gif",  "image/png,image/jpeg,image/gif,image/apng,image/svg+xml,image/*,*/*;q=0.8" },
		{ "webp", "image/png,image/jpeg,image/gif,image/apng,image/svg+xml,image/*,*/*;q=0.8" },
		{ "png",  "image/png,image/jpeg,image/gif,image/apng,image/svg+xml,image/*,*/*;q=0.8" },
		{ "jpg",  "image/png,image/jpeg,image/gif,image/apng,image/svg+xml,image/*,*/*;q=0.8" },
		{ "jpeg", "image/png,image/jpeg,image/gif,image/apng,image/svg+xml,image/*,*/*;q=0.8" },
		{ "bmp",  "image/png,image/jpeg,image/gif,image/apng,image/svg+xml,image/*,*/*;q=0.8" },
		{ "ico",  "image/png,image/jpeg,image/gif,image/apng,image/svg+xml,image/*,*/*;q=0.8" },
		{ "svg",  "image/png,image/jpeg,image/gif,image/apng,image/svg+xml,image/*,*/*;q=0.8" },
		{ "css",  "text/css,*/*;q=0.1" },
		{ "js",   "*/*" },
		{ "mjs",  "*/*" },
		/* Webfonts used to fall through to the document Accept, the
		 * same hotlink-looking mismatch described above -- and it
		 * would now also contradict Sec-Fetch-Dest: font. Firefox
		 * sends a wildcard Accept for fonts. */
		{ "woff2", "*/*" },
		{ "woff",  "*/*" },
		{ "ttf",   "*/*" },
		{ "otf",   "*/*" },
		{ "eot",   "*/*" },
	};

	if (pathq == NULL)
		goto document;

	/* isolate the path (drop the query) and find the last extension */
	q = strchr(pathq, '?');
	dot = NULL;
	for (e = pathq; *e != '\0' && (q == NULL || e < q); e++) {
		if (*e == '.')
			dot = e + 1;
		else if (*e == '/')
			dot = NULL;
	}
	if (dot == NULL)
		goto document;

	for (i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
		size_t el = strlen(map[i].ext);
		const char *end = dot + el;
		if (!strncasecmp(dot, map[i].ext, el) &&
		    (*end == '\0' || *end == '?' || (q != NULL && end == q)))
			return map[i].accept;
	}

document:
	return "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8";
}

/* ---- fetcher operation table -------------------------------------------- */

/*
 * Hand every socket we own back to the kernel before the process dies.
 *
 * This is not tidiness, it is survival: the kernel does NOT clean up TCP
 * sockets of a dead process. SOCKET_process_end() only zeroes SOCKET.PID and
 * calls tcp_disconnect -- the socket stays on net_sockets and SOCKET.TID still
 * names the thread that is gone. Every later segment or timer for it reaches
 * SOCKET_notify(), which fails to find the thread and takes its .error2 path
 * ("TODO: close socket!"), so the zombie is never reclaimed and the stack keeps
 * walking it. That is the ring-0 page fault we kept seeing right after
 * "Process - forced terminate", preceded by a flood of
 * "SOCKET_notify: error finding thread".
 *
 * Parked h2 connections made it reproducible rather than caused it: up to
 * H2_CONN_MAX sockets live for HTTPS_POOL_IDLE_H2_CS on top of the h1 pool, so
 * a crash mid-page abandons dozens of ESTABLISHED sockets at once instead of a
 * couple.
 *
 * Registered with atexit() because the crash path matters more than the clean
 * one: __assert_func() calls exit(), which never reaches the fetcher's
 * finalise. Only ks_close() is done here -- freeing mbedTLS/nghttp2 state while
 * unwinding from an assert buys nothing and can fault on its own.
 */
static void https_kolibri_close_all_sockets(void)
{
	int i;

	/* WebSocket sockets too: nothing else ever closed them, and on this
	 * kernel a dead process's sockets are not reclaimed. Closed, not
	 * freed -- see the ks_close()-only rule above. */
	nsk_ws_close_sockets();

	for (i = 0; i < H2_CONN_MAX; i++) {
		struct h2_conn *hc = h2_conns[i];

		if (hc == NULL)
			continue;
		h2_conns[i] = NULL;
		if (hc->sock > 0) {
			ks_close(hc->sock);
			hc->sock = -1;
		}
	}

	/* Queued for deferred destroy: unpublished, but the socket is still
	 * open and would outlive us just the same. */
	{
		struct h2_conn *q;

		for (q = h2_dead_list; q != NULL; q = q->next_dead) {
			if (q->sock > 0) {
				ks_close(q->sock);
				q->sock = -1;
			}
		}
	}

	for (i = 0; i < HTTPS_POOL_MAX; i++) {
		if (https_pool[i].sock > 0) {
			ks_close(https_pool[i].sock);
			https_pool[i].sock = -1;
		}
	}

	/* Fetches still in flight own a socket that is in neither pool. */
	if (https_head != NULL) {
		struct https_fetch *f;

		for (f = https_head->next; f != NULL; f = f->next) {
			if (f->sock > 0) {
				ks_close(f->sock);
				f->sock = -1;
			}
		}
	}
}

static bool fetch_https_kolibri_initialise(lwc_string *scheme)
{
	(void)scheme;
	https_head = calloc(1, sizeof(struct https_fetch));
	if (https_head == NULL)
		return false;
	atexit(https_kolibri_close_all_sockets);
	return true;
}

static void fetch_https_kolibri_finalise(lwc_string *scheme)
{
	(void)scheme;
	/* The orderly path can afford the full teardown (and should: it also
	 * runs the close handshake bookkeeping and frees the list). */
	nsk_ws_finalise();
	https_kolibri_close_all_sockets();
}

static bool fetch_https_kolibri_can_fetch(const struct nsurl *url)
{
	return nsurl_get_component((nsurl *)url, NSURL_SCHEME) == corestring_lwc_https;
}

static bool fetch_httpplain_kolibri_can_fetch(const struct nsurl *url)
{
	return nsurl_get_component((nsurl *)url, NSURL_SCHEME) == corestring_lwc_http;
}

static void *fetch_https_kolibri_setup(struct fetch *parent_fetch, struct nsurl *url,
		bool only_2xx, bool downgrade_tls, const char *post_urlenc,
		const struct fetch_multipart_data *post_multipart,
		const char **headers)
{
	struct https_fetch *f;
	lwc_string *host = NULL, *port = NULL;
	char *pathq = NULL, *cookies = NULL;
	char *authhdr = NULL;		/* "Authorization: Basic ..." or NULL */
	const char **hdrs_auth = NULL;	/* headers[] + authhdr, when we add it */
	/* Private instructions from the caller, carried in the header vector
	 * because fetch_start() has no other channel and never reach the
	 * wire (both builders drop every X-NSK-* line):
	 *
	 *   X-NSK-Method: <M>   send this request line instead of the
	 *                       GET/POST the body's presence would pick.
	 *                       PUT/DELETE/PATCH from an XHR, and the
	 *                       OPTIONS of a CORS preflight, come this way.
	 *   X-NSK-Cookies: omit send no Cookie header. A preflight is made
	 *                       without credentials whatever the request
	 *                       it precedes carries.
	 */
	const char *method_override = NULL;
	bool omit_cookies = false;
	const char *accept_lang;	/* from policy; nsoption may override */
	size_t pathq_len = 0;
	int i;
	size_t reqcap;

	size_t bodylen;
	/* The body actually sent: post_urlenc, or the multipart blob built
	 * below (which owns memory `mp_body` frees at the end). */
	const char *body = post_urlenc;
	char *mp_body = NULL;
	char mp_boundary[80];
	char *mp_ctype = NULL;

	(void)only_2xx; (void)downgrade_tls;

	if (post_multipart != NULL) {
		bodylen = 0;
		mp_body = nsk_mp_build(post_multipart, mp_boundary, &bodylen);
		if (mp_body == NULL) {
			nsk_log("HTTPS: multipart POST encode failed\n");
			bodylen = 0;
		} else {
			body = mp_body;
			/* An empty boundary is the encoder saying the body is
			 * a file sent raw (NSK_MP_RAW_BODY): there is no
			 * multipart framing to describe, and the page set the
			 * Content-Type it wants -- image/png, say -- through
			 * setRequestHeader(). Overwriting it here would be
			 * the one thing the server cannot recover from. */
			if (mp_boundary[0] != '\0') {
				mp_ctype = malloc(SLEN("multipart/form-data; "
						       "boundary=") +
						  strlen(mp_boundary) + 1);
				if (mp_ctype != NULL) {
					sprintf(mp_ctype,
						"multipart/form-data; boundary=%s",
						mp_boundary);
				}
			}
			{
				char b[128];

				/* An empty boundary is either raw form: a file
				 * sent as the body, or an ArrayBuffer sent as
				 * the body. The log says "raw" for both --
				 * which one it was is a line above, in the
				 * XHRPART the binding logged. */
				sprintf(b, "HTTPS: %s POST %u bytes\n",
					(mp_boundary[0] != '\0') ?
						"multipart" : "raw",
					(unsigned)bodylen);
				nsk_log(b);
			}
		}
	} else {
		bodylen = (post_urlenc != NULL) ? strlen(post_urlenc) : 0;
	}

	f = calloc(1, sizeof(struct https_fetch));
	if (f == NULL) {
		free(mp_body);
		free(mp_ctype);
		return NULL;
	}
	f->fetch_handle = parent_fetch;
	f->navigation = fetch_is_verifiable(parent_fetch);
	f->sock = -1;
	f->state = HS_INIT;
	/* One setup for both schemes; the URL says which transport to use. */
	f->plain = (nsurl_get_component(url, NSURL_SCHEME) ==
			corestring_lwc_http);

	host = nsurl_get_component(url, NSURL_HOST);
	port = nsurl_get_component(url, NSURL_PORT);
	nsurl_get(url, NSURL_PATH | NSURL_QUERY, &pathq, &pathq_len);
	nsurl_get_utf8(url, &f->url_string, &pathq_len);

	if (host == NULL || pathq == NULL) {
		if (host) lwc_string_unref(host);
		if (port) lwc_string_unref(port);
		free(pathq);
		free(mp_body);
		free(mp_ctype);
		free(f->url_string);
		free(f);
		return NULL;
	}

	f->host = strdup(lwc_string_data(host));
	f->port = strdup(port ? lwc_string_data(port)
			      : (f->plain ? "80" : "443"));
	/* http_proxy is the checkbox on about:settings; the address itself
	 * stays in network.ini. Read per fetch, so a save applies to the
	 * next connection without a restart. */
	f->px = nsoption_bool(http_proxy) ? nsk_proxy_for(f->host) : NULL;

	nsk_request_policy(f->host, &f->pol);
	{ char b[256]; sprintf(b, "%s-POLICY %.60s force_h1=%d ua=[%.140s]\n",
		SCH(f), f->host, (int) f->pol.force_h1, f->pol.ua); nsk_log(b); }

	{
		int hi;

		for (hi = 0; headers && headers[hi] != NULL; hi++) {
			const char *h = headers[hi];
			const char *v;

			if (!strncasecmp(h, "X-NSK-Method:", 13)) {
				v = h + 13;
				while (*v == ' ' || *v == '\t') v++;
				if (*v != '\0')
					method_override = v;
			} else if (!strncasecmp(h, "X-NSK-Cookies:", 14)) {
				v = h + 14;
				while (*v == ' ' || *v == '\t') v++;
				if (!strcasecmp(v, "omit"))
					omit_cookies = true;
			}
		}
	}

	cookies = omit_cookies ? NULL : urldb_get_cookie(url, true);
	/* Whole cookie header, not a prefix of it. Sites put diagnostics in
	 * cookies: Google's anti-abuse signal SG_SS carries the *text of the
	 * exception* when its own computation throws ("SG_SS=E:<message>: at
	 * ...<stack>"), which is the only place that failure is visible to us
	 * -- their code catches it. Ninety characters cut the message off at
	 * the first stack frame. */
	{
		size_t clen = cookies ? strlen(cookies) : 6;
		char *b = malloc(clen + 80);

		if (b != NULL) {
			sprintf(b, "%s-COOKIE %.40s send=[%s]\n",
				SCH(f), f->host, cookies ? cookies : "(none)");
			nsk_log(b);
			free(b);
		}
	}

	/* Language preference. NetSurf only sends Accept-Language when the
	 * accept_language option is set (which it is not by default), so
	 * multilingual sites saw no preference. Prefer an explicit option if
	 * the user set one, otherwise advertise the OS system language
	 * (fn 26.5) so the browser behaves like a normal localized client. */
	accept_lang = f->pol.accept_lang;
	{
		const char *l = nsoption_charp(accept_language);
		if (l != NULL && l[0] != '\0')
			accept_lang = l;
	}

	/* Build the request. Ask for gzip/deflate/br -- https_emit() buffers the
	   whole response before delivering it and inflates there, so there is
	   no streaming constraint, and HTML/CSS/JS compress 3-5x, which is the
	   single biggest win available on a slow link. Connection: close so
	   end-of-body == socket EOF. A urlencoded POST body (form submits, e.g.
	   DuckDuckGo search) is appended after the headers with its
	   Content-Type/Content-Length.

	   Connection: keep-alive so the socket can be parked for the next
	   sub-resource (see the pool above). https_response_complete() finds
	   the end of the body from Content-Length/chunked instead of relying
	   on the close; a server that delimits the body neither way must close
	   anyway, and the EOF path still handles that. */
	/* Slack covers every fixed header name plus the Accept VALUE, which is
	 * picked later and so cannot be measured here: the longest is the
	 * ~75-byte image list, and the fixed names (including the ~100 bytes
	 * of Sec-Fetch-*) come to ~270 more. 768 keeps a comfortable margin --
	 * the request is built with sprintf(), so running out is a heap
	 * overflow, not a truncated header. */
	/* HTTP Basic credentials the user has already given for this URL
	 * (nsk_auth_header(), http_kolibri.c). Appended to the caller's header
	 * vector rather than to one of the request builders, because there are
	 * two of them -- the HTTP/1.1 text below and the h2 NVADD list -- and
	 * both walk exactly this vector. */
	for (i = 0; headers && headers[i] != NULL; i++) {
		if (!strncasecmp(headers[i], "Authorization:", 14))
			break;
	}
	if (headers == NULL || headers[i] == NULL)
		authhdr = nsk_auth_header(url);
	if (authhdr != NULL) {
		size_t n = 0, k;

		while (headers && headers[n] != NULL)
			n++;
		hdrs_auth = calloc(n + 2, sizeof(*hdrs_auth));
		if (hdrs_auth != NULL) {
			for (k = 0; k < n; k++)
				hdrs_auth[k] = headers[k];
			hdrs_auth[n] = authhdr;
			headers = hdrs_auth;
			nsk_log("HTTPS auth: sending Basic credentials\n");
		}
	}

	/* Headers only: the body is not part of f->request any more (see the
	 * single-buffer comment below), so it does not size this block. */
	reqcap = strlen(pathq) + strlen(f->host) + 768
		+ strlen(f->pol.ua) + strlen(accept_lang);
	if (f->px != NULL)	/* absolute URI + Proxy-Authorization */
		reqcap += strlen(f->host) + 16 + sizeof(f->px->auth);
	for (i = 0; headers && headers[i] != NULL; i++)
		reqcap += strlen(headers[i]) + 2;
	if (cookies) reqcap += strlen(cookies) + 16;

	/* The caller's Content-Type, kept aside because both request builders
	 * drop it from the header list to avoid emitting it twice -- and then
	 * used to send a fixed "application/x-www-form-urlencoded" for every
	 * POST regardless of what the body actually was. An XHR posting JSON
	 * therefore arrived labelled as a form: techpowerup.com's bot wall
	 * answered its /.firewall/verify with 400, which is as far as the
	 * check could ever get. The urlencoded default is right only for the
	 * form submits this originally served. */
	for (i = 0; headers && headers[i] != NULL; i++) {
		if (!strncasecmp(headers[i], "Content-Type:", 13)) {
			const char *v = headers[i] + 13;

			while (*v == ' ' || *v == '\t') v++;
			if (*v != '\0') {
				free(f->req_ctype);
				f->req_ctype = strdup(v);
			}
			break;
		}
	}

	/* A multipart body carries the boundary in its type, so it is the
	 * encoder that decides the Content-Type -- never the caller. (An XHR
	 * sending a FormData sets no type for exactly this reason; if one
	 * arrived anyway it would name a boundary that is not in the body.) */
	if (mp_ctype != NULL) {
		free(f->req_ctype);
		f->req_ctype = mp_ctype;
		mp_ctype = NULL;
	}

	/* Sec-Fetch-* describing this request. The Referer the core built for
	 * us (llcache get_referer_header) is what tells same-origin from
	 * cross-site, so pick it back out of the header list. */
	{
		const char *ref = NULL;

		for (i = 0; headers && headers[i] != NULL; i++) {
			if (!strncasecmp(headers[i], "Referer:", 8)) {
				ref = headers[i] + 8;
				while (*ref == ' ' || *ref == '\t') ref++;
				break;
			}
		}
		nsk_secfetch_derive(pathq, f->host, !f->plain, ref,
				nsk_psl_lookup, &f->sf);

		/* Dest and Mode are derived from the path's extension, which
		 * is all this layer can see -- and it calls an XHR to
		 * /api/items a navigation. The one caller that knows better
		 * (XMLHttpRequest.bnd) says so in the vector, and its word
		 * wins. Site stays ours: it is computed from the Referer and
		 * a caller has no business claiming same-origin. A request
		 * that is not a navigation carries no Sec-Fetch-User. */
		for (i = 0; headers && headers[i] != NULL; i++) {
			const char *v;
			char *dst;
			size_t cap;

			if (!strncasecmp(headers[i], "Sec-Fetch-Dest:", 15)) {
				v = headers[i] + 15;
				dst = f->sf_dest_buf;
				cap = sizeof(f->sf_dest_buf);
			} else if (!strncasecmp(headers[i],
						"Sec-Fetch-Mode:", 15)) {
				v = headers[i] + 15;
				dst = f->sf_mode_buf;
				cap = sizeof(f->sf_mode_buf);
			} else {
				continue;
			}
			while (*v == ' ' || *v == '\t') v++;
			if (*v == '\0' || strlen(v) >= cap)
				continue;
			strcpy(dst, v);
			if (dst == f->sf_dest_buf) {
				f->sf.dest = dst;
			} else {
				f->sf.mode = dst;
				if (strcmp(dst, "navigate") != 0)
					f->sf.user = false;
			}
		}
	}

	f->request = malloc(reqcap);
	if (f->request == NULL) {
		lwc_string_unref(host); if (port) lwc_string_unref(port);
		free(pathq); free(cookies); free(mp_body); free(mp_ctype);
		free(authhdr); free(hdrs_auth);
		https_free(f); return NULL;
	}

	{
		const char *method = (method_override != NULL) ? method_override :
				     (body != NULL) ? "POST" : "GET";
		/* Pick an Accept header matching the resource type, keyed off the
		 * path extension. A document Accept (text/html...) on a sub-resource
		 * request makes some CDNs (e.g. giphy media) treat it as a hotlink/bot
		 * and return an HTML interstitial instead of the asset. Real browsers
		 * send image/* for <img>, text/css for stylesheets, etc. */
		const char *accept = nsk_accept_for(pathq);
		/* An explicit Accept from the caller (an XHR's setRequestHeader,
		 * a fetch() init) outranks the extension-derived default: the
		 * loop below drops it as a duplicate, so without this the value
		 * never reached the wire at all. speedtest.net's results.php
		 * answers JSON only when asked with Accept: application/json --
		 * fed the derived default it falls back to a urlencoded body,
		 * axios's JSON.parse leaves it a string, and the app never
		 * learns its result id (no /result/<id> route, no Share row). */
		for (i = 0; headers && headers[i] != NULL; i++) {
			if (!strncasecmp(headers[i], "Accept:", 7)) {
				const char *av = headers[i] + 7;

				while (*av == ' ' || *av == '\t')
					av++;
				if (*av != '\0')
					accept = av;
				break;
			}
		}
		/* Through a proxy, http:// names the whole URL on the request
		 * line (RFC 9112 3.2.2); https:// is inside a CONNECT tunnel
		 * and looks exactly like a direct request. */
		const char *target = pathq;
		char *abs = NULL;

		if (f->px != NULL && f->plain) {
			size_t al = strlen(f->host) + strlen(f->port) +
				    strlen(pathq) + 16;

			abs = malloc(al);
			if (abs != NULL) {
				snprintf(abs, al, "http://%s%s%s%s", f->host,
					 strcmp(f->port, "80") ? ":" : "",
					 strcmp(f->port, "80") ? f->port : "",
					 pathq);
				target = abs;
			}
		}
		int n = sprintf(f->request,
			"%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\n"
			"Accept: %s\r\n"
			"Accept-Language: %s\r\nAccept-Encoding: gzip, deflate, br\r\n"
			"Upgrade-Insecure-Requests: 1\r\nConnection: keep-alive\r\n"
			"Sec-Fetch-Dest: %s\r\nSec-Fetch-Mode: %s\r\n"
			"Sec-Fetch-Site: %s\r\n%s",
			method, target, f->host, f->pol.ua,
			accept, accept_lang,
			f->sf.dest, f->sf.mode, f->sf.site,
			f->sf.user ? "Sec-Fetch-User: ?1\r\n" : "");
		free(abs);
		if (f->px != NULL && f->plain)
			n += sprintf(f->request + n, "%s", f->px->auth);
		for (i = 0; headers && headers[i] != NULL; i++) {
			/* drop headers we set ourselves to avoid duplicates */
			if (!strncasecmp(headers[i], "Accept-Encoding:", 16) ||
			    !strncasecmp(headers[i], "Accept-Language:", 16) ||
			    !strncasecmp(headers[i], "Accept:", 7) ||
			    !strncasecmp(headers[i], "Upgrade-Insecure-Requests:", 26) ||
			    !strncasecmp(headers[i], "Connection:", 11) ||
			    !strncasecmp(headers[i], "User-Agent:", 11) ||
			    !strncasecmp(headers[i], "Content-Type:", 13) ||
			    !strncasecmp(headers[i], "Content-Length:", 15) ||
			    !strncasecmp(headers[i], "Sec-Fetch-", 10) ||
			    !strncasecmp(headers[i], "X-NSK-", 6) ||
			    !strncasecmp(headers[i], "Host:", 5))
				continue;
			n += sprintf(f->request + n, "%s\r\n", headers[i]);
		}
		if (cookies)
			n += sprintf(f->request + n, "Cookie: %s\r\n", cookies);
		if (body != NULL)
			n += sprintf(f->request + n,
				"Content-Type: %s\r\n"
				"Content-Length: %u\r\n",
				(f->req_ctype != NULL) ? f->req_ctype :
					"application/x-www-form-urlencoded",
				(unsigned)bodylen);
		n += sprintf(f->request + n, "\r\n");
		f->req_len = n;
	}

	/* Stash the raw request pieces for the HTTP/2 path (used only if the
	 * server negotiates h2 at handshake). nghttp2 wants the individual
	 * fields, not the pre-formatted HTTP/1.1 blob built above. */
	f->h2_method = strdup((method_override != NULL) ? method_override :
			      (body != NULL) ? "POST" : "GET");
	f->h2_has_body = (body != NULL);
	f->h2_path   = strdup(pathq);
	{
		/* Same caller-Accept override as the HTTP/1.1 blob above. */
		const char *h2acc = nsk_accept_for(pathq);

		for (i = 0; headers && headers[i] != NULL; i++) {
			if (!strncasecmp(headers[i], "Accept:", 7)) {
				const char *av = headers[i] + 7;

				while (*av == ' ' || *av == '\t')
					av++;
				if (*av != '\0')
					h2acc = av;
				break;
			}
		}
		f->h2_accept = strdup(h2acc);
	}
	f->h2_lang   = strdup(accept_lang);
	f->h2_cookie = cookies ? strdup(cookies) : NULL;

	/* The body lives in ONE buffer, f->h2_post, whichever transport wins
	 * the ALPN toss: HS_SEND streams it out after the header block above,
	 * and the h2 data provider reads it through h2_postoff.  It used to be
	 * copied into BOTH request builders on top of the encoder's own buffer
	 * -- a 25 MB blob upload (speedtest.net) held three copies at once,
	 * per request, and three runs of the test ran the process out of RAM. */
	if (mp_body != NULL) {
		/* The encoder's buffer becomes the body: ownership moves,
		 * nothing is copied. */
		f->h2_post = mp_body;
		f->h2_postlen = bodylen;
		mp_body = NULL;
	} else if (body != NULL && bodylen > 0) {
		f->h2_post = malloc(bodylen);
		if (f->h2_post == NULL) {
			/* f->request already promises this Content-Length; a
			 * POST that cannot carry its body must fail here, not
			 * leave the server waiting for bytes that never come. */
			lwc_string_unref(host);
			if (port) lwc_string_unref(port);
			free(pathq); free(cookies); free(mp_ctype);
			free(authhdr); free(hdrs_auth);
			https_free(f);
			return NULL;
		}
		memcpy(f->h2_post, body, bodylen);
		f->h2_postlen = bodylen;
	}
	{
		int cnt = 0, j;
		for (j = 0; headers && headers[j] != NULL; j++) cnt++;
		if (cnt > 0) {
			f->h2_xhdrs = calloc((size_t)cnt * 2 + 1, sizeof(char *));
			if (f->h2_xhdrs != NULL) {
				size_t xi = 0;
				for (j = 0; headers[j] != NULL; j++) {
					const char *h = headers[j];
					const char *colon;
					size_t nlen, t;
					char *nm;
					const char *v;
					if (!strncasecmp(h, "Accept-Encoding:", 16) ||
					    !strncasecmp(h, "Accept-Language:", 16) ||
					    !strncasecmp(h, "Accept:", 7) ||
					    !strncasecmp(h, "Upgrade-Insecure-Requests:", 26) ||
					    !strncasecmp(h, "Connection:", 11) ||
					    !strncasecmp(h, "User-Agent:", 11) ||
					    !strncasecmp(h, "Content-Type:", 13) ||
					    !strncasecmp(h, "Content-Length:", 15) ||
					    !strncasecmp(h, "Sec-Fetch-", 10) ||
					    !strncasecmp(h, "X-NSK-", 6) ||
					    !strncasecmp(h, "Host:", 5))
						continue;
					colon = strchr(h, ':');
					if (colon == NULL || colon == h) continue;
					nlen = (size_t)(colon - h);
					v = colon + 1;
					while (*v == ' ' || *v == '\t') v++;
					nm = malloc(nlen + 1);
					if (nm == NULL) continue;
					for (t = 0; t < nlen; t++)
						nm[t] = (char)tolower((unsigned char)h[t]);
					nm[nlen] = '\0';
					f->h2_xhdrs[xi++] = nm;
					f->h2_xhdrs[xi++] = strdup(v);
				}
				f->h2_xhdrs[xi] = NULL;
			}
		}
	}

	lwc_string_unref(host);
	if (port) lwc_string_unref(port);
	free(pathq);
	free(cookies);
	free(mp_body);
	free(mp_ctype);
	free(authhdr);		/* both builders have copied it by now */
	free(hdrs_auth);
	return f;
}

static bool fetch_https_kolibri_start(void *fetch)
{
	struct https_fetch *f = fetch;
	struct https_fetch *p = https_head;
	while (p->next != NULL) p = p->next;
	p->next = f;
	f->last_progress_cs = ks_now_cs();
	f->last_state = f->state;
	f->last_len = f->resp_len;
	return true;
}

static void fetch_https_kolibri_abort(void *fetch)
{
	((struct https_fetch *)fetch)->abort = true;
}

static void fetch_https_kolibri_free(void *fetch)
{
	https_free((struct https_fetch *)fetch);
}

/* Why a stream sat at zero bytes until the watchdog killed it. The two
 * candidate explanations look identical from the outside -- korrespondent.net
 * lost exactly its two >100KB stylesheets while every small one on the same
 * connection arrived -- so print both sides at once:
 *
 *   rx/tx grew, our stream got nothing  -> the bytes went to other streams;
 *                                          we are being starved, not blocked.
 *   rx flat, conn eff_local ~0          -> we owe a WINDOW_UPDATE that never
 *                                          went out (check wblock).
 *   rx flat, windows healthy            -> the socket itself went quiet.
 */
static void https_stall_dump(struct https_fetch *f)
{
	struct h2_conn *hc = f->h2c;
	char b[256];

	/* sent= is the request body's progress, and the two protocols keep it
	 * in different counters: h1 walks f->req_sent through headers+body,
	 * h2 hands the body to nghttp2 and tracks f->h2_postoff. Printing the
	 * h1 counter for an h2 fetch reads as "we never sent the request",
	 * which is a lie that costs the next reader an hour -- chatgpt.com's
	 * stalled POST printed `sent=0/7303` for a request the server had
	 * already answered. */
	snprintf(b, sizeof b,
		 "STALL st=%d h2=%d sid=%d hdr=%u body=%u sent=%d/%d url=%.80s\n",
		 (int)f->state, f->is_h2, (int)f->h2_streamid,
		 (unsigned)f->h2_hdr_len, (unsigned)f->resp_len,
		 f->is_h2 ? (int)f->h2_postoff : f->req_sent,
		 f->is_h2 ? (int)f->h2_postlen
			  : f->req_len + (int)f->h2_postlen,
		 f->url_string ? f->url_string : "?");
	nsk_log(b);

	if (hc == NULL || hc->sess == NULL)
		return;

	snprintf(b, sizeof b,
		 "STALL conn %.40s streams=%d refs=%d%s rx=%lu (+%lu since) "
		 "tx=%lu wblock=%u want_r=%d want_w=%d\n",
		 hc->host ? hc->host : "?", hc->nstreams, hc->refs,
		 hc->dead ? " dead" : "", hc->rx_bytes,
		 hc->rx_bytes - f->last_conn_rx, hc->tx_bytes,
		 hc->wblock,
		 nghttp2_session_want_read(hc->sess),
		 nghttp2_session_want_write(hc->sess));
	nsk_log(b);

	/* eff_local is the window we have advertised and not yet consumed;
	 * recv is what has arrived against it. eff_local heading to zero with
	 * recv piled up is the WINDOW_UPDATE we failed to send. */
	snprintf(b, sizeof b,
		 "STALL wnd conn eff_local=%d recv=%d remote=%d | "
		 "strm eff_local=%d recv=%d remote=%d\n",
		 (int)nghttp2_session_get_effective_local_window_size(hc->sess),
		 (int)nghttp2_session_get_effective_recv_data_length(hc->sess),
		 (int)nghttp2_session_get_remote_window_size(hc->sess),
		 (int)nghttp2_session_get_stream_effective_local_window_size(
			 hc->sess, f->h2_streamid),
		 (int)nghttp2_session_get_stream_effective_recv_data_length(
			 hc->sess, f->h2_streamid),
		 (int)nghttp2_session_get_stream_remote_window_size(
			 hc->sess, f->h2_streamid));
	nsk_log(b);
}

static void fetch_https_kolibri_poll(lwc_string *scheme)
{
	struct https_fetch *poller;
	uint64_t poll_nt0 = nsk_prof_now();
	(void)scheme;

	/* WebSocket progress rides on this poll: the core runs it every
	 * event-loop turn, where the sockets' own scheduled callback starves
	 * under load. See nsk_ws_pump(). */
	nsk_ws_pump();

	if (https_in_poll == 0) {
		while (https_dead_list != NULL) {
			struct https_fetch *d = https_dead_list;
			https_dead_list = d->next_dead;
			free(d);
		}
		while (h2_dead_list != NULL) {
			struct h2_conn *d = h2_dead_list;
			h2_dead_list = d->next_dead;
			d->next_dead = NULL;
			h2_conn_destroy(d);	/* now safe: no poll running */
		}
	}
	https_in_poll++;

	poller = https_head->next;
	while (poller != NULL) {
		struct https_fetch *next = poller->next;

		if (poller->dead || poller->finished) { poller = next; continue; }

		if (poller->abort) { https_teardown(poller); poller = next; continue; }

		/* A failure the drain met while dialling, held until now. */
		if (poller->deferred_err != NULL) {
			const char *msg = poller->deferred_err;

			poller->deferred_err = NULL;
			https_error(poller, msg);
			poller = next;
			continue;
		}

		https_step(poller);

		/* Stall watchdog. Progress is either bytes arriving or the
		 * state machine moving on -- sitting in ANY state counts
		 * against the clock, including the connect and handshake
		 * states that used to be exempt. */
		if (!poller->dead && !poller->finished) {
			unsigned int now = ks_now_cs();
			if (poller->resp_len != poller->last_len ||
			    poller->state != poller->last_state) {
				poller->last_len = poller->resp_len;
				poller->last_state = poller->state;
				poller->last_progress_cs = now;
				poller->last_conn_rx = poller->h2c
					? poller->h2c->rx_bytes : 0;
			} else if (poller->h2c != NULL &&
				   poller->h2c->rx_bytes != poller->last_conn_rx) {
				/* Starvation, not a stall: bytes are arriving
				 * on the shared connection, just for other
				 * streams. The server decides that order, and
				 * a queued stream can sit at zero bytes for as
				 * long as the ones ahead of it take.
				 *
				 * bbc.com/sport lost 12 images to this --
				 * killed with "rx=1450276 (+243054 since)"
				 * printed right next to them. Charging the
				 * per-stream clock only while the connection
				 * itself is quiet is self-limiting: once the
				 * streams ahead finish, either ours starts or
				 * the connection goes silent and the normal
				 * timeout applies. */
				poller->last_conn_rx = poller->h2c->rx_bytes;
				poller->last_progress_cs = now;
			} else {
				/* Until the first response byte the fetch is
				 * still "getting started", whatever state it
				 * says it is in -- and since the connect
				 * became non-blocking, a fetch to a
				 * black-holed host now sits in HS_SEND or
				 * HS_RECV with its request parked in the
				 * socket ring rather than in HS_INIT. Keying
				 * the short budget on the first byte instead
				 * of on the state keeps such a fetch from
				 * holding an active slot for the full stall
				 * timeout. */
				unsigned int limit =
					(poller->state == HS_INIT ||
					 poller->state == HS_CONNECT ||
					 poller->state == HS_TUNNEL ||
					 poller->state == HS_HANDSHAKE ||
					 poller->t_firstbyte_cs == 0)
						? HTTPS_SETUP_CS
						: HTTPS_STALL_CS;
				bool wedged_now = false;

				/* An h2 response whose headers have arrived
				 * and whose body has not ended may simply be
				 * waiting on the server to write more, so
				 * probe the connection rather than assume.
				 * See HTTPS_STREAM_CS. */
				if (limit == HTTPS_STALL_CS &&
				    poller->is_h2 && poller->h2c != NULL &&
				    !poller->h2c->dead && !poller->h2_done &&
				    poller->h2_hdr_len > 0 &&
				    (now - poller->last_progress_cs) >
							HTTPS_STALL_CS) {
					struct h2_conn *hc = poller->h2c;

					limit = HTTPS_STREAM_CS;

					if (hc->ping_sent_cs != 0) {
						if ((now - hc->ping_sent_cs) >
						    HTTPS_PING_WAIT_CS)
							wedged_now = true;
					} else if (hc->ping_ok_cs == 0 ||
						   (now - hc->ping_ok_cs) >
						   HTTPS_PING_EVERY_CS) {
						/* Goes out on the next pump,
						 * which runs a session_send
						 * before anything else. */
						if (nghttp2_submit_ping(
								hc->sess,
								NGHTTP2_FLAG_NONE,
								NULL) == 0) {
							char pb[128];

							hc->ping_sent_cs =
								now | 1u;
							snprintf(pb, sizeof pb,
								 "HTTPS h2 ping %.40s quiet=%ums sid=%d\n",
								 hc->host ? hc->host : "?",
								 (now - poller->last_progress_cs) * 10,
								 (int)poller->h2_streamid);
							nsk_log(pb);
						} else {
							wedged_now = true;
						}
					}
				}

				if (wedged_now ||
				    (now - poller->last_progress_cs) > limit) {
					https_stall_dump(poller);
					/* Reaching THIS branch on a shared h2
					 * connection means the connection sent
					 * nothing at all for the whole timeout
					 * -- the starvation branch above already
					 * took the case where bytes were landing
					 * on other streams. The socket is wedged,
					 * not the stream, so retire the whole
					 * connection: h2_conn_find() must stop
					 * handing it out.
					 *
					 * docs.google.com found this. A Sheets
					 * page pushed 4.4 MB through one
					 * connection and then went silent for
					 * good ("rx=4470917 (+0 since)" with
					 * both windows wide open and want_w=0 --
					 * we owed the server nothing). We kept
					 * the corpse in the pool, so every
					 * further request to the origin was
					 * spliced onto it and died 20s later;
					 * the page looped that until Google's
					 * own client gave up and navigated to
					 * ?usp=fatal-error-notifier-usp. Fresh
					 * connections to www.google.com and
					 * ssl.gstatic.com answered in 80ms
					 * throughout, so nothing but this one
					 * socket was broken. */
					if (poller->h2c != NULL &&
					    !poller->h2c->dead) {
						{ char b[128]; snprintf(b, sizeof(b),
							"HTTPS h2 conn wedged, retiring %.60s\n",
							poller->h2c->host ? poller->h2c->host : "?");
						  nsk_log(b); }
						/* Restarts on a fresh socket AND
						 * marks the connection dead, so
						 * the streams still on it redial
						 * on their next pump instead of
						 * sitting out their own timeout. */
						if (https_retry_stale(poller)) {
							poller = next;
							continue;
						}
						poller->h2c->dead = true;
					}
					https_error(poller, poller->plain ? "HTTP stalled"
						  : "HTTPS stalled");
				}
			}
		}

		poller = next;
	}

	https_in_poll--;
	if (https_in_poll == 0)
		nsk_netcpu_add(NSK_NETCPU_POLL, poll_nt0);
}

/* http:// shares the ring with https://, and the ring is walked by the https
 * poll above -- which always runs, since both fetchers are registered
 * together at startup. Walking it a second time per pass would just spend
 * the bounded per-poll read budget twice. */
static void fetch_httpplain_kolibri_poll(lwc_string *scheme)
{
	(void)scheme;
}

static bool fetch_httpplain_kolibri_initialise(lwc_string *scheme)
{
	(void)scheme;
	/* The ring and the atexit hook belong to the shared state, which the
	 * https fetcher's initialise() sets up; both are registered from
	 * fetcher_init() in the same breath. Nothing to do per-scheme. */
	return true;
}

static void fetch_httpplain_kolibri_finalise(lwc_string *scheme)
{
	(void)scheme;
}

nserror fetch_https_kolibri_register(void)
{
	const struct fetcher_operation_table ops = {
		.initialise = fetch_https_kolibri_initialise,
		.acceptable = fetch_https_kolibri_can_fetch,
		.setup      = fetch_https_kolibri_setup,
		.start      = fetch_https_kolibri_start,
		.abort      = fetch_https_kolibri_abort,
		.free       = fetch_https_kolibri_free,
		.poll       = fetch_https_kolibri_poll,
		.finalise   = fetch_https_kolibri_finalise
	};
	return fetcher_add(lwc_string_ref(corestring_lwc_https), &ops);
}

/* Registered AFTER fetch_https_kolibri_register(): the shared ring is created
 * by that one's initialise(). */
nserror fetch_httpplain_kolibri_register(void)
{
	const struct fetcher_operation_table ops = {
		.initialise = fetch_httpplain_kolibri_initialise,
		.acceptable = fetch_httpplain_kolibri_can_fetch,
		.setup      = fetch_https_kolibri_setup,
		.start      = fetch_https_kolibri_start,
		.abort      = fetch_https_kolibri_abort,
		.free       = fetch_https_kolibri_free,
		.poll       = fetch_httpplain_kolibri_poll,
		.finalise   = fetch_httpplain_kolibri_finalise
	};
	return fetcher_add(lwc_string_ref(corestring_lwc_http), &ops);
}
