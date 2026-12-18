/*
 * Copyright 2008 Vincent Sanders <vince@simtec.co.uk>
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

#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "utils/sys_time.h"
#include "utils/log.h"

#include "kolibrios/schedule.h"
#include "kolibrios/kolibri_time.h"

/* content/fetchers/https_kolibri.h; declared here rather than included so
 * the frontend does not grow a dependency on the fetcher's include chain. */
void nsk_net_drain_maybe(void);
void nsk_fetch_poll_now(void);
/* content/handlers/javascript/quickjs/nsk_worker.h and
 * desktop/post_message.h, likewise. */
void nsk_worker_poll_now(void);
void browser_window_post_message_flush(void);

/** A callback overdue by this much means the main loop was away, not busy.
 * Long enough that ordinary scheduling jitter (a 100ms pass budget, a paint)
 * never reaches it; short enough to catch every stall that matters. */
#define NSK_SCHED_STALL_MS 250

/** How many passes found one. Non-zero says the loop is being held somewhere
 * that does not pump the network, and the count is the number of times the
 * network was delivered ahead of the timers that expired during it. */
unsigned int nsk_sched_stalls = 0;

/* HUNTING (nytimes.com, 2026-09-07): schedule_run's epilogue popped its
 * saved registers 100 bytes BELOW where its prologue had pushed them --
 * straight out of its own "SCHEDSTALL late=..." text buffer, so EIP became
 * "LL l" (0x6c204c4c) and the kernel's dump read "ate=3080ms n=3". Something
 * this function called came back with ESP lower than it went in. The
 * candidates are few: the drain and the fetcher poll in the stall branch,
 * and every scheduler callback. So ESP is sampled around each of them, into
 * a GLOBAL (a local is addressed off ESP and would move with the skew), and
 * a mismatch names the callee, dumps the stack, and puts ESP back so the
 * pass can return normally instead of into text. */
static unsigned int nsk_stk_want[16];
static int nsk_stk_depth;

#define NSK_STKCHK_BEGIN() do { \
	if (nsk_stk_depth < 16) \
		__asm__ __volatile__ ("movl %%esp, %0" \
				      : "=m" (nsk_stk_want[nsk_stk_depth])); \
	nsk_stk_depth++; \
} while (0)

#define NSK_STKCHK_END(what, fn) do { \
	unsigned int nsk_e_; \
	nsk_stk_depth--; \
	if (nsk_stk_depth < 16) { \
		__asm__ __volatile__ ("movl %%esp, %0" : "=r" (nsk_e_)); \
		if (nsk_e_ != nsk_stk_want[nsk_stk_depth]) { \
			/* ESP first: `fn` may be a local, and a local is \
			 * addressed off the ESP that just moved. */ \
			__asm__ __volatile__ ("movl %0, %%esp" \
				: : "r" (nsk_stk_want[nsk_stk_depth])); \
			nsk_stk_skew(what, (const void *) (fn), nsk_e_, \
				     nsk_stk_want[nsk_stk_depth]); \
		} \
	} \
} while (0)

static void nsk_stk_skew(const char *what, const void *fn,
		unsigned int have, unsigned int want)
{
	extern void nsk_log(const char *);
	extern void nsk_log_flush(void);
	extern void nsk_log_stack(const char *, int);
	extern void debug_board_force_str(const char *);
	char b[120];

	snprintf(b, sizeof(b),
		 "STKSKEW %s fn=%p esp=%08x want=%08x delta=%d\n",
		 what, fn, have, want, (int) (have - want));
	debug_board_force_str(b);
	nsk_log(b);
	nsk_log_stack("STKSKEWSTK", 0);
	nsk_log_flush();
}

/* linked list of scheduled callbacks, oldest arming first */
static struct nscallback *schedule_list = NULL;
static struct nscallback *schedule_tail = NULL;

/**
 * scheduled callback.
 */
struct nscallback
{
        struct nscallback *next;
	struct timeval tv;
	void (*callback)(void *p);
	void *p;
};

