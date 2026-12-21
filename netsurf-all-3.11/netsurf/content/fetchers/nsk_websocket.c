/*
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 *
 * Copyright 2026 KolibriOS NetSurf port
 */

/**
 * \file
 * RFC 6455 WebSocket client over the ColibriOS socket layer.
 *
 * Structure mirrors the HTTPS fetcher next door, because the constraints are
 * the same: ColibriOS sockets are non-blocking, there is no select(), and the
 * only place the browser is willing to spend time is the scheduler callback.
 * So each connection is a state machine that is asked to make progress
 * roughly every SCHEDULE_TIME, and the poll arms itself only while a
 * connection is live.
 *
 * What is implemented:
 *
 *   - the opening handshake, including Sec-WebSocket-Accept verification.
 *     Skipping that check is the classic shortcut and it is a real hole: it
 *     is what stops a plain HTTP server, or a cache, from being talked into
 *     answering a request that was never a WebSocket handshake.
 *   - the full frame layer: continuation frames, all three payload length
 *     forms, and client-to-server masking with a fresh key per frame drawn
 *     from the platform CSPRNG (the RFC requires unpredictability, and a
 *     counter or a constant would defeat the cache-poisoning defence the
 *     mask exists for).
 *   - control frames: ping is answered with a pong carrying the same
 *     payload, pong is accepted and ignored, close runs the closing
 *     handshake from either side.
 *   - wss:// over the same mbedTLS client configuration the HTTPS fetcher
 *     uses, with ALPN pinned to http/1.1.
 *
 * What is not: permessage-deflate (no extension is offered, so the server may
 * not use one), and fragmenting outgoing messages (each send is a single
 * frame). Neither is observable to a conforming peer.
 */


#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* mbedTLS 4: low-level crypto lives in mbedtls/private/ behind this */
#define MBEDTLS_DECLARE_PRIVATE_IDENTIFIERS
#include "mbedtls/base64.h"
#include "mbedtls/private/sha1.h"
#include "mbedtls/ssl.h"
#include "mbedtls/net_sockets.h"

#include "utils/errors.h"
#include "utils/nsurl.h"
#include <nsutils/time.h>
#include "utils/nsoption.h"
#include "netsurf/misc.h"
#include "desktop/gui_internal.h"

#include "content/fetchers/https_kolibri.h"
#include "content/fetchers/nsk_adns.h"
#include "content/fetchers/nsk_dns.h"
#include "content/fetchers/nsk_proxy.h"
#include "content/fetchers/nsk_request.h"
#include "content/fetchers/nsk_sock.h"
#include "content/fetchers/nsk_tlsbio.h"
#include "content/fetchers/nsk_websocket.h"

#include "kolibrios/kolibri_random.h"
#include "kolibrios/kolibri_debug.h"

/** How often a live connection is asked to make progress, in ms. */
#define NSK_WS_POLL_MS 10

/** Give up on a connection that has not completed its handshake in 20 s. */
#define NSK_WS_SETUP_CS 2000u

/** Largest message this client will assemble, and largest it will queue. */
#define NSK_WS_MAX_MESSAGE (8u * 1024u * 1024u)
#define NSK_WS_MAX_SEND_Q  (2u * 1024u * 1024u)

/** The RFC 6455 GUID appended to the client key before hashing. */
#define NSK_WS_GUID "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

enum nsk_ws_state {
	WS_RESOLVE = 0,		/**< waiting on the async DNS lookup */
	WS_CONNECTING,		/**< TCP connect in progress */
	WS_TUNNEL,		/**< CONNECT sent to the proxy */
	WS_TLS,			/**< TLS handshake in progress */
	WS_HANDSHAKE,		/**< HTTP upgrade sent, reading the response */
	WS_OPEN,
	WS_CLOSING,		/**< a close frame has been sent */
	WS_CLOSED
};

/** A growable byte buffer. */
struct nsk_ws_buf {
	uint8_t *data;
	size_t len;
	size_t alloc;
};

struct nsk_ws {
	struct nsk_ws *next;

	enum nsk_ws_state state;

	int sock;
	struct nsk_adns adns;	/**< in flight while state is WS_RESOLVE */
	bool secure;
	char *host;
	char *port;
	char *resource;
	char *key_b64;		/**< the Sec-WebSocket-Key we sent */
	/* network.ini's proxy, NULL when direct: the socket goes to it and a
	 * CONNECT tunnel carries ws:// and wss:// alike. */
	const struct nsk_proxy *px;
	char px_buf[768];	/**< CONNECT out, then the proxy's answer */
	int px_len, px_off;
	char protocol[64];	/**< subprotocol the server chose */

	mbedtls_ssl_context *ssl;
	/* Length handed to the mbedtls_ssl_write() that answered WANT_WRITE,
	 * so the retry passes the SAME length: mbedTLS has already copied
	 * that many bytes into its record and answers the retry with the
	 * length it is given, copying nothing -- a longer retry (JS queued
	 * more meanwhile) would retire bytes that never went out. */
	size_t tls_wlen;

	struct nsk_ws_buf out;	/**< bytes waiting for the socket */
	/* One record per chunk queued into `out`, so bufferedAmount can say
	 * how much of what is left is application payload rather than frame
	 * headers or handshake. Without it the figure a page polls to pace
	 * its sends would count bytes it never wrote. */
	struct { size_t total, payload; } *q;
	size_t q_len, q_alloc, q_head;
	struct nsk_ws_buf in;	/**< bytes read but not yet framed */
	int last_err;		/**< what the last failing read/write returned */
	unsigned long rx_bytes, tx_bytes;
	unsigned long rx_polls;	/**< polls that read at least one byte */
	unsigned long rx_capped;/**< polls that spent the whole read budget */
	unsigned long rx_msgs;	/**< messages delivered (caps the WSRX trace) */
	struct nsk_ws_buf msg;	/**< payload of the message being assembled */
	uint8_t msg_opcode;	/**< opcode of the first frame of that message */
	bool msg_active;
	bool in_frames;		/**< ws_process_frames() is on the stack */

	unsigned int started_cs;

	/* Set when the connection could not even be dialled. The failure is
	 * reported from the poll rather than from nsk_ws_open(), because the
	 * API says a WebSocket constructor throws only for a bad URL -- a host
	 * that does not resolve is an `error` event and a 1006 close, exactly
	 * like a connection that drops later. */
	const char *doomed;

	/* Closing handshake bookkeeping. */
	uint16_t close_code;
	char close_reason[128];
	bool close_sent;
	bool close_received;

	nsk_ws_cb cb;
	void *pw;		/**< NULL once the client has dropped us */
};

static struct nsk_ws *nsk_ws_list;
static bool nsk_ws_poll_armed;

static void nsk_ws_poll_cb(void *unused);

/* ---- buffers ------------------------------------------------------------ */

static bool buf_reserve(struct nsk_ws_buf *b, size_t extra)
{
	size_t want = b->len + extra;
	uint8_t *grown;

	if (want <= b->alloc)
		return true;

	/* Doubling, but starting at a page: ColibriOS charges a kernel page
	 * operation per allocation, so the first append should not cost one
	 * per byte. */
	if (b->alloc == 0)
		b->alloc = 4096;
	while (b->alloc < want)
		b->alloc *= 2;

	grown = realloc(b->data, b->alloc);
	if (grown == NULL)
		return false;

	b->data = grown;

	return true;
}

static bool buf_append(struct nsk_ws_buf *b, const void *data, size_t len)
{
	if (len == 0)
		return true;

	if (buf_reserve(b, len) == false)
		return false;

	memcpy(b->data + b->len, data, len);
	b->len += len;

	return true;
}

