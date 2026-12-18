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
 * mbedTLS transport callbacks over a ColibriOS fn-75 socket.
 *
 * The HTTPS fetcher (per fetch and per shared h2 connection) and the
 * WebSocket client each had their own copy of these two; the fix for a
 * full transmit ring had to be carried from one to the next by hand, and the
 * WebSocket copy never counted what it received. The callers keep only the
 * part that differs -- where the socket comes from.
 */

#ifndef NETSURF_CONTENT_FETCHERS_NSK_TLSBIO_H
#define NETSURF_CONTENT_FETCHERS_NSK_TLSBIO_H

#include <stddef.h>

/* The includer brings mbedtls/ssl.h and mbedtls/net_sockets.h itself, after
 * whatever it defines first (https_kolibri.c: MBEDTLS_ALLOW_PRIVATE_ACCESS);
 * pulling them in here fixed their configuration too early. */
#include "content/fetchers/nsk_sock.h"

/* Receive syscalls made for TLS, for the F12 network line (kolibri_prof.c
 * reads them through nsk_tls_recv_counters() in https_kolibri.c, which
 * defines them). One mbedtls_ssl_read can issue several recvs, so these
 * count kernel round trips, not reads. */
extern unsigned int nsk_tls_recv_calls;
extern unsigned int nsk_tls_recv_empty;		/* returned EWOULDBLOCK */
extern unsigned long long nsk_tls_recv_bytes;	/* delivered */

static inline void nsk_tls_recv_note(int n)
{
	nsk_tls_recv_calls++;
	if (n < 0)
		nsk_tls_recv_empty++;
	else
		nsk_tls_recv_bytes += (unsigned long long) n;
}

/** mbedTLS f_send over \a sock. */
static inline int nsk_tlsbio_send(int sock, const unsigned char *buf,
		size_t len)
{
	int n = ks_send(sock, buf, (int) len, 0);

	if (n < 0)
		return (nsk_neterr == KE_WOULDBLOCK)
			? MBEDTLS_ERR_SSL_WANT_WRITE
			: MBEDTLS_ERR_NET_SEND_FAILED;
	/* A full transmit ring answers 0-bytes-taken with errorcode 0, not
	 * EWOULDBLOCK. mbedTLS's contract for f_send has no such value: its
	 * flush loop reads a 0 as "flushed", abandons the unsent tail of the
	 * record and lets the next write clobber it -- after which every
	 * record on the wire is torn and the server can only stay silent.
	 * Any request bigger than the ring could hit it; speedtest.net's
	 * 25 MB upload POST hit it every time. */
	if (n == 0)
		return MBEDTLS_ERR_SSL_WANT_WRITE;
	return n;
}

/** mbedTLS f_recv over \a sock. 0 is the peer's FIN: mbedTLS turns it into
 * CONN_EOF, which mbedtls_ssl_read() reports as 0. */
static inline int nsk_tlsbio_recv(int sock, unsigned char *buf, size_t len)
{
	int n = ks_recv(sock, buf, (int) len, KMSG_DONTWAIT);

	nsk_tls_recv_note(n);
	if (n < 0)
		return (nsk_neterr == KE_WOULDBLOCK)
			? MBEDTLS_ERR_SSL_WANT_READ
			: MBEDTLS_ERR_NET_RECV_FAILED;
	return n;
}

/** mbedtls_ssl_read that skips TLS 1.3 NewSessionTicket: mbedTLS 4 always
 * reports one as MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET, which is not an
 * error -- read on. */
static inline int nsk_ssl_read(mbedtls_ssl_context *ssl, unsigned char *buf,
		size_t len)
{
	int n;

	do
		n = mbedtls_ssl_read(ssl, buf, len);
	while (n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET);
	return n;
}

/** mbedtls_ssl_write, same skip: a write that meets the ticket in the record
 * layer reports it too. Treated as an error, it killed h2 connections
 * (habr's stylesheets). */
static inline int nsk_ssl_write(mbedtls_ssl_context *ssl,
		const unsigned char *buf, size_t len)
{
	int n;

	do
		n = mbedtls_ssl_write(ssl, buf, len);
	while (n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET);
	return n;
}

#endif