/* The scheduler used to carry its own centisecond clock here, because
   newlib's gettimeofday() on ColibriOS has whole-second resolution and every
   sub-second callback slipped to the next whole second. kolibri_time.c fixed
   that for the whole binary -- but gettimeofday() is the WALL clock there,
   and it steps back by the timezone offset once the first HTTP Date header
   calibrates it (kolibri_time.h). A due-time compared across that step would
   sit for hours, so the scheduler reads nsk_clock_raw(): same 10 ms
   resolution, never backwards, and disciplined against the RTC by slewing
   rather than stepping, so no due time is ever jumped over. */

/* How the scheduler behaved, reported per load by NETIDLE.
 *
 * schedule_run() restarts its enumeration from the head of the list after
 * every callback it fires, and framebuffer_schedule() inserts at the head --
 * so a callback that re-arms itself at 0ms goes back to the front and is due
 * again immediately. The pass keeps picking it until the 32-fire cap, then
 * returns 0, and the main loop comes straight back with no wait. Anything
 * further down the list (the fetcher poll) never gets looked at.
 *
 * Whether that is actually happening is the difference between capped being
 * ~0 and capped being most of the passes. */
unsigned int nsk_sched_passes = 0;	/* schedule_run() calls */
unsigned int nsk_sched_fired = 0;	/* callbacks actually run */
unsigned int nsk_sched_capped = 0;	/* passes that hit the 32-fire cap */
unsigned int nsk_sched_overdue = 0;	/* passes that returned 0 as overdue */
unsigned int nsk_sched_timecap = 0;	/* passes that hit the time budget */

/* How long one pass may spend running callbacks before handing the main loop
 * back, in milliseconds.
 *
 * The 32-fire cap below counts callbacks, and a count is only a proxy for time
 * when callbacks are cheap. They are not: framebuffer_run() reads the keyboard
 * only AFTER schedule_run() returns, so a page whose timer callbacks each cost
 * a quarter of a second holds the whole pass -- 32 x 250ms is eight seconds
 * with no keystroke read, no paint, no fetcher poll. bing.com's homepage does
 * exactly this (its search-box wrapper re-clicks the box from its own click
 * handler, ~250ms of preact diff per hop, indefinitely), and typing into it was
 * impossible: characters landed twenty seconds late, or looked lost entirely.
 *
 * 50ms is a frame and a half: long enough that a page of ordinary 1-5ms
 * callbacks still drains its queue in one pass and pays nothing for the check,
 * short enough that input stays interactive under a runaway one. Returning 0
 * costs no throughput -- the main loop polls its event with a zero wait and
 * comes straight back here. */
#define NSK_SCHED_PASS_BUDGET_MS 50

/* Milliseconds from a to b, saturating at 0. nsk_clock_raw() is monotonic
 * (kolibri_time.c), so b < a only via the 10ms granularity. */
static unsigned nsk_sched_elapsed_ms(const struct timeval *a,
				     const struct timeval *b)
{
	long ms = (long)(b->tv_sec - a->tv_sec) * 1000L +
		  (long)(b->tv_usec - a->tv_usec) / 1000L;

	return (ms < 0) ? 0u : (unsigned)ms;
}

/* Where the returned wait actually comes from, and how far the pass gets.
 *
 * capped and overdue turned out to be noise, so nearly every zero wait is
 * coming out of the final return -- which computes 0 whenever the next due
 * time is less than a millisecond away. On a 10ms clock that means a node
 * whose due time is exactly now: schedule(0, ...) sets tv = now, and the
 * strict timercmp() below refuses to fire it until the tick advances, so the
 * pass reports "no wait" and the main loop comes straight back. There are a
 * dozen schedule(0, ...) callers and the busy ones (llcache catch-up, object
 * settle) fire constantly during a page load.
 *
 * nodes/examined say whether the pass even reaches the tail of the list,
 * which is where a poll armed 10ms ago would be sitting. */
unsigned int nsk_sched_ret0 = 0;	/* final return computed 0 */
unsigned int nsk_sched_empty = 0;	/* nothing scheduled at all */
unsigned int nsk_sched_nodes = 0;	/* list length, summed over passes */
unsigned int nsk_sched_examined = 0;	/* nodes looked at, summed */