static void buf_consume(struct nsk_ws_buf *b, size_t len)
{
	if (len >= b->len) {
		b->len = 0;
		return;
	}

	memmove(b->data, b->data + len, b->len - len);
	b->len -= len;
}

/**
 * Note that  total bytes were appended to the out buffer, of which
 *  payload are application data.
 */
static bool ws_q_push(nsk_ws *ws, size_t total, size_t payload)
{
	if (total == 0)
		return true;

	if (ws->q_head > 0 && ws->q_head == ws->q_len) {
		ws->q_len = 0;
		ws->q_head = 0;
	}

	if (ws->q_len == ws->q_alloc) {
		size_t want = (ws->q_alloc == 0) ? 16 : ws->q_alloc * 2;
		void *grown;

		if (ws->q_head > 0) {
			memmove(ws->q, ws->q + ws->q_head,
				(ws->q_len - ws->q_head) * sizeof(*ws->q));
			ws->q_len -= ws->q_head;
			ws->q_head = 0;
			if (ws->q_len < ws->q_alloc)
				goto store;
		}

		grown = realloc(ws->q, want * sizeof(*ws->q));
		if (grown == NULL)
			return false;
		ws->q = grown;
		ws->q_alloc = want;
	}

store:
	ws->q[ws->q_len].total = total;
	ws->q[ws->q_len].payload = payload;
	ws->q_len++;

	return true;
}

/** Account for  n bytes leaving the out buffer. */
static void ws_q_drain(nsk_ws *ws, size_t n)
{
	while (n > 0 && ws->q_head < ws->q_len) {
		size_t *total = &ws->q[ws->q_head].total;
		size_t *payload = &ws->q[ws->q_head].payload;
		size_t take = (n < *total) ? n : *total;
		size_t pay;

		/* Headers go out ahead of the payload they introduce, so a
		 * partial chunk retires its non-payload bytes first. */
		pay = (take > *total - *payload) ? take - (*total - *payload)
						 : 0;

		*total -= take;
		*payload -= pay;
		n -= take;

		if (*total == 0)
			ws->q_head++;
	}
}

/** Application payload still queued. */
static size_t ws_q_payload(const nsk_ws *ws)
{
	size_t i, sum = 0;

	for (i = ws->q_head; i < ws->q_len; i++)
		sum += ws->q[i].payload;

	return sum;
}

static void buf_free(struct nsk_ws_buf *b)
{
	free(b->data);
	b->data = NULL;
	b->len = 0;
	b->alloc = 0;
}

/* ---- transport ---------------------------------------------------------- */

static int ws_bio_send(void *pw, const unsigned char *buf, size_t len)
{
	nsk_ws *ws = pw;

	return nsk_tlsbio_send(ws->sock, buf, len);
}

static int ws_bio_recv(void *pw, unsigned char *buf, size_t len)
{
	nsk_ws *ws = pw;

	/* 0 is the peer's FIN, and must go up as 0. Handed up as WANT_READ
	 * it was never noticed: a wss server killed without a close_notify
	 * left the socket OPEN for ever, no `close` event, no reconnect. */
	return nsk_tlsbio_recv(ws->sock, buf, len);
}

/** Write to the socket, TLS or not. Negative means fatal. */
static int ws_write(nsk_ws *ws, const void *data, size_t len)
{
	int n;

	if (ws->secure) {
		size_t want = len;

		if (ws->tls_wlen != 0 && ws->tls_wlen <= len)
			want = ws->tls_wlen;	/* retry: same length */
		n = nsk_ssl_write(ws->ssl, data, want);
		if (n == MBEDTLS_ERR_SSL_WANT_READ ||
		    n == MBEDTLS_ERR_SSL_WANT_WRITE) {
			ws->tls_wlen = want;
			return 0;
		}
		ws->tls_wlen = 0;
		return n;
	}

	n = ks_send(ws->sock, data, (int)len, 0);
	if (n < 0)
		return (nsk_neterr == KE_WOULDBLOCK) ? 0 : -1;

	return n;
}

/** Read from the socket. 0 means "nothing right now", negative is fatal. */
static int ws_read(nsk_ws *ws, void *data, size_t len)
{
	int n;

	if (ws->secure) {
		n = nsk_ssl_read(ws->ssl, data, len);
		if (n == MBEDTLS_ERR_SSL_WANT_READ ||
		    n == MBEDTLS_ERR_SSL_WANT_WRITE)
			return 0;
		/* Every mbedTLS failure is negative, close_notify included. */
		if (n < 0) {
			ws->last_err = n;
			return -1;
		}
		if (n == 0) {
			ws->last_err = 0;	/* TCP EOF, no close_notify */
			return -1;
		}
		return n;
	}

	n = ks_recv(ws->sock, data, (int)len, KMSG_DONTWAIT);
	if (n < 0) {
		if (nsk_neterr == KE_WOULDBLOCK)
			return 0;
		ws->last_err = nsk_neterr;
		return -1;
	}
	if (n == 0) {
		ws->last_err = 0;	/* peer closed */
		return -1;
	}

	return n;
}

/* ---- events ------------------------------------------------------------- */

static void ws_emit(nsk_ws *ws, enum nsk_ws_event ev, const void *data,
		    size_t len, uint16_t code, const char *reason, bool clean)
{
	if (ws->cb == NULL || ws->pw == NULL)
		return;

	ws->cb(ws->pw, ev, data, len, code, reason != NULL ? reason : "",
	       clean);
}

/**
 * Move to CLOSED and tell the client once.
 *
 * \param clean  Whether the closing handshake completed. A connection that
 *               dies mid-flight reports 1006 and clean == false, which is
 *               what the WebSocket API defines for an abnormal closure --
 *               and what a page's reconnect logic keys off.
 */
static void ws_finish(nsk_ws *ws, uint16_t code, const char *reason,
		      bool clean)
{
	if (ws->state == WS_CLOSED)
		return;

	if (ws->secure && ws->ssl != NULL && ws->state >= WS_HANDSHAKE)
		mbedtls_ssl_close_notify(ws->ssl);

	if (ws->sock >= 0) {
		ks_close(ws->sock);
		ws->sock = -1;
	}

	ws->state = WS_CLOSED;

	{ char b[192]; snprintf(b, sizeof(b),
		"WSCLOSE %.90s code=%u clean=%d rx=%lu tx=%lu ms=%u "
		"polls=%lu capped=%lu\n",
		ws->host ? ws->host : "?", (unsigned)code, (int)clean,
		ws->rx_bytes, ws->tx_bytes,
		(unsigned)((ks_now_cs() - ws->started_cs) * 10u),
		ws->rx_polls, ws->rx_capped); nsk_log(b); }

	ws_emit(ws, NSK_WS_CLOSE, NULL, 0, code, reason, clean);
}

/** Report a failure that happened before the connection was ever open. */
static void ws_fail(nsk_ws *ws, const char *why)
{
	char b[160];

	snprintf(b, sizeof(b), "WS: %s (%s%s)\n", why,
		 ws->secure ? "wss://" : "ws://",
		 ws->host != NULL ? ws->host : "?");
	nsk_log(b);

	if (ws->state != WS_CLOSED && ws->state < WS_OPEN)
		ws_emit(ws, NSK_WS_ERROR, NULL, 0, 0, why, false);

	ws_finish(ws, 1006, "", false);
}

/* ---- opening handshake -------------------------------------------------- */

/**
 * Compute the Sec-WebSocket-Accept value for a key.
 *
 * base64(SHA1(key + GUID)), per RFC 6455 section 4.2.2. Comparing it against
 * what the server sent is the only thing that proves the peer understood the
 * handshake rather than merely returning 101.
 */
