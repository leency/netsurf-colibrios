/*
 * Copyright 2006,2007 Daniel Silverstone <dsilvers@digital-scurf.org>
 * Copyright 2007 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2003 Phil Mellor <monkeyson@users.sourceforge.net>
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

/**
 * \file
 * Implementation of fetching of data from a URL.
 *
 * The implementation is the fetch factory and the generic operations
 * around the fetcher specific methods.
 *
 * Active fetches are held in the circular linked list ::fetch_ring. There may
 * be at most nsoption max_fetchers_per_host active requests per Host: header.
 * There may be at most nsoption max_fetchers active requests that go to the
 * network, and separately at most that many host-less ones (data:, about:,
 * resource:, x-ns-css: ...), which cost no socket. Inactive fetches are
 * stored in the ::queue_ring waiting for use.
 */

#include <stdlib.h>
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <libwapcaplet/libwapcaplet.h>
#include <nsutils/time.h>

#include "utils/config.h"
#include "utils/corestrings.h"
#include "utils/nsoption.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "utils/nsurl.h"
#include "utils/ring.h"
#include "netsurf/misc.h"
#include "desktop/gui_internal.h"

#include "content/fetch.h"
#include "content/fetchers.h"
#include "content/fetchers/resource.h"
#include "content/fetchers/about/about.h"
#ifdef WITH_CURL
#include "content/fetchers/curl.h"
#endif
#ifdef _KOLIBRIOS
#include "content/fetchers/https_kolibri.h"
#include "content/fetchers/kosicon.h"
#include "content/fetchers/blob.h"
#endif
#include "content/fetchers/data.h"
#include "content/fetchers/file/file.h"
#include "javascript/fetcher.h"
#include "content/urldb.h"

/** The maximum number of fetchers that can be added */
#define MAX_FETCHERS 10

/** The time in ms between polling the fetchers.
 *
 * \todo The schedule timeout should be profiled to see if there is a
 * better value or even if it needs to be dynamic.
 */
#define SCHEDULE_TIME 10

/** The fdset timeout in ms */
#define FDSET_TIMEOUT 1000

/**
 * Information about a fetcher for a given scheme.
 */
typedef struct scheme_fetcher_s {
	lwc_string *scheme; /**< The scheme. */

	struct fetcher_operation_table ops; /**< The fetchers operations. */
	int refcount; /**< When zero the fetcher is no longer in use. */
} scheme_fetcher;

static scheme_fetcher fetchers[MAX_FETCHERS];

/** Information for a single fetch. */
struct fetch {
	fetch_callback callback;/**< Callback function. */
	nsurl *url;		/**< URL. */
	nsurl *referer;		/**< Referer URL. */
	bool verifiable;	/**< Transaction is verifiable */
	void *p;		/**< Private data for callback. */
	lwc_string *host;	/**< Host part of URL, interned */
	long http_code;		/**< HTTP response code, or 0. */
	bool verbatim_status;	/**< Caller reads the status itself. */
	fetch_upload_callback upload_cb; /**< Body progress, or NULL. */
	int fetcherd;           /**< Fetcher descriptor for this fetch */
	void *fetcher_handle;	/**< The handle for the fetcher. */
	bool fetch_is_active;	/**< This fetch is active. */
	fetch_msg_type last_msg;/**< The last message sent for this fetch */
	struct fetch *r_prev;	/**< Previous active fetch in ::fetch_ring. */
	struct fetch *r_next;	/**< Next active fetch in ::fetch_ring. */
};

static struct fetch *fetch_ring = NULL;	/**< Ring of active fetches. */
static struct fetch *queue_ring = NULL;	/**< Ring of queued fetches */

#ifdef _KOLIBRIOS
#include "kolibrios/kolibri_debug.h"
#include "kolibrios/kolibri_adblock.h"

/* Liveness registry for struct fetch.
 *
 * llcache keeps a raw `object->fetch.fetch` pointer and calls fetch_abort()
 * on it from half a dozen places. If any fetcher tears a fetch down without
 * llcache having been told (or twice), that pointer dangles and the next
 * fetch_abort() faults on `fetchers[f->fetcherd]` with a garbage descriptor
 * (seen as a page fault at fetch_abort+0x1d on kolibrios.org navigation).
 *
 * Rather than trust every teardown path, keep a flat list of the fetches
 * that are actually alive and make abort/free/remove no-ops on anything
 * else, logging loudly so the offending sequence is visible in nsdbg.txt.
 */
/* The table has to grow: an unregistered fetch reads as dead, and a dead
   fetch has every callback dropped, so overflowing it stalls the page
   instead of merely losing the guard. bbc.com alone opens well over a
   hundred concurrent image fetches. */
#define NSK_FETCH_LIVE_INIT 128
static struct fetch **nsk_live_fetches;
static int nsk_live_fetches_len;

static void nsk_fetch_register(struct fetch *f)
{
	int i;
	struct fetch **grown;
	int newlen;

	for (i = 0; i < nsk_live_fetches_len; i++) {
		if (nsk_live_fetches[i] == NULL) {
			nsk_live_fetches[i] = f;
			return;
		}
	}

	newlen = nsk_live_fetches_len ?
		nsk_live_fetches_len * 2 : NSK_FETCH_LIVE_INIT;
	grown = realloc(nsk_live_fetches, newlen * sizeof(*grown));
	if (grown == NULL) {
		/* Out of memory: this one stays unregistered and will be
		   treated as stale. Loud, because the page will stall. */
		nsk_log("FETCHREG grow failed\n");
		return;
	}
	memset(grown + nsk_live_fetches_len, 0,
	       (newlen - nsk_live_fetches_len) * sizeof(*grown));
	grown[nsk_live_fetches_len] = f;
	nsk_live_fetches = grown;
	nsk_live_fetches_len = newlen;
}