/* Who the scheduler's time actually goes to, by callback pointer.
 *
 * Needed because a bbc.com reload spends 154 of its 154 seconds inside
 * scheduler callbacks while every existing instrument -- the load phases,
 * the profiler zones, JSEXEC, JSFUNC -- accounts for only ~40s of it. The
 * missing ~110s is single callbacks costing 200-800ms each that declare no
 * phase and enter no zone, and the only honest way to name them is to time
 * every dispatch and aggregate by function pointer. Symbolize the pointers
 * offline against the archived netsurf311.elf (tools/sym.py / nm).
 *
 * The table is tiny: distinct callback functions in a run number a couple
 * of dozen. Reset per load from nsk_load_begin(); dumped as SCHEDTOP lines
 * next to NETSCHED. */
#define NSK_CB_TOP 24
static struct {
	void (*fn)(void *);
	unsigned long long ms;
	unsigned int n;
	unsigned int worst;
} nsk_cb_top[NSK_CB_TOP];

void nsk_sched_top_reset(void)
{
	memset(nsk_cb_top, 0, sizeof(nsk_cb_top));
}

static void nsk_sched_top_note(void (*fn)(void *), unsigned int ms)
{
	int i;

	for (i = 0; i < NSK_CB_TOP; i++) {
		if (nsk_cb_top[i].fn == fn || nsk_cb_top[i].fn == NULL) {
			nsk_cb_top[i].fn = fn;
			nsk_cb_top[i].ms += ms;
			nsk_cb_top[i].n++;
			if (ms > nsk_cb_top[i].worst)
				nsk_cb_top[i].worst = ms;
			return;
		}
	}
	/* Table full: fold the stragglers into the last slot rather than
	 * dropping them -- a "lost" bucket that stays honest in the total. */
	nsk_cb_top[NSK_CB_TOP - 1].ms += ms;
	nsk_cb_top[NSK_CB_TOP - 1].n++;
}

/* The same table over a few seconds, for the main loop's LOOPWIN line.
 * The per-load table above is dumped when a load finishes, and a page that
 * plays video finished loading long before the loop started to crawl:
 * youtube.com (2026-09-14) served a 0ms timer 1.2s late on average for the
 * whole of playback and nothing in the log said what the turns were spent
 * on. The last slot collects whatever did not fit and is printed as such. */
static struct {
	void (*fn)(void *);
	unsigned int ms;
	unsigned int n;
	unsigned int worst;
} nsk_cb_win[NSK_CB_TOP];

static void nsk_sched_win_note(void (*fn)(void *), unsigned int ms)
{
	int i;

	for (i = 0; i < NSK_CB_TOP - 1; i++) {
		if (nsk_cb_win[i].fn == fn || nsk_cb_win[i].fn == NULL) {
			nsk_cb_win[i].fn = fn;
			nsk_cb_win[i].ms += ms;
			nsk_cb_win[i].n++;
			if (ms > nsk_cb_win[i].worst)
				nsk_cb_win[i].worst = ms;
			return;
		}
	}
	nsk_cb_win[NSK_CB_TOP - 1].ms += ms;
	nsk_cb_win[NSK_CB_TOP - 1].n++;
	if (ms > nsk_cb_win[NSK_CB_TOP - 1].worst)
		nsk_cb_win[NSK_CB_TOP - 1].worst = ms;
}

/* Print the window's eight most expensive callbacks (when \a emit), then
 * start a new window. Symbolize fn= with tools/sym.py. */
void nsk_sched_win_dump(int emit)
{
	extern void nsk_log(const char *);
	char b[120];
	int k, i;

	for (k = 0; emit && k < 8; k++) {
		int bi = -1;

		for (i = 0; i < NSK_CB_TOP - 1; i++) {
			if (nsk_cb_win[i].fn != NULL && nsk_cb_win[i].ms > 0 &&
			    (bi < 0 || nsk_cb_win[i].ms > nsk_cb_win[bi].ms))
				bi = i;
		}
		if (bi < 0)
			break;
		snprintf(b, sizeof b, "LOOPTOP fn=%p ms=%u n=%u worst=%u\n",
			 (void *) nsk_cb_win[bi].fn, nsk_cb_win[bi].ms,
			 nsk_cb_win[bi].n, nsk_cb_win[bi].worst);
		nsk_log(b);
		nsk_cb_win[bi].ms = 0;
	}
	if (emit && nsk_cb_win[NSK_CB_TOP - 1].n > 0) {
		snprintf(b, sizeof b, "LOOPTOP other ms=%u n=%u worst=%u\n",
			 nsk_cb_win[NSK_CB_TOP - 1].ms,
			 nsk_cb_win[NSK_CB_TOP - 1].n,
			 nsk_cb_win[NSK_CB_TOP - 1].worst);
		nsk_log(b);
	}
	memset(nsk_cb_win, 0, sizeof(nsk_cb_win));
}