static bool ws_accept_for_key(const char *key_b64, char *out, size_t outlen)
{
	unsigned char digest[20];
	char concat[128];
	size_t olen = 0;
	int len;

	len = snprintf(concat, sizeof(concat), "%s%s", key_b64, NSK_WS_GUID);
	if (len <= 0 || (size_t)len >= sizeof(concat))
		return false;

	if (mbedtls_sha1((const unsigned char *)concat, (size_t)len,
			      digest) != 0)
		return false;

	return mbedtls_base64_encode((unsigned char *)out, outlen, &olen,
				     digest, sizeof(digest)) == 0;
}

/** Draw a fresh 16-byte nonce and base64 it, per RFC 6455 section 4.1. */
static char *ws_make_key(void)
{
	unsigned char nonce[16];
	char b64[32];
	size_t olen = 0;

	if (nsk_random_bytes(nonce, sizeof(nonce)) != 0)
		return NULL;

	if (mbedtls_base64_encode((unsigned char *)b64, sizeof(b64), &olen,
				  nonce, sizeof(nonce)) != 0)
		return NULL;

	b64[olen] = '\0';

	return strdup(b64);
}

/* A request-line or header field may carry nothing below a space and no DEL:
 * a CR/LF in the resource or the subprotocol list (both come straight from
 * the page's JS) would end the line early and let the page write headers of
 * its own into the upgrade request. The API's answer is a SyntaxError. */
static bool ws_field_clean(const char *s)
{
	if (s == NULL)
		return true;
	for (; *s != '\0'; s++)
		if ((unsigned char) *s <= 0x20 || *s == 0x7f)
			return false;
	return true;
}

/* Percent-encode what cannot appear in a request line (space, controls,
 * DEL), leaving everything else alone -- the path is already in URL form,
 * so re-encoding '%' or the reserved characters would corrupt it. */
static char *ws_encode_resource(const char *s)
{
	size_t n = strlen(s), i, o = 0;
	char *out = malloc(n * 3 + 1);

	if (out == NULL)
		return NULL;
	for (i = 0; i < n; i++) {
		unsigned char c = (unsigned char) s[i];

		if (c <= 0x20 || c == 0x7f) {
			static const char hex[] = "0123456789ABCDEF";

			out[o++] = '%';
			out[o++] = hex[(c >> 4) & 0xF];
			out[o++] = hex[c & 0xF];
		} else {
			out[o++] = (char) c;
		}
	}
	out[o] = '\0';
	return out;
}

static bool ws_send_handshake(nsk_ws *ws, const char *protocols,
			      const char *origin)
{
	struct nsk_req_policy pol;
	char *req;
	size_t cap;
	int n;

	if (ws_field_clean(protocols) == false ||
	    ws_field_clean(origin) == false) {
		ws->doomed = "bad handshake field";
		return false;
	}

	ws->key_b64 = ws_make_key();
	if (ws->key_b64 == NULL)
		return false;

	/* The same User-Agent the HTTP fetchers present. A browser sends one
	 * on the upgrade too, and a server may insist: Ookla's speedtest
	 * servers close the connection without a byte of response when it is
	 * missing, which read as "the WebSocket died" rather than "the
	 * request was refused". */
	nsk_request_policy(ws->host, &pol);

	/* Sized to the request: it used to be a fixed 1 KB, and a URL with a
	 * 900-byte token in its query (SignalR, Pusher, Centrifugo) failed the
	 * open as "out of memory" on every attempt. */
	cap = 512 + strlen(ws->resource) + strlen(ws->host) +
	      strlen(ws->port) + strlen(pol.ua) + strlen(ws->key_b64) +
	      (protocols != NULL ? strlen(protocols) : 0) +
	      (origin != NULL ? strlen(origin) : 0);
	req = malloc(cap);
	if (req == NULL)
		return false;

	/* Host carries the port only when it is not the scheme default, which
	 * is what a server comparing Host against its own name expects. */
	n = snprintf(req, cap,
		     "GET %s HTTP/1.1\r\n"
		     "Host: %s%s%s\r\n"
		     "User-Agent: %s\r\n"
		     "Upgrade: websocket\r\n"
		     "Connection: Upgrade\r\n"
		     "Sec-WebSocket-Key: %s\r\n"
		     "Sec-WebSocket-Version: 13\r\n",
		     ws->resource,
		     ws->host,
		     (strcmp(ws->port, ws->secure ? "443" : "80") == 0)
			     ? "" : ":",
		     (strcmp(ws->port, ws->secure ? "443" : "80") == 0)
			     ? "" : ws->port,
		     pol.ua,
		     ws->key_b64);
	if (n <= 0 || (size_t)n >= cap)
		goto fail;

	if (protocols != NULL && protocols[0] != '\0') {
		int m = snprintf(req + n, cap - n,
				 "Sec-WebSocket-Protocol: %s\r\n", protocols);
		if (m <= 0 || (size_t)(n + m) >= cap)
			goto fail;
		n += m;
	}

	if (origin != NULL && origin[0] != '\0') {
		int m = snprintf(req + n, cap - n, "Origin: %s\r\n", origin);
		if (m <= 0 || (size_t)(n + m) >= cap)
			goto fail;
		n += m;
	}

	if ((size_t)n + 2 >= cap)
		goto fail;
	memcpy(req + n, "\r\n", 2);
	n += 2;

	{
		bool ok = buf_append(&ws->out, req, (size_t)n);
		free(req);
		return ok;
	}
fail:
	free(req);
	return false;
}

/** Case-insensitive header lookup within one response's header block. */
static const char *ws_header(const char *headers, const char *name,
			     size_t *len_out)
{
	size_t nlen = strlen(name);
	const char *p = headers;

	while (*p != '\0') {
		const char *eol = strstr(p, "\r\n");
		size_t linelen = (eol != NULL) ? (size_t)(eol - p) : strlen(p);

		if (linelen > nlen && p[nlen] == ':' &&
		    strncasecmp(p, name, nlen) == 0) {
			const char *v = p + nlen + 1;

			while (*v == ' ' || *v == '\t')
				v++;

			*len_out = linelen - (size_t)(v - p);
			while (*len_out > 0 &&
			       (v[*len_out - 1] == ' ' ||
				v[*len_out - 1] == '\t'))
				(*len_out)--;

			return v;
		}

		if (eol == NULL)
			break;
		p = eol + 2;
	}

	return NULL;
}

static bool ws_header_is(const char *headers, const char *name,
			 const char *want)
{
	size_t len = 0;
	const char *v = ws_header(headers, name, &len);

	return v != NULL && len == strlen(want) &&
			strncasecmp(v, want, len) == 0;
}

/** Does a comma-separated header list contain  token (lower case)? */
static bool ws_header_has_token(const char *headers, const char *name,
				const char *token)
{
	size_t len = 0;
	const char *v = ws_header(headers, name, &len);
	size_t tlen = strlen(token);
	size_t i;

	if (v == NULL)
		return false;

	for (i = 0; i + tlen <= len; i++) {
		if (strncasecmp(v + i, token, tlen) != 0)
			continue;

		/* Must be a whole token, not a substring of a longer one. */
		if ((i == 0 || v[i - 1] == ',' || v[i - 1] == ' ' ||
		     v[i - 1] == '	') &&
		    (i + tlen == len || v[i + tlen] == ',' ||
		     v[i + tlen] == ' ' || v[i + tlen] == '	'))
			return true;
	}

	return false;
}

/**
 * Parse the server's handshake response.
 *
 * \return 1 accepted, 0 not complete yet, -1 rejected.
 */
