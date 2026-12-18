/*
 * HTTP status-code presentation for the ColibriOS fetchers.
 * See nsk_status.h.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "nsk_status.h"

/* Exported function documented in nsk_status.h */
char *nsk_auth_realm(const char *www_authenticate)
{
	const char *p = www_authenticate;
	const char *end;
	char *realm;
	size_t len;

	if (p == NULL)
		return NULL;

	while (*p == ' ' || *p == '\t')
		p++;
	if (strncasecmp(p, "Basic", 5) != 0)
		return NULL;
	p += 5;
	if (*p != '\0' && *p != ' ' && *p != '\t')
		return NULL;		/* "BasicSomething", not our scheme */

	/* auth-param list; realm may sit anywhere in it, quoted or not. */
	while (*p != '\0' && strncasecmp(p, "realm", 5) != 0)
		p++;
	if (*p == '\0')
		return strdup("");
	p += 5;
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p != '=')
		return strdup("");
	p++;
	while (*p == ' ' || *p == '\t')
		p++;

	if (*p == '"') {
		p++;
		end = strchr(p, '"');
		if (end == NULL)
			end = p + strlen(p);
	} else {
		end = p;
		while (*end != '\0' && *end != ',')
			end++;
		while (end > p && (end[-1] == ' ' || end[-1] == '\t'))
			end--;
	}

	len = (size_t)(end - p);
	realm = malloc(len + 1);
	if (realm != NULL) {
		memcpy(realm, p, len);
		realm[len] = '\0';
	}
	return realm;
}

/* Reason phrase for the status codes that actually reach the error path, so
   the user sees "HTTP 403 Forbidden" instead of a bare number. Anything not
   listed falls back to the class ("Client error"/"Server error"). */
const char *nsk_http_reason(unsigned int code)
{
	switch (code) {
	case 400: return "Bad Request";
	case 401: return "Unauthorized";
	case 402: return "Payment Required";
	case 403: return "Forbidden";
	case 404: return "Not Found";
	case 405: return "Method Not Allowed";
	case 406: return "Not Acceptable";
	case 407: return "Proxy Authentication Required";
	case 408: return "Request Timeout";
	case 409: return "Conflict";
	case 410: return "Gone";
	case 411: return "Length Required";
	case 413: return "Payload Too Large";
	case 414: return "URI Too Long";
	case 415: return "Unsupported Media Type";
	case 418: return "I'm a teapot";
	case 421: return "Misdirected Request";
	case 422: return "Unprocessable Content";
	case 425: return "Too Early";
	case 426: return "Upgrade Required";
	case 429: return "Too Many Requests";
	case 431: return "Request Header Fields Too Large";
	case 451: return "Unavailable For Legal Reasons";
	case 500: return "Internal Server Error";
	case 501: return "Not Implemented";
	case 502: return "Bad Gateway";
	case 503: return "Service Unavailable";
	case 504: return "Gateway Timeout";
	case 505: return "HTTP Version Not Supported";
	case 507: return "Insufficient Storage";
	case 508: return "Loop Detected";
	case 511: return "Network Authentication Required";
	}

	if (code >= 500) return "Server error";
	if (code >= 400) return "Client error";
	if (code >= 300) return "Unexpected redirect";
	if (code == 0)   return "No status line";
	return "Unexpected status";
}

/* exported interface documented in nsk_status.h */
void nsk_format_stub_error(char *buf, size_t buflen, unsigned int code,
			   const void *body, unsigned int blen)
{
	const unsigned char *p = (const unsigned char *)body;
	int n;

	n = snprintf(buf, buflen, "HTTP %u %s", code, nsk_http_reason(code));
	if (n < 0)
		return;

	if (p != NULL && blen > 0 && (size_t)n + 6 < buflen) {
		unsigned int i;
		int o = n;
		bool sp = false;

		o += snprintf(buf + o, buflen - o, " -- ");
		for (i = 0; i < blen && (size_t)o < buflen - 1; i++) {
			unsigned char ch = p[i];

			if (ch <= ' ') {
				/* collapse runs of whitespace, never lead
				   with one */
				if (!sp && o > n + 4)
					buf[o++] = ' ';
				sp = true;
				continue;
			}
			sp = false;
			buf[o++] = (ch < 127) ? (char)ch : '.';
		}
		while (o > 0 && buf[o - 1] == ' ')
			o--;
		buf[o] = '\0';
	}
}
