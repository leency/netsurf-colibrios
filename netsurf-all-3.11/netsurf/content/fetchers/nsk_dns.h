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
 * DNS wire format: build an A query, parse the response.
 *
 * Pure functions over byte buffers -- no sockets, no syscalls, no
 * allocation -- so hosttools/dnstest.c can compile this file natively and
 * hold the parser to synthetic and live responses on the host. The async
 * transport (UDP over fn 75, retries, the HS_RESOLVE fetcher state) lives
 * in https_kolibri.c; network.obj's blocking getaddrinfo, which this
 * replaces, froze the whole browser for its 5 s timeout per lookup.
 */

#ifndef NETSURF_CONTENT_FETCHERS_NSK_DNS_H
#define NETSURF_CONTENT_FETCHERS_NSK_DNS_H

/** Longest name we will ask about (RFC 1035 limit, plus NUL). */
#define NSK_DNS_HOST_MAX 254

/** A query for that name fits in this (12 header + 255 name + 4 tail). */
#define NSK_DNS_QUERY_MAX 300

/**
 * Recognise a host that needs no resolver at all.
 *
 * Dotted-quad literals ("10.0.2.2") and "localhost". Strict: four decimal
 * parts, each 0-255, digits only -- "1.2.3", "1.2.3.4.5" and hex/octal
 * forms are not literals and fall through to DNS, same as network.obj.
 *
 * \return 1 and fills \a out (network byte order) for a literal, else 0.
 */
int nsk_dns_ip4_literal(const char *host, unsigned char out[4]);

/**
 * Build a recursion-desired A/IN query for \a host.
 *
 * A trailing dot ("example.com.") is accepted and ignored. Overlong names
 * and empty/oversize labels are rejected.
 *
 * \return total packet length, or -1 if the name cannot be encoded.
 */
int nsk_dns_build_query(unsigned char *buf, int cap,
			const char *host, unsigned short id);

/** nsk_dns_parse_response() results. */
enum nsk_dns_result {
	NSK_DNS_OK = 1,		/**< out[] holds the first A record */
	NSK_DNS_FAIL = 0,	/**< valid answer, but no address (NXDOMAIN,
				     SERVFAIL, or a CNAME chain the server
				     did not follow) -- do not retry */
	NSK_DNS_IGNORE = -1	/**< not our answer / malformed -- keep
				     waiting for the real one */
};

/**
 * Parse a response to the query \a id for \a qhost.
 *
 * Walks the answer section for the first A/IN record; CNAME records in
 * between are skipped (every real resolver, slirp's included, chases the
 * chain server-side and appends the terminal A to the same response).
 * Compressed names are handled. Never reads past \a len, whatever the
 * packet claims.
 *
 * \return see enum nsk_dns_result; on NSK_DNS_OK \a out is the address in
 *         network byte order.
 */
int nsk_dns_parse_response(const unsigned char *msg, int len,
			   unsigned short id, const char *qhost,
			   unsigned char out[4]);

#endif