/* The live queue, on demand (F12 dump). Exists for the class of hang where
 * the mouse still moves but nothing else happens: that is the main loop
 * waiting on an empty or far-future schedule list, and the one question is
 * WHAT is (or is not) in it. Symbolize fn= with tools/sym.py. */
void nsk_sched_queue_dump(void)
{
	extern void nsk_log(const char *);
	struct nscallback *cb;
	struct timeval now;
	char b[120];
	int n = 0;

	nsk_clock_raw(&now);
	for (cb = schedule_list; cb != NULL && n < 64; cb = cb->next, n++) {
		long ms = (long) (cb->tv.tv_sec - now.tv_sec) * 1000L +
			  (long) (cb->tv.tv_usec - now.tv_usec) / 1000L;

		snprintf(b, sizeof b, "SCHEDQ fn=%p p=%p due=%ldms\n",
			 (void *) cb->callback, cb->p, ms);
		nsk_log(b);
	}
	snprintf(b, sizeof b, "SCHEDQ end n=%d%s\n", n,
		 (schedule_list == NULL) ? " EMPTY" : "");
	nsk_log(b);
}

void nsk_sched_top_dump(void)
{
	extern void nsk_log(const char *);
	char b[120];
	int i;

	for (i = 0; i < NSK_CB_TOP; i++) {
		if (nsk_cb_top[i].fn == NULL || nsk_cb_top[i].ms == 0)
			continue;
		snprintf(b, sizeof b,
			 "SCHEDTOP fn=%p ms=%llu n=%u worst=%u\n",
			 (void *) nsk_cb_top[i].fn,
			 nsk_cb_top[i].ms, nsk_cb_top[i].n,
			 nsk_cb_top[i].worst);
		nsk_log(b);
	}
}

/**
 * Unschedule a callback.
 *
 * \param  callback  callback function
 * \param  p         user parameter, passed to callback function
 *
 * All scheduled callbacks matching both callback and p are removed.
 */
static nserror schedule_remove(void (*callback)(void *p), void *p)
{
        struct nscallback *cur_nscb;
        struct nscallback *prev_nscb;
        struct nscallback *unlnk_nscb;
	/* check there is something on the list to remove */
        if (schedule_list == NULL) {
                return NSERROR_OK;
	}

	NSLOG(schedule, DEBUG, "removing %p, %p", callback, p);

        cur_nscb = schedule_list;
        prev_nscb = NULL;

        while (cur_nscb != NULL) {
                if ((cur_nscb->callback ==  callback) &&
                    (cur_nscb->p ==  p)) {
                        /* item to remove */

                        NSLOG(schedule, DEBUG,
			      "callback entry %p removing  %p(%p)",
                             cur_nscb, cur_nscb->callback, cur_nscb->p);

                        /* remove callback */
                        unlnk_nscb = cur_nscb;
                        cur_nscb = unlnk_nscb->next;

                        if (prev_nscb == NULL) {
                                schedule_list = cur_nscb;
                        } else {
                                prev_nscb->next = cur_nscb;
                        }
			if (schedule_tail == unlnk_nscb) {
				schedule_tail = prev_nscb;
			}
                        free (unlnk_nscb);
                } else {
                        /* move to next element */
                        prev_nscb = cur_nscb;
                        cur_nscb = prev_nscb->next;
                }
        }

	return NSERROR_OK;
}

