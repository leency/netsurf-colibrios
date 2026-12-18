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
 * HTTP proxy settings and the CONNECT exchange (see nsk_proxy.h).
 */

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

#include "nsk_proxy.h"

static void copy_trim(char *dst, size_t cap, const char *s, size_t n)
{
	while (n > 0 && isspace((unsigned char)*s)) { s++; n--; }
	while (n > 0 && isspace((unsigned char)s[n - 1])) n--;
	if (n >= cap)
		n = cap - 1;
	memcpy(dst, s, n);
	dst[n] = '\0';
}

static void base64(char *dst, size_t cap, const unsigned char *s, size_t n)
{
	static const char tab[] =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
		"0123456789+/";
	size_t o = 0, i;

	for (i = 0; i < n && o + 5 < cap; i += 3) {
		unsigned int v = (unsigned int)s[i] << 16;

		if (i + 1 < n) v |= (unsigned int)s[i + 1] << 8;
		if (i + 2 < n) v |= s[i + 2];
		dst[o++] = tab[(v >> 18) & 63];
		dst[o++] = tab[(v >> 12) & 63];
		dst[o++] = (i + 1 < n) ? tab[(v >> 6) & 63] : '=';
		dst[o++] = (i + 2 < n) ? tab[v & 63] : '=';
	}
	dst[o] = '\0';
}

int nsk_proxy_parse_ini(const char *text, struct nsk_proxy *out)
{
	char host[256] = "", port[16] = "", user[128] = "", pass[128] = "";
	int in_proxy = 0;
	const char *p = text;
	char *c;

	memset(out, 0, sizeof(*out));

	while (p != NULL && *p != '\0') {
		const char *eol = strpbrk(p, "\r\n");
		size_t n = eol ? (size_t)(eol - p) : strlen(p);
		const char *l = p, *eq;

		p = eol ? eol + 1 : NULL;
		while (n > 0 && isspace((unsigned char)*l)) { l++; n--; }
		if (n == 0 || *l == ';' || *l == '#')
			continue;
		if (*l == '[') {
			in_proxy = (n >= 7 && strncasecmp(l, "[proxy]", 7) == 0);
			continue;
		}
		if (!in_proxy)
			continue;
		eq = memchr(l, '=', n);
		if (eq == NULL)
			continue;
		{
			char key[32], val[256];

			copy_trim(key, sizeof(key), l, (size_t)(eq - l));
			copy_trim(val, sizeof(val), eq + 1,
				  n - (size_t)(eq + 1 - l));
			if (!strcasecmp(key, "proxy"))
				snprintf(host, sizeof(host), "%s", val);
			else if (!strcasecmp(key, "port"))
				snprintf(port, sizeof(port), "%s", val);
			else if (!strcasecmp(key, "user"))
				snprintf(user, sizeof(user), "%s", val);
			else if (!strcasecmp(key, "password"))
				snprintf(pass, sizeof(pass), "%s", val);
		}
	}

	/* Forgiving about the address: "http://1.2.3.4:3128/" is what people
	 * paste from a proxy app's screen. */
	c = host;
	if (!strncasecmp(c, "http://", 7))
		c += 7;
	memmove(host, c, strlen(c) + 1);
	c = strchr(host, '/');
	if (c != NULL)
		*c = '\0';
	c = strchr(host, ':');
	if (c != NULL) {
		*c = '\0';
		if (port[0] == '\0')
			snprintf(port, sizeof(port), "%s", c + 1);
	}
	if (host[0] == '\0' || host[0] == '<')
		return 0;

	snprintf(out->host, sizeof(out->host), "%s", host);
	/* http.obj's default when port= is missing. */
	snprintf(out->port, sizeof(out->port), "%s",
		 (port[0] >= '0' && port[0] <= '9') ? port : "80");

	if (user[0] != '\0') {
		char up[260], b64[360];

		snprintf(up, sizeof(up), "%s:%s", user, pass);
		base64(b64, sizeof(b64), (const unsigned char *)up, strlen(up));
		snprintf(out->auth, sizeof(out->auth),
			 "Proxy-Authorization: Basic %s\r\n", b64);
	}
	return 1;
}

const struct nsk_proxy *nsk_proxy_for(const char *host)
{
	static struct nsk_proxy px;
	static int state;		/* 0 unread, 1 proxy, 2 direct */

	if (state == 0) {
		static char text[8192];
		FILE *fp = fopen(NSK_PROXY_INI, "rb");
		size_t n = 0;

		if (fp != NULL) {
			n = fread(text, 1, sizeof(text) - 1, fp);
			fclose(fp);
		}
		text[n] = '\0';
		state = nsk_proxy_parse_ini(text, &px) ? 1 : 2;
	}
	if (state != 1 || host == NULL)
		return NULL;
	if (!strcasecmp(host, "localhost") || !strncmp(host, "127.", 4))
		return NULL;
	return &px;
}

int nsk_proxy_connect_req(const struct nsk_proxy *px, char *buf, int cap,
			  const char *host, const char *port)
{
	int n = snprintf(buf, (size_t)cap,
			 "CONNECT %s:%s HTTP/1.1\r\n"
			 "Host: %s:%s\r\n"
			 "Proxy-Connection: keep-alive\r\n"
			 "%s\r\n",
			 host, port, host, port, px->auth);

	return (n < 0 || n >= cap) ? -1 : n;
}

int nsk_proxy_reply(const char *buf, int len, int cap, int *status)
{
	int i;

	*status = 0;
	for (i = 3; i < len; i++) {
		if (buf[i - 3] == '\r' && buf[i - 2] == '\n' &&
		    buf[i - 1] == '\r' && buf[i] == '\n') {
			/* "HTTP/1.x NNN reason" */
			if (len >= 12 && !strncmp(buf, "HTTP/", 5)) {
				const char *sp = memchr(buf, ' ', (size_t)i);

				if (sp != NULL && isdigit((unsigned char)sp[1]) &&
				    isdigit((unsigned char)sp[2]) &&
				    isdigit((unsigned char)sp[3]))
					*status = (sp[1] - '0') * 100 +
						  (sp[2] - '0') * 10 +
						  (sp[3] - '0');
			}
			return i + 1;
		}
	}
	return (len >= cap) ? -1 : 0;
}