static void nsk_fetch_unregister(struct fetch *f)
{
	int i;
	for (i = 0; i < nsk_live_fetches_len; i++) {
		if (nsk_live_fetches[i] == f) {
			nsk_live_fetches[i] = NULL;
			return;
		}
	}
}

static bool nsk_fetch_is_live(struct fetch *f)
{
	int i;
	for (i = 0; i < nsk_live_fetches_len; i++) {
		if (nsk_live_fetches[i] == f)
			return true;
	}
	return false;
}

/* Log a fetch lifecycle event with its URL, so nsdbg.txt carries the full
   alloc/abort/free ordering for whichever fetch later goes stale. */
static void nsk_fetch_trace(const char *what, struct fetch *f, const char *url)
{
	char b[160];
	snprintf(b, sizeof(b), "%s f=%p %.100s\n", what, (void *)f,
		 url != NULL ? url : "?");
	nsk_log(b);
}

/* As above, but keeping the whole query string.
 *
 * A truncated URL is enough to pair an alloc with its free, and that is all
 * the trace above is for. It is not enough to read a beacon: a site's own
 * error reporting (Google's /httpservice/retry/jserror, for one) carries the
 * message, the script and the stack in query parameters that start well past
 * the hundredth character, and those say what broke on a page whose script
 * caught the error before we could see it. Only the new-fetch event gets
 * this, so the log does not grow a kilobyte per fetch lifecycle. */
static void nsk_fetch_trace_full(const char *what, struct fetch *f,
				 const char *url)
{
	size_t len = (url != NULL) ? strlen(url) : 1;
	char *b = malloc(len + 64);

	if (b == NULL) {
		nsk_fetch_trace(what, f, url);
		return;
	}
	sprintf(b, "%s f=%p %s\n", what, (void *)f, (url != NULL) ? url : "?");
	nsk_log(b);
	free(b);
}
#endif

/******************************************************************************
 * fetch internals							      *
 ******************************************************************************/

static inline void fetch_ref_fetcher(int fetcherd)
{
	fetchers[fetcherd].refcount++;
}

static inline void fetch_unref_fetcher(int fetcherd)
{
	fetchers[fetcherd].refcount--;
	if (fetchers[fetcherd].refcount == 0) {
		fetchers[fetcherd].ops.finalise(fetchers[fetcherd].scheme);
		lwc_string_unref(fetchers[fetcherd].scheme);
	}
}

/**
 * Find a suitable fetcher for a scheme.
 */
static int get_fetcher_for_scheme(lwc_string *scheme)
{
	int fetcherd;
	bool match;

	for (fetcherd = 0; fetcherd < MAX_FETCHERS; fetcherd++) {
		if ((fetchers[fetcherd].refcount > 0) &&
		    (lwc_string_isequal(fetchers[fetcherd].scheme,
					scheme, &match) == lwc_error_ok) &&
		    (match == true)) {
			return fetcherd;
	       }
	}
	return -1;
}

/**
 * Dispatch a single job
 */
static bool fetch_dispatch_job(struct fetch *fetch)
{
	RING_REMOVE(queue_ring, fetch);
	NSLOG(fetch, DEBUG,
	      "Attempting to start fetch %p, fetcher %p, url %s", fetch,
	      fetch->fetcher_handle,
	      nsurl_access(fetch->url));

	if (!fetchers[fetch->fetcherd].ops.start(fetch->fetcher_handle)) {
		RING_INSERT(queue_ring, fetch); /* Put it back on the end of the queue */
		return false;
	} else {
		RING_INSERT(fetch_ring, fetch);
		fetch->fetch_is_active = true;
		return true;
	}
}

/**
 * Choose and dispatch a single job. Return false if we failed to dispatch
 * anything.
 *
 * We don't check the overall dispatch size here because we're not called unless
 * there is room in the fetch queue for us.
 */
static bool fetch_choose_and_dispatch(bool remote_full, bool local_full,
				      bool *dispatched_remote)
{
	bool same_host;
	struct fetch *queueitem;
	queueitem = queue_ring;
	do {
		/* We can dispatch the selected item if there is room in the
		 * fetch ring
		 */
		int countbyhost;
		if (queueitem->host == NULL) {
			/* Host-less schemes -- x-ns-css:, data:, resource:,
			 * about: -- are local and need no politeness limit.
			 * They must also not be COUNTED against one: the
			 * lwc_string_isequal() behind RING_COUNTBYLWCHOST is a
			 * pointer compare, so every NULL host matches every
			 * other one and they all shared a single 5-deep
			 * bucket. A page with 105 inline stylesheets then
			 * dribbled them through five at a time. */
			if (local_full) {
				queueitem = queueitem->r_next;
				continue;
			}
			*dispatched_remote = false;
			return fetch_dispatch_job(queueitem);
		}
		if (remote_full) {
			/* The network budget is full. Keep walking the queue
			 * anyway: a host-less job further down it costs
			 * neither a socket nor a byte on the wire, so it must
			 * not be held up behind one that does -- and the same
			 * the other way round. */
			queueitem = queueitem->r_next;
			continue;
		}
		RING_COUNTBYLWCHOST(struct fetch, fetch_ring, countbyhost,
				    queueitem->host);
		{
			int cap = nsoption_int(max_fetchers_per_host);
#ifdef _KOLIBRIOS
			/* The per-host limit exists to avoid opening a pile of
			 * TCP connections to one server. Over HTTP/2 there is
			 * only ever ONE connection and the requests are
			 * streams on it, so the limit buys nothing and costs a
			 * great deal: olx.ua fetches 137 of its 141 resources
			 * from one h2 origin, and dribbling those through five
			 * at a time turned a round-trip-bound load into a
			 * 39-second queue. Streams are still capped, by
			 * H2_MAX_STREAMS in the fetcher and by the peer's
			 * SETTINGS_MAX_CONCURRENT_STREAMS. */
			if (nsk_fetch_host_multiplexes(
					lwc_string_data(queueitem->host),
					lwc_string_length(queueitem->host))) {
				cap = nsoption_int(max_fetchers);
			}
#endif
			if (countbyhost < cap) {
				/* We can dispatch this item in theory */
				*dispatched_remote = true;
				return fetch_dispatch_job(queueitem);
			}
		}
		/* skip over other items with the same host */
		same_host = true;
		while (same_host == true && queueitem->r_next != queue_ring) {
			if (lwc_string_isequal(queueitem->host,
					       queueitem->r_next->host, &same_host) ==
			    lwc_error_ok && same_host == true) {
				queueitem = queueitem->r_next;
			}
		}
		queueitem = queueitem->r_next;
	} while (queueitem != queue_ring);
	return false;
}