/* exported function documented in framebuffer/schedule.h */
nserror framebuffer_schedule(int tival, void (*callback)(void *p), void *p)
{
	struct nscallback *nscb;
	struct timeval tv;
	nserror ret;

	/* ensure uniqueness of the callback and context */
	ret = schedule_remove(callback, p);
	if ((tival < 0) || (ret != NSERROR_OK)) {
		return ret;
	}

	NSLOG(schedule, DEBUG, "Adding %p(%p) in %d", callback, p, tival);

        tv.tv_sec = tival / 1000; /* miliseconds to seconds */
        tv.tv_usec = (tival % 1000) * 1000; /* remainder to microseconds */

	nscb = calloc(1, sizeof(struct nscallback));
	if (nscb == NULL)
		return NSERROR_NOMEM;

	nsk_clock_raw(&nscb->tv);
	timeradd(&nscb->tv, &tv, &nscb->tv);

	nscb->callback = callback;
	nscb->p = p;

	/* Add to the BACK of the list, not the front.
	 *
	 * schedule_run() below restarts its walk at the head after every
	 * callback it fires, and gives the pass back after 32 fires or
	 * 50ms.  With head insertion, a callback that re-arms itself lands
	 * in front of everything else and is picked again on the very next
	 * pass -- so on a page whose front-of-list callbacks each cost more
	 * than the 50ms budget (cnn.com's JS does), one long callback ends
	 * every pass and the walk never reaches the tail.  Anything armed
	 * early in the run and re-armed on a long period sits there
	 * forever: the autotest's own 60s capture deadline
	 * (nsk_test_tick) is exactly such a node, and it did not fire for
	 * the whole 200s of a cnn.com load.
	 *
	 * Appending makes the due nodes FIFO instead: a self-re-arming 0ms
	 * chain goes behind whatever else is waiting, so every other timer
	 * gets its turn before that chain's next hop.  The chain still
	 * advances -- the pass takes a fresh clock after each fire and the
	 * final wait is computed from it, so a 0ms re-arm costs no wait. */
	nscb->next = NULL;
	if (schedule_tail == NULL) {
		schedule_list = nscb;
	} else {
		schedule_tail->next = nscb;
	}
	schedule_tail = nscb;

	return NSERROR_OK;
}

