#ifndef HTTP_KOLIBRI_H
#define HTTP_KOLIBRI_H

/*We don't have a sys/select.h header */
/*#include <sys/select.h>*/

#include <time.h>

#include "utils/errors.h"
#include "content/fetchers.h"

/* http_msg defined in kolibrios/kolibri_http.h */
extern struct http_msg;

/* Smallest non-2xx body still treated as a page to render rather than an
   error to report. Real error pages carry a document (<html>, a heading, a
   stylesheet link) and clear this easily; what falls below is a stub -- an
   anti-bot script tag, a bare "Forbidden", an empty body -- which renders as
   a blank window. 512 bytes sits well clear of both. Shared by the plain and
   the TLS fetcher so both judge a response the same way. */
#define NSK_NON2XX_MIN_BODY 512u

/* Reason phrase for a status code ("Forbidden" for 403), falling back to the
   class ("Server error") for codes outside the registry. */
const char *nsk_http_reason(unsigned int code);

/* Build "HTTP <code> <reason> -- <body>" into buf: the body is whitespace-
   collapsed and stripped of unprintables so a one-line stub reads inline,
   and is omitted entirely when empty. */
void nsk_format_stub_error(char *buf, size_t buflen, unsigned int code,
			   const void *body, unsigned int blen);

bool http_kolibri_handle_init(void);

/* TODO: multi handle should be a linked list of http_msg just like we implemented in Sourcerer's port */
struct http_kolibri_multi_handle {

};

extern struct http_kolibri_multi_handle* fetch_http_kolibri_multi;

int http_kolibri_multi_fdset(struct http_kolibri_multi_handle *multi_handle,
			     fd_set *read_fd_set,
			     fd_set *write_fd_set,
			     fd_set *exc_fd_set,
			     int *max_fd);

bool fetch_http_kolibri_initialise(lwc_string *scheme);
bool fetch_http_kolibri_can_fetch(const struct nsurl *url);

/* TODO: This should be simplified, CURL makes it overly complex */
void * fetch_http_kolibri_setup(struct fetch *parent_fetch, struct nsurl *url,
		bool only_2xx, bool downgrade_tls, const char *post_urlenc,
		const struct fetch_multipart_data *post_multipart,
		const char **headers);
bool fetch_http_kolibri_start(void *);
void fetch_http_kolibri_abort(void *);
void fetch_http_kolibri_free(void *);
void fetch_http_kolibri_poll(lwc_string *scheme);
void fetch_http_kolibri_finalise(lwc_string *scheme);


nserror fetch_http_kolibri_register(void);

time_t kolibri_getdate(char *datestring);
#endif /* HTTP_KOLIBRI_H */
