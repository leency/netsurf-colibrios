/*
 * Host-side test for the fetcher's DNS wire code (nsk_dns.c).
 *
 * The parser eats packets straight off the network, so beyond the golden
 * cases every truncation and every single-byte corruption of a valid
 * response is fed through it -- with the packet copied flush against a
 * PROT_NONE guard page, so that a single byte read past the declared
 * length faults instead of passing silently (this mingw has no ASan).
 *
 *   dnstest.exe                  run the suite
 *   dnstest.exe live <host> [srv]  resolve for real over UDP (default
 *                                  8.8.8.8), proving builder+parser
 *                                  against a live resolver
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nsk_dns.h"

static int failures = 0;

#define CHECK(cond, ...) do { \
	if (!(cond)) { \
		failures++; \
		printf("FAIL %s:%d: ", __FILE__, __LINE__); \
		printf(__VA_ARGS__); \
		printf("\n"); \
	} } while (0)

/* ---- guard page: out-of-bounds reads fault ------------------------------ */

#ifdef _WIN32
#include <windows.h>

static unsigned char *guard_base;

/* Copy pkt so its LAST byte sits right before a PROT_NONE page. */
static const unsigned char *place(const unsigned char *pkt, int len)
{
	static unsigned char *region;
	SYSTEM_INFO si;
	DWORD old;

	GetSystemInfo(&si);
	if (region == NULL) {
		region = VirtualAlloc(NULL, 2 * si.dwPageSize,
				      MEM_COMMIT | MEM_RESERVE,
				      PAGE_READWRITE);
		VirtualProtect(region + si.dwPageSize, si.dwPageSize,
			       PAGE_NOACCESS, &old);
	}
	guard_base = region + si.dwPageSize - len;
	memcpy(guard_base, pkt, len);
	return guard_base;
}
#else
static const unsigned char *place(const unsigned char *pkt, int len)
{
	(void)len;
	return pkt;
}
#endif

/* ---- synthetic responses ------------------------------------------------ */

struct pkt {
	unsigned char b[600];
	int len;
};

static void put16(struct pkt *p, int v)
{
	p->b[p->len++] = (unsigned char)(v >> 8);
	p->b[p->len++] = (unsigned char)v;
}

static void put_name(struct pkt *p, const char *name)
{
	const char *s = name, *dot;

	while (*s != '\0') {
		dot = strchr(s, '.');
		if (dot == NULL)
			dot = s + strlen(s);
		p->b[p->len++] = (unsigned char)(dot - s);
		memcpy(p->b + p->len, s, dot - s);
		p->len += dot - s;
		s = (*dot == '.') ? dot + 1 : dot;
	}
	p->b[p->len++] = 0;
}

/* header + echoed question; returns offset of the question name (for
 * compression pointers). */
static int resp_open(struct pkt *p, unsigned short id, int rcode,
		     int ancount, const char *qname)
{
	int qoff;

	p->len = 0;
	put16(p, id);
	p->b[p->len++] = 0x81;			/* QR|RD */
	p->b[p->len++] = (unsigned char)(0x80 | rcode);	/* RA|rcode */
	put16(p, 1);				/* QDCOUNT */
	put16(p, ancount);
	put16(p, 0);
	put16(p, 0);
	qoff = p->len;
	put_name(p, qname);
	put16(p, 1);				/* A */
	put16(p, 1);				/* IN */
	return qoff;
}

/* one RR; name as a compression pointer to \a nameoff */
static void resp_rr(struct pkt *p, int nameoff, int type, int rdlen,
		    const unsigned char *rdata)
{
	put16(p, 0xC000 | nameoff);
	put16(p, type);
	put16(p, 1);				/* IN */
	put16(p, 0); put16(p, 60);		/* TTL */
	put16(p, rdlen);
	memcpy(p->b + p->len, rdata, rdlen);
	p->len += rdlen;
}