/* exported function documented in framebuffer/schedule.h */
int schedule_run(void)
{
	struct timeval tv;
	struct timeval tv_start;
	struct timeval nexttime;
	struct timeval rettime;
        struct nscallback *cur_nscb;
        struct nscallback *prev_nscb;
        struct nscallback *unlnk_nscb;
	int fired = 0;

	nsk_sched_passes++;

        if (schedule_list == NULL) {
		nsk_sched_empty++;
                return -1;
	}

	for (cur_nscb = schedule_list; cur_nscb != NULL;
	     cur_nscb = cur_nscb->next)
		nsk_sched_nodes++;

	nsk_clock_raw(&tv);
	tv_start = tv;

	/* Did the main loop just come back from a long stall?
	 *
	 * This block sits BEFORE the enumeration is set up, and must. The
	 * poll below delivers fetch completions into JS, and the page then
	 * arms and clears timers -- schedule_remove() frees nodes, the head
	 * included. Until 2026-09-09 `cur_nscb` had already been read off
	 * the head, so the walk went on into freed memory: speedtest.net's
	 * /hello answer came in from this poll, its onload cleared a timer,
	 * and schedule_run faulted on a node reused for a data: URL string
	 * (ebx = "imag"); the run before that called the dead node's
	 * callback with a dead argument and died in __JS_FindAtom instead.
	 *
	 * If a callback has been due for longer than this, the loop was
	 * somewhere else -- a promise-job drain, a synchronous re-box, one
	 * enormous event handler -- and the network sat unread the whole
	 * time. Everything on the wire arrived BEFORE these timers came due,
	 * so deliver it before firing them. Otherwise a `setTimeout` that
	 * expired fifteen seconds ago runs first and can cancel a response
	 * that arrived twenty seconds ago: ibm.com's image component aborts
	 * its own crop-list fetch that way (AbortSignal.timeout(8000)) and
	 * leaves every card on a placeholder.
	 *
	 * Only on a real stall. In normal running nothing is overdue by a
	 * quarter of a second, so this costs one list walk and no poll. */
	{
		struct nscallback *scan;
		unsigned worst = 0;

		for (scan = schedule_list; scan != NULL; scan = scan->next) {
			unsigned late = nsk_sched_elapsed_ms(&scan->tv, &tv);

			if (late > worst) {
				worst = late;
			}
		}
		if (worst >= NSK_SCHED_STALL_MS) {
			nsk_sched_stalls++;
			/* Budgeted: a page that stalls once a second would
			 * otherwise fill the log. The number that matters is
			 * the worst overdue, which is how long the loop was
			 * away and therefore how long the network waited. */
			{
				extern void nsk_log(const char *);
				static int budget = 40;

				if (budget > 0) {
					char b[80];

					budget--;
					snprintf(b, sizeof(b),
						 "SCHEDSTALL late=%ums n=%u\n",
						 worst, nsk_sched_stalls);
					nsk_log(b);
				}
			}
			NSK_STKCHK_BEGIN();
			nsk_net_drain_maybe();
			NSK_STKCHK_END("stall-drain", nsk_net_drain_maybe);
			NSK_STKCHK_BEGIN();
			nsk_fetch_poll_now();
			NSK_STKCHK_END("stall-poll", nsk_fetch_poll_now);

			/* Messages are the same case as the network. A worker
			 * thread kept computing through the hold, and whatever
			 * it answered sits in its queue; frames posted to each
			 * other during it. All of that was sent before these
			 * timers came due. reCAPTCHA was the proof: its anchor
			 * held the loop 18 s, its worker (on its own thread)
			 * had answered long before, and the RPC layer's 15 s
			 * timeouts fired first -- "reCAPTCHA Timeout" with the
			 * answer one callback further down the list. */
			NSK_STKCHK_BEGIN();
			nsk_worker_poll_now();
			NSK_STKCHK_END("stall-workers", nsk_worker_poll_now);
			NSK_STKCHK_BEGIN();
			browser_window_post_message_flush();
			NSK_STKCHK_END("stall-pmsg",
				       browser_window_post_message_flush);
			nsk_clock_raw(&tv);
			tv_start = tv;

			/* The poll may have emptied the list. */
			if (schedule_list == NULL) {
				nsk_sched_empty++;
				return -1;
			}
		}
	}

	/* reset enumeration to the start of the list -- only now, with the
	 * list in the state the walk will actually see */
        cur_nscb = schedule_list;
        prev_nscb = NULL;
	nexttime = cur_nscb->tv;

        while (cur_nscb != NULL) {
		nsk_sched_examined++;
		/* Due EXACTLY now counts as due.
		 *
		 * The clock has 10ms granularity, so a callback scheduled at
		 * 0ms gets tv == now -- and a strict > refuses to run it
		 * until the clock ticks, while the wait computed at the
		 * bottom is nevertheless zero, because the next event is
		 * "less than a millisecond away". The main loop then comes
		 * straight back and spins out the whole tick, and every other
		 * timer on the list, the fetcher poll included, waits that
		 * tick out with it. On a bbc.com load that was 792541
		 * scheduler passes, 791996 of them returning zero and firing
		 * nothing, at 6000 spins a second for two minutes.
		 *
		 * Spelled out rather than as timercmp(..., >=): the fallback
		 * macro in utils/sys_time.h is the broken form,
		 *   (a->tv_sec cmp b->tv_sec) || (secs equal && usec cmp)
		 * whose first clause is already true for >= whenever the
		 * seconds match, so every callback in the current second
		 * would fire at once. */
                if (tv.tv_sec > cur_nscb->tv.tv_sec ||
		    (tv.tv_sec == cur_nscb->tv.tv_sec &&
		     tv.tv_usec >= cur_nscb->tv.tv_usec)) {
                        /* scheduled time */

                        /* remove callback */
                        unlnk_nscb = cur_nscb;

                        if (prev_nscb == NULL) {
                                schedule_list = unlnk_nscb->next;
                        } else {
                                prev_nscb->next = unlnk_nscb->next;
                        }
			if (schedule_tail == unlnk_nscb) {
				schedule_tail = prev_nscb;
			}

			{
				/* tv is fresh here: read at pass start and
				 * re-read after every fire, so it doubles as
				 * the pre-dispatch stamp. */
				void (*cb_fn)(void *) = unlnk_nscb->callback;
				struct timeval cb_pre = tv;
				struct timeval cb_post;

				NSK_STKCHK_BEGIN();
				unlnk_nscb->callback(unlnk_nscb->p);
				NSK_STKCHK_END("callback", cb_fn);
				nsk_sched_fired++;

				nsk_clock_raw(&cb_post);
				{
					unsigned int cb_ms =
						nsk_sched_elapsed_ms(&cb_pre,
								     &cb_post);

					nsk_sched_top_note(cb_fn, cb_ms);
					nsk_sched_win_note(cb_fn, cb_ms);
				}

				/* Keep the network moving between callbacks:
				 * a pass can spend its whole 100ms+ budget on
				 * heavy nodes, and the fetcher poll is just
				 * another node waiting its turn. Rate-limited
				 * and delivery-free; see https_kolibri.h. */
				NSK_STKCHK_BEGIN();
				nsk_net_drain_maybe();
				NSK_STKCHK_END("drain", nsk_net_drain_maybe);
			}

                        free(unlnk_nscb);

                        /* need to deal with callback modifying the list. */
			if (schedule_list == NULL)
				return -1; /* no more callbacks scheduled */

			/* A pass with a stale clock starves timer CHAINS: a
			 * callback that runs for N ms and re-arms itself at
			 * +0ms is "not due yet" against a clock N ms old, so
			 * one hop fired per main-loop turn and the turn then
			 * WAITED the phantom N ms the comparison computed.
			 * React's scheduler is exactly such a chain -- its
			 * hydration commit crawled hop-by-hop and bbc.com
			 * looked frozen mid-render (as did the re-box
			 * debounce, REBOXCB never seeming to fire). Take a
			 * fresh clock so work scheduled by the callback is
			 * eligible in this same pass -- but cap the pass, or
			 * a self-re-arming 0ms chain would starve input and
			 * paints entirely. */
			nsk_clock_raw(&tv);

			if (++fired >= 32) {
				nsk_sched_capped++;
				return 0; /* re-enter after event handling */
			}

			/* Hand the main loop back so the keyboard, the paint
			 * and the fetcher poll get their turn; whatever is
			 * still due is fired on the next pass, which follows
			 * immediately (this returns a zero wait). */
			if (nsk_sched_elapsed_ms(&tv_start, &tv) >=
			    NSK_SCHED_PASS_BUDGET_MS) {
				nsk_sched_timecap++;
				return 0;
			}

                        /* reset enumeration to the start of the list */
                        cur_nscb = schedule_list;
                        prev_nscb = NULL;
			nexttime = cur_nscb->tv;
                } else {
			/* if the time to the event is sooner than the
			 * currently recorded soonest event record it
			 */
			if (timercmp(&nexttime, &cur_nscb->tv, >)) {
				nexttime = cur_nscb->tv;
			}
                        /* move to next element */
                        prev_nscb = cur_nscb;
                        cur_nscb = prev_nscb->next;
                }
        }

	/* make rettime relative to now -- the CURRENT now, not the clock the
	 * pass started with, or the wait overshoots by however long the
	 * callbacks above ran */
	nsk_clock_raw(&tv);
	timersub(&nexttime, &tv, &rettime);
	if (rettime.tv_sec < 0) {
		/* Due in the past but not fired: timercmp() above is a strict
		 * >, and the clock has 10ms granularity, so a callback sits
		 * here for a whole tick with the loop spinning on a zero
		 * wait. Counted separately from the fire cap because the two
		 * want opposite fixes. */
		nsk_sched_overdue++;
		return 0; /* already overdue: come straight back */
	}

	NSLOG(schedule, DEBUG,
	      "returning time to next event as %ldms",
	      (rettime.tv_sec * 1000) + (rettime.tv_usec / 1000));

	/* return next event time in milliseconds (24days max wait) */
	{
		int ms = (rettime.tv_sec * 1000) + (rettime.tv_usec / 1000);

		if (ms <= 0)
			nsk_sched_ret0++;	/* next event under a ms away */

		return ms;
	}
}


/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