static void dump_rings(void)
{
	struct fetch *q;
	struct fetch *f;

	q = queue_ring;
	if (q) {
		do {
			NSLOG(fetch, DEBUG, "queue_ring: %s",
			      nsurl_access(q->url));
			q = q->r_next;
		} while (q != queue_ring);
	}
	f = fetch_ring;
	if (f) {
		do {
			NSLOG(fetch, DEBUG, "fetch_ring: %s",
			      nsurl_access(f->url));
			f = f->r_next;
		} while (f != fetch_ring);
	}
}

/**
 * Dispatch as many jobs as we have room to dispatch.
 *
 * @return true if there are active fetchers that require polling else false.
 */
/* How many active fetches actually hold a socket. */
static int fetch_count_remote(void)
{
	struct fetch *f = fetch_ring;
	int n = 0;

	if (f == NULL) {
		return 0;
	}
	do {
		if (f->host != NULL) {
			n++;
		}
		f = f->r_next;
	} while (f != fetch_ring);

	return n;
}

static bool fetch_dispatch_jobs(void)
{
	int all_active;
	int all_queued;
	int remote_active;
	int local_active;
	int cap = nsoption_int(max_fetchers);

	RING_GETSIZE(struct fetch, queue_ring, all_queued);
	RING_GETSIZE(struct fetch, fetch_ring, all_active);
	remote_active = fetch_count_remote();
	local_active = all_active - remote_active;

	NSLOG(fetch, DEBUG,
	      "queue_ring %i, fetch_ring %i",
	      all_queued,
	      all_active);
	dump_rings();

	/* max_fetchers is a SOCKET budget: the frontend settled on 24 because a
	 * wider burst floods QEMU's RTL8139 (the long note in
	 * frontends/kolibrios/gui.c has the numbers). A data:, x-ns-css:,
	 * resource: or about: fetch costs neither a socket nor a byte on the
	 * wire, so spending a network slot on one buys nothing -- and it can
	 * cost the page dearly. www.ibm.com/us-en holds 20 inline
	 * `data:image/svg+xml` icons open at the moment its Adobe image
	 * component fires, leaving 4 of the 24 slots for the network; the eight
	 * `.../smartCrops` probes queued behind them then waited 10.18 s just
	 * to reach DNS -- the query itself answers in 110 ms -- and the site's
	 * own AbortSignal.timeout(8000) killed them first. Losing that probe is
	 * what leaves the "Recommended for you" and "Training for what's next"
	 * cards pointing at the stale dm-p-oid-- URL, which really does 404.
	 *
	 * So give the two kinds separate budgets of the same size. The network
	 * one is untouched -- that is the number that was measured -- and the
	 * local one only bounds how many cheap fetches sit in the ring at once.
	 */
	while (all_queued != 0) {
		bool remote = false;

		if (remote_active >= cap && local_active >= cap) {
			break;
		}
		if (fetch_choose_and_dispatch(remote_active >= cap,
					      local_active >= cap,
					      &remote) == false) {
			break;
		}
		all_queued--;
		all_active++;
		if (remote) {
			remote_active++;
		} else {
			local_active++;
		}
		NSLOG(fetch, DEBUG,
		      "%d queued, %d fetching",
		      all_queued,
		      all_active);
	}

	NSLOG(fetch, DEBUG, "Fetch ring is now %d elements.", all_active);
	NSLOG(fetch, DEBUG, "Queue ring is now %d elements.", all_queued);

	return (all_active > 0);
}

#include "kolibrios/kolibri_prof.h"

static void fetcher_poll_inner(void *unused);
static void fetcher_poll(void *unused);

/* Is a poll already armed, and when is it due?
 *
 * guit->misc->schedule() guarantees uniqueness by REMOVING any pending entry
 * for the same callback before adding the new one, so every re-arm pushes the
 * poll a fresh SCHEDULE_TIME into the future. fetch_start() re-arms on every
 * new fetch, and a page that queues hundreds of images starts them faster than
 * 10ms apart -- so the poll that was about to fire kept being cancelled and
 * the fetchers were driven a few times a SECOND instead of a hundred times.
 * Together with the bounded reads per poll in the ColibriOS TLS fetcher, that
 * is what held seznam.cz to ~21 KB/s (487s of its 558s load).
 *
 * Track our own due time and let an armed, still-pending poll stand.
 */
static bool fetcher_poll_armed = false;
static uint64_t fetcher_poll_due_ms = 0;

/* How many times the fetchers were actually cranked. The comment above is a
 * claim about a rate ("a few times a SECOND instead of a hundred"), and the
 * only way to tell whether the arming fix holds on a given page is to count.
 * Read per load by the ColibriOS load summary. */
unsigned int nsk_fetch_poll_calls = 0;

/* Cranks that got as far as the fetchers, against cranks that happened at all.
 * fetcher_poll_inner() only polls -- and only re-arms itself -- when
 * fetch_dispatch_jobs() reports an active fetch, so the two counts answer
 * different questions: fires far above calls means the timer is running fine
 * and the dispatch check is turning it away, while both being low means the
 * timer itself is not coming round. */
