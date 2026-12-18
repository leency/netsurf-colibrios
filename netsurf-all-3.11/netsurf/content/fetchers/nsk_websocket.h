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
 * RFC 6455 WebSocket client.
 *
 * Protocol only: this knows nothing about JavaScript. The binding in
 * javascript/quickjs/WebSocket.bnd drives it and turns the callbacks below
 * into DOM events.
 *
 * Every connection is non-blocking and driven from the scheduler, the same
 * way the fetchers are; nsk_ws_poll() arms itself while any connection is
 * live and stops when the last one closes.
 */

#ifndef NETSURF_CONTENT_FETCHERS_NSK_WEBSOCKET_H
#define NETSURF_CONTENT_FETCHERS_NSK_WEBSOCKET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct nsk_ws nsk_ws;

/** What the client is telling its owner about. */
enum nsk_ws_event {
	NSK_WS_OPEN,		/**< handshake accepted; the socket is open */
	NSK_WS_TEXT,		/**< a complete text message (UTF-8, not NUL
				 *   terminated) */
	NSK_WS_BINARY,		/**< a complete binary message */
	NSK_WS_CLOSE,		/**< closed; \a code and \a reason say why */
	NSK_WS_ERROR		/**< failed before or outside a clean close */
};

/**
 * Connection callback.
 *
 * \param pw      Client data given to nsk_ws_open()
 * \param ev      What happened
 * \param data    Message payload for TEXT/BINARY, else NULL
 * \param len     Payload length
 * \param code    Close code for CLOSE (1005 if the peer sent none)
 * \param reason  Close reason for CLOSE, never NULL (may be "")
 * \param clean   For CLOSE: whether the closing handshake completed
 */
typedef void (*nsk_ws_cb)(void *pw, enum nsk_ws_event ev,
			  const void *data, size_t len,
			  uint16_t code, const char *reason, bool clean);

/**
 * Start a connection.
 *
 * The opening handshake is sent as soon as the socket connects; nothing
 * blocks here beyond the DNS lookup, which the platform resolver makes
 * synchronous.
 *
 * \param url        ws:// or wss:// URL
 * \param protocols  Comma-separated subprotocol list, or NULL
 * \param origin     Value for the Origin header, or NULL to omit it
 * \param cb         Event callback
 * \param pw         Client data for \a cb
 * \return the connection, or NULL if \a url is not a valid WebSocket URL or
 *         the socket could not be created. A connection that fails later
 *         reports NSK_WS_ERROR through \a cb instead.
 */
nsk_ws *nsk_ws_open(const char *url, const char *protocols, const char *origin,
		    nsk_ws_cb cb, void *pw);

/**
 * Queue a message.
 *
 * \param binary  false for a text (UTF-8) message, true for binary
 * \return false if the connection is not open, or the send buffer is full
 */
bool nsk_ws_send(nsk_ws *ws, const void *data, size_t len, bool binary);

/**
 * Start the closing handshake.
 *
 * \param code    Close code, or 0 to send no status at all
 * \param reason  UTF-8 reason, at most 123 bytes; may be NULL
 */
void nsk_ws_close(nsk_ws *ws, uint16_t code, const char *reason);

/**
 * Release the client's reference.
 *
 * The connection stays alive until its close completes, so a script that
 * drops its WebSocket mid-close still gets the socket shut down properly --
 * it just stops hearing about it.
 */
void nsk_ws_destroy(nsk_ws *ws);

/** Bytes queued by nsk_ws_send() and not yet handed to the socket. */
size_t nsk_ws_buffered(const nsk_ws *ws);

/** Subprotocol the server selected; "" until the handshake completes. */
const char *nsk_ws_protocol(const nsk_ws *ws);

/** Extensions the server selected; always "" -- none are offered. */
const char *nsk_ws_extensions(const nsk_ws *ws);

/** Close every connection; called when the browser is shutting down. */
void nsk_ws_finalise(void);

/**
 * ks_close() every live WebSocket socket, freeing nothing.
 *
 * For the crash-exit path, where touching the heap is the hazard; the
 * orderly shutdown calls nsk_ws_finalise() instead.
 */
void nsk_ws_close_sockets(void);

/**
 * Advance every live socket now.
 *
 * Called from the HTTPS fetcher's poll entry, which the core runs every
 * event-loop turn, so socket progress does not depend on the starvable
 * scheduled callback. Cheap when nothing is live.
 */
void nsk_ws_pump(void);

#endif
