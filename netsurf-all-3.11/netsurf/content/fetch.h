/*
 * Copyright 2003 James Bursa <bursa@users.sourceforge.net>
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

/** \file
 * Fetching of data from a URL (interface).
 */

#ifndef _NETSURF_DESKTOP_FETCH_H_
#define _NETSURF_DESKTOP_FETCH_H_

#include <stdbool.h>
#include <stdint.h>

#include "utils/config.h"
#include "utils/nsurl.h"
#include "utils/inet.h"
#include "netsurf/ssl_certs.h"

struct content;
struct fetch;
struct ssl_cert_info;

/**
 * Fetcher message types
 */
typedef enum {
	FETCH_PROGRESS,
	FETCH_CERTS,
	FETCH_HEADER,
	FETCH_DATA,
	/* Anything after here is a completed fetch of some kind. */
	FETCH_FINISHED,
	FETCH_TIMEDOUT,
	FETCH_ERROR,
	FETCH_REDIRECT,
	FETCH_NOTMODIFIED,
	FETCH_AUTH,
	FETCH_CERT_ERR,
	FETCH_SSL_ERR
} fetch_msg_type;

/** Minimum finished message type.
 *
 * If a fetch does not progress this far, it's an error and the fetch machinery
 * will send FETCH_ERROR to the llcache on fetch_free()
 */
#define FETCH_MIN_FINISHED_MSG FETCH_FINISHED

/**
 * This message is actually an internal message used to indicate
 * that a fetch was aborted.  Do not send this, nor expect it.
 */
#define FETCH__INTERNAL_ABORTED FETCH_ERROR

/**
 * Fetcher message data
 */
typedef struct fetch_msg {
	fetch_msg_type type;

	union {
		const char *progress;

		struct {
			const uint8_t *buf;
			size_t len;
		} header_or_data;

		const char *error;

		/** \todo Use nsurl */
		const char *redirect;

		struct {
			const char *realm;
		} auth;

		const struct cert_chain *chain;
	} data;
} fetch_msg;

/**
 * Fetcher post data types
 */
typedef enum {
	FETCH_POSTDATA_NONE,
	FETCH_POSTDATA_URLENC,
	FETCH_POSTDATA_MULTIPART,
} fetch_postdata_type;


/**
 * Fetch POST multipart data
 */
struct fetch_multipart_data {
	struct fetch_multipart_data *next; /**< Next in linked list */

	char *name; /**< Name of item */
	char *value; /**< Item value */

	char *rawfile; /**< Raw filename if file is true */
	bool file; /**< Item is a file */

	/**
	 * Length of \a value in bytes, when it is not a C string.
	 *
	 * Zero everywhere a form submit builds these, and read only by the
	 * ColibriOS multipart encoder for the one part kind whose value is
	 * binary (NSK_MP_RAW_MEM -- an ArrayBuffer posted as the whole body).
	 * Everything else keeps measuring \a value with strlen().
	 */
	size_t value_len;
};

/**
 * fetch POST data
 */
struct fetch_postdata {
	fetch_postdata_type type;
	union {
		/** Url encoded POST string if type is FETCH_POSTDATA_URLENC */
		char *urlenc;
		/** Multipart post data if type is FETCH_POSTDATA_MULTIPART */
		struct fetch_multipart_data *multipart;
	} data;
};


typedef void (*fetch_callback)(const fetch_msg *msg, void *p);

/**
 * Start fetching data for the given URL.
 *
 * The function returns immediately. The fetch may be queued for later
 * processing.
 *
 * A pointer to an opaque struct fetch is returned, which can be passed to
 * fetch_abort() to abort the fetch at any time. Returns NULL if memory is
 * exhausted (or some other fatal error occurred).
 *
 * The caller must supply a callback function which is called when anything
 * interesting happens. The callback function is first called with msg
 * FETCH_HEADER, with the header in data, then one or more times
 * with FETCH_DATA with some data for the url, and finally with
 * FETCH_FINISHED. Alternatively, FETCH_ERROR indicates an error occurred:
 * data contains an error message. FETCH_REDIRECT may replace the FETCH_HEADER,
 * FETCH_DATA, FETCH_FINISHED sequence if the server sends a replacement URL.
 *
 * \param url URL to fetch
 * \param referer
 * \param callback
 * \param p
 * \param only_2xx
 * \param post_urlenc
 * \param post_multipart
 * \param verifiable
 * \param downgrade_tls
 * \param headers
 * \param fetch_out ponter to recive new fetch object.
 * \return NSERROR_OK and fetch_out updated else appropriate error code
 */