static int ws_check_handshake(nsk_ws *ws)
{
	char accept[64];
	const char *end;
	const char *status;
	size_t hlen = 0;
	const char *v;

	if (buf_reserve(&ws->in, 1) == false)
		return -1;
	ws->in.data[ws->in.len] = '\0';

	end = strstr((char *)ws->in.data, "\r\n\r\n");
	if (end == NULL) {
		/* A response header block this large is not one. */
		return (ws->in.len > 16384) ? -1 : 0;
	}

	status = (const char *)ws->in.data;
	if (strncmp(status, "HTTP/1.1 101", 12) != 0 &&
	    strncmp(status, "HTTP/1.0 101", 12) != 0) {
		char b[96];
		size_t sl = strcspn(status, "\r\n");

		snprintf(b, sizeof(b), "WS: handshake not 101: %.*s\n",
			 (int)(sl < 60 ? sl : 60), status);
		nsk_log(b);
		return -1;
	}

	if (ws_header_is(status, "Upgrade", "websocket") == false) {
		nsk_log("WS: response is not an Upgrade to websocket\n");
		return -1;
	}

	/* Connection is a comma-separated list of tokens, and naming Upgrade
	 * anywhere in it is what counts -- some servers send
	 * "keep-alive, Upgrade". */
	if (ws_header_has_token(status, "Connection", "upgrade") == false) {
		nsk_log("WS: response does not name Connection: Upgrade\n");
		return -1;
	}

	if (ws_accept_for_key(ws->key_b64, accept, sizeof(accept)) == false)
		return -1;

	v = ws_header(status, "Sec-WebSocket-Accept", &hlen);
	if (v == NULL || hlen != strlen(accept) ||
	    memcmp(v, accept, hlen) != 0) {
		nsk_log("WS: Sec-WebSocket-Accept mismatch\n");
		return -1;
	}

	/* No extension was offered, so any the server names is one it invented
	 * for us; per RFC 6455 that must fail the connection rather than be
	 * ignored, because the frames would then not mean what we think. */
	if (ws_header(status, "Sec-WebSocket-Extensions", &hlen) != NULL &&
	    hlen > 0) {
		nsk_log("WS: server chose an extension we did not offer\n");
		return -1;
	}

	v = ws_header(status, "Sec-WebSocket-Protocol", &hlen);
	if (v != NULL && hlen < sizeof(ws->protocol)) {
		memcpy(ws->protocol, v, hlen);
		ws->protocol[hlen] = '\0';
	}

	buf_consume(&ws->in, (size_t)(end - (const char *)ws->in.data) + 4);

	return 1;
}

/* ---- frames ------------------------------------------------------------- */

#define WS_OP_CONT   0x0
#define WS_OP_TEXT   0x1
#define WS_OP_BINARY 0x2
#define WS_OP_CLOSE  0x8
#define WS_OP_PING   0x9
#define WS_OP_PONG   0xa

/**
 * Queue one frame.
 *
 * Client frames are always masked with a fresh key, which is why this cannot
 * simply write the payload: every byte is XORed on the way into the buffer.
 */
static bool ws_queue_frame(nsk_ws *ws, uint8_t opcode, const void *payload,
			   size_t len, bool fin)
{
	uint8_t hdr[14];
	size_t hlen = 0;
	uint8_t mask[4];
	size_t i;

	if (nsk_random_bytes(mask, sizeof(mask)) != 0)
		return false;

	hdr[hlen++] = (uint8_t)((fin ? 0x80 : 0x00) | opcode);

	if (len < 126) {
		hdr[hlen++] = (uint8_t)(0x80 | len);
	} else if (len <= 0xffff) {
		hdr[hlen++] = 0x80 | 126;
		hdr[hlen++] = (uint8_t)(len >> 8);
		hdr[hlen++] = (uint8_t)(len & 0xff);
	} else {
		hdr[hlen++] = 0x80 | 127;
		/* size_t is 32 bits here, so the top four length bytes are
		 * always zero -- but they must still be on the wire. */
		hdr[hlen++] = 0;
		hdr[hlen++] = 0;
		hdr[hlen++] = 0;
		hdr[hlen++] = 0;
		hdr[hlen++] = (uint8_t)((len >> 24) & 0xff);
		hdr[hlen++] = (uint8_t)((len >> 16) & 0xff);
		hdr[hlen++] = (uint8_t)((len >> 8) & 0xff);
		hdr[hlen++] = (uint8_t)(len & 0xff);
	}

	memcpy(hdr + hlen, mask, 4);
	hlen += 4;

	if (buf_append(&ws->out, hdr, hlen) == false)
		return false;

	if (buf_reserve(&ws->out, len) == false)
		return false;

	for (i = 0; i < len; i++) {
		ws->out.data[ws->out.len + i] =
			((const uint8_t *)payload)[i] ^ mask[i & 3];
	}
	ws->out.len += len;

	/* Only data frames count towards bufferedAmount: a close or a pong is
	 * this client's own traffic, not the page's. */
	return ws_q_push(ws, hlen + len,
			 (opcode == WS_OP_TEXT || opcode == WS_OP_BINARY)
				 ? len : 0);
}

/** Queue a close frame carrying \a code and \a reason. */
static bool ws_queue_close(nsk_ws *ws, uint16_t code, const char *reason)
{
	uint8_t body[125];
	size_t len = 0;

	if (ws->close_sent)
		return true;

	if (code != 0) {
		body[0] = (uint8_t)(code >> 8);
		body[1] = (uint8_t)(code & 0xff);
		len = 2;

		if (reason != NULL) {
			size_t rlen = strlen(reason);

			if (rlen > sizeof(body) - 2)
				rlen = sizeof(body) - 2;
			memcpy(body + 2, reason, rlen);
			len += rlen;
		}
	}

	ws->close_sent = true;

	return ws_queue_frame(ws, WS_OP_CLOSE, body, len, true);
}

/**
 * Consume as many complete frames as the input buffer holds.
 *
 * \return false if the connection must be failed.
 */
/* The last frame consumed, for WSDESYNC. Shared by all sockets: good enough
 * for a diagnostic line, which only matters on the socket that fails. */
static uint8_t ws_last_hdr[2];
static uint64_t ws_last_plen;
static int ws_last_fin;

static bool ws_process_frames_body(nsk_ws *ws);

/* Not re-entrant, and must not be entered twice: a message is handed to
 * script before its frame is consumed and before msg_active is cleared, and
 * that script can pump this same socket. The nested pass then met the frame
 * it was sitting in with msg_active still set, called it "a new message
 * inside a fragmented one" and failed the connection with 1002 --
 * web.telegram.org lost every media socket after the first large file part
 * (WSDESYNC msglen == plen, bytes = a well-formed 82 7f header). The nested
 * call now leaves the buffer to the outer loop, which is still running. */
/* How long one poll may spend delivering messages to the page, in ms.
 *
 * Every message runs the page's handler before the next is framed, and a
 * handler is not free: websdr.org decodes its audio in JS, ~90 ms a message
 * in the guest. A poll that found a backlog delivered all of it in one go --
 * 27.8 s inside one loop turn, no paint, no input -- so past the budget the
 * rest stays buffered for the next turn. Each socket still gets at least one
 * message per poll, so nothing starves. 0 = no poll in progress. */
#define NSK_WS_DELIVER_MS 50
static uint64_t ws_deliver_deadline;

/* WSRX: the head of each of a socket's first few messages, printable. Not
 * every message: a streaming socket (WebSDR audio, ~20 a second) wrote a
 * line of raw binary per message, and the log flushes stalled the loop. */