unsigned int nsk_fetch_poll_fires = 0;

/* Arm attempts, and how many of them the dedup below turned away. The poll
 * fired 200 times in a 108-second load while the main loop turned 240000
 * times, so either the timer is not being armed or it is armed and never
 * comes due. These two separate those: skips ~= calls means the dedup is
 * holding the arm off, while calls ~= scheduled means the entry is being
 * added and the scheduler is losing it. */
unsigned int nsk_fetch_arm_calls = 0;
unsigned int nsk_fetch_arm_skips = 0;

/* Arm-to-fire latency, summed over the hops that completed one. Armed at
 * SCHEDULE_TIME, so a healthy mean is ~10-20ms; the counts so far imply
 * something nearer half a second, and that number is the whole problem. */
unsigned long long nsk_fetch_hop_ms = 0;
unsigned int nsk_fetch_hop_n = 0;
static uint64_t fetcher_poll_armed_ms = 0;

static void fetcher_poll_arm(void)
{
	uint64_t now = 0;

	nsu_getmonotonic_ms(&now);

	nsk_fetch_arm_calls++;

	if (fetcher_poll_armed && fetcher_poll_due_ms > now &&
	    fetcher_poll_due_ms <= now + SCHEDULE_TIME) {
		/* One is already due within the interval; leave it alone. */
		nsk_fetch_arm_skips++;
		return;
	}

	fetcher_poll_armed = true;
	fetcher_poll_due_ms = now + SCHEDULE_TIME;
	fetcher_poll_armed_ms = now;
	guit->misc->schedule(SCHEDULE_TIME, fetcher_poll, NULL);
}

/* Crank the fetchers NOW, ahead of whatever else the scheduler is holding.
 *
 * For the one case that needs it: the main loop has just come back from a
 * long stall (a promise-job drain of 43.8 s on www.ibm.com/us-en -- one
 * `JSJOBS n=333 ms=43830`), and the schedule list now holds both the network
 * poll and every timer that came due while it ran. The list fires in list
 * order, so a `setTimeout` that expired fifteen seconds ago can run before a
 * response that arrived twenty seconds ago is delivered.
 *
 * That inversion is what empties ibm.com's cards. Its image component asks
 * for each crop list with `fetch(url, {signal: AbortSignal.timeout(8000)})`;
 * the bytes are on the socket in under three seconds (dns=390 tls=370
 * wait=90) and then sit there -- `body=23320` for a 1001-byte response --
 * because nothing polls. When the stall ends the abort timer wins the race,
 * the answer is thrown away, and the component falls back to a URL that
 * really does 404.
 *
 * A browser with one task queue never has this race: the network task was
 * queued when the bytes arrived, which is before the timer was due. Running
 * the poll first restores that order. It is the same work the list entry
 * would do a moment later, so nothing is done twice that matters.
 */
void nsk_fetch_poll_now(void)
{
	fetcher_poll(NULL);
}

static void fetcher_poll(void *unused)
{
	uint64_t t0 = nsk_prof_begin();
	int nsk_ph = nsk_load_enter(NSK_LOAD_NET);

	if (fetcher_poll_armed_ms != 0) {
		uint64_t now = 0;

		nsu_getmonotonic_ms(&now);
		if (now >= fetcher_poll_armed_ms) {
			nsk_fetch_hop_ms += now - fetcher_poll_armed_ms;
			nsk_fetch_hop_n++;
		}
		fetcher_poll_armed_ms = 0;
	}

	fetcher_poll_armed = false;
	fetcher_poll_inner(unused);
	nsk_load_leave(nsk_ph);
	nsk_prof_end(NSK_PROF_FETCH, t0);
}

/* Depth of fetcher_poll_inner(), for fetch_poll_active(). A poll delivers,
 * delivery runs client code, and client code can poll again -- legitimately,
 * via fetch_sync_poll(). This only lets an optional pump stand aside. */
static int fetch_poll_depth;

static void fetcher_poll_inner(void *unused)
{
	int fetcherd;

	nsk_fetch_poll_fires++;

	fetch_poll_depth++;
	if (fetch_dispatch_jobs()) {
		NSLOG(fetch, DEBUG, "Polling fetchers");
		nsk_fetch_poll_calls++;
		for (fetcherd = 0; fetcherd < MAX_FETCHERS; fetcherd++) {
			if (fetchers[fetcherd].refcount > 0) {
				/* fetcher present */
				fetchers[fetcherd].ops.poll(fetchers[fetcherd].scheme);
			}
		}

		/* schedule active fetchers to run again in 10ms */
		fetcher_poll_arm();
	}
	fetch_poll_depth--;
}

/* exported interface documented in content/fetch.h */
bool fetch_poll_active(void)
{
	return fetch_poll_depth > 0;
}

/* exported interface documented in content/fetch.h
 *
 * One synchronous crank of the fetch machinery, for callers that must see
 * the result of an internal fetch (an x-ns-css inline sheet) before they
 * can answer -- getComputedStyle() after a script edits a <style>. It runs
 * ONLY the fetchers, not the general scheduler, so page timers cannot
 * re-enter the caller. */
void fetch_sync_poll(void)
{
	fetcher_poll_inner(NULL);
}