nserror fetch_start(nsurl *url, nsurl *referer, fetch_callback callback,
		    void *p, bool only_2xx, const char *post_urlenc,
		    const struct fetch_multipart_data *post_multipart,
		    bool verifiable, bool downgrade_tls,
		    const char *headers[], struct fetch **fetch_out);

/**
 * Abort a fetch.
 */
void fetch_abort(struct fetch *f);


/**
 * Check if a URL's scheme can be fetched.
 *
 * \param  url  URL to check
 * \return  true if the scheme is supported
 */
bool fetch_can_fetch(const nsurl *url);

/**
 * How many fetches are in flight, so the front end can say so.
 *
 * "Fetching" on its own tells the user nothing about whether a slow page is
 * waiting on one stuck request or on eighty images.
 *
 * \param active Filled with the number of dispatched fetches, or NULL.
 * \param queued Filled with the number waiting for a slot, or NULL.
 */
void fetch_get_counts(int *active, int *queued);

/**
 * Change the callback function for a fetch.
 */
void fetch_change_callback(struct fetch *fetch, fetch_callback callback, void *p);

/**
 * Get the HTTP response code.
 */
long fetch_http_code(struct fetch *fetch);

/**
 * Is this fetch a verifiable transaction?
 *
 * Only browser_window document loads set LLCACHE_RETRIEVE_VERIFIABLE, so this
 * is "the user navigated here", as opposed to a sub-resource, an XHR or any
 * other fetch a page made for itself. Named for the cookie-policy term it
 * comes from, but a fetcher may reasonably treat it as "this one is the page".
 */
bool fetch_is_verifiable(const struct fetch *fetch);


/**
 * Free a linked list of fetch_multipart_data.
 *
 * \param list Pointer to head of list to free
 */
void fetch_multipart_data_destroy(struct fetch_multipart_data *list);

/**
 * Clone a linked list of fetch_multipart_data.
 *
 * \param list  List to clone
 * \return Pointer to head of cloned list, or NULL on failure
 */
struct fetch_multipart_data *fetch_multipart_data_clone(const struct fetch_multipart_data *list);

/**
 * Find an entry in a fetch_multipart_data
 *
 * \param list Pointer to the multipart list
 * \param name The name to look for in the list
 * \return The value found, or NULL if not present
 */
const char *fetch_multipart_data_find(const struct fetch_multipart_data *list,
				      const char *name);

/**
 * Create an entry for a fetch_multipart_data
 *
 * If an entry exists of the same name, it will *NOT* be overwritten
 *
 * \param list Pointer to the pointer to the current multipart list
 * \param name The name of the entry to create
 * \param value The value of the entry to create
 * \return The result of the attempt
 */
nserror fetch_multipart_data_new_kv(struct fetch_multipart_data **list,
				    const char *name,
				    const char *value);

/**
 * send message to fetch
 */
void fetch_send_callback(const fetch_msg *msg, struct fetch *fetch);

/**
 * remove a queued fetch
 */
void fetch_remove_from_queues(struct fetch *fetch);

/**
 * Free a fetch structure and associated resources.
 */
void fetch_free(struct fetch *f);

/**
 * Run the fetchers immediately, outside the scheduler's ordering.
 *
 * For a caller that has just returned from a long stall and is about to fire
 * timers that came due during it: the network happened first and must be
 * delivered first. See the note on nsk_fetch_poll_now() in fetch.c.
 */
void nsk_fetch_poll_now(void);

/**
 * set the http code of a fetch
 */
void fetch_set_http_code(struct fetch *fetch, long http_code);

/**
 * Deliver every response on this fetch verbatim.
 *
 * A document navigation may have an error status turned into something the
 * user can read: a 401 becomes the login page (about:query/auth), and a
 * 4xx/5xx too short to be a page becomes an error report rather than a blank
 * window. For a script-issued request the status IS the answer -- XHR 4.6.2
 * and Fetch 5.5 give the caller the status and the body, and a fetch only
 * fails on a NETWORK error -- so synthesising either would fire onerror and
 * throw the response away. XHR calls this right after fetch_start().
 *
 * \param fetch  The fetch to mark.
 */
void fetch_set_verbatim_status(struct fetch *fetch);

/**
 * Callback for request-body progress, see fetch_set_upload_callback().
 *
 * \param pw     The fetch's callback private data (the p of fetch_start()).
 * \param sent   Body bytes handed to the transport so far.
 * \param total  Size of the whole body.
 */
