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
 * DNS wire format (see nsk_dns.h for why this is transport-free).
 */

#include <string.h>
#include <strings.h>

#include "nsk_dns.h"

int nsk_dns_ip4_literal(const char *host, unsigned char out[4])
{
	int part = 0, val = 0, digits = 0;
	const char *p;

	if (host == NULL || host[0] == '\0')
		return 0;

	if (strcasecmp(host, "localhost") == 0) {
		out[0] = 127; out[1] = 0; out[2] = 0; out[3] = 1;
		return 1;
	}

	for (p = host; ; p++) {
		if (*p >= '0' && *p <= '9') {
			/* No leading-zero / octal forms: "010.1.1.1" is not
			 * what an URL means by it and browsers reject it too;
			 * plain "0" per part is still fine. */
			if (digits > 0 && val == 0)
				return 0;
			val = val * 10 + (*p - '0');
			digits++;
			if (val > 255 || digits > 3)
				return 0;
		} else if (*p == '.' || *p == '\0') {
			if (digits == 0)
				return 0;	/* empty part ("1..2.3") */
			if (part > 3)
				return 0;	/* five parts */
			out[part++] = (unsigned char)val;
			val = 0;
			digits = 0;
			if (*p == '\0')
				return part == 4;
		} else {
			return 0;	/* any other character: a name */
		}
	}
}

int nsk_dns_build_query(unsigned char *buf, int cap,
			const char *host, unsigned short id)
{
	int off, label_at;
	const char *p;

	if (host == NULL || buf == NULL)
		return -1;
	if (strlen(host) >= NSK_DNS_HOST_MAX)
		return -1;
	if (cap < 12 + (int)strlen(host) + 2 + 4)
		return -1;

	buf[0] = (unsigned char)(id >> 8);
	buf[1] = (unsigned char)id;
	buf[2] = 0x01;			/* RD */
	buf[3] = 0x00;
	buf[4] = 0x00; buf[5] = 0x01;	/* QDCOUNT = 1 */
	memset(buf + 6, 0, 6);		/* AN/NS/AR = 0 */

	off = 12;
	label_at = off++;		/* length byte of the pending label */
	buf[label_at] = 0;

	for (p = host; *p != '\0'; p++) {
		if (*p == '.') {
			if (p[1] == '\0')
				break;	/* trailing dot: the FQDN spelling */
			if (buf[label_at] == 0)
				return -1;	/* ".." or a leading dot */
			label_at = off++;
			buf[label_at] = 0;
		} else {
			if (buf[label_at] == 63)
				return -1;	/* label overflow */
			buf[off++] = (unsigned char)*p;
			buf[label_at]++;
		}
	}
	if (buf[label_at] == 0)
		return -1;	/* "", ".", or a host ending in ".." */

	buf[off++] = 0;			/* root */
	buf[off++] = 0x00; buf[off++] = 0x01;	/* QTYPE = A */
	buf[off++] = 0x00; buf[off++] = 0x01;	/* QCLASS = IN */
	return off;
}

/* Step over a (possibly compressed) name. Returns the offset just past it,
 * or -1 if it runs off the end. A compression pointer ends the name. */
static int dns_skip_name(const unsigned char *msg, int len, int off)
{
	while (off < len) {
		int c = msg[off];

		if (c == 0)
			return off + 1;
		if ((c & 0xC0) == 0xC0)
			return (off + 2 <= len) ? off + 2 : -1;
		if ((c & 0xC0) != 0)
			return -1;	/* 0x40/0x80: reserved forms */
		off += 1 + c;
	}
	return -1;
}

/* Case-insensitively compare the name at \a off against \a want.
 * Returns 1 match / 0 mismatch. Meeting a compression pointer counts as a
 * match: the question we echo back is never compressed in practice, and the
 * query id has already vouched for the packet -- this check only guards
 * against a stale answer from a previous query on a reused socket. */
static int dns_name_matches(const unsigned char *msg, int len, int off,
			    const char *want)
{
	const char *w = want;

	while (off < len) {
		int c = msg[off];

		if ((c & 0xC0) == 0xC0)
			return 1;
		if (c == 0)
			return *w == '\0' || strcmp(w, ".") == 0;
		if ((c & 0xC0) != 0)
			return 0;
		if (w != want) {
			if (*w != '.')
				return 0;
			w++;
		}
		off++;
		if (off + c > len)
			return 0;
		while (c-- > 0) {
			int a = msg[off++], b = (unsigned char)*w++;

			if (b == 0)
				return 0;
			if (a >= 'A' && a <= 'Z') a += 32;
			if (b >= 'A' && b <= 'Z') b += 32;
			if (a != b)
				return 0;
		}
	}
	return 0;
}

int nsk_dns_parse_response(const unsigned char *msg, int len,
			   unsigned short id, const char *qhost,
			   unsigned char out[4])
{
	int qd, an, i, off;

	if (msg == NULL || len < 12)
		return NSK_DNS_IGNORE;
	if (((msg[0] << 8) | msg[1]) != id)
		return NSK_DNS_IGNORE;
	if ((msg[2] & 0x80) == 0)
		return NSK_DNS_IGNORE;	/* a question, not an answer */
	if (((msg[2] >> 3) & 0x0F) != 0)
		return NSK_DNS_IGNORE;	/* not a standard query response */
	/* rcode: 0 is an answer, everything else (NXDOMAIN, SERVFAIL,
	 * REFUSED) is a firm "no address here". Retrying the same server
	 * with the same question buys nothing. */
	if ((msg[3] & 0x0F) != 0)
		return NSK_DNS_FAIL;
	/* Deliberately no TC check: a truncated response that still carries
	 * an A record in what did arrive is an answer; one that does not
	 * falls out at the bottom as NSK_DNS_FAIL. */

	qd = (msg[4] << 8) | msg[5];
	an = (msg[6] << 8) | msg[7];

	off = 12;
	for (i = 0; i < qd; i++) {
		if (i == 0 && qhost != NULL &&
		    !dns_name_matches(msg, len, off, qhost))
			return NSK_DNS_IGNORE;
		off = dns_skip_name(msg, len, off);
		if (off < 0 || off + 4 > len)
			return NSK_DNS_IGNORE;
		off += 4;		/* qtype + qclass */
	}

	for (i = 0; i < an; i++) {
		int type, klass, rdlen;

		off = dns_skip_name(msg, len, off);
		if (off < 0 || off + 10 > len)
			return NSK_DNS_IGNORE;
		type  = (msg[off] << 8) | msg[off + 1];
		klass = (msg[off + 2] << 8) | msg[off + 3];
		rdlen = (msg[off + 8] << 8) | msg[off + 9];
		off += 10;
		if (off + rdlen > len)
			return NSK_DNS_IGNORE;
		if (type == 1 && klass == 1 && rdlen == 4) {
			memcpy(out, msg + off, 4);
			return NSK_DNS_OK;
		}
		off += rdlen;		/* CNAME et al: keep walking */
	}

	return NSK_DNS_FAIL;		/* answered, but no A anywhere */
}
