/*
 * Host test for content/fetchers/nsk_proxy.c: network.ini parsing, Basic
 * credentials, the CONNECT request and the proxy's answer.
 *
 *   gcc -I../netsurf-all-3.11/netsurf/content/fetchers proxytest.c \
 *       ../netsurf-all-3.11/netsurf/content/fetchers/nsk_proxy.c -o proxytest
 */

#include <stdio.h>
#include <string.h>

#include "nsk_proxy.h"

static int fails;

#define CHECK(c) do { if (!(c)) { fails++; \
	printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

int main(void)
{
	struct nsk_proxy px;
	char buf[768];
	int st, n;

	/* The shipped file: everything commented out. */
	CHECK(nsk_proxy_parse_ini(
		"[ip1]\nip_type = auto\n\n[proxy]\n"
		";proxy  = <set your proxy IP-addr or domain name here>\n"
		";port   = <set your proxy port here>\n", &px) == 0);

	CHECK(nsk_proxy_parse_ini(
		"[ip1]\r\nproxy = wrong\r\n[proxy]\r\n"
		"proxy  = 192.168.1.5\r\nport   = 3128\r\n", &px) == 1);
	CHECK(!strcmp(px.host, "192.168.1.5"));
	CHECK(!strcmp(px.port, "3128"));
	CHECK(px.auth[0] == '\0');

	/* No port= : http.obj's default. Pasted URL form. */
	CHECK(nsk_proxy_parse_ini("[proxy]\nproxy=proxy.lan\n", &px) == 1);
	CHECK(!strcmp(px.port, "80"));
	CHECK(nsk_proxy_parse_ini("[Proxy]\nproxy=http://10.0.0.1:8080/\n",
				  &px) == 1);
	CHECK(!strcmp(px.host, "10.0.0.1") && !strcmp(px.port, "8080"));

	/* RFC 7617's example pair. */
	CHECK(nsk_proxy_parse_ini("[proxy]\nproxy=p\nport=1\n"
				  "user=Aladdin\npassword=open sesame\n",
				  &px) == 1);
	CHECK(!strcmp(px.auth, "Proxy-Authorization: Basic "
			       "QWxhZGRpbjpvcGVuIHNlc2FtZQ==\r\n"));

	n = nsk_proxy_connect_req(&px, buf, sizeof(buf), "example.com", "443");
	CHECK(n > 0 && !strncmp(buf, "CONNECT example.com:443 HTTP/1.1\r\n"
				     "Host: example.com:443\r\n", 57));
	CHECK(n > 4 && !strcmp(buf + n - 4, "==\r\n\r\n" + 2));

	CHECK(nsk_proxy_reply("HTTP/1.1 200 Connection es", 26, 767, &st) == 0);
	n = nsk_proxy_reply("HTTP/1.1 200 Connection established\r\n\r\n",
			    39, 767, &st);
	CHECK(n == 39 && st == 200);
	n = nsk_proxy_reply("HTTP/1.0 407 Auth\r\nX: y\r\n\r\n", 27, 767, &st);
	CHECK(n == 27 && st == 407);

	printf(fails ? "%d FAILED\n" : "all ok\n", fails);
	return fails != 0;
}