typedef void (*fetch_upload_callback)(void *pw, uint64_t sent,
		uint64_t total);

/**
 * Ask to be told how much of the request body has gone out.
 *
 * XHR's upload.onprogress is the one consumer: without this, nothing comes
 * back while a body is going out, so an upload bar jumped 0 -> 100 when the
 * response headers arrived. Reports come from the fetcher poll only, thinned
 * out, and are not messages: they never advance or end the fetch.
 *
 * \param fetch  The fetch to watch.
 * \param cb     Called with the fetch's private data, or NULL to stop.
 */
void fetch_set_upload_callback(struct fetch *fetch, fetch_upload_callback cb);

/**
 * Fetcher side of fetch_set_upload_callback().
 *
 * \param fetch  The fetch whose body is going out.
 * \param sent   Body bytes handed to the transport so far.
 * \param total  Size of the whole body.
 */
void fetch_report_upload(struct fetch *fetch, uint64_t sent, uint64_t total);

/**
 * Whether responses on this fetch must be delivered verbatim.
 *
 * \param fetch  The fetch to query.
 * \return true if the caller reads the status itself.
 */
bool fetch_verbatim_status(const struct fetch *fetch);

/**
 * set cookie data on a fetch
 */
void fetch_set_cookie(struct fetch *fetch, const char *data);

/**
 * Get the set of file descriptors the fetchers are currently using.
 *
 * This obtains the file descriptors the fetch system is using to
 * obtain data. It will cause the fetchers to make progress, if
 * possible, potentially completing fetches before requiring activity
 * on file descriptors.
 *
 * If a set of descriptors is returned (maxfd is not -1) The caller is
 * expected to wait on them (with select etc.) and continue to obtain
 * the fdset with this call. This will switch the fetchers from polled
 * mode to waiting for network activity which is much more efficient.
 *
 * \note If the caller does not subsequently obtain the fdset again
 * the fetchers will fall back to the less efficient polled
 * operation. The fallback to polled operation will only occour after
 * a timeout which introduces additional delay.
 *
 * \param[out] read_fd_set The fd set for read.
 * \param[out] write_fd_set The fd set for write.
 * \param[out] except_fd_set The fd set for exceptions.
 * \param[out] maxfd The highest fd number in the set or -1 if no fd available.
 * \return NSERROR_OK on success or appropriate error code.
 */
nserror fetch_fdset(fd_set *read_fd_set, fd_set *write_fd_set, fd_set *except_fd_set, int *maxfd);

/**
 * Poll the active fetchers once, synchronously.
 *
 * For code that needs an internal fetch (inline stylesheet compile) to
 * complete inside the current call rather than on the scheduler.
 */
void fetch_sync_poll(void);

/**
 * Poll only the fetchers serving a host-less (local) fetch, synchronously.
 *
 * For the caller that is waiting on an inline <style> or a UA sheet and
 * nothing else: polling the network fetchers as well cannot make that arrive
 * any sooner, and costs a TLS drain of every open connection each time. The
 * network poll is left to the timer, which this re-arms.
 */
void fetch_sync_poll_local(void);

/**
 * Is a fetcher poll already on the stack?
 *
 * A poll delivers, delivery runs client code, and client code can reach
 * back here -- which is what fetch_sync_poll() exists for and what the
 * fetchers' own re-entrancy handling covers. A caller that merely *would
 * like* to pump the network (rather than needing an answer before it can
 * continue) has no reason to add a level to that, and asks here first.
 */
bool fetch_poll_active(void);

#ifdef _KOLIBRIOS
/**
 * Whether requests to this host share one multiplexed (HTTP/2) connection.
 *
 * The scheduler's per-host politeness limit is about not opening many TCP
 * connections to one server; it is meaningless, and expensive, for an origin
 * that is already answering on a single h2 connection.
 *
 * \param host     Host name, not necessarily NUL terminated.
 * \param hostlen  Length of \a host.
 * \return true iff a live h2 connection to \a host can take another stream.
 */
bool nsk_fetch_host_multiplexes(const char *host, size_t hostlen);
#endif

extern unsigned int nsk_fetch_arm_calls;
extern unsigned int nsk_fetch_arm_skips;
extern unsigned long long nsk_fetch_hop_ms;
extern unsigned int nsk_fetch_hop_n;
extern unsigned int nsk_fetch_poll_calls;
extern unsigned int nsk_fetch_poll_fires;

#endif