static void ws_trace_rx(nsk_ws *ws)
{
	char b[64], t[41];
	size_t k = ws->msg.len < 40 ? ws->msg.len : 40, j;

	if (ws->rx_msgs++ >= 8)
		return;
	for (j = 0; j < k; j++) {
		uint8_t c = ws->msg.data[j];

		t[j] = (c >= 0x20 && c < 0x7f) ? (char)c : '.';
	}
	t[k] = '\0';
	snprintf(b, sizeof(b), "WSRX %u [%s]\n", (unsigned)ws->msg.len, t);
	nsk_log(b);
}

static bool ws_over_budget(void)
{
	uint64_t now = 0;

	if (ws_deliver_deadline == 0)
		return false;
	nsu_getmonotonic_ms(&now);
	return now >= ws_deliver_deadline;
}

static bool ws_process_frames(nsk_ws *ws)
{
	bool ok;

	if (ws->in_frames)
		return true;
	ws->in_frames = true;
	ok = ws_process_frames_body(ws);
	ws->in_frames = false;
	return ok;
}

static bool ws_process_frames_body(nsk_ws *ws)
{
	unsigned int delivered = 0;

	while (ws->state == WS_OPEN || ws->state == WS_CLOSING) {
		const uint8_t *p = ws->in.data;
		size_t avail = ws->in.len;
		size_t need = 2;
		uint64_t plen;
		size_t hdr;
		bool fin;
		uint8_t opcode;

		if (avail < need)
			return true;

		/* Leave the rest framed-but-undelivered for the next poll. */
		if (delivered > 0 && ws_over_budget())
			return true;

		fin = (p[0] & 0x80) != 0;
		opcode = p[0] & 0x0f;

		/* Reserved bits must be zero: no extension was negotiated, so
		 * a set bit means the peer is speaking a protocol we did not
		 * agree to. */
		if ((p[0] & 0x70) != 0) {
			nsk_log("WS: reserved bit set\n");
			return false;
		}

		/* A server frame must not be masked (RFC 6455 5.1). */
		if ((p[1] & 0x80) != 0) {
			nsk_log("WS: masked frame from server\n");
			return false;
		}

		plen = p[1] & 0x7f;
		hdr = 2;

		if (plen == 126) {
			if (avail < 4)
				return true;
			plen = ((uint64_t)p[2] << 8) | p[3];
			hdr = 4;
		} else if (plen == 127) {
			int i;

			if (avail < 10)
				return true;
			plen = 0;
			for (i = 0; i < 8; i++)
				plen = (plen << 8) | p[2 + i];
			hdr = 10;
		}

		/* Control frames carry at most 125 bytes and are never
		 * fragmented. */
		if (opcode >= 0x8 && (plen > 125 || fin == false)) {
			nsk_log("WS: malformed control frame\n");
			return false;
		}

		if (plen > NSK_WS_MAX_MESSAGE) {
			nsk_log("WS: frame too large\n");
			return false;
		}

		if (avail < hdr + (size_t)plen)
			return true;

		p += hdr;

		switch (opcode) {
		case WS_OP_CONT:
		case WS_OP_TEXT:
		case WS_OP_BINARY:
			if (opcode == WS_OP_CONT) {
				if (ws->msg_active == false) {
					nsk_log("WS: continuation with no "
						"message\n");
					return false;
				}
			} else {
				if (ws->msg_active) {
					char b[256];
					const uint8_t *h = ws->in.data;
					int k, o;

					nsk_log("WS: new message inside a "
						"fragmented one\n");
					/* WSDESYNC: is this a real second message,
					 * or a header read from the middle of a
					 * payload? Garbage bytes, an absurd plen or a
					 * previous frame whose length does not match
					 * what was consumed say the stream slipped. */
					o = snprintf(b, sizeof(b),
						"WSDESYNC op=%u fin=%d plen=%lu hdr=%u "
						"inlen=%u msgop=%u msglen=%u "
						"prev=[%02x %02x plen=%lu fin=%d] "
						"bytes=",
						opcode, fin, (unsigned long)plen,
						(unsigned)hdr, (unsigned)ws->in.len,
						ws->msg_opcode, (unsigned)ws->msg.len,
						ws_last_hdr[0], ws_last_hdr[1],
						(unsigned long)ws_last_plen,
						ws_last_fin);
					for (k = 0; k < 16 && (size_t)k < avail &&
					     o < (int)sizeof(b) - 4; k++)
						o += snprintf(b + o, sizeof(b) - o,
							      "%02x", h[k]);
					snprintf(b + o, sizeof(b) - o, "\n");
					nsk_log(b);
					return false;
				}
				ws->msg_active = true;
				ws->msg_opcode = opcode;
				ws->msg.len = 0;
			}

			if (ws->msg.len + (size_t)plen > NSK_WS_MAX_MESSAGE) {
				nsk_log("WS: message too large\n");
				return false;
			}

			if (buf_append(&ws->msg, p, (size_t)plen) == false)
				return false;

			if (fin) {
				/* A close already in flight means the message
				 * is arriving after we said goodbye; the RFC
				 * lets it be discarded. */
				if (ws->state == WS_OPEN) {
					ws_trace_rx(ws);
					delivered++;
					ws_emit(ws,
						ws->msg_opcode == WS_OP_TEXT
							? NSK_WS_TEXT
							: NSK_WS_BINARY,
						ws->msg.data, ws->msg.len,
						0, NULL, false);
				}
				ws->msg_active = false;
				ws->msg.len = 0;
			}
			break;

		case WS_OP_PING:
			/* Answered even while closing: the peer is entitled to
			 * a pong until the connection actually goes. */
			if (ws_queue_frame(ws, WS_OP_PONG, p, (size_t)plen,
					   true) == false)
				return false;
			break;

		case WS_OP_PONG:
			break;

		case WS_OP_CLOSE:
		{
			uint16_t code = 1005;	/* "no status received" */
			char reason[124];
			size_t rlen = 0;

			reason[0] = '\0';

			/* RFC 6455 7.4.1: a one-byte payload, and the codes
			 * reserved for local use (1005/1006/1015), 1004 and
			 * anything below 1000 or in the unassigned gap must
			 * not arrive on the wire -- fail with 1002 rather
			 * than echo them back as our own close. */
			if (plen == 1)
				return false;
			if (plen >= 2) {
				code = (uint16_t)((p[0] << 8) | p[1]);
				if (code < 1000 || code == 1004 ||
				    code == 1005 || code == 1006 ||
				    /* 1014 (Bad Gateway) is registered and
				     * a proxy really does send it. */
				    (code >= 1015 && code < 3000) ||
				    code >= 5000)
					return false;
				rlen = (size_t)plen - 2;
				if (rlen > sizeof(reason) - 1)
					rlen = sizeof(reason) - 1;
				memcpy(reason, p + 2, rlen);
				reason[rlen] = '\0';
			}

			ws->close_received = true;
			ws->close_code = code;
			snprintf(ws->close_reason, sizeof(ws->close_reason),
				 "%s", reason);

			/* Echo the close, then let the socket go. Both sides
			 * having sent one is what makes the closure clean, and
			 * that is the flag the API reports. */
			ws_queue_close(ws, code == 1005 ? 1000 : code, "");
			ws->state = WS_CLOSING;
			break;
		}

		default:
			nsk_log("WS: unknown opcode\n");
			return false;
		}

		ws_last_hdr[0] = ws->in.data[0];
		ws_last_hdr[1] = ws->in.data[1];
		ws_last_plen = plen;
		ws_last_fin = fin;
		buf_consume(&ws->in, hdr + (size_t)plen);
	}

	return true;
}

