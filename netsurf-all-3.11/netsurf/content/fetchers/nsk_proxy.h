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
 * HTTP proxy from /sys/settings/network.ini, the same [proxy] section
 * http.obj reads (proxy, port, user, password).
 *
 * http:// goes to the proxy as an absolute-URI request; https:// and the
 * WebSocket schemes open a CONNECT tunnel and run TLS (or the upgrade)
 * inside it. Only the proxy's own name is resolved here -- behind a proxy
 * the origin's name often does not resolve at all, which is the reason to
 * have one.
 *
 * The parsing and formatting functions are pure so hosttools/proxytest.c
 * can compile this file natively.
 */

#ifndef NETSURF_CONTENT_FETCHERS_NSK_PROXY_H
#define NETSURF_CONTENT_FETCHERS_NSK_PROXY_H

#define NSK_PROXY_INI "/sys/settings/network.ini"

struct nsk_proxy {
	char host[256];
	char port[8];
	/** "Proxy-Authorization: Basic ...\r\n", or "" without a user. */
	char auth[480];
};

/**
 * Pull the [proxy] section out of network.ini text.
 *
 * \return 1 and fills \a out when a proxy is configured, else 0.
 */
int nsk_proxy_parse_ini(const char *text, struct nsk_proxy *out);

/**
 * The proxy to use for \a host, or NULL to go direct.
 *
 * network.ini is read once, on first use. localhost and 127.x never go
 * through the proxy.
 */
const struct nsk_proxy *nsk_proxy_for(const char *host);

/**
 * Format the CONNECT request that opens a tunnel to host:port.
 *
 * \return its length, or -1 if it does not fit in \a cap.
 */
int nsk_proxy_connect_req(const struct nsk_proxy *px, char *buf, int cap,
			  const char *host, const char *port);

/**
 * Look for the end of the proxy's answer to CONNECT in the \a len bytes
 * received so far.
 *
 * \return 0 while the header is incomplete, the header's length once it is
 *         (\a status then holds the status code, 0 if the line was not
 *         HTTP), -1 if it cannot be one (too long).
 */
int nsk_proxy_reply(const char *buf, int len, int cap, int *status);

#endif
