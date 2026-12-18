/* Host harness for the HTTP/1.1 response framing used by the keep-alive pool
 * (content/fetchers/nsk_framing.c). Build/run with tcc:
 *   tcc -Ishimh -I../netsurf-all-3.11/netsurf/content/fetchers \
 *       -o frametest.exe frametest.c \
 *       ../netsurf-all-3.11/netsurf/content/fetchers/nsk_framing.c
 */
#include <stdio.h>
#include <string.h>
#include "nsk_framing.h"

static int fails;

static void check(const char *what, const char *resp, size_t len,
		int want_complete, size_t want_end, int want_no_reuse)
{
	struct nsk_framing fr;

	nsk_framing_scan((const unsigned char *) resp, len, &fr);

	if (fr.complete != (want_complete != 0) ||
	    (want_complete && fr.body_end != want_end) ||
	    fr.no_reuse != (want_no_reuse != 0)) {
		printf("FAIL  %s\n"
		       "        want complete=%d end=%u no_reuse=%d\n"
		       "        got  complete=%d end=%u no_reuse=%d\n",
			what, want_complete, (unsigned) want_end, want_no_reuse,
			fr.complete, (unsigned) fr.body_end, fr.no_reuse);
		fails++;
	} else {
		printf("ok    %s (end=%u reuse=%s)\n", what,
			(unsigned) fr.body_end, fr.no_reuse ? "no" : "yes");
	}
}

#define S(x) x, sizeof(x) - 1

int main(void)
{
	/* --- Content-Length ------------------------------------------------ */
	check("content-length, complete",
		S("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello"),
		1, 43, 0);
	check("content-length, one byte short",
		S("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhell"),
		0, 0, 0);
	check("content-length: 0",
		S("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n"),
		1, 38, 0);
	check("headers not finished yet",
		S("HTTP/1.1 200 OK\r\nContent-Len"),
		0, 0, 0);

	/* --- chunked ------------------------------------------------------- */
	check("chunked, complete",
		S("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
		  "5\r\nhello\r\n0\r\n\r\n"),
		1, 62, 0);
	check("chunked, terminator not yet arrived",
		S("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
		  "5\r\nhello\r\n"),
		0, 0, 0);
	check("chunked, last chunk half-written",
		S("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
		  "5\r\nhello\r\n0\r\n"),
		0, 0, 0);
	check("chunked with a trailer",
		S("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
		  "5\r\nhello\r\n0\r\nX-Sig: abc\r\n\r\n"),
		1, 74, 0);
	check("chunked, trailer incomplete",
		S("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
		  "5\r\nhello\r\n0\r\nX-Sig: abc\r\n"),
		0, 0, 0);
	check("chunked, multiple chunks",
		S("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
		  "3\r\nabc\r\n2\r\nde\r\n0\r\n\r\n"),
		1, 67, 0);

	/* --- bodiless statuses --------------------------------------------- */
	check("304 Not Modified",
		S("HTTP/1.1 304 Not Modified\r\nETag: \"x\"\r\n\r\n"),
		1, 40, 0);
	check("204 No Content",
		S("HTTP/1.1 204 No Content\r\n\r\n"),
		1, 27, 0);

	/* --- connection must not be reused ---------------------------------- */
	check("explicit Connection: close",
		S("HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nhi"),
		1, 59, 1);
	check("HTTP/1.0 reply",
		S("HTTP/1.0 200 OK\r\nContent-Length: 2\r\n\r\nhi"),
		1, 40, 1);
	check("undelimited body (close-delimited)",
		S("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n<html>"),
		0, 0, 1);

	/* --- shapes that must not be mistaken for framing ------------------- */
	check("Content-Length only in the body text",
		S("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n\r\n"
		  "Content-Length: 999"),
		0, 0, 1);
	check("gzip: length counts wire bytes, not inflated",
		S("HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\n"
		  "Content-Length: 4\r\n\r\n\x1f\x8b\x08\x00"),
		1, 66, 0);

	/* --- 1xx informational blocks in front of the real response --------- */
	/* 103 Early Hints is what mspaintmeme.com sends: keeping it as the
	 * response left no Content-Type, so the page became a download. */
	check("103 Early Hints then 200 with Content-Length",
		S("HTTP/1.1 103 Early Hints\r\n"
		  "Link: </s.css>; rel=preload; as=style\r\n\r\n"
		  "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n"
		  "Content-Length: 6\r\n\r\n<html>"),
		1, 136, 0);
	check("100 Continue then 204",
		S("HTTP/1.1 100 Continue\r\n\r\n"
		  "HTTP/1.1 204 No Content\r\n\r\n"),
		1, 52, 0);
	check("two 103 blocks then 200 chunked",
		S("HTTP/1.1 103 Early Hints\r\nLink: </a>\r\n\r\n"
		  "HTTP/1.1 103 Early Hints\r\nLink: </b>\r\n\r\n"
		  "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
		  "3\r\nabc\r\n0\r\n\r\n"),
		1, 140, 0);
	check("103 alone: final response still arriving",
		S("HTTP/1.1 103 Early Hints\r\nLink: </a>\r\n\r\n"),
		0, 0, 0);

	/* --- hostile framing (32-bit arithmetic) --------------------------- */
	/* Every one of these used to wrap a size_t and come out "complete"
	 * at an offset inside data already received. Now: unframeable means
	 * single-use, read to the close. */
	check("content-length 4294967295 (would wrap body_end)",
		S("HTTP/1.1 200 OK\r\nContent-Length: 4294967295\r\n\r\nx"),
		0, 0, 1);
	check("content-length -1 (strtoul accepts it as ULONG_MAX)",
		S("HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\nx"),
		0, 0, 1);
	check("content-length 2147483600 (fits: still framed, waiting)",
		S("HTTP/1.1 200 OK\r\nContent-Length: 2147483600\r\n\r\nx"),
		0, 0, 0);
	check("chunk size FFFFFFF0 (in + sz wraps below len)",
		S("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
		  "5\r\nhello\r\nFFFFFFF0\r\n0\r\n\r\n"),
		0, 0, 1);
	check("chunk size with nine hex digits (accumulator would wrap)",
		S("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
		  "100000000\r\nabc\r\n0\r\n\r\n"),
		0, 0, 1);

	/* --- header values end at their line ------------------------------- */
	/* ci_find() used to scan to the buffer's NUL, i.e. through the body:
	 * "close" in the page text made every keep-alive response single-use,
	 * and "chunked" in a body picked chunked framing. */
	check("'close' in the body does not end keep-alive",
		S("HTTP/1.1 200 OK\r\nConnection: keep-alive\r\n"
		  "Content-Length: 21\r\n\r\n<a onclose=\"close()\">"),
		1, 84, 0);
	check("'chunked' in the body with Transfer-Encoding: identity",
		S("HTTP/1.1 200 OK\r\nTransfer-Encoding: identity\r\n"
		  "Content-Length: 7\r\n\r\nchunked"),
		1, 74, 0);

	printf("\n%s (%d failure%s)\n", fails ? "FAILED" : "PASSED",
		fails, fails == 1 ? "" : "s");
	return fails != 0;
}