/* ---- the state machine -------------------------------------------------- */

static void ws_pump_out(nsk_ws *ws)
{
	while (ws->out.len > 0) {
		int n = ws_write(ws, ws->out.data, ws->out.len);

		if (n < 0) {
			ws_fail(ws, "send failed");
			return;
		}
		if (n == 0)
			return;			/* would block; try later */

		ws->tx_bytes += (unsigned long)n;
		buf_consume(&ws->out, (size_t)n);
		ws_q_drain(ws, (size_t)n);
	}
}

/* Deliver what is framed in ws->in. False when the peer broke the framing,
 * and the connection is closed for it already. */
static bool ws_deliver(nsk_ws *ws)
{
	if ((ws->state != WS_OPEN && ws->state != WS_CLOSING) ||
	    ws_process_frames(ws))
		return true;
	ws_queue_close(ws, 1002, "protocol error");
	ws_pump_out(ws);
	ws_finish(ws, 1002, "protocol error", false);
	return false;
}

static void ws_pump_in(nsk_ws *ws)
{
	uint8_t tmp[16384];
	int rounds = 0;
	bool read_any = false;

	/* Reads per poll. Like the budget in https_kolibri.c's h2_pump(),
	 * this is a THROUGHPUT CEILING and not just a fairness knob: the
	 * socket only advances while this callback runs, and although it is
	 * scheduled at 10 ms it does not run at all while script is on the
	 * stack -- and a page whose whole protocol lives on the socket keeps
	 * script on the stack for seconds at a time, because every message
	 * dispatched from the loop below runs its handlers before the next
	 * read.
	 *
	 * At 16 x 4K the cap was 64K per poll. web.telegram.org opens a chat
	 * by pushing the account's whole unacked backlog -- 944 KB on this
	 * account -- while its keepalive gives each ping five seconds to
	 * round-trip, three times, before it declares the connection dead,
	 * closes it and reconnects. The server then resends the same backlog
	 * from the start, so the client never gets far enough to acknowledge
	 * any of it: forty reconnects in one session, all identical, and the
	 * conversation never opened. A larger budget costs nothing when the
	 * socket is empty (the first would-block breaks out) and only bites
	 * when data really is waiting. */

	/* What the last poll framed but left undelivered (its time budget
	 * ran out) goes first. */
	if (ws->in.len > 0 && ws_deliver(ws) == false)
		return;

	while (rounds++ < 64) {
		int n;

		/* One read per poll even past the budget, so a socket whose
		 * neighbour spent it still completes its partial frames --
		 * unless enough is already waiting here. */
		if ((rounds > 1 || ws->in.len > 65536) && ws_over_budget())
			break;
		n = ws_read(ws, tmp, sizeof(tmp));

		if (n < 0) {
			if (ws->state == WS_CLOSING) {
				/* The peer hung up after the exchange: that is
				 * the normal end of a clean close. */
				ws_finish(ws, ws->close_received
						? ws->close_code : 1000,
					  ws->close_reason,
					  ws->close_received && ws->close_sent);
			} else {
				char why[64];

				snprintf(why, sizeof(why),
					 "connection lost st=%d err=%d",
					 (int)ws->state, ws->last_err);
				ws_fail(ws, why);
			}
			return;
		}
		if (n == 0) {
			if (read_any)
				ws->rx_polls++;
			return;
		}

		read_any = true;
		ws->rx_bytes += (unsigned long)n;
		if (buf_append(&ws->in, tmp, (size_t)n) == false) {
			ws_fail(ws, "out of memory");
			return;
		}

		if (ws->state == WS_HANDSHAKE) {
			int rc = ws_check_handshake(ws);

			if (rc < 0) {
				ws_fail(ws, "handshake rejected");
				return;
			}
			if (rc == 0)
				continue;

			ws->state = WS_OPEN;
			{ char b[192]; snprintf(b, sizeof(b),
				"WSOPEN %.120s:%.8s%.40s\n", ws->host,
				ws->port, ws->resource); nsk_log(b); }
			ws_emit(ws, NSK_WS_OPEN, NULL, 0, 0, NULL, false);
		}

		if (ws_deliver(ws) == false)
			return;
	}

	/* Fell out with the budget spent rather than with an empty socket:
	 * more was waiting than one poll would take. A run whose WSCLOSE
	 * reports capped > 0 is a run where this cap, and not the link, set
	 * the receive rate. */
	if (read_any) {
		ws->rx_polls++;
		ws->rx_capped++;
	}
}

/**
 * Act on what connect() answered for a socket in WS_CONNECTING.
 *
 * Moves on to the TLS or HTTP handshake once the connection is up, stays
 * put while it is still being dialled (the setup watchdog is the bound),
 * and fails on anything else.
 */
static void ws_tunnel_step(nsk_ws *ws);

static void ws_connecting(nsk_ws *ws, int ret)
{
	if (ret != 0 && nsk_neterr != KE_ISCONN) {
		if (nsk_neterr != KE_INPROGRESS && nsk_neterr != KE_ALREADY) {
			char why[48];

			snprintf(why, sizeof(why), "connect failed err=%d",
				 nsk_neterr);
			ws_fail(ws, why);
		}
		return;			/* still dialling */
	}

	if (ws->px != NULL) {
		ws->px_len = nsk_proxy_connect_req(ws->px, ws->px_buf,
				(int)sizeof(ws->px_buf), ws->host, ws->port);
		ws->px_off = 0;
		if (ws->px_len < 0) {
			ws_fail(ws, "proxy request too long");
			return;
		}
		ws->state = WS_TUNNEL;
		ws_tunnel_step(ws);
		return;
	}

	ws->state = ws->secure ? WS_TLS : WS_HANDSHAKE;
	if (ws->secure == false)
		ws_pump_out(ws);
}

/** WS_TUNNEL: the same CONNECT exchange as the HTTPS fetcher's. */
static void ws_tunnel_step(nsk_ws *ws)
{
	int ret, status, hlen;

	if (ws->px_off < ws->px_len) {
		ret = ks_send(ws->sock, ws->px_buf + ws->px_off,
			      ws->px_len - ws->px_off, 0);
		if (ret < 0) {
			if (nsk_neterr != KE_WOULDBLOCK)
				ws_fail(ws, "proxy connection failed");
			return;
		}
		ws->px_off += ret;
		if (ws->px_off < ws->px_len)
			return;
		ws->px_len = 0;
	}

	for (;;) {
		ret = ks_recv(ws->sock, ws->px_buf + ws->px_len,
			      (int)sizeof(ws->px_buf) - 1 - ws->px_len,
			      KMSG_DONTWAIT);
		if (ret < 0 && nsk_neterr == KE_WOULDBLOCK)
			return;
		if (ret <= 0) {
			ws_fail(ws, "proxy closed the connection");
			return;
		}
		ws->px_len += ret;
		hlen = nsk_proxy_reply(ws->px_buf, ws->px_len,
				       (int)sizeof(ws->px_buf) - 1, &status);
		if (hlen == 0)
			continue;
		{ char b[160]; snprintf(b, sizeof(b),
			"WSPROXY CONNECT %.60s:%s -> %d\n",
			ws->host, ws->port, status); nsk_log(b); }
		if (hlen < 0 || hlen != ws->px_len ||
		    status < 200 || status > 299) {
			char why[48];

			snprintf(why, sizeof(why), "proxy refused (%d)",
				 status);
			ws_fail(ws, why);
			return;
		}
		break;
	}

	ws->state = ws->secure ? WS_TLS : WS_HANDSHAKE;
	if (ws->secure == false)
		ws_pump_out(ws);
}

