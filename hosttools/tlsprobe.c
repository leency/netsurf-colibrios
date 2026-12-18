/*
 * tlsprobe -- reproduce the ColibriOS port's TLS handshake on the host.
 *
 * Same mbedTLS 2.16.6 sources, same config.h, same ssl_config as
 * content/fetchers/https_kolibri.c (PRESET_DEFAULT, VERIFY_NONE, SNI,
 * ALPN h2 + http/1.1). The only difference is the socket underneath, so
 * whatever a server says to this ClientHello it says to the port's.
 *
 *   tlsprobe <host> [port] [h1]
 *
 * "h1" selects the http/1.1-only ALPN config (the force_h1 twin).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* tcc ships no winsock headers, so declare the handful we use. All of
 * these live in ws2_32.dll; on x86_64 there is one calling convention, so
 * no decoration to worry about. */
typedef unsigned long long SOCKET;
#define INVALID_SOCKET ((SOCKET) ~0)

struct sockaddr { unsigned short sa_family; char sa_data[14]; };

struct addrinfo {
	int ai_flags, ai_family, ai_socktype, ai_protocol;
	size_t ai_addrlen;
	char *ai_canonname;
	struct sockaddr *ai_addr;
	struct addrinfo *ai_next;
};

#define AF_INET     2
#define SOCK_STREAM 1

int WSAStartup(unsigned short ver, void *data);
int WSAGetLastError(void);
SOCKET socket(int af, int type, int protocol);
int connect(SOCKET s, const struct sockaddr *name, int namelen);
int send(SOCKET s, const char *buf, int len, int flags);
int recv(SOCKET s, char *buf, int len, int flags);
int getaddrinfo(const char *node, const char *service,
		const struct addrinfo *hints, struct addrinfo **res);
void freeaddrinfo(struct addrinfo *ai);

#include "mbedtls/ssl.h"
#include "mbedtls/error.h"
#include "mbedtls/debug.h"
#include "mbedtls/x509_crt.h"

static SOCKET g_sock = INVALID_SOCKET;

static int rng(void *p, unsigned char *buf, size_t len)
{
	size_t i;
	(void) p;
	for (i = 0; i < len; i++)
		buf[i] = (unsigned char) (rand() & 0xff);
	return 0;
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
	int n;
	(void) ctx;
	n = send(g_sock, (const char *) buf, (int) len, 0);
	if (n < 0)
		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	return n;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len)
{
	int n;
	(void) ctx;
	n = recv(g_sock, (char *) buf, (int) len, 0);
	if (n < 0)
		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	if (n == 0)
		return MBEDTLS_ERR_SSL_CONN_EOF;
	return n;
}

static void dbg(void *ctx, int level, const char *file, int line,
		const char *str)
{
	(void) ctx; (void) level; (void) file; (void) line;
	fputs(str, stdout);
}

int main(int argc, char **argv)
{
	char wsa[512];
	struct addrinfo hints, *res = NULL;
	mbedtls_ssl_config conf;
	mbedtls_ssl_context ssl;
	const char *host = argc > 1 ? argv[1] : "aliexpress.com";
	const char *port = argc > 2 ? argv[2] : "443";
	int force_h1 = (argc > 3 && strcmp(argv[3], "h1") == 0);
	static const char *alpn_h2[] = { "h2", "http/1.1", NULL };
	static const char *alpn_h1[] = { "http/1.1", NULL };
	const mbedtls_x509_crt *peer;
	const char *alp;
	char errbuf[256];
	int ret;

	srand((unsigned) time(NULL));

	WSAStartup(0x0202, wsa);

	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, port, &hints, &res) != 0) {
		printf("getaddrinfo failed\n");
		return 1;
	}

	g_sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
	if (connect(g_sock, res->ai_addr, (int) res->ai_addrlen) != 0) {
		printf("connect failed %d\n", WSAGetLastError());
		return 1;
	}
	printf("connected to %s:%s\n", host, port);

	mbedtls_ssl_config_init(&conf);
	ret = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
			MBEDTLS_SSL_TRANSPORT_STREAM,
			MBEDTLS_SSL_PRESET_DEFAULT);
	if (ret != 0) {
		printf("config_defaults %d\n", ret);
		return 1;
	}
	mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
	mbedtls_ssl_conf_rng(&conf, rng, NULL);
	mbedtls_ssl_conf_alpn_protocols(&conf, force_h1 ? alpn_h1 : alpn_h2);
	mbedtls_ssl_conf_dbg(&conf, dbg, NULL);
	mbedtls_debug_set_threshold(getenv("TLSPROBE_DEBUG") ?
			atoi(getenv("TLSPROBE_DEBUG")) : 0);

	mbedtls_ssl_init(&ssl);
	if ((ret = mbedtls_ssl_setup(&ssl, &conf)) != 0) {
		printf("ssl_setup %d\n", ret);
		return 1;
	}
	mbedtls_ssl_set_hostname(&ssl, host);
	mbedtls_ssl_set_bio(&ssl, NULL, bio_send, bio_recv, NULL);

	ret = mbedtls_ssl_handshake(&ssl);
	if (ret != 0) {
		mbedtls_strerror(ret, errbuf, sizeof(errbuf));
		printf("HANDSHAKE FAIL -0x%x  %s\n", -ret, errbuf);
		printf("last alert: level=%u desc=%u\n",
		       (unsigned) ssl.in_msg[0], (unsigned) ssl.in_msg[1]);
		return 2;
	}

	peer = mbedtls_ssl_get_peer_cert(&ssl);
	alp = mbedtls_ssl_get_alpn_protocol(&ssl);
	printf("HANDSHAKE OK  ver=%s cipher=%s alpn=%s peercert=%s\n",
	       mbedtls_ssl_get_version(&ssl),
	       mbedtls_ssl_get_ciphersuite(&ssl),
	       alp ? alp : "(none)",
	       peer ? "yes" : "no");
	return 0;
}

/* tcc's msvcrt import list has no gmtime_s; mbedtls uses it for cert
 * validity, which VERIFY_NONE never looks at anyway. */
struct tm *gmtime(const long long *t);
int gmtime_s(struct tm *out, const long long *t)
{
	struct tm *p = gmtime(t);
	if (p == NULL) return 1;
	*out = *p;
	return 0;
}
