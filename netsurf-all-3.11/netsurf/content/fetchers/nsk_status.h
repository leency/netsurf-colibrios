/*
 * HTTP status-code presentation for the ColibriOS fetchers.
 *
 * Split out of http_kolibri.c when the http:// scheme moved onto the raw
 * socket state machine in https_kolibri.c: both the stub rule and the error
 * text have to read the same either way, and neither has anything to do with
 * transport. Free of NetSurf and mbedTLS dependencies.
 */

#ifndef NSK_STATUS_H
#define NSK_STATUS_H

#include <stddef.h>

/* Smallest non-2xx body still treated as a page to render rather than an
   error to report. Real error pages carry a document (<html>, a heading, a
   stylesheet link) and clear this easily; what falls below is a stub -- an
   anti-bot script tag, a bare "Forbidden", an empty body -- which renders as
   a blank window. 512 bytes sits well clear of both. */
#define NSK_NON2XX_MIN_BODY 512u

/* Reason phrase for a status code ("Forbidden" for 403), falling back to the
   class ("Server error") for codes outside the registry. */
const char *nsk_http_reason(unsigned int code);

/* Build "HTTP <code> <reason> -- <body>" into buf: the body is whitespace-
   collapsed and stripped of unprintables so a one-line stub reads inline,
   and is omitted entirely when empty. */
void nsk_format_stub_error(char *buf, size_t buflen, unsigned int code,
			   const void *body, unsigned int blen);

/* Realm out of a WWW-Authenticate value, malloc'd, for a **Basic** challenge
   only -- NULL for Bearer/Digest/Negotiate, where a username/password box
   cannot help and the response belongs to the page instead. A Basic
   challenge with no realm parameter yields "", which is legal and is what
   the login page then labels itself with. */
char *nsk_auth_realm(const char *www_authenticate);

#endif /* NSK_STATUS_H */