/* exported interface documented in content/fetch.h
 *
 * The same crank, restricted to the fetchers that can finish from memory or
 * disk -- the ones serving an active host-less fetch (x-ns-css:, data:,
 * resource:, file:, about:), which is exactly the test the dispatcher uses to
 * tell a local fetch from one that holds a socket.
 *
 * html_css_flush_pending_styles() is the caller that needs this. It cranks the
 * machinery so that an inline <style> a script has just edited is compiled
 * before getComputedStyle() answers, and its gate admits no network scheme --
 * so the https/http fetchers it used to poll along with the rest could never
 * be the reason it was still waiting. Polling them is not free: each one
 * drains TLS reads and HTTP/2 frames for every connection the page has open,
 * and the loop runs up to four times per computed read.
 *
 * reddit.com made 795 computed-style reads while streaming 1224 inline sheets
 * into the document, so a freshly created sheet was pending on nearly every
 * one of them and nearly every read paid four full network polls: 39% of
 * getComputedStyle's total cost was this spin (GCSPROF spin=100758 Mcy of
 * 157704 in pend, itself 61% of the call).
 *
 * The network fetchers are not being abandoned -- the timer is re-armed below
 * exactly as the full poll does, so they are driven on their own schedule by
 * the event loop.
 */
void fetch_sync_poll_local(void)
{
	bool wanted[MAX_FETCHERS];
	struct fetch *f;
	int fetcherd;
	bool any = false;

	nsk_fetch_poll_fires++;

	fetch_poll_depth++;
	if (fetch_dispatch_jobs()) {
		nsk_fetch_poll_calls++;

		memset(wanted, 0, sizeof(wanted));

		f = fetch_ring;
		if (f != NULL) {
			do {
				if (f->host == NULL && f->fetcherd >= 0 &&
				    f->fetcherd < MAX_FETCHERS) {
					wanted[f->fetcherd] = true;
					any = true;
				}
				f = f->r_next;
			} while (f != fetch_ring);
		}

		for (fetcherd = 0; any && fetcherd < MAX_FETCHERS; fetcherd++) {
			if (wanted[fetcherd] &&
			    fetchers[fetcherd].refcount > 0) {
				fetchers[fetcherd].ops.poll(
					fetchers[fetcherd].scheme);
			}
		}

		fetcher_poll_arm();
	}
	fetch_poll_depth--;
}

/******************************************************************************
 * Public API								      *
 ******************************************************************************/

/* exported interface documented in content/fetch.h */
nserror fetcher_init(void)
{
	nserror ret;

#ifdef WITH_CURL
	ret = fetch_curl_register();
	if (ret != NSERROR_OK) {
		return ret;
	}
#endif

#ifdef _KOLIBRIOS
	/* ColibriOS https:// fetcher: mbedTLS over raw fn-75 sockets. */
	ret = fetch_https_kolibri_register();
	if (ret != NSERROR_OK) {
		return ret;
	}
	/* ...and http:// against the same state machine with the TLS steps
	 * skipped. Order matters: this one relies on the shared ring the
	 * https fetcher's initialise() allocates. */
	ret = fetch_httpplain_kolibri_register();
	if (ret != NSERROR_OK) {
		return ret;
	}
	/* ColibriOS "kosicon:" scheme: system icons for the <kosicon> tag. */
	ret = fetch_kosicon_register();
	if (ret != NSERROR_OK) {
		return ret;
	}
	/* "blob:" MediaSource object URLs for <video> (fetchers/blob.c). */
	ret = fetch_blob_register();
	if (ret != NSERROR_OK) {
		return ret;
	}
#endif

	ret = fetch_data_register();
	if (ret != NSERROR_OK) {
		return ret;
	}

	ret = fetch_file_register();
	if (ret != NSERROR_OK) {
		return ret;
	}

	ret = fetch_resource_register();
	if (ret != NSERROR_OK) {
		return ret;
	}

	ret = fetch_about_register();
	if (ret != NSERROR_OK) {
		return ret;
	}

	ret = fetch_javascript_register();

	return ret;
}

/* exported interface documented in content/fetchers.h */
void fetcher_quit(void)
{
	int fetcherd; /* fetcher index */
	for (fetcherd = 0; fetcherd < MAX_FETCHERS; fetcherd++) {
		if (fetchers[fetcherd].refcount > 1) {
			/* fetcher still has reference at quit. This
			 * should not happen as the fetch should have
			 * been aborted in llcache shutdown.
			 *
			 * This appears to be normal behaviour if a
			 * curl operation is still in progress at exit
			 * as the abort waits for curl to complete.
			 *
			 * We could make the user wait for curl to
			 * complete but we are exiting anyway so thats
			 * unhelpful. Instead we just log it and force
			 * the reference count to allow the fetcher to
			 * be stopped.
			 */
			NSLOG(fetch, INFO,
			      "Fetcher for scheme %s still has %d active users at quit.",
			      lwc_string_data(fetchers[fetcherd].scheme),
			      fetchers[fetcherd].refcount);

			fetchers[fetcherd].refcount = 1;
		}
		if (fetchers[fetcherd].refcount == 1) {

			fetch_unref_fetcher(fetcherd);
		}
	}
}

/* exported interface documented in content/fetchers.h */
nserror
fetcher_add(lwc_string *scheme, const struct fetcher_operation_table *ops)
{
	int fetcherd;

	/* find unused fetcher descriptor */
	for (fetcherd = 0; fetcherd < MAX_FETCHERS; fetcherd++) {
		if (fetchers[fetcherd].refcount == 0) {
			break;
		}
	}
	if (fetcherd == MAX_FETCHERS) {
		return NSERROR_INIT_FAILED;
	}

	if (!ops->initialise(scheme)) {
		return NSERROR_INIT_FAILED;
	}

	fetchers[fetcherd].scheme = scheme;
	fetchers[fetcherd].ops = *ops;

	fetch_ref_fetcher(fetcherd);

	return NSERROR_OK;
}