static void ws_step(nsk_ws *ws)
{
	if (ws->doomed != NULL) {
		const char *why = ws->doomed;

		ws->doomed = NULL;
		ws_fail(ws, why);
		return;
	}

	switch (ws->state) {
	case WS_RESOLVE:
		switch (nsk_adns_poll(&ws->adns,
				      ws->px ? ws->px->host : ws->host,
				      ws->px ? ws->px->port : ws->port)) {
		case 0:
			break;		/* still in flight */
		case 1:
			ws->sock = ks_socket(KAF_INET,
					     KSOCK_STREAM | (int)KSO_NONBLOCK,
					     KIPPROTO_TCP);
			if (ws->sock < 0) {
				ws_fail(ws, "no socket");
				break;
			}
			ws->state = WS_CONNECTING;
			ws_connecting(ws, ks_connect(ws->sock, ws->adns.raddr,
						     ws->adns.raddrlen));
			break;
		default:
			ws_fail(ws, "host does not resolve");
			break;
		}
		break;

	case WS_CONNECTING:
		/* Re-issuing connect() is the side-effect-free way to ask
		 * this stack whether the socket is up: EALREADY while the
		 * handshake runs, EISCONN once it has. Writing to a socket
		 * that is still dialling would be buffered in the send ring
		 * and the first read would come back 0 -- which reads as a
		 * peer that hung up, and was reported as "connection lost"
		 * for every wss:// the moment lookups started working. */
		ws_connecting(ws, ks_connect(ws->sock, ws->adns.raddr,
					     ws->adns.raddrlen));
		break;

	case WS_TUNNEL:
		ws_tunnel_step(ws);
		break;

	case WS_TLS:
	{
		int ret = mbedtls_ssl_handshake(ws->ssl);

		if (ret == 0) {
			ws->state = WS_HANDSHAKE;
			ws_pump_out(ws);
		} else if (ret != MBEDTLS_ERR_SSL_WANT_READ &&
			   ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
			ws_fail(ws, "TLS handshake failed");
		}
		break;
	}

	case WS_HANDSHAKE:
	case WS_OPEN:
	case WS_CLOSING:
		ws_pump_out(ws);
		if (ws->state != WS_CLOSED)
			ws_pump_in(ws);

		/* Both close frames exchanged and ours is on the wire: the
		 * handshake is complete, so stop rather than wait for the
		 * peer's FIN. */
		if (ws->state == WS_CLOSING && ws->close_sent &&
		    ws->close_received && ws->out.len == 0) {
			ws_finish(ws, ws->close_code, ws->close_reason, true);
		}
		break;

	case WS_CLOSED:
		break;
	}

	if (ws->state < WS_OPEN && ws->state != WS_CLOSED &&
	    ks_now_cs() - ws->started_cs > NSK_WS_SETUP_CS) {
		ws_fail(ws, "handshake timed out");
	}
}

static void ws_free(nsk_ws *ws)
{
	nsk_adns_cancel(&ws->adns);

	if (ws->ssl != NULL) {
		mbedtls_ssl_free(ws->ssl);
		free(ws->ssl);
	}
	if (ws->sock >= 0)
		ks_close(ws->sock);

	buf_free(&ws->out);
	buf_free(&ws->in);
	buf_free(&ws->msg);
	free(ws->q);

	free(ws->host);
	free(ws->port);
	free(ws->resource);
	free(ws->key_b64);
	free(ws);
}

static void nsk_ws_arm(void)
{
	if (nsk_ws_poll_armed)
		return;

	nsk_ws_poll_armed = true;
	guit->misc->schedule(NSK_WS_POLL_MS, nsk_ws_poll_cb, NULL);
}

static void nsk_ws_poll_cb(void *unused)
{
	nsk_ws **cur = &nsk_ws_list;
	bool any = false;
	uint64_t outer_deadline = ws_deliver_deadline;

	(void)unused;
	nsk_ws_poll_armed = false;

	/* A poll nested inside a page handler keeps the outer one's. */
	if (outer_deadline == 0) {
		uint64_t now = 0;

		nsu_getmonotonic_ms(&now);
		ws_deliver_deadline = now + NSK_WS_DELIVER_MS;
	}

	while (*cur != NULL) {
		nsk_ws *ws = *cur;

		if (ws->state != WS_CLOSED)
			ws_step(ws);

		/* A closed connection stays on the list only while the client
		 * still holds it, so that the binding can read its final
		 * state; once dropped, it goes. */
		if (ws->state == WS_CLOSED && ws->pw == NULL) {
			*cur = ws->next;
			ws_free(ws);
			continue;
		}

		if (ws->state != WS_CLOSED)
			any = true;

		cur = &ws->next;
	}

	ws_deliver_deadline = outer_deadline;

	if (any)
		nsk_ws_arm();
}

/* documented in nsk_websocket.h */
void nsk_ws_pump(void)
{
	/* The self-scheduled 10ms callback is the idle-time driver, and under
	 * load it is not a 10ms callback at all: the frontend scheduler that
	 * runs it caps its per-sweep work, so during a speedtest download
	 * stage a live socket saw TWO polls in ten seconds -- the server's
	 * PONG sat unread past the page's timeout and the engine declared the
	 * connection dead (WSCLOSE rx=190 polls=2 in the log). The HTTP
	 * fetchers never starve because the core calls their poll entry every
	 * event-loop turn; this is the same entry for the sockets, called
	 * from the HTTPS fetcher's poll. The armed flag is untouched: the
	 * scheduled callback stays as the driver of last resort for when no
	 * fetch poll is running. */
	nsk_ws_poll_cb(NULL);
}

/* ---- public interface --------------------------------------------------- */