/* ---- the suite ---------------------------------------------------------- */

static void test_literal(void)
{
	static const struct { const char *in; int ok; unsigned char ip[4]; }
	t[] = {
		{ "10.0.2.2",       1, {10, 0, 2, 2} },
		{ "127.0.0.1",      1, {127, 0, 0, 1} },
		{ "255.255.255.255",1, {255, 255, 255, 255} },
		{ "0.0.0.0",        1, {0, 0, 0, 0} },
		{ "localhost",      1, {127, 0, 0, 1} },
		{ "LocalHost",      1, {127, 0, 0, 1} },
		{ "256.1.1.1",      0, {0} },
		{ "1.2.3",          0, {0} },
		{ "1.2.3.4.5",      0, {0} },
		{ "1..2.3",         0, {0} },
		{ "1.2.3.4.",       0, {0} },	/* FQDN dot: goes to DNS */
		{ "01.2.3.4",       0, {0} },	/* octal-ish: not a literal */
		{ "1.2.3.4a",       0, {0} },
		{ "a.b.c.d",        0, {0} },
		{ "www.google.com", 0, {0} },
		{ "",               0, {0} },
	};
	unsigned char ip[4];
	size_t i;

	for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		int r = nsk_dns_ip4_literal(t[i].in, ip);

		CHECK(r == t[i].ok, "literal \"%s\": got %d want %d",
		      t[i].in, r, t[i].ok);
		if (r && t[i].ok)
			CHECK(memcmp(ip, t[i].ip, 4) == 0,
			      "literal \"%s\": wrong address", t[i].in);
	}
}

static void test_build(void)
{
	static const unsigned char golden[] = {
		0x12, 0x34, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00,
		7, 'e', 'x', 'a', 'm', 'p', 'l', 'e',
		3, 'c', 'o', 'm', 0,
		0x00, 0x01, 0x00, 0x01
	};
	unsigned char q[NSK_DNS_QUERY_MAX], q2[NSK_DNS_QUERY_MAX];
	char big[300];
	int n, n2;

	n = nsk_dns_build_query(q, sizeof(q), "example.com", 0x1234);
	CHECK(n == (int)sizeof(golden), "query len %d want %d",
	      n, (int)sizeof(golden));
	CHECK(n > 0 && memcmp(q, golden, n) == 0, "query bytes differ");

	n2 = nsk_dns_build_query(q2, sizeof(q2), "example.com.", 0x1234);
	CHECK(n2 == n && memcmp(q, q2, n) == 0, "trailing dot not ignored");

	CHECK(nsk_dns_build_query(q, sizeof(q), "a..b", 1) < 0,
	      "empty label accepted");
	CHECK(nsk_dns_build_query(q, sizeof(q), ".ab", 1) < 0,
	      "leading dot accepted");
	CHECK(nsk_dns_build_query(q, sizeof(q),
	      "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
	      "aaaa.com", 1) < 0, "64-char label accepted");

	memset(big, 'a', sizeof(big) - 1);
	big[sizeof(big) - 1] = '\0';
	CHECK(nsk_dns_build_query(q, sizeof(q), big, 1) < 0,
	      "overlong host accepted");

	CHECK(nsk_dns_build_query(q, 20, "example.com", 1) < 0,
	      "tiny buffer accepted");
}