/* exported interface documented in content/fetch.h */
nserror
fetch_fdset(fd_set *read_fd_set,
		      fd_set *write_fd_set,
		      fd_set *except_fd_set,
		      int *maxfd_out)
{
	int maxfd = -1;
	int fetcherd; /* fetcher index */

	if (!fetch_dispatch_jobs()) {
		NSLOG(fetch, DEBUG, "No jobs");
		*maxfd_out = -1;
		return NSERROR_OK;
	}

	NSLOG(fetch, DEBUG, "Polling fetchers");

	for (fetcherd = 0; fetcherd < MAX_FETCHERS; fetcherd++) {
		if (fetchers[fetcherd].refcount > 0) {
			/* fetcher present */
			fetchers[fetcherd].ops.poll(fetchers[fetcherd].scheme);
		}
	}

	FD_ZERO(read_fd_set);
	FD_ZERO(write_fd_set);
	FD_ZERO(except_fd_set);

	for (fetcherd = 0; fetcherd < MAX_FETCHERS; fetcherd++) {
		if ((fetchers[fetcherd].refcount > 0) &&
		    (fetchers[fetcherd].ops.fdset != NULL)) {
			/* fetcher present */
			int fetcher_maxfd;
			fetcher_maxfd = fetchers[fetcherd].ops.fdset(
				fetchers[fetcherd].scheme, read_fd_set,
				write_fd_set, except_fd_set);
			if (fetcher_maxfd > maxfd)
				maxfd = fetcher_maxfd;
		}
	}

	if (maxfd >= 0) {
		/* change the scheduled poll to happen is a 1000ms as
		 * we assume fetching an fdset means the fetchers will
		 * be run by the client waking up on data available on
		 * the fd and re-calling fetcher_fdset() if this does
		 * not happen the fetch polling will continue as
		 * usual.
		 */
		/** @note adjusting the schedule time is only done for
		 * curl currently. This is because as it is assumed to
		 * be the only fetcher that can possibly have fd to
		 * select on. All the other fetchers continue to need
		 * polling frequently.
		 */
		guit->misc->schedule(FDSET_TIMEOUT, fetcher_poll, NULL);
	}

	*maxfd_out = maxfd;

	return NSERROR_OK;
}

/* exported interface documented in content/fetch.h */
nserror
fetch_start(nsurl *url,
	    nsurl *referer,
	    fetch_callback callback,
	    void *p,
	    bool only_2xx,
	    const char *post_urlenc,
	    const struct fetch_multipart_data *post_multipart,
	    bool verifiable,
	    bool downgrade_tls,
	    const char *headers[],
	    struct fetch **fetch_out)
{
	struct fetch *fetch;
	lwc_string *scheme;

#ifdef _KOLIBRIOS
	/* Ad/tracker blocking. This is the one choke point every network
	 * request passes through, and the check is a single pass over the
	 * host string, so it sits here rather than in the fetchers. Only
	 * third-party requests are candidates -- see nsk_adblock_check(). */
	/* Path-scoped rules first: they take no referer (an iframe embed is as
	 * expensive first party) and no blocklist file. */
	{
		lwc_string *bh = nsurl_get_component(url, NSURL_HOST);
		lwc_string *bp = nsurl_get_component(url, NSURL_PATH);
		bool blocked = false;

		if (bh != NULL && bp != NULL) {
			blocked = nsk_adblock_url_blocked(
				lwc_string_data(bh), lwc_string_length(bh),
				lwc_string_data(bp), lwc_string_length(bp));
		}
		if (bh != NULL)
			lwc_string_unref(bh);
		if (bp != NULL)
			lwc_string_unref(bp);

		if (blocked) {
			nsk_fetch_trace("ADBLOCK", NULL, nsurl_access(url));
			return NSERROR_NOT_FOUND;
		}
	}

	if (referer != NULL && nsk_adblock_enabled()) {
		lwc_string *bh = nsurl_get_component(url, NSURL_HOST);
		lwc_string *br = nsurl_get_component(referer, NSURL_HOST);
		bool blocked = false;

		if (bh != NULL && br != NULL) {
			blocked = nsk_adblock_check(
				lwc_string_data(bh), lwc_string_length(bh),
				lwc_string_data(br), lwc_string_length(br));
		}
		if (bh != NULL)
			lwc_string_unref(bh);
		if (br != NULL)
			lwc_string_unref(br);

		if (blocked) {
			/* Truncating trace, not the full one: this fires
			 * dozens of times per page and each log line is a
			 * flushed disk write. */
			nsk_fetch_trace("ADBLOCK", NULL, nsurl_access(url));
			/* Looks to the caller like the resource is simply not
			 * there: scripts get their error event, images their
			 * broken-object handling, and nothing waits on a
			 * socket that will never open. */
			return NSERROR_NOT_FOUND;
		}
	}
#endif

	fetch = calloc(1, sizeof (*fetch));
	if (fetch == NULL) {
		return NSERROR_NOMEM;
	}

	/* The URL we're fetching must have a scheme */
	scheme = nsurl_get_component(url, NSURL_SCHEME);
	assert(scheme != NULL);

	/* try and obtain a fetcher for this scheme */
	fetch->fetcherd = get_fetcher_for_scheme(scheme);
	lwc_string_unref(scheme);
	if (fetch->fetcherd == -1) {
		free(fetch);
		return NSERROR_NO_FETCH_HANDLER;
	}

	NSLOG(fetch, DEBUG, "fetch %p, url '%s'", fetch, nsurl_access(url));

	/* construct a new fetch structure */
	fetch->callback = callback;
	fetch->url = nsurl_ref(url);
	fetch->verifiable = verifiable;
	fetch->p = p;
	fetch->host = nsurl_get_component(url, NSURL_HOST);

	if (referer != NULL) {
		fetch->referer = nsurl_ref(referer);
	}

	/* try and set up the fetch */
	fetch->fetcher_handle = fetchers[fetch->fetcherd].ops.setup(fetch,
						url,
						only_2xx, downgrade_tls,
						post_urlenc, post_multipart,
						headers);
	if (fetch->fetcher_handle == NULL) {

		if (fetch->host != NULL)
			lwc_string_unref(fetch->host);

		if (fetch->url != NULL)
			nsurl_unref(fetch->url);

		if (fetch->referer != NULL)
			nsurl_unref(fetch->referer);

		free(fetch);


	/** \todo The fetchers setup should return nserror and that be
	 * passed back rather than assuming a bad url
	 */
		return NSERROR_BAD_URL;
	}