/* documented in nsk_websocket.h */
nsk_ws *nsk_ws_open(const char *url, const char *protocols, const char *origin,
		    nsk_ws_cb cb, void *pw)
{
	nsk_ws *ws;
	const char *p;
	const char *hostpart;
	const char *slash;
	const char *colon;
	size_t hostlen;
	bool secure;

	if (url == NULL)
		return NULL;

	if (strncmp(url, "wss://", 6) == 0) {
		secure = true;
		p = url + 6;
	} else if (strncmp(url, "ws://", 5) == 0) {
		secure = false;
		p = url + 5;
	} else {
		return NULL;
	}

	hostpart = p;
	slash = strchr(p, '/');
	colon = memchr(p, ':', (slash != NULL) ? (size_t)(slash - p)
					       : strlen(p));

	hostlen = (colon != NULL) ? (size_t)(colon - hostpart)
		: (slash != NULL) ? (size_t)(slash - hostpart)
		: strlen(hostpart);
	if (hostlen == 0)
		return NULL;

	ws = calloc(1, sizeof(*ws));
	if (ws == NULL)
		return NULL;

	ws->sock = -1;
	ws->secure = secure;
	ws->cb = cb;
	ws->pw = pw;
	ws->started_cs = ks_now_cs();
	ws->state = WS_RESOLVE;

	ws->host = malloc(hostlen + 1);
	if (ws->host == NULL) {
		free(ws);
		return NULL;
	}
	memcpy(ws->host, hostpart, hostlen);
	ws->host[hostlen] = '\0';

	if (colon != NULL) {
		size_t plen = (slash != NULL) ? (size_t)(slash - colon - 1)
					      : strlen(colon + 1);

		ws->port = malloc(plen + 1);
		if (ws->port != NULL) {
			memcpy(ws->port, colon + 1, plen);
			ws->port[plen] = '\0';
		}
	} else {
		ws->port = strdup(secure ? "443" : "80");
	}

	/* The path is ENCODED, not rejected: a space in a query string is
	 * common and a browser sends it as %20. Returning NULL for it left
	 * the constructor with a socket that never opens and never reports
	 * anything -- the binding only raises SyntaxError for a bad scheme. */
	ws->resource = ws_encode_resource(
			(slash != NULL && slash[0] != '\0') ? slash : "/");

	if (ws->port == NULL || ws->resource == NULL) {
		ws_free(ws);
		return NULL;
	}

	/* A host or port that would break the request line really is an
	 * invalid URL: NULL here is the constructor's SyntaxError. */
	if (ws_field_clean(ws->host) == false ||
	    ws_field_clean(ws->port) == false) {
		ws_free(ws);
		return NULL;
	}

	/* From here on the URL is known good, so every failure is reported
	 * asynchronously through the callback instead of by returning NULL:
	 * the object exists, it just never opens.
	 *
	 * The address is looked up asynchronously and the socket dialled from
	 * the poll: this used to call network.obj's blocking getaddrinfo,
	 * which stopped being loadable once the HTTPS fetcher grew its own
	 * resolver, so every wss:// URL failed here with "no resolver".
	 */
	{
		unsigned char ip[4];
		const char *dh, *dp;

		ws->px = nsoption_bool(http_proxy)
			? nsk_proxy_for(ws->host) : NULL;
		dh = ws->px ? ws->px->host : ws->host;
		dp = ws->px ? ws->px->port : ws->port;
		if (nsk_dns_ip4_literal(dh, ip)) {
			ws->adns.raddrlen = nsk_adns_sockaddr(ws->adns.raddr,
							      ip, dp);
			if (ws->adns.raddrlen == 0)
				ws->doomed = "bad port";
			else
				ws->adns.done = 1;
		} else if (nsk_adns_begin(&ws->adns, dh) != 0) {
			ws->doomed = "no resolver";
		}
	}

	if (ws->doomed == NULL &&
	    ws_send_handshake(ws, protocols, origin) == false &&
	    ws->doomed == NULL) {
		ws->doomed = "out of memory";
	}

	if (ws->doomed == NULL && secure) {
		mbedtls_ssl_config *conf = nsk_tls_config_h1();

		if (conf == NULL) {
			ws->doomed = "no TLS";
		} else if ((ws->ssl = calloc(1, sizeof(*ws->ssl))) == NULL) {
			ws->doomed = "out of memory";
		} else {
			mbedtls_ssl_init(ws->ssl);
			if (mbedtls_ssl_setup(ws->ssl, conf) != 0 ||
			    mbedtls_ssl_set_hostname(ws->ssl, ws->host) != 0) {
				ws->doomed = "TLS setup failed";
			} else {
				mbedtls_ssl_set_bio(ws->ssl, ws, ws_bio_send,
						    ws_bio_recv, NULL);
			}
		}
	}

	ws->next = nsk_ws_list;
	nsk_ws_list = ws;

	nsk_ws_arm();

	return ws;
}

/* documented in nsk_websocket.h */
bool nsk_ws_send(nsk_ws *ws, const void *data, size_t len, bool binary)
{
	if (ws == NULL || ws->state != WS_OPEN || ws->close_sent) {
		{ char b[120]; snprintf(b, sizeof(b),
			"WSTX-DROP st=%d %u%s", ws ? (int)ws->state : -1,
			(unsigned)len, "\n"); nsk_log(b); }
		return false;
	}

	{ char b[120]; int k = (int)len;
	  if (k > 40) k = 40;
	  snprintf(b, sizeof(b), "WSTX %u [%.*s]%s", (unsigned)len,
		   binary ? 0 : k, (const char *)data, "\n");
	  nsk_log(b); }

	/* A queue the link cannot drain: the API's answer is to fail the
	 * connection, so the page sees `error` and close(1006). Dropping the
	 * message silently (as this used to) left the server assembling a
	 * file with a chunk missing and nobody told. */
	if (ws->out.len + len > NSK_WS_MAX_SEND_Q) {
		nsk_log("WS: send queue full, failing the connection\n");
		/* Closed BEFORE the callbacks: ws_emit runs the page's
		 * onerror synchronously, and a handler that calls send()
		 * again would otherwise re-enter here with the connection
		 * still reading as OPEN and queue on top of the queue that
		 * just overflowed. The guard at the top of this function
		 * rejects the nested call once close_sent is set. */
		ws->close_sent = true;
		ws_emit(ws, NSK_WS_ERROR, NULL, 0, 0, "send queue full", false);
		ws_finish(ws, 1006, "", false);
		return false;
	}

	if (ws_queue_frame(ws, binary ? WS_OP_BINARY : WS_OP_TEXT, data, len,
			   true) == false)
		return false;

	nsk_ws_arm();

	return true;
}

/* documented in nsk_websocket.h */
void nsk_ws_close(nsk_ws *ws, uint16_t code, const char *reason)
{
	if (ws == NULL || ws->state == WS_CLOSED)
		return;

	if (ws->state < WS_OPEN) {
		/* Nothing was ever established, so there is no handshake to
		 * run: the API calls this an abnormal closure. */
		ws_finish(ws, 1006, "", false);
		return;
	}

	{ char b[120]; snprintf(b, sizeof(b), "WSAPPCLOSE code=%u%s",
		(unsigned)code, "\n"); nsk_log(b); }
	ws_queue_close(ws, code != 0 ? code : 1000, reason);
	ws->state = WS_CLOSING;

	nsk_ws_arm();
}

/* documented in nsk_websocket.h */
void nsk_ws_destroy(nsk_ws *ws)
{
	if (ws == NULL)
		return;

	/* Detach the client but leave the connection to finish its close;
	 * the poll reaps it once it reaches CLOSED. */
	ws->pw = NULL;
	ws->cb = NULL;

	if (ws->state != WS_CLOSED && ws->state >= WS_OPEN)
		nsk_ws_close(ws, 1001, "");
	else if (ws->state != WS_CLOSED)
		ws_finish(ws, 1006, "", false);

	nsk_ws_arm();
}

/* documented in nsk_websocket.h */
size_t nsk_ws_buffered(const nsk_ws *ws)
{
	if (ws == NULL)
		return 0;

	/* What the API means by bufferedAmount is payload not yet handed to
	 * the network, so the frame headers and any handshake bytes still in
	 * the queue do not count. */
	return ws_q_payload(ws);
}

/* documented in nsk_websocket.h */
const char *nsk_ws_protocol(const nsk_ws *ws)
{
	return (ws != NULL) ? ws->protocol : "";
}

/* documented in nsk_websocket.h */
const char *nsk_ws_extensions(const nsk_ws *ws)
{
	(void)ws;

	return "";
}

/* documented in nsk_websocket.h */
void nsk_ws_close_sockets(void)
{
	nsk_ws *ws;

	/* Sockets only, no heap teardown: this runs from the atexit handler,
	 * which is reached from __assert_func() -- i.e. while unwinding from
	 * the heap corruption being reported. mbedtls_ssl_free() and the
	 * buffer frees on that path can fault and take the rest of the
	 * handler (every h2 and pooled HTTPS socket) with them. */
	for (ws = nsk_ws_list; ws != NULL; ws = ws->next) {
		if (ws->sock >= 0) {
			ks_close(ws->sock);
			ws->sock = -1;
		}
	}
}

/* documented in nsk_websocket.h */
void nsk_ws_finalise(void)
{
	while (nsk_ws_list != NULL) {
		nsk_ws *ws = nsk_ws_list;

		nsk_ws_list = ws->next;
		ws->cb = NULL;
		ws->pw = NULL;
		ws_free(ws);
	}
}