static void test_parse(void)
{
	static const unsigned char a1234[4] = { 1, 2, 3, 4 };
	static const unsigned char sixteen[16] = { 0 };
	unsigned char ip[4];
	struct pkt p;
	int qoff, r, i;

	/* direct A */
	qoff = resp_open(&p, 0xBEEF, 0, 1, "example.com");
	resp_rr(&p, qoff, 1, 4, a1234);
	r = nsk_dns_parse_response(place(p.b, p.len), p.len, 0xBEEF,
				   "example.com", ip);
	CHECK(r == NSK_DNS_OK && memcmp(ip, a1234, 4) == 0, "direct A");

	/* case-insensitive question echo */
	qoff = resp_open(&p, 0xBEEF, 0, 1, "EXAMPLE.CoM");
	resp_rr(&p, qoff, 1, 4, a1234);
	r = nsk_dns_parse_response(place(p.b, p.len), p.len, 0xBEEF,
				   "example.com", ip);
	CHECK(r == NSK_DNS_OK, "case-insensitive qname, got %d", r);

	/* CNAME then A (the canonical live-site shape) */
	{
		struct pkt c;
		int coff;

		qoff = resp_open(&c, 0x0001, 0, 2, "www.example.com");
		coff = c.len + 12;	/* rdata offset of the CNAME RR */
		{
			unsigned char cname[64];
			struct pkt tmp;

			tmp.len = 0;
			put_name(&tmp, "edge.cdn.example.net");
			memcpy(cname, tmp.b, tmp.len);
			resp_rr(&c, qoff, 5, tmp.len, cname);
		}
		resp_rr(&c, coff, 1, 4, a1234);	/* A named via pointer */
		r = nsk_dns_parse_response(place(c.b, c.len), c.len, 0x0001,
					   "www.example.com", ip);
		CHECK(r == NSK_DNS_OK && memcmp(ip, a1234, 4) == 0,
		      "CNAME+A, got %d", r);
	}

	/* NXDOMAIN */
	qoff = resp_open(&p, 0x0002, 3, 0, "nosuch.example");
	r = nsk_dns_parse_response(place(p.b, p.len), p.len, 0x0002,
				   "nosuch.example", ip);
	CHECK(r == NSK_DNS_FAIL, "NXDOMAIN, got %d", r);

	/* SERVFAIL */
	qoff = resp_open(&p, 0x0003, 2, 0, "x.example");
	r = nsk_dns_parse_response(place(p.b, p.len), p.len, 0x0003,
				   "x.example", ip);
	CHECK(r == NSK_DNS_FAIL, "SERVFAIL, got %d", r);

	/* CNAME only: no address in the packet */
	qoff = resp_open(&p, 0x0004, 0, 1, "www.example.com");
	resp_rr(&p, qoff, 5, 4, a1234);	/* rdata content irrelevant */
	r = nsk_dns_parse_response(place(p.b, p.len), p.len, 0x0004,
				   "www.example.com", ip);
	CHECK(r == NSK_DNS_FAIL, "CNAME-only, got %d", r);

	/* AAAA only */
	qoff = resp_open(&p, 0x0005, 0, 1, "v6.example.com");
	resp_rr(&p, qoff, 28, 16, sixteen);
	r = nsk_dns_parse_response(place(p.b, p.len), p.len, 0x0005,
				   "v6.example.com", ip);
	CHECK(r == NSK_DNS_FAIL, "AAAA-only, got %d", r);

	/* wrong id */
	qoff = resp_open(&p, 0x1111, 0, 1, "example.com");
	resp_rr(&p, qoff, 1, 4, a1234);
	r = nsk_dns_parse_response(place(p.b, p.len), p.len, 0x2222,
				   "example.com", ip);
	CHECK(r == NSK_DNS_IGNORE, "wrong id, got %d", r);

	/* a question, not an answer (QR=0) */
	qoff = resp_open(&p, 0x0006, 0, 0, "example.com");
	p.b[2] &= ~0x80;
	r = nsk_dns_parse_response(place(p.b, p.len), p.len, 0x0006,
				   "example.com", ip);
	CHECK(r == NSK_DNS_IGNORE, "QR=0, got %d", r);

	/* answer to a different question on a reused id */
	qoff = resp_open(&p, 0x0007, 0, 1, "evil.example.org");
	resp_rr(&p, qoff, 1, 4, a1234);
	r = nsk_dns_parse_response(place(p.b, p.len), p.len, 0x0007,
				   "example.com", ip);
	CHECK(r == NSK_DNS_IGNORE, "qname mismatch, got %d", r);

	/* runt */
	r = nsk_dns_parse_response(place(a1234, 4), 4, 0x0102, "x", ip);
	CHECK(r == NSK_DNS_IGNORE, "runt, got %d", r);

	/* every truncation of a good packet: any verdict, no fault */
	qoff = resp_open(&p, 0x0008, 0, 2, "www.example.com");
	resp_rr(&p, qoff, 5, 4, a1234);
	resp_rr(&p, qoff, 1, 4, a1234);
	for (i = 0; i <= p.len; i++) {
		r = nsk_dns_parse_response(place(p.b, i), i, 0x0008,
					   "www.example.com", ip);
		CHECK(r >= -1 && r <= 1, "truncation %d: verdict %d", i, r);
	}

	/* every single-byte corruption: any verdict, no fault */
	for (i = 0; i < p.len; i++) {
		struct pkt m = p;

		m.b[i] ^= 0xFF;
		r = nsk_dns_parse_response(place(m.b, m.len), m.len, 0x0008,
					   "www.example.com", ip);
		CHECK(r >= -1 && r <= 1, "corrupt byte %d: verdict %d", i, r);
	}

	/* compression pointer pointing at itself must not loop */
	{
		unsigned char loop[32];

		qoff = resp_open(&p, 0x0009, 0, 1, "example.com");
		p.b[p.len++] = 0xC0;	/* answer name: pointer to itself */
		p.b[p.len] = (unsigned char)(p.len - 1);
		p.len++;
		(void)loop;
		r = nsk_dns_parse_response(place(p.b, p.len), p.len,
					   0x0009, "example.com", ip);
		CHECK(r >= -1 && r <= 1, "self-pointer: verdict %d", r);
	}
}