	/* Rah, got it, so ref the fetcher. */
	fetch_ref_fetcher(fetch->fetcherd);

#ifdef _KOLIBRIOS
	nsk_fetch_register(fetch);
	nsk_fetch_trace_full("FETCHNEW", fetch, nsurl_access(url));
#endif

	/* Dump new fetch in the queue. */
	RING_INSERT(queue_ring, fetch);

	/* Only ARM the poll; do not dispatch here. Dispatching runs the
	 * fetcher's start() inline, and on ColibriOS the http fetcher's
	 * start() is http_get_asm() -- a blocking DNS+TCP connect. Whoever
	 * created the fetch pays for the connection of everything queued:
	 * the speculative <img> fetches from the DOMNodeInserted default
	 * action put 7.05s of connect time (15 images, one dead host with
	 * two DNS timeouts) inside "html parse" on board.kolibrios.org's
	 * viewtopic. The armed poll dispatches from the scheduler 10ms
	 * later, so starting a fetch is queue-insert cost only. */
	fetcher_poll_arm();

	*fetch_out = fetch;
	return NSERROR_OK;
}

/* exported interface documented in content/fetch.h */
void fetch_abort(struct fetch *f)
{
	assert(f);
#ifdef _KOLIBRIOS
	if (!nsk_fetch_is_live(f)) {
		/* Stale pointer held by llcache: a fetcher tore this fetch
		   down without llcache being told. Dereferencing it faults. */
		nsk_fetch_trace("FETCHABORT-STALE", f, NULL);
		return;
	}
	nsk_fetch_trace("FETCHABORT", f, nsurl_access(f->url));
#endif
	f->last_msg = FETCH__INTERNAL_ABORTED;
	NSLOG(fetch, DEBUG,
	      "fetch %p, fetcher %p, url '%s'", f, f->fetcher_handle,
	     nsurl_access(f->url));
	fetchers[f->fetcherd].ops.abort(f->fetcher_handle);
}

/* exported interface documented in content/fetch.h */
void fetch_free(struct fetch *f)
{
#ifdef _KOLIBRIOS
	if (!nsk_fetch_is_live(f)) {
		/* Double free from a fetcher teardown path. */
		nsk_fetch_trace("FETCHFREE-STALE", f, NULL);
		return;
	}
	nsk_fetch_trace("FETCHFREE", f, nsurl_access(f->url));
	nsk_fetch_unregister(f);
#endif
	if (f->last_msg < FETCH_MIN_FINISHED_MSG) {
		/* We didn't finish, so tell our user that an error occurred */
		fetch_msg msg;

		msg.type = FETCH_ERROR;
		msg.data.error = "FetchFailedToFinish";

		NSLOG(fetch, CRITICAL,
		      "During the fetch of %s, the fetcher did not finish.",
		      nsurl_access(f->url));

		fetch_send_callback(&msg, f);
	}

	NSLOG(fetch, DEBUG,
	      "Freeing fetch %p, fetcher %p",
	      f,
	      f->fetcher_handle);

	fetchers[f->fetcherd].ops.free(f->fetcher_handle);

	fetch_unref_fetcher(f->fetcherd);

	nsurl_unref(f->url);
	if (f->referer != NULL) {
		nsurl_unref(f->referer);
	}
	if (f->host != NULL) {
		lwc_string_unref(f->host);
	}
	free(f);
}



/* exported interface documented in content/fetch.h */
bool fetch_can_fetch(const nsurl *url)
{
	lwc_string *scheme = nsurl_get_component(url, NSURL_SCHEME);
	int fetcherd;

	fetcherd = get_fetcher_for_scheme(scheme);
	lwc_string_unref(scheme);

	if (fetcherd == -1) {
		return false;
	}

	return fetchers[fetcherd].ops.acceptable(url);
}

/* exported interface documented in content/fetch.h */
void fetch_get_counts(int *active, int *queued)
{
	int a, q;

	RING_GETSIZE(struct fetch, fetch_ring, a);
	RING_GETSIZE(struct fetch, queue_ring, q);

	if (active != NULL) {
		*active = a;
	}
	if (queued != NULL) {
		*queued = q;
	}
}

/* exported interface documented in content/fetch.h */
void fetch_change_callback(struct fetch *fetch,
			   fetch_callback callback,
			   void *p)
{
	assert(fetch);
	fetch->callback = callback;
	fetch->p = p;
}

/* exported interface documented in content/fetch.h */
long fetch_http_code(struct fetch *fetch)
{
	return fetch->http_code;
}


/* exported interface documented in content/fetch.h */
void fetch_set_verbatim_status(struct fetch *fetch)
{
	if (fetch != NULL)
		fetch->verbatim_status = true;
}


/* exported interface documented in content/fetch.h */
void fetch_set_upload_callback(struct fetch *fetch, fetch_upload_callback cb)
{
	if (fetch != NULL)
		fetch->upload_cb = cb;
}


/* exported interface documented in content/fetch.h */
void fetch_report_upload(struct fetch *fetch, uint64_t sent, uint64_t total)
{
	if (fetch != NULL && fetch->upload_cb != NULL)
		fetch->upload_cb(fetch->p, sent, total);
}


/* exported interface documented in content/fetch.h */
bool fetch_verbatim_status(const struct fetch *fetch)
{
	return (fetch != NULL) ? fetch->verbatim_status : false;
}


/* exported interface documented in content/fetch.h */
bool fetch_is_verifiable(const struct fetch *fetch)
{
	return fetch->verifiable;
}


