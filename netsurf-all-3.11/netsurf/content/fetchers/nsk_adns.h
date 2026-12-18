/*
 * Copyright 2026 NetSurf Browser Project
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

/**
 * \file
 * Asynchronous DNS lookup for the ColibriOS fetchers.
 *
 * A query goes out over a non-blocking UDP socket to the stack's resolver
 * and the caller polls for the answer from its own state machine, so a
 * lookup never holds the event loop. This replaced network.obj's blocking
 * getaddrinfo, whose 5 s single-attempt timeout froze the browser once per
 * unresolved host.
 *
 * The implementation lives in https_kolibri.c beside the fetcher that grew
 * it; the WebSocket client uses the same one, having previously had only
 * network.obj to call -- which the async work left unloaded, so every
 * wss:// URL failed with "no resolver" and never opened a socket at all.
 */

#ifndef NETSURF_CONTENT_FETCHERS_NSK_ADNS_H
#define NETSURF_CONTENT_FETCHERS_NSK_ADNS_H

#include "nsk_dns.h"

struct nsk_adns {
	int            sock;	/* UDP socket to <resolver>:53; 0 = none */
	unsigned short id;
	int            done;	/* 0 in flight, 1 raddr valid, -1 failed */
	int            tries;
	unsigned int   sent_cs;	/* last attempt went out */
	unsigned int   t0_cs;	/* first attempt went out */
	unsigned char  q[NSK_DNS_QUERY_MAX];
	int            qlen;
	unsigned char  raddr[16];	/* resolved sockaddr, port set */
	int            raddrlen;
};

/**
 * Fill \a dst with a ColibriOS sockaddr for ip:port.
 *
 * \return its length (16), or 0 for a port outside 1-65535.
 */
int nsk_adns_sockaddr(unsigned char *dst, const unsigned char ip[4],
		      const char *port);

/**
 * Drop an in-flight lookup, releasing its socket.
 */
void nsk_adns_cancel(struct nsk_adns *a);

/**
 * Kick off a lookup for \a host.
 *
 * \return 0 = in flight (poll for it); -1 = could not even start (no
 *         resolver configured, no socket).
 */
int nsk_adns_begin(struct nsk_adns *a, const char *host);

/**
 * Advance an in-flight lookup; never blocks.
 *
 * \return 0 still in flight, 1 \a a->raddr is valid, -1 failed.
 */
int nsk_adns_poll(struct nsk_adns *a, const char *host, const char *port);

#endif