/* ---- live mode ---------------------------------------------------------- */

#ifdef _WIN32
#include <winsock2.h>

static int live(const char *host, const char *server)
{
	unsigned char q[NSK_DNS_QUERY_MAX], resp[1500], ip[4];
	unsigned short id = (unsigned short)(GetTickCount() ^ 0x5A17);
	struct sockaddr_in sa;
	WSADATA wd;
	SOCKET s;
	int n, r, tmo = 3000;

	WSAStartup(MAKEWORD(2, 2), &wd);
	n = nsk_dns_build_query(q, sizeof(q), host, id);
	if (n < 0) {
		printf("cannot encode \"%s\"\n", host);
		return 1;
	}

	s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&tmo, sizeof(tmo));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(53);
	sa.sin_addr.s_addr = inet_addr(server);
	if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) != 0 ||
	    send(s, (char *)q, n, 0) != n) {
		printf("cannot reach %s\n", server);
		return 1;
	}

	for (;;) {
		n = recv(s, (char *)resp, sizeof(resp), 0);
		if (n <= 0) {
			printf("no answer from %s\n", server);
			return 1;
		}
		r = nsk_dns_parse_response(resp, n, id, host, ip);
		if (r == NSK_DNS_IGNORE)
			continue;
		if (r == NSK_DNS_OK) {
			printf("%s = %u.%u.%u.%u (%d bytes from %s)\n", host,
			       ip[0], ip[1], ip[2], ip[3], n, server);
			return 0;
		}
		printf("%s: no A record (server said no)\n", host);
		return 1;
	}
}
#endif

int main(int argc, char **argv)
{
#ifdef _WIN32
	if (argc >= 3 && strcmp(argv[1], "live") == 0)
		return live(argv[2], argc >= 4 ? argv[3] : "8.8.8.8");
#else
	(void)argc; (void)argv;
#endif

	test_literal();
	test_build();
	test_parse();

	if (failures == 0) {
		printf("dnstest: all tests passed\n");
		return 0;
	}
	printf("dnstest: %d FAILURES\n", failures);
	return 1;
}