/* exported interface documented in content/fetch.h */
struct fetch_multipart_data *
fetch_multipart_data_clone(const struct fetch_multipart_data *list)
{
	struct fetch_multipart_data *clone, *last = NULL;
	struct fetch_multipart_data *result = NULL;

	for (; list != NULL; list = list->next) {
		clone = malloc(sizeof(struct fetch_multipart_data));
		if (clone == NULL) {
			if (result != NULL)
				fetch_multipart_data_destroy(result);

			return NULL;
		}

		clone->file = list->file;

		clone->name = strdup(list->name);
		if (clone->name == NULL) {
			free(clone);
			if (result != NULL)
				fetch_multipart_data_destroy(result);

			return NULL;
		}

		clone->value = strdup(list->value);
		if (clone->value == NULL) {
			free(clone->name);
			free(clone);
			if (result != NULL)
				fetch_multipart_data_destroy(result);

			return NULL;
		}

		if (clone->file) {
			clone->rawfile = strdup(list->rawfile);
			if (clone->rawfile == NULL) {
				free(clone->value);
				free(clone->name);
				free(clone);
				if (result != NULL)
					fetch_multipart_data_destroy(result);

				return NULL;
			}
		} else {
			clone->rawfile = NULL;
		}

		clone->next = NULL;

		if (result == NULL)
			result = clone;
		else
			last->next = clone;

		last = clone;
	}

	return result;
}


/* exported interface documented in content/fetch.h */
const char *
fetch_multipart_data_find(const struct fetch_multipart_data *list,
			  const char *name)
{
	while (list != NULL) {
		if (strcmp(list->name, name) == 0) {
			return list->value;
		}
		list = list->next;
	}

	return NULL;
}


/* exported interface documented in content/fetch.h */
void fetch_multipart_data_destroy(struct fetch_multipart_data *list)
{
	struct fetch_multipart_data *next;

	for (; list != NULL; list = next) {
		next = list->next;
		free(list->name);
		free(list->value);
		if (list->file) {
			NSLOG(fetch, DEBUG,
			      "Freeing rawfile: %s", list->rawfile);
			free(list->rawfile);
		}
		free(list);
	}
}


/* exported interface documented in content/fetch.h */
nserror
fetch_multipart_data_new_kv(struct fetch_multipart_data **list,
			    const char *name,
			    const char *value)
{
	struct fetch_multipart_data *newdata;

	assert(list);

	newdata = calloc(sizeof(*newdata), 1);

	if (newdata == NULL) {
		return NSERROR_NOMEM;
	}

	newdata->name = strdup(name);
	if (newdata->name == NULL) {
		free(newdata);
		return NSERROR_NOMEM;
	}

	newdata->value = strdup(value);
	if (newdata->value == NULL) {
		free(newdata->name);
		free(newdata);
		return NSERROR_NOMEM;
	}

	newdata->next = *list;
	*list = newdata;

	return NSERROR_OK;
}


/* exported interface documented in content/fetch.h */
void
fetch_send_callback(const fetch_msg *msg, struct fetch *fetch)
{
#ifdef _KOLIBRIOS
	if (!nsk_fetch_is_live(fetch)) {
		nsk_fetch_trace("FETCHCB-STALE", fetch, NULL);
		return;
	}
#endif
	/* Bump the last_msg to the greatest seen msg */
	if (msg->type > fetch->last_msg)
		fetch->last_msg = msg->type;
	fetch->callback(msg, fetch->p);
}


/* exported interface documented in content/fetch.h */
void fetch_remove_from_queues(struct fetch *fetch)
{
	int all_active;
	int all_queued;

#ifdef _KOLIBRIOS
	if (!nsk_fetch_is_live(fetch)) {
		/* Already unlinked and freed: RING_REMOVE on this would
		   corrupt whichever ring the freed node's stale links point
		   into. */
		nsk_fetch_trace("FETCHDEQ-STALE", fetch, NULL);
		return;
	}
#endif

	NSLOG(fetch, DEBUG,
	      "Fetch %p, fetcher %p can be freed",
	      fetch,
	      fetch->fetcher_handle);

	/* Go ahead and free the fetch properly now */
	if (fetch->fetch_is_active) {
		RING_REMOVE(fetch_ring, fetch);
	} else {
		RING_REMOVE(queue_ring, fetch);
	}


	RING_GETSIZE(struct fetch, fetch_ring, all_active);
	RING_GETSIZE(struct fetch, queue_ring, all_queued);

	NSLOG(fetch, DEBUG, "Fetch ring is now %d elements.", all_active);
	NSLOG(fetch, DEBUG, "Queue ring is now %d elements.", all_queued);
}


/* exported interface documented in content/fetch.h */
void fetch_set_http_code(struct fetch *fetch, long http_code)
{
	NSLOG(fetch, DEBUG, "Setting HTTP code to %ld", http_code);

	fetch->http_code = http_code;
}


/* exported interface documented in content/fetch.h */
void fetch_set_cookie(struct fetch *fetch, const char *data)
{
	assert(fetch && data);

	/* If the fetch is unverifiable err on the side of caution and
	 * do not set the cookie */

	if (fetch->verifiable) {
		/* If the transaction's verifiable, we don't require
		 * that the request uri and the parent domain match,
		 * so don't pass in any referer/parent in this case. */
		urldb_set_cookie(data, fetch->url, NULL);
	} else if (fetch->referer != NULL) {
		/* Permit the cookie to be set if the fetch is unverifiable
		 * and the fetch URI domain matches the referer. */
		/** \todo Long-term, this needs to be replaced with a
		 * comparison against the origin fetch URI. In the case
		 * where a nested object requests a fetch, the origin URI
		 * is the nested object's parent URI, whereas the referer
		 * for the fetch will be the nested object's URI. */
		urldb_set_cookie(data, fetch->url, fetch->referer);
	}
}
